> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-client-retained-inventory-pages--tier-2-design-2026-11-05"></a>

### Client retained inventory pages — Tier 2 design, 2026-11-05

**Frame / Patterns & Conventions Found:** deeper container and Store navigation
needs its installed source pages to remain live while child views are displayed.
`tools/client/browser_views.cpp:32` partitions twenty owned rows; `:1148` replaces
all live views of the same kind. Its dependency cleanup (`:213`, `:247`) makes
only one pass, which cannot cover a deeper chain when children occupy earlier
slots than parents. Existing request IDs, snapshots, install acknowledgements,
`require_with_context`, and batch close APIs are the reusable boundaries. This
step completes that client lifecycle prerequisite; workbench navigation and
ancestor-aware preview integration still require their own acceptance checks.
Plan B is to keep the current one-level UI until those consumers are ready.

**Real data / platform / cost:** a read-only scan of all 609 Awakening CAF files
found 294 explicit grid arrays and 322 inline inventory Item entries, all at the
first containment depth; no deeper inline Item grid was present in that scan.
Blueprint expansion and Store stock are not measured by that scan. The earlier
guild sample has Store stock counts 27, 156 and 0. The common case is therefore
the current placed-owner page. ASSUMPTION: authored nested containers must work
even though this corpus has none — existing local navigation and native nested
fixtures define that requirement. Linux client owner-thread processing, bounded
GNS queues and the existing 32 server interests constrain this change. Keep the
original twenty partitions and add twelve shared overflow rows used only by
inventory/list pages. Cost is twelve empty BrowserView values per connection,
plus the bounded snapshots actually retained; no eager document fetch. Report
`sizeof` in verification rather than inventing a byte estimate. Page ancestry
and close expansion scan at most 32 rows per level; no performance improvement
is claimed. All scans use contiguous indices; full ObjectHandles are wire
identities, not native object pointers.

**Architecture Decision / batch transform contract:** existing 1..16 page,
information, record and Variables selections (icons 1..128) may name one live
installed grid or Store-list request as their source. Every Item must occur in
that exact source snapshot. Value-only list rows grant no membership; separate
sources cannot be unioned. Each row retains the root Area request and optionally
one earlier source-page request. The latter must strictly decrease along the
chain, have matching world/source/Area identity and a complete correlated
snapshot. Server authorization remains authoritative and wire messages unchanged.
A complete install retains the source-page ancestors needed by its new rows;
other same-kind rows and their descendants retain replacement semantics. Closing
or invalidating an ancestor releases every descendant regardless of slot order.
No extra retention flags, pointer graph or duplicate membership table is added.

**Component Design / Implementation Map:** extend `browser_views.{hpp,cpp}`
with shared grid/Store membership validation, bounded overflow allocation,
ancestor-aware installation and transitive close/invalidation. Reuse that capacity
query in `browser_inventory.cpp` and `browser_lists.cpp` so controllers do not
wait forever on occupied fixed slots while overflow is free. Update
`browser_area_presentation.cpp` list cleanup capacity to cover its two dedicated slots and twelve possible
overflow slots within the existing <=16 explicit-close batch. Extend
`tests/server_browser_views.cpp` with actual encoded receipt/install chains,
Store/value-list distinction, mixed-member failures, replacement, resync,
late acceptance, capacity and malformed ancestry checks. No new module, library,
protocol, source-project write or NWN-specific selection policy is needed.

**Data flow / errors / lifetime:** request -> validate one complete installed
source -> queue existing open -> receive/validate bounded snapshot -> install
while retaining its ancestors -> acknowledge. No child starts before source
installation acknowledgement. Invalid input, stale/closing parents, exhausted
slots and queues leave existing rows, counters and outputs unchanged. Cleanup
fails atomically if its bounded control queue cannot accept the entire cascade;
the existing caller then resets the connection. Consumers continue to own their
copied presentations and must release them before closing their sources.

**Simplification pass:** reuse the existing row table and earlier request IDs;
retain only selected source pages, never the entire containment graph. Compute
ancestry at transitions instead of maintaining another mutable graph/cache.
Use one membership path for grids and Store stock; other lists remain values.
Keep all non-page slot limits unchanged. No change to asset acquisition or icon
texture ownership in this prerequisite.

**Build Sequence / Define done / Verify:** implement lifecycle and focused tests,
then build with -j2 and run BrowserViews, record/catalogue and existing client
inventory/list/Details tests under bounded timeouts. Prove three-plus page levels,
exact Store page membership and complete cleanup including reverse slot order.
A single live descendant after ancestor resync, or replacement closing its own
source, disproves this design. Record code review, format/ledger/history checks
and evidence here. This is not GUI acceptance: subsequent work must wire bounded
Back/navigation state, reacquire the selected Store page, and preserve trusted
ancestor context for previews before the deeper UI gate can close.

<a id="legacy-client-retained-inventory-pages--evidence-2026-11-06"></a>

### Client retained inventory pages — evidence, 2026-11-06

Implemented the lifecycle prerequisite described above. Grids, Store stock,
selected information, records, Variables and icons reuse exact installed-page
membership. Child grid/list installation retains its required source ancestors;
unrelated replacement, close and resync release the complete descendant closure,
including children allocated before their parents. No wire or server policy
changed. Normal server workbench controllers still enforce their existing one-level
navigation limit; this checkpoint does not claim deeper UI or preview acceptance.

Linux verification artifacts are under `tmp/server-client-verification/`:

| Artifact prefix `nested-client-pages-` | Passing tests | Test-reported seconds |
|---|---:|---:|
| `browser.xml` | 98 | 0.061 |
| `inventory.xml` | 34 | 25.958 |
| `workbench.xml` | 39 | 28.549 |
| `list-titles.xml` | 33 | 22.537 |
| `scenes.xml` | 41 | 0.187 |
| `previews.xml` | 9 | 6.683 |

**254 distinct tests; none failed or skipped.** Nine new lifecycle tests include
three-level chains, 14-grid capacity/exhaustion/reuse, Store page membership,
Store Item presentations/Variables/icons/records, property-list overflow replacement,
no grant union across pages, stale handles/sequence/snapshots, cycles, receipt vs
installation barriers, ancestor resync, atomic queue failure and late acceptance
after close. Existing one-level Item Back, empty grids, list ownership, title/
Details parity and offscreen preview lifetimes pass. The user's inline-first,
then TLK preference is already implemented in `f801cb969` and remains verified.

All four affected targets (`rollnw_browser_test`, `rollnw_browser_scene_test`,
`rollnw_test`, `rollnw-client`) build with -j2. The final rebuild is warning-free;
it removes a shadowed local and an unnecessary message copy found by the first
build. The profile display boundary CTest, all 129 audit ledger entries,
clang-format and `git diff --check` pass. Retained historical requirements remain
byte-identical to the established `04f0ccdee` suffix.

Measured Linux layout: BrowserView **1,184 bytes**, BrowserViews **38,640 bytes**,
so twelve extra empty rows cost **14,208 bytes per connection**. Snapshots add
only their actually retained bounded pages. No latency improvement is asserted.
The simplification pass removes duplicated inventory/list/record capacity probes
and uses existing request IDs instead of another mutable ownership graph.
Invalid inputs and capacity failure preserve existing state; cleanup is atomic
with respect to the bounded control queue. Final self-check found no new profile
policy, native ownership, source-project writes or speculative protocol fields.

`nested-client-pages-verification.json` records the exact test inventory and
limits. No new normal-shell graphical run or hardware GPU/Windows validation was
performed for this internal prerequisite. Installed binaries remain at the last
verified `2730ba0cf` checkpoint. Next: wire bounded retained workbench parents and
Back navigation, explicitly reacquire a selected Store row's page, and finish
trusted ancestor context for previews. Those gates and the remaining plan stay
open; passing lifecycle tests does not complete the server-client goal.

<a id="legacy-nested-grid-workbench-navigation--tier-2-design-2026-11-06"></a>

### Nested grid workbench navigation — Tier 2 design, 2026-11-06

**Frame / data / platform:** turn the verified page lifecycle into normal Item
inventory navigation. Existing `browser_workbench.cpp:247` retains one page and
has a separate nested-section branch; Details, Appearance and Lists each assume
that page's owner is the selected placed object. Input is an explicit current
read-only widget edge plus immutable installed page batches and a placed Area
selection. Output is the existing Details/section widgets, Item preview demand,
and Back to each containing inventory. The 609-CAF scan above contains only
one-level inline inventories; multi-level fixtures supply the missing cases.
Linux owner-thread execution, the existing fixed 32 interests and the registered
widget texture-cache address are constraints. No new UI, native client objects,
wire fields or profile policy. Store page reacquisition and trusted ancestor
preview context remain required parts of the full navigation gate, not removed
requirements; do not promote an intermediate build as completed nested browsing.

**Patterns & Conventions Found / Architecture Decision:** reuse BrowserObjectTarget
for root plus selected Item/source page, BrowserInventory for each acquired grid,
and the existing widget parent titles/Back control. Replace the single optional
parent with contiguous value frames containing its controller, inactive rows and
title. Keep only the visible widget's registered icon cache; inactive frames never
own textures. Use one ordinary section dispatcher for placed and nested owners,
with unsupported nested sections rejected before issuing requests for the root.

**Batch contracts / ownership / errors:** add a <=128 Item batch query over live
page ancestry, returning the placed inventory owners atomically; validate exact
snapshot correlation, decreasing request IDs and one source membership per Item.
Details/Appearance/Lists compare the result with their captured Area selection;
Variables validates the returned owner against the Area snapshot. Extend the
inventory demand with its actual owner and optional source-page context; its
placed selection remains stable for viewport and session checks. A frame's rows
and page remain live until Back, selection change or invalidation. Retain at most
12 parent frames, reserving the existing grid capacity for the current page and
one replacement. Over-depth/stale edges preserve the current view and report an
error. Invalid ancestors clear consumers without automatic reopen; explicit Back
can return to the nearest still-admissible parent, including the placed root.

**Cost / simplification:** no performance improvement is claimed. Each retained
parent adds one installed controller and owned page presentation; installed
controllers have already released transfer staging. Installed-parent validation scans at
most 12 frames on the client owner thread. Resolve membership/ancestry once at
request entry; immutable context and transitive invalidation fence subsequent
frames without rescanning each ancestor snapshot. The common one-level path remains
one parent. Reuse full server handles only as identity, contiguous frame indices
for traversal, and bounded snapshot scans instead of a second containment index.
Remove the duplicated nested section dispatcher and capacity/lifetime rules;
restore retained rows instead of downloading their inventory pages again.
ASSUMPTION: Item previews inside deeper containers need ancestor context beyond
the current direct-parent contract — keep preview parity explicitly unverified
until that remaining server/profile design is implemented and tested.

**Component Design / Implementation Map / Build Sequence:** update
`browser_views.{hpp,cpp}` with the atomic owner query; reuse it in
`browser_details.cpp`, `browser_lists.cpp`, `browser_appearance.cpp` and
`browser_variables.cpp`. Extend `browser_inventory.{hpp,cpp}` with selected-owner
context while keeping the direct-entry wrapper. Replace retained-parent state in
`browser_workbench.{hpp,cpp}` and remove one-level widget capture restrictions in
`object_workbench_view.cpp`. Extend existing browser/controller/DOM fixtures for
multiple containers, nested section targets, Back/page/selection/cache retention,
invalid ancestors, stale clicks, capacity and cleanup. Build -j2, run bounded
focused regressions, then record evidence. Normal-shell graphical nested fixtures,
Store selection/reacquisition and ancestor-aware preview parity remain explicit
acceptance work before promoting the complete navigation gate.

**Define done / verify:** a selected contained Item can acquire only its own
grid, inspect a child, and return through multiple preserved parents using the
normal UI. Exact server identities, immutable sources and read-only mutation
barriers survive each transition. A Back operation that refetches an already
retained inventory page, changes the area selection, loses selected rows, closes
an ancestor early or displays another owner's section falsifies this step.

**Observed lifecycle corrections during verification:** the multi-level fixture
reproduced parent invalidation when a later grid replaced the parent icon interest,
and loss of parent pixels when the icon compositor pruned to the child batch.
Retire acknowledged icon interests after publication; immutable page lifetime
continues to fence their owned rows/pixels. The existing icon cache gains owned
retained source names, rebuilt only on parent-frame changes. Composition keeps
those pixels across registry publication and prunes released names on the next
batch. Native callers have no retained names and keep their current behavior.
This adds one string per referenced ancestor row across at most 12 retained
pages. Wire validation bounds grid cells/equipment, and the assembler admits at
most 128 distinct Items per page. Each referenced pixel buffer remains once in
the registered widget cache;
it does not copy buffers into frames or run row scans every frame. Changes also
touch `tools/ui/smalls_item_icons.{hpp,cpp}` and their existing tests. Reject
malformed layer batches before modifying either cached pixels or output. Verify
pixel-buffer identity through child composition, resource publication and Back,
and release after the parent lifetime ends. No performance claim is made.

The same regression also reproduced an Item preview reset when child composition
advanced the cache generation despite retaining the parent's exact pixels.
`item_preview.cpp` now recognizes explicitly retained sources on that generation
transition and preserves the preview/camera/gender state. Stable frames keep the
existing generation check; the bounded retained-source search runs only when the
cache generation changes. Missing, released or future-generation sources retain
the existing invalidation behavior. The simplification pass also removes the
workbench Lists wrapper's duplicate ancestry query; its shared begin path performs
the actual membership validation once.

**Normal-shell affordance correction:** the Item Details refresh script hides its
existing Inventory tab from `toolset.item.details`'s local ItemEditor snapshot.
External Appearance/Details deliberately bypass native refresh, so that snapshot
cannot decide whether a received Item can be inspected. For external Items the
command exposes the existing Inventory section; selecting it uses the already
bounded server grid/absence response. Native editing retains its existing
profile-owned `has_inventory` rule. This is one cold command branch, with no
extra data transfer until an explicit section selection, no rule data fetched
locally and no new UI/protocol field. Extend the DOM fixture through that actual
command route, then verify nested clicks/Back in the normal application. Also
separate the five new ancestry queries from diagnostic string-view conversion,
so argument evaluation cannot discard their failure text; assert the specific
membership failure and Item identity at the outer Details boundary.

The first recorded deep GUI batch falsified the initial affordance check: it
opened Outer container Details, but the hidden Inventory tab prevented all deeper
steps. Appearance binding exists only while its surface is active, so it cannot
identify read-only Details. Use the existing command workspace's read-only mode
before native refresh instead of adding another state flag. The regression now
executes Details with no external Appearance binding; normal native editing keeps
its existing profile check. The failed batch remains evidence, not a GUI pass.

<a id="legacy-nested-grid-workbench-navigation--implementation-and-evidence-2026-11-06"></a>

### Nested grid workbench navigation — implementation and evidence, 2026-11-06

**Implemented:** one selected workbench now follows contained Item grids through
up to 12 retained parents and returns to each with the existing Back control.
The common section dispatcher targets the displayed Item for Details, Inventory,
Variables, Appearance and assigned properties while the Area selection stays on
the placed root. A batch owner query validates exact installed-page ancestry;
stale, foreign, conflicting and excessive-depth requests cannot acquire another
owner's data. Invalidation clears values without automatic reopening, preserves
an empty read-only error header for explicit Back, and releases consumers before
their source pages. No native client Item graph, extra wire field or NWN rule was
added. The user-selected inline-text-first naming policy is preserved.

Parents retain page presentations and selected rows; their pixel buffers remain
once in the visible widget's registered icon cache. Temporary icon subscriptions
retire after installation acknowledgment. Cache generation changes preserve
explicitly retained pixels and the corresponding preview state. Back restores
the existing inventory page instead of requesting it again. The read-only Item
Details command keeps the existing Inventory tab available before Appearance has
been selected; the server returns a grid or explicit absence on demand. Native
editing still uses the existing profile-owned applicability rule.

**Verification:** 398 distinct tests pass across the following selected runs;
overlapping reruns are deduplicated by suite and test name. Durations describe
correctness tests, not interactive performance.

| Run (`nested-workbench-*.xml`) | Tests | Seconds |
| --- | ---: | ---: |
| browser | 99 | 0.063 |
| navigation | 25 | 20.993 |
| inventory | 46 | 33.035 |
| variables-details | 34 | 26.903 |
| lists-titles | 33 | 23.757 |
| appearance | 47 | 43.714 |
| dom | 20 | 7.830 |
| previews | 9 | 9.682 |
| scenes | 41 | 0.392 |
| details-final | 52 | 43.417 |
| ancestry-final | 29 | 23.436 |
| native-editors | 1 | 0.849 |

These cover multi-level child/section identity, page selection, retained-page
Back without refetch, icon-buffer identity through resource generation changes,
preview-state preservation, the 12-parent limit, stale clicks, transitive source
loss, explicit Back after loss, tab/session cleanup and read-only command/DOM
barriers. The last 29-test run repeats the affected ancestry entry points and
executes the tab command with no bound Appearance model. The native-editor test
checks the unchanged script/command path, including property selector retention.
Earlier failed fixture, icon-lifetime, preview-reset and error-header expectation
runs remain in the evidence directory; they are not counted as passing evidence.

**Normal-shell graphical evidence:** a seven-file synthetic module contains one
placed inventory owner, Outer container, Inner container and Leaf bow. This is a
deliberate multi-level fixture, not a claim about real-module distributions or a
copy of The Awakening. The recorded final run opens the Area explicitly, inspects
each Item through the normal grid controls, shows the inner Item's `level = 2`,
shows the leaf's empty Inventory response, and returns through all three parents.
All parent grids retain their icons and selected rows. Ten screenshots were
visually reviewed. The app closes normally with exit 0 and zero remaining session
cache files. All seven authored file hashes are unchanged, with no added files.
Process maps confirm software Vulkan and no Radeon driver; `LP_NUM_THREADS=2`.

The first deep GUI batch could only reach Outer container because the Inventory
tab was hidden; its subsequent clicks do not prove navigation. The final batch
uses the corrected command and coordinates observed from the normal layout.
Fixture bow models are unavailable in the installed assets, so the existing icon
fallback/no-3D message is visible; this run does not prove 3D preview parity.
Known base-resource/tileset diagnostics and the previously recorded thick green
selection outline remain separate from this navigation check. No hardware GPU,
Wayland or Windows result is added by this run.

Builds use `-j2`, with no build/test/GUI overlap. The final client/test rebuild,
profile-boundary CTest, 129-command ledger, clang-format and `git diff --check`
pass. The retained requirements/history suffix remains byte-identical to
`04f0ccdee`. Artifacts are under `tmp/server-client-verification/`:
`nested-workbench-*.{log,xml,json}`, `nested-grid-final-actions.{jsonl,log}`,
`nested-grid-fixture-sha256.json`, `make_nested_grid_fixture.py` and
`gui-nested-grid-final/`. The verification manifest records source and artifact
hashes. Installed client/server binaries are unchanged at `2730ba0cf`.

**Simplification / final self-check:** reuse one batch ancestry query and one
section dispatcher; no second containment index, per-parent texture cache,
protocol capability flag or eager inventory transfer. Membership walks bounded
contiguous page rows once at request entry; steady frames validate immutable
context and at most 12 retained controllers. Full ObjectHandles supply identity,
not pointer ownership. One visible workbench is the documented singleton over
batch requests. Invalid inputs preserve output or publish an explicit empty
error state; the existing transport and cache ownership contracts remain intact.
No unmeasured performance improvement is claimed. This satisfies the grid
navigation prerequisite, not the complete nested-browsing gate or the plan.

**Next required work:** design and implement selected Store-row page reacquisition
before inspecting its Item; do not retain an unbounded Store-wide membership
grant. Separately define trusted ancestor context for previews without changing
the existing profile producer's direct-parent argument. Verify both through
normal-shell navigation and preview parity before promoting the complete build.
Legacy ARE/other document routes, large-area measurements, hardware GPU/Windows
and the remaining authoritative-editing gates remain open.

<a id="legacy-selected-store-row-navigation--tier-2-design-2026-11-06"></a>

### Selected Store row navigation — Tier 2 design, 2026-11-06

**Frame / data / platform:** finish normal Store-to-Item navigation, including
return to the existing list and nested grids. Store display rows already contain
full server ObjectHandle keys (`object_list_presentation.cpp:29`); the selected
index is a position in the installed profile's ordered list. BrowserLists owns
only incomplete staging, while VirtualListHost owns the complete displayed rows
and selection. It retires earlier page interests and retains the final one, so a
row from an earlier page is not an admission source. The recorded guild sample
has 27, 156 and zero stock entries; the installed UI caps display at 1024, while
the generic list contract permits 65535. ASSUMPTION: users usually inspect one
selected row at a time — affects the singleton UI controller, not wire batching.
Rows are stable at their exact Area source sequence; selection and subscription
state are volatile. Linux owner-thread execution, 32 bounded interests, existing
128-row/16-selection transfer APIs and no native client objects constrain this
work. No Store category, price or NWN policy enters transport. Re-reading
`rad_guild_002.caf.json` confirms the 27/156/0 counts across its stock arrays;
purchase-filter arrays are not stock. The profile's existing range producer
projects only the requested rows, while native membership validation still
checks them against authoritative stock; this change does not optimize that scan.

**Patterns & Conventions Found / Architecture Decision:** reuse BrowserLists,
VirtualListHost publication/generation identities and the existing list capture,
transfer and install-acknowledgment path. On an explicit inspect gesture, request
one row at its displayed index and validate its full Item handle and total before
installation. Installation replaces the list controller's final page interest
with this selected-page interest; the complete owned display and its publication
stay unchanged. It does not grant the whole Store. Reopening the same admitted
row can reuse its still-live page. Invalid input preserves the prior consumer;
failed reacquisition retains list display and a diagnostic, with no auto-retry.

**Batch contract / component design:** requests use the existing plural list
interface with one `{owner, surface, language, first, count=1}` selection. Output
is an installed source page for exactly the selected Item, not an Item object or
borrowed UI row. BrowserLists owns the pending request and captured selection
until explicit cancel/replacement or transfer failure. Source sequence, host
generation/publication, selected index/key and returned owner/range/total/member
must match before handoff. Wrong/missing members, changed selection, source loss,
timeouts or capacity exhaustion reject; cancellation closes only owned requests.
This is a true singleton selection controller for the one displayed inspector;
the lower protocol remains batched. No DOM/string/VM borrows cross frames.

**Implementation Map / Data Flow:** first extend `browser_lists.{hpp,cpp}` with
selected-member reacquisition and focused controller tests. Then extend the
existing captured Store inspect edge with list publication/selection identities,
retain the root Store controller while the Item is visible, and compose it with
the current grid-parent stack. Back restores its existing list/selection. Use
existing Item icon acquisition/preview paths for the selected admitted member;
if reuse needs a shared helper, extract the concrete acquisition work rather than
introducing a Store-specific renderer. Item Properties must retain the Store
source while installing another list. Cleanup releases Item consumers, nested
grid ancestors and the Store source in that order. Trusted ancestor preview
context remains a distinct required server/profile contract, not silently
reinterpreted direct-parent data.

**Cost / simplification:** the normal gesture adds one bounded compressed row
transfer and one existing subscription, replacing the prior final-list interest.
No complete-list row copy, full Store reacquisition or persistent membership index is
needed. Host lookups and fixed BrowserViews scans serve the cold gesture; stable
frames use existing immutable context checks. Full handles are identity values;
contiguous rows/indices carry traversal. No new pointer-heavy hot path, worker,
protocol version or performance improvement is proposed. The simplest fallback
on failure is the retained list plus explicit retry/section navigation.

**Define done / verify / build sequence:** prove earlier-page, final-page and
single-row selection; exact identity/index/total checks; no row republication;
receipt/install barriers; stale clicks/selection/publication/source rejection;
failure and cancellation before/after acknowledgment; read-only script/DOM
barriers; nested grid and Item-section use; and Back retaining list/selection.
Use headless controller tests, existing server/transport admission evidence and
normal-shell software-Vulkan checks of a multi-page fixture. Hash authored files
before/after. Build at `-j2` and run bounded checks without build/test/GUI overlap.
A passing reacquisition test alone does not complete Store navigation. Do not
promote the complete browsing build until ordinary clicks, icons and previews
also pass. Hardware GPU/Windows and all remaining plan gates stay open.

<a id="legacy-selected-store-row-navigation--reacquisition-evidence-2026-11-06"></a>

### Selected Store row navigation — reacquisition evidence, 2026-11-06

Implemented the first controller stage of the design above. BrowserLists now
accepts one explicit selected Store row from its own installed host publication,
requests that single row through the existing list batch path, and verifies its
Item handle and total at the original Area sequence. It waits for installation
acknowledgment before reporting the member ready. The selected-page interest
replaces the old final-list interest; the complete displayed rows, publication
and selected index are preserved. Repeating the same admitted selection sends no
additional request. The controller contains one owned selector/identity and
request lifecycle; it adds no rows proportional to Store size or new native
client objects. Pending cleanup handles at most two owned list requests.

Invalid preflight preserves the previous demand. Wrong/missing members, changed
totals and selection changes during acquisition fail only the attempted handoff
and retain the displayed list. An explicit retry can replace the failed attempt.
Session/Area/publication loss clears readiness and follows the existing consumer
cleanup rules; a replacement publisher's rows survive. Contextual errors include
Store owner, selected index/key, request and returned total/row count. A failed
connection cannot start another selection request. There is no automatic retry.

**Verification:** 73 distinct tests pass: 49 list/selection/workbench-list tests
in 41.579 s and 24 composed workbench/nested-grid tests in 22.843 s. These include
15 new selection tests covering indices 0, 127, 128 and 155 of a 156-row list,
the one-row case, receipt versus applied acknowledgment, reuse without refetch,
unchanged row-buffer address/publication/selection, exact member/total checks,
changed selection before opening/after acceptance/after receipt/after installation,
explicit retry, failed connection/capability admission, transfer timeout, two-
request cleanup, publisher replacement and Area loss. The earlier-page cases
prove the selected row is reacquired even after its original page was retired.
The received-page path admits Item properties only after installation, using
existing full ObjectHandles and source-page admission. Test times are correctness
run durations, not latency or throughput claims.

The final `-j2` build rebuilds client and tests without warnings; no build/test
overlap occurred. Profile-boundary CTest, 129-command ledger, clang-format and
`git diff --check` pass. The retained requirements/history suffix remains
byte-identical to `04f0ccdee`. Evidence is under
`tmp/server-client-verification/`: `store-member-{controller,lists-final,workbench}.{log,xml}`,
`store-member-{build,final-build,boundary}.log` and
`store-member-verification.json`. No new graphical, transport, hardware GPU,
Wayland or Windows evidence is claimed. Installed applications are unchanged.

**Simplification / final self-check:** one-row acquisition reuses the existing
capture/transfer/installation path and replaces the final interest instead of
adding a separate membership cache or retaining every Store page. It copies no
complete display list, changes no wire contract and introduces no game-specific
rule. The one-inspector controller is the documented singleton over batch APIs;
all stored state is owned and traversal uses bounded arrays/indices. Bad input
and failure behavior are explicit. Existing native membership scanning remains
unchanged; no unmeasured speedup is claimed.

**Still required:** wire the existing Store inspect control using captured list
generation/publication and selection identities; retain the Store controller
while Item sections/nested grids are visible; restore its list/selection on Back;
and share the existing icon asset preparation/compositor for the selected Item.
Complete normal-shell graphical acceptance and trusted ancestor-preview parity.
This checkpoint is an admission prerequisite, not completed Store navigation or
completion of the overall plan.

<a id="legacy-selected-store-row-navigation--composition-implementation-2026-11-06"></a>

### Selected Store row navigation — composition implementation, 2026-11-06

The next composition step uses the design above. `object_workbench_view.cpp:3262`
already captures pressed Inspect/Back controls, and `browser_workbench.cpp:308`
consumes their publication tokens on the owner thread. Extend that token with the
existing list generation/publication and full row key; share its validation
between DOM application and frame consumption. Reject stale captures without
changing the displayed consumer. Keep native navigation unchanged.

A Store is a placed root in this path, so retain at most one Store frame beside
the existing contiguous grid-parent vector. It owns the moved BrowserLists and
its title, while the host keeps rows/selection in place. Include this frame in
the existing twelve-parent bound. A separate pending-gesture bit permits a
handoff only after explicit Inspect and the selected-row install acknowledgment;
an already admitted row cannot reopen itself after Back. The normal stable frame
checks the existing source lease, without copying list rows. No new protocol or
profile logic is required. Cleanup releases descendants before the Store source.

Modify `browser_workbench.{hpp,cpp}`, `object_workbench_view.{hpp,cpp}` and their
existing controller/DOM tests. Reuse the common section dispatcher for Item
Details, Variables, Properties, Appearance and nested grids. Explicit Back
restores the retained list, rebinding its Details publication; source loss keeps
Back available and reacquires only on the user's explicit return. Store Item
icons still require the shared acquisition step recorded above before this
combined navigation work can be promoted. Existing local fixtures cover bounded
range and publication failures; add multi-page composed navigation, stale DOM
edges, failure/cancel and Back checks. No latency improvement is claimed.

<a id="legacy-store-navigation-gui--notice-layout-correction-design-2026-11-06"></a>

### Store navigation GUI — notice layout correction design, 2026-11-06

The software-rendered 1280x800 Store list exposed a pre-existing layout error:
the read-only notice precedes a 100%-height Area surface inside block-flow
`#workspace_content`, placing the action bar partly below the window. The
application can prepend two notices (read-only status plus a diagnostic), whose
height depends on wrapping. The normal shell must retain those messages and
allocate only the remaining height to the existing document.

Use a flex-column notice wrapper and one remaining-space document container only
when the existing read-only notices are present. Preserve the document's block
flow inside that container; do not hardcode a notice height or change the native
workspace. Cost is two DOM nodes and one flex layout on content hydration. Modify
`client_application_workspace.cpp` and `ui/panel.rcss`; verify actual CSS with
one/two notices, wrapped diagnostic text, two viewport sizes, and a hit-testable
Store Inspect button wholly within the viewport. Recheck the ordinary shell and
authored fixture hashes. This is a layout correction to the existing controls,
not a new workbench or speculative layout framework.

The subsequent normal-shell navigation check retained row 131 in the host but
rebuilt its Store DOM at scroll zero on Back. Reuse the managed-list renderer’s
existing `data-scroll-selected` contract: reveal the retained selection once on
forced recreation, then allow ordinary scrolling on unchanged frames. This
removes the need for another captured offset or Store-specific scroll cache.
Verify selection 131/156 is visibly materialized after repeated DOM replacement,
that manual scrolling remains free, and that host publication/selection do not
change. Repeat the normal-shell check before accepting this navigation step.

<a id="legacy-store-inspection-and-back--implementation-and-evidence-2026-11-06"></a>

### Store inspection and Back — implementation and evidence, 2026-11-06

Implemented the navigation composition above. Pressed Store Inspect controls
capture owned list generation/publication, selected index/key and full Item
handle. DOM application and frame consumption share the same validation; an
additional preflight rejects selection changes after the install acknowledgment
but before handoff. Only an explicit gesture opens the admitted Item. Returning
with Back does not reopen it automatically. One moved Store frame retains its
source and host-owned rows beside the existing grid-parent vector, within the
same twelve-parent bound. Item sections reuse the normal dispatcher; cleanup
releases children before the Store source. Stale gestures, source loss and
reacquisition failure preserve safe navigation without implicit retry.

Integration tests exposed two real lifecycle defects: contained Item Properties
used Area-selection invalidation, closing its Store ancestor; Back to that same
placed Store also invalidated its retained list. `browser_lists.cpp` now follows
the existing contained-Details selection path, and `browser_details.cpp` preserves
the same placed selection when returning from a contained Item. Different Area
selections retain their existing dependent-interest invalidation behavior. No
protocol, server/profile rule, native object graph or storage change was needed.

**Verification:** client/test builds pass at `-j2`, with no final build warnings.
There are **150 distinct passing headless tests**: 39 workbench/navigation/icon
regressions, 49 list/reacquisition checks, 43 Details/invalidation checks, and 19
DOM/native Store checks. The latter include both new layout/scroll regressions
and the original native Store editing/save test. Coverage includes first/final
transfer-page rows, exact membership and install barriers, stale clicks and late
selection changes, nested grids and Item Properties, source invalidation,
explicit retry, cancellation, unchanged host publication/row storage/selection,
no native client objects, disabled removal and normal cleanup. The profile
boundary CTest and 129-command static ledger check pass. Formatting and diff
checks pass; the retained historical suffix remains byte-identical to `04f0ccdee`.

**Graphical checks:** the seven-file synthetic Store fixture contains 156 stock
entries and nested containers. `gui-store-navigation-final` demonstrates row 0
inspection, its level-1 Variables, its grid, the inner container, and Back through
the grid to the Store. It also opens row 131 on the second transfer page. That
run exposed the scroll restoration failure, which was fixed using the existing
managed-list selected-row reveal contract. The subsequent full repeat in
`gui-store-navigation-scroll` changed window dimensions during automation and is
retained as rejected evidence for its later clicks, not a passing navigation run.
The focused final `gui-store-navigation-return` run stays at 1280x800, opens row
155 and returns with that row visible and selected. Both accepted runs exit zero;
driver mappings confirm lavapipe with two workers and no Radeon driver. All seven
fixture file hashes remain unchanged and both session caches contain zero files
after close. The Awakening project was only read to obtain a representative Store
shape; no full project copy or source write was made.

The graphical check also found and fixed the read-only notice's full-height
layout overflow. The normal Store Inspect/Remove action bar is now fully inside
the window. One/two notices, wrapped diagnostics and two window sizes pass DOM
hit tests. Two wrapper nodes preserve existing document block layout, while the
flex parent assigns the remaining height without a fixed notice-height guess.
The existing selected-row reveal feature avoids a new captured scroll offset,
cache, controller or per-frame forced scrolling. These are the simplification
results; no measured performance improvement is claimed.

**Limits / next:** this completes the Store navigation integration step, not the
whole Store presentation milestone or server-client plan. Selected Store Item
icons still show the empty fallback; nested grid icons already work. Extract and
reuse the existing icon asset preparation/acquisition path for that selected
member, then complete the trusted ancestor-preview contract and parity checks.
The synthetic bow fixture has no matching 3D part models and cannot prove 3D
preview parity. The conspicuous selection outline and Store collection caption/
column presentation seen in these captures also remain presentation follow-ups.
Hardware GPU, Wayland and Windows were not revalidated here. Do not promote the
complete nested-browsing build yet; installed applications remain `2730ba0cf`.
Evidence, source hashes and commands are indexed in
`tmp/server-client-verification/store-navigation-verification.json`.

<a id="legacy-selected-store-item-icons--tier-2-design-2026-11-06"></a>

## Selected Store Item icons — Tier 2 design, 2026-11-06

Patterns & Conventions Found
- `browser_inventory.cpp:108` already resolves received layer batches with the
  compositor's PLT or DDS/TGA order, bounded asset requests and installed-resource
  precedence. `smalls_item_icons.cpp:260` composes received layers without native
  objects. `browser_views.cpp:729` already admits icons from installed Store rows.
- `browser_workbench.cpp:140` retains parent source names in the widget's registered
  texture cache; `item_preview.cpp:163` displays a selected source without owning
  duplicate pixels. Reuse these paths and their contextual errors/phase conventions.

Architecture Decision
- Complete the selected Store Item icon, using the same received layer batch and
  image compositor as inventory grids. Extract only their image acquisition stage;
  add a small batch demand for selected icons, fenced by its retained source page.
  Do not acquire all Store icons, synthesize an inventory grid, or create native Items.
- Real platform: Linux desktop, owner-thread frame loop, asynchronous bounded GNS
  queues, synchronous resource readers and CPU icon composition. GPU verification
  remains software Vulkan because of the earlier desktop freeze.
- Data observed: the guild Store has 156 rows; the UI admits at most 1024 rows,
  icon requests at most 128 Items, each with at most six contiguous layers. This
  UI sends a batch of one selected Item. Existing synthetic navigation data has
  three Item levels. Installed layer bytes are read locally; only missing module
  winners enter the session transfer queue. Empty layers/resources remain an
  explicit missing-icon result; malformed ranges, stale scopes and failed transfers
  reject before presentation. No claim about production layer distributions.
- The common case after installation is stable selected identity/source and owned
  pixels: validate the source, without copying pixels or repeating requests. Selection,
  source invalidation and resource publication are volatile; profile layer records
  are immutable within the admitted source sequence.

Component Design / Implementation Map
- Create `tools/client/browser_icons.{hpp,cpp}`: `BrowserIconAssets` owns catalog
  index, deduplicated image keys, current bounded batch and cursor. Preparation takes
  a validated `ItemIconViewSnapshot`; acquisition publishes nothing and advances at
  most one asset batch per call. Move the existing inventory implementation here.
  `BrowserIcons` owns one explicit batch demand (1..128 full Item handles, variant,
  source/context/session scope, received staging and aligned generated source names).
  Begin preflights before replacing; advance verifies source/request/leases, prepares
  and acquires resources, publishes the registry, composes, then acknowledges. Retire
  the temporary interest after its applied ack; the source continues fencing pixels.
  Cancel clears consumers before closing only its original request/session.
- Modify `browser_inventory.{hpp,cpp}` to use shared image preparation/acquisition,
  preserving its page, summary and publication lifecycle. Modify client/test CMake
  source lists for the shared implementation.
- Modify `browser_workbench.{hpp,cpp}`: the retained Store frame owns the selected
  icon demand. Preserve its source names alongside grid ancestors. During delayed
  Store composition also protect the currently displayed grid, then restore the
  ordinary retention set. Cancel icon interest before Store source release. Stable
  frames do no retention rebuild. Failed demands do not retry automatically.
- Modify `item_preview.{hpp,cpp}`: share the existing received-source refresh between
  inventory selection and Store selection. This singleton represents the sole visible
  preview. Keep service/cache generation checks and no-native-object behavior.
- Modify `tests/rollnw_client_browser_details.cpp` and inventory tests as needed:
  exercise selection, retained pixels, source loss, late replies, cache generation,
  batching and installed/module resource precedence using existing fixture transports.

Data Flow / Contract
- Explicit Store selection -> installed one-row membership -> selected icon batch
  -> validated contiguous profile layers -> ordered resource keys -> paced module
  acquisition -> synchronous existing compositor -> aligned source strings -> the
  existing Item panel. No changes to wire formats, core engine or profile rules.
- Owners: controller owns names/staging; session owns complete resource files; the
  registered widget cache owns pixels; preview borrows no row/VM/texture pointers.
  Full handles are required protocol identities, not pointer chasing. Batch arrays
  are linear; candidate lookup uses the existing catalog index. Installed source
  checking scans the existing bounded interest table. No new background thread.
- Bounds/errors: existing wire validator rejects layer ranges/flags; existing asset
  limits bound requests/bytes; source/session/lease mismatch fails without publishing
  a successor's state. Close failure requires reset. Missing optional images show the
  normal fallback; no implicit downloads from installed HAK/base resources.

Cost / Simplification
- Acquisition retains one catalog index (O(catalog resources)) and O(selected layers)
  keys/staging per active demand; Store selection adds one icon result and at most
  one temporary interest. CPU composition is paid once per acquired layer batch on
  this client; pixels stay in one existing cache. No measured speed claim.
- Questions 1–3 and 8 remove full-stock requests, duplicate compositor logic, copied
  pixels, stable-frame regeneration and new protocol/schema work. Existing bounded
  transfer batches already provide producer/consumer decoupling; no additional FIFO
  or lookup table is needed. If integration cannot preserve these lifetimes, leave
  Store icons unavailable and retain the current unpromoted build rather than widen
  this slice into another renderer or authoring migration.

Build Sequence / Done
1. Extract acquisition and implement the source-fenced batch controller.
2. Connect Store retention/preview; run focused inventory and navigation checks,
   including an icon finishing while a child grid is visible, cancellation/reconnect,
   invalid replies and no automatic retry/native Item creation.
3. Run the bounded software-rendered Store fixture, verify icon/Back and unchanged
   project files, record results and final self-check. Installed binaries remain at
   `2730ba0cf` until the separate trusted-ancestor preview contract/parity is finished.
   Missing pixels, old-source publication, loss of retained grid pixels, new native
   objects, or repeated requests on stable frames falsify this implementation.

<a id="legacy-selected-store-item-icons--implementation-and-open-graphical-gate-2026-11-06"></a>

## Selected Store Item icons — implementation and open graphical gate, 2026-11-06

**Correction, 2026-11-07:** the blank-pane interpretation below was incorrect;
see the [hash-verified artifact audit](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-selected-store-item-icons--artifact-correction-and-acceptance-2026-11-07).
The diagnostic history is retained; it does not establish a rendering failure.

The acquisition implementation is checkpointed separately from acceptance. The
**graphical gate is not complete**; do not promote this build or begin the next
ancestor-preview implementation until the blank-panel reproduction below is
resolved. Full gate 2 and the full server-client plan remain incomplete.

Implementation and simplification:
- Extracted the inventory's exact PLT/DDS/TGA acquisition order into
  `browser_icons.{hpp,cpp}`. Inventory and selected Store inspection now share
  catalog lookup, installed/HAK precedence, empty-module-DDS shadowing, bounded
  image requests and the existing CPU compositor. No wire/core/profile changes.
- One selected Store member owns a batch demand and aligned generated source names;
  the existing registered inventory cache owns pixels. Parent/grid sources survive
  composition. The live membership source fences the result after its temporary
  icon interest retires. Failures do not retry; cleanup does not close a reused
  request from another session.
- The displayed preview shares received-source refresh with grid inspection. A late
  icon preserves the independent 3D scene, selected gender and drag state. No native
  Item replica, new renderer, duplicate pixel cache or full-stock icon request.

Automated verification (Linux, bounded separate runs):
- `store-icons-acquisition.xml`: **33 passed**, 30.012 s. Shared inventory asset
  acquisition plus Store navigation and ten selected-icon cases: early/final row,
  stable frames, nested Back and retained pixels, late icon/independent scene,
  changed registry, source loss, reconnect with reused request ID, invalid layer
  ranges, bad preflight/capacity timeout, cancellation before acceptance, and missing
  completed cache file. The registry test initially tried to rebuild a frozen
  registry; the fixture now unfreezes it, changes generation, and verifies rejection.
- `store-icons-navigation.xml`: **33 passed**, 27.540 s. Existing workbench/nested
  navigation and selected icon regression coverage, plus a **17-Item** icon batch
  using actual bounded resource exchange to acquire only its new required module
  image. Stable frames preserve pixel pointers/request sequence; cancellation retains
  the source page. No production latency improvement is claimed.
- `store-icons-dom.xml`: **19 passed**, 8.904 s. External DOM/read-only routes and
  ordinary local Store editing regression. Union: **85 distinct passing tests**.
- Client and test builds complete with `-j2`. Final builds have no warnings;
  the first build's test-size narrowing warning was corrected. Formatting,
  `git diff --check`, profile display-boundary CTest and all **129** audited command
  IDs pass. The retained historical suffix remains byte-identical to `04f0ccdee`.

Graphical evidence and remaining failure:
- All four GUI runs use the ordinary application, the seven-file synthetic Store
  fixture, software Vulkan/lavapipe and two workers. Driver evidence confirms lvp
  loaded and Radeon absent; all exit normally with code 0, release session cache
  files, and leave all seven fixture hashes unchanged. No authored project copy or
  source-module writes. This fixture's synthetic bow part models are deliberately
  unavailable; its missing-3D warning does not establish mannequin/ancestor parity.
- `gui-store-icons` shows Stock 000's bow icon, Variables, its child grid, nested
  Item icon, and restored Store Item icon on Back. Stock 155's Details arrives but
  the entire preview pane is blank, including its static label and status text.
- `gui-store-icons-return` missed the intended Objects/Store navigation and remained
  on Area Properties. **Rejected as Store evidence**, despite its normal exit.
- `gui-store-icons-trace` temporarily logged state and called
  `item_preview_icon->GetAbsoluteOffset()` after the main context Update. This run
  displays Stock 155 correctly. Its installed icon source length is 155, preview
  revision 3, source publication 37, diagnostic length 26, and icon position
  (429.5, 396.5); these values remain stable. The trace was removed in full; no
  diagnostic hook remains in application source.
- `gui-store-icons-final` uses the normal rebuilt executable with no trace. It
  reproduces the blank Stock 155 pane at two seconds, after five more seconds,
  and across **20 further frames**. All twenty preview-region pixel hashes are
  identical. Stock 155's 3D record acquisition completed with the expected missing
  model warnings; no new icon/session failure diagnostic was reported.

Next investigation, explicitly unresolved:
- Isolate the effect of the diagnostic position read from logging/timing. A lazy
  RmlUi layout/offset or render-order fault is a **hypothesis**, not an established
  root cause. Do not fix it by adding unconditional position probes or sleeps.
- Inspect actual draw/clip data without first querying descendant screen positions;
  add a failing regression at the discovered boundary. Existing DOM assertions
  inspect element state/attributes and did not detect the blank rendered pane.
- The main UI is updated/rendered in `render_client_layout`; browser workbench
  advancement and possible markup replacement currently occur afterward inside
  `render_client_workspace`/`render_client_browser_area`. This ordering is observed
  code, not yet proven to cause this reproduction. Any restructuring requires its
  own data/cost design before edits, retaining the agreed UI.
- Only after the normal build renders both early/final Store items through repeated
  selection/Back should this graphical gate close. Then complete the separate
  trusted-ancestor preview contract. Hardware GPU, Wayland and Windows have no new
  validation from this slice. Previously observed Store outline/category-spacing
  presentation issues remain open.

Final self-check: framing, observed bounds, owners, costs, shared batch paths,
explicit failure behavior, common stable path and simplification are documented.
No speculative protocol or native-object path was added. Automated criteria pass;
graphical acceptance fails as recorded above. Evidence index:
`tmp/server-client-verification/store-icons-verification.json`, with test XML/logs,
source hashes, all GUI drivers/actions/captures and the unchanged fixture manifest.

<a id="legacy-blank-item-preview--diagnostic-design-2026-11-06"></a>

## Blank Item preview — diagnostic design, 2026-11-06

**Correction, 2026-11-07:** the blank-pane interpretation below was incorrect;
see the [hash-verified artifact audit](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-selected-store-item-icons--artifact-correction-and-acceptance-2026-11-07).
The diagnostic history is retained; it does not establish a rendering failure.

Tier 1 investigation within the existing Tier 2 presentation gate. Frame the
problem as received icon/state -> normal Item pane pixels: Stock 155 has a blank
pane in the normal build, while the earlier combined state-log/position probe
rendered it. Both static label and status disappear, so acquisition tests alone
cannot close this failure. Limit this experiment to observing the existing frame
path; do not change the UI, renderer architecture or network contract.

Patterns/data: `client_application_frame.cpp:175` hydrates and updates the RmlUi
context before drawing; `Element.cpp:355` resolves lazy absolute offsets on a
position query. The ordinary acquisition tests pass. The actual fixture has 156
Store rows and two nested containers; the failing final pane persists in 20
captures. The preceding trace combined a position query with SDL logging, so its
cause is unknown. ASSUMPTION: the same action sequence still reproduces with an
instrumented executable's probe disabled — affects whether the comparison is
causal; reject that comparison if the control no longer reproduces.

Architecture/transform: temporarily add one environment-selected probe at the
same post-Update boundary, with three modes in one executable: none, position
only, state-log only. Input is the existing external Item identity, preview
revision/source/publication and phase; output is bounded diagnostic lines or the
single discarded position result. State logs stop after 60 frames per selected
Item. No resource reads, writes, request opens or retained DOM pointers are added.
The common normal mode is one predictable branch. Temporary observation cost is
one lookup/query or one formatted log per sampled frame on the Linux owner thread;
no performance conclusion follows from diagnostic timing. Software Vulkan/two
workers only; separate bounded GUI processes, no simultaneous builds/tests/GUI.

Implementation map: temporary `client_application_frame.cpp` probe; existing
`gui_nested_properties.py` and action JSONL artifacts run the same ordinary UI.
Reuse the driver/fixture/hash checks. Remove the probe before acceptance. This is
a true singleton frame observation, not a new batch application subsystem.

Simplification: one binary avoids three source variants; separate probe modes
remove the combined experiment's ambiguity. No permanent diagnostic framework,
new threading, sleeps in application code or unconditional position workaround.
Done for diagnosis: reproduce the control and distinguish the probes, or explicitly
reject an inconclusive experiment. Done for the fix remains a normal-build GUI
pass on early/final rows and Back plus a regression at the demonstrated failing
boundary. If a broader frame/render restructuring is required, write its data and
cost design first; the original presentation and full plan scope remain intact.
