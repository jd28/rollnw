> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-inspection-delivery-and-admission--implementation-plan-2026-10-29"></a>

### Inspection delivery and admission — implementation plan, 2026-10-29

**Patterns / frame (Tier 2):** the owned producer is checkpointed at `4d40a9bcb`.
Reuse `view_protocol.cpp`'s bounded little-endian readers/writers,
`view_transfer.cpp`'s paced 24-KiB Zstd frames and receipt barrier, and
`view_subscriptions.cpp`'s trusted area grants, native bindings, pins and install
leases. `transport_gns.cpp:127` already routes admitted interests through these
stages. This slice completes common inspection wire/receipt and native/GNS
admission; BrowserViews selection/correlation and normal UI activation follow.
Do not change the normal application's route or advertise inspection to that
client before its selection adapter exists. Plan B is rejection/resync retaining
the previous complete client output and releasing the interest pin.

**Real data / platform / cost:** Linux owner-thread objects/profile and GNS reliable
bounded queues. Prior fixture counts are 11..79 presented Details rows, 19 default
sheet rows; the common case is one selected object/surface, not every area member.
Input is 1..16 selections `(full ObjectHandle, surface, language)` scoped to one
registered area. Stable labels/strings and snapshot identity change on selection,
language/resource change or authoritative sequence advance; runtime-derived sheet
values require the host to publish a sequence advance when they change.
ASSUMPTION: pinned native membership and values remain stable within the existing
read-only authority sequence — affects freshness; no gameplay delta guarantee is
introduced. Module roots/inventory descendants are outside the current area grant.
Cost: O(selected rows/text) projection/codec, at most 16 binding binary searches
and native lookups at admission, and <=16 selected-handle checks per retained
inspection during reconciliation. Snapshot wire and decoded owned storage each
<=1 MiB; <=16 snapshots / <=16 MiB aggregate per codec batch. Existing sender/global
budgets, one active transfer per peer, 120-second progress/install leases and
one cached chunk remain. VM scratch and previous installed UI state are separate.

**Architecture / batch contracts:** add `ViewKind::inspections = 3` and an owned
`InspectionViewSnapshot { context, area, views }`, with no persistence IDs or
edit metadata. RNWV v1 kind 3: ordinary 32-byte context header, area:u64,
selection count:u32, then handle:u64/surface:u8/language:u32, row count:u32 and
length-prefixed group/label/value strings. Existing producer limits and strict
UTF-8/NUL rules apply before publication. RNWT v1 adds kind 3 without changing
its 48-byte frame header. RNVI inspection controls use explicit v2, retaining
the 54-byte base header/count and 13-byte selection rows; existing area/name
controls remain byte-identical v1. Non-open controls carry no selections. Old
peers reject the unknown kind/version. These codecs validate syntax/context;
application installation must also compare the returned area/ordered selections
with its original request before presenting it, as it already does for area data.

Inspection requires independent `read_inspection_views` capability (bit 8).
Permission and granted-area membership precede native reads. Every selection must
be the root or a directly placed object in its trusted sorted binding table;
all are validated before any profile capture. No fallback to all object fields or
inventory traversal. Owner-thread capture produces one immutable snapshot at the
assigned subscription/sequence. A subscription retains selected handles for stale
native detection; no native pointer crosses capture. Close/cancel/disconnect,
revocation, service/incarnation/sequence changes release pins/staging through the
existing lifecycle. Receipt remains distinct from applied. Any malformed frame,
unsupported tag, duplicate selection, oversized count/text or stale identity has
explicit reject/resync behavior and cannot overwrite old complete output.

**Implementation map / sequence:** extend view_protocol.hpp/cpp and
view_interest.hpp for the snapshot/selection schema; view_transfer.hpp/cpp for
kind dispatch and per-kind staging limits; view_subscriptions.hpp/cpp for the
capability, bound selections and stale checks. Use the existing GNS dispatcher
and trusted grant API without adding catalog discovery/UI support yet. Extend
server_view_protocol/interest/transfer/subscriptions/transport tests and the
profile-consumer guard. No new serializer framework or transport state machine.

**Simplification / done:** share the existing transfer, pin, lease and install
machinery; request only selected data and preserve existing area/name bytes.
Verify strict/truncated/corrupted codecs and atomic output, a multi-chunk compressed
inspection, stale/mismatched contexts, cancellation/duplicates/leases, denied
foreign and nested-inventory objects, stale native handles and sequence changes,
and two independently granted GNS peers with receipt/applied/close/disconnect.
Measure actual raw/framed bytes for a deterministic fixture, without claiming a
production compression ratio or FPS gain. Build client/server and focused test
binaries at -j2; no desktop/GPU launch. Record Linux evidence, unresolved module/
list/BrowserViews integration and Windows/GPU checks in this same plan.

<a id="legacy-inspection-delivery-and-admission--implementation-and-evidence-2026-10-29"></a>

### Inspection delivery and admission — implementation and evidence, 2026-10-29

**Implemented:** the common snapshot/transfer path now carries inspection kind 3.
RNWV v1 encodes ordered selected-object presentation batches; RNWT v1 delivers
bounded compressed parts through the existing sender/receiver. RNVI v2 is used
only for inspection controls and their 13-byte selection rows. Area/name controls
remain v1 with unchanged bytes/layout. Snapshot decoding stages and validates the
whole payload before publication, including context, strings, counts, selections
and presentation headings. Inspection wire and owned decode limits are each
1 MiB, with the existing 16-entry/16-MiB aggregate codec limit. Sender and receiver
retention now apply each kind's own limit (including the existing 1-MiB names
limit), not the larger area limit for every kind.

`read_inspection_views` is a separate trusted capability. The server verifies the
entire selection against the granted area's sorted native bindings before
calling the selected-profile producer. Area roots and direct placements are
allowed; foreign roots, unbound objects and inventory descendants are denied.
The existing GNS dispatcher carries the new kind without a second transfer queue
or protocol state machine. Capture/receipt/applied/close keep their existing
sequence, pin and lease rules. Inspection subscriptions retain <=16 full handles
for reconciliation; native replacement invalidates the subscription even if its
area root is still live. No inspection capability is automatically granted or
advertised by catalog discovery yet; that is paired with the forthcoming
BrowserViews support. Ordinary read-only clients therefore retain their existing
behavior.

**Identity correction found during admission review:** ObjectManager's pool
lookup checks slot/version, not the handle's type byte. The inspection producer
and reconciliation now also compare the resolved object's full native handle.
Tests cover forged type bytes and native-handle replacement. No ObjectManager
refactor or new identity scheme was introduced.

**Verification (Linux, headless):** all final focused runs pass: 53 protocol/
compression/transfer tests, 78 native workspace/profile tests, 35 GNS/workspace
transport tests and 86 browser/asset/lifecycle tests — 252 passing tests total.
Two optional real-CAF corpus tests skipped with `ROLLNW_WORKSPACE_CORPUS` unset.
Client/server and all four test binaries built at `-j2` without warnings. Logs
and XML: `tmp/server-client-verification/inspection-wire-*`.

New coverage includes strict/truncated/corrupted payloads and controls, version/
kind mismatch, UTF-8/NUL and allocation/count/text limits, all-or-nothing output
when a later payload fails, exact ordered selections, multi-chunk receipt,
inner/outer context mismatch, cancellation and expiry preserving previous output,
default denial, all-selection area membership, inventory exclusion, native
replacement, and independent install/close state. The native placement test uses
the prepared `cloth028.uti` fixture; an unprepared Item correctly fails existing
root registration and is not a valid substitute for that setup.

The two-peer native GNS fixture obtains one English and one French inspection of
the same area through explicitly granted connections. The English name/comment
payload exceeds one decoded chunk; the French selection remains independent.
Receipt does not imply applied. Close, cancellation, client disconnect and
session-generation revocation release pins without disturbing the other client.
These are two real GNS connections with the common client receiver, not graphical
application acceptance. No local client native deserialization is involved.

**Measured fixture cost:** the deterministic repeated-text inspection encodes to
65,895 RNWV bytes and three RNWT data frames totaling 440 bytes, including frame
headers/compressed payloads but excluding control/request/receipt messages.
This confirms bounded compression/pacing on that synthetic input; it is not a
production compression ratio, CPU/latency benchmark or FPS claim.

The 129-command ledger, expanded profile-consumer boundary guard and
`git diff --check` pass. Retained issue history remains byte-identical to
`04f0ccdee`. The prior module-save fixture failure remains documented; this slice
did not change or rerun that unrelated authoring fixture.

**Simplification / self-check / remaining boundary:** common reader/writer,
compression, transfer, trusted grant, pin and install machinery were reused;
only the selected rows travel. Native pointers remain short owner-thread borrows;
connection/root indices and owned handles/arrays survive transfer. Bounds and
failure behavior are explicit and tested. There is no parallel editor schema,
authoring protocol, speculative inventory traversal or scheduler change.

Next, add BrowserViews inspection selection/cancellation/receipt correlation with
its original area and ordered selections, paired capability discovery/granting,
and the existing read-only Details adapter. The common receiver checks complete
schema and subscription context; callers must check those requested selections
before UI installation. Module-root and list/inventory inspection need separate
admission/field contracts. Normal viewport activation, live gameplay version
publication, large-area frame timing, Windows and new-route GPU/graphical parity
remain gated. No new GUI/GPU run or normal editing activation is claimed.

<a id="legacy-browser-inspection-selection-and-presentation--implementation-plan-2026-10-29"></a>

### Browser inspection selection and presentation — implementation plan, 2026-10-29

Tier 2 continuation. This slice connects the existing common inspection transport
to BrowserViews selection, cancellation and the existing read-only Details data.
Normal viewport activation and multi-tab/list-family migration remain separate.

**Patterns & Conventions Found:** `tools/client/browser_views.cpp:70` already owns
acceptance, transfer, receipt/install, cancellation and leases;
`browser_connection.cpp:110` routes common messages on the connection owner thread.
`lib/nw/server/transport_gns.cpp:188` discovers selected-profile capabilities and
loads/grants catalog areas. `tools/ui/smalls_object_properties.cpp:499` already
converts owned inspections to the existing Details snapshot with no native lookup.
Reuse these, the common codecs and the paced GNS sender. Preserve snake_case,
span batches, value ownership, explicit diagnostics and clang-format.

**Architecture Decision / framing:** extend one lifecycle across four fixed slots:
one installed area plus replacement, one installed inspection batch plus
replacement. An inspection batch belongs to a live area request and holds 1..16
ordered `(ObjectHandle, surface, language)` selections. Generalize install/close
transitions rather than copy the area state machine. No selection implicitly
opens a document. Discovery advertises inspection support only when the selected
profile has its hook; catalog area admission grants the same capability.
Plan B is explicit rejection/resync/connection reset with no partial presentation.

**Real data and cost:** Linux owner-thread GNS/client; one active server transfer
per peer, <=4 queued controls, 120-second progress/install leases. Existing
fixtures have 11..79 Details rows and 19 creature sheet rows. Common input is one
selected object, with selection/language changes occasional relative to frames.
Snapshots are immutable within the authority sequence; selection and connection
identity are volatile. ASSUMPTION: one active viewport and one active inspection
batch suffice for the opt-in consumer — affects fixed slot capacity; normal
multi-tab activation is still gated. Per inspection: <=16 selections, <=128
presented rows each, <=16 KiB per string, <=1 MiB owned/wire input. Two retained
inspection slots add <=2 MiB decoded storage plus bounded transfer staging and
caller-owned presentation. Adaptation costs O(selected rows/text) only on request,
not each frame; lifecycle scans <=4 contiguous rows. Native pointers are absent;
server handles are opaque identity, never client ObjectManager lookup keys.
No latency/FPS improvement is claimed. Reads come from complete correlated remote
snapshots; writes are controls, client staging and owned Details rows only.

**Component Design / batch contracts:**
- BrowserViews owns four rows and the existing control queue. Open inspection is
  one request containing a batch (true singleton connection/active inspector).
  Require live parent, discovered capability, no transfer already pending, valid
  unique selections and an empty replacement slot. Keep original area/selections
  for exact acceptance and final snapshot correlation. Wrong kind, area, handle,
  surface, language, order or count fails before ready/publication.
- Install/close accept bounded request-ID batches with atomic prevalidation and
  queued controls. Receipt is distinct from presentation installation; caller
  acknowledges only after installing complete output. Installing a replacement
  closes the previous same-kind view; closing/replacing an area also closes its
  dependent inspections, including cancellation before acceptance. Reject queue
  exhaustion without partial transitions. Late/duplicate replies do not renew
  leases; resync invalidates dependent presentation and releases staging/pins.
- The presentation adapter takes one correlated ready/applying/live request and
  an output span exactly matching its selections. Reuse build_inspection_details;
  output remains unchanged on error. All rows are read-only with no propset or
  mutation routes. Caller releases presentation before close/reset. This slice
  supplies that consumer boundary; it does not publish server IDs to local scripts.

**Implementation Map:** modify browser_views.hpp/cpp and their tests for the
shared fixed-slot lifecycle and presentation entry point; browser protocol/GNS
for capability bit 8 and matched grants; transport tests for two actual browser
connections. Extract the existing read-only adapter and Details text accessor
into tools/ui/object_inspection_details.cpp, linked by client core, so browser
consumers/tests reuse it without pulling local SmallS editing functions. Existing
header declarations and UI rendering remain. Update client CMake and focused
protocol tests; keep retained issue history untouched.

**Data Flow / Build Sequence:** discovery → catalog area open/receipt/install →
selection batch → common RNVI admission/RNWT receive → original-request correlation
→ receipt → ready → existing Details adaptation → caller installation/applied.
First share the lifecycle and extraction; then add capability/grant discovery;
then prove malformed replies, replacement/cancellation/dependency teardown and
two independently selecting clients. No retry scheduler, new queue or wire format.

**Simplification / Critical Details / done:** reuse the original lifecycle and
presentation rather than another inspector. Bound simultaneous transfers instead
of adding scheduling. Adapt once; no per-frame native or profile lookups. Verify
request correlation including valid-but-wrong snapshots, no output before final
receipt, immutable previous presentation on failure, permission denial, separate
languages, read-only editor metadata, area-dependent teardown, queue/lease bounds,
disconnect/reconnect and real GNS clients without CAF downloads. Build client/server
and focused tests at -j2, run audit/profile boundary/whitespace checks. No desktop
launch. Record Linux evidence and remaining normal-route/GPU/Windows checks here.

<a id="legacy-browser-inspection-selection-and-presentation--evidence-2026-10-29"></a>

### Browser inspection selection and presentation — evidence, 2026-10-29

**Implemented:** BrowserViews now uses the same acceptance/receive/install/close
machine for area and inspection kinds. Four contiguous slots hold an area and
inspection batch plus their replacements. Original selections remain owned until
close, and every completed inspection must match the requested area, object
handles, surface, language, count and order. Acceptance also checks the live
parent's authority sequence. Wrong kind/context/area replies cannot become ready.
Only a live area may supply inspection identity; the client never consults its
native object pool. The server remains responsible for selected-object admission.

`open_browser_inspections` sends one bounded selection batch through common RNVI.
`install_browser_views` and `close_browser_views` prevalidate request-ID batches
and stage controls before mutating state. Replacing/closing/resynchronizing an
area closes dependent inspections, including cancellation before their accepted
identity arrives. Inspection replacement preserves the previous complete view
until explicit installation; receipt alone never sends applied. Active transfers
are serialized within the existing per-peer sender limit. There is no new queue,
retry scheduler or network format.

Catalog discovery/granting adds bit 8 only when the selected profile provides
its inspection hook. Profiles without it retain their existing capabilities.
Unknown capability bits still reject. The existing Details adapter and text
accessor were extracted to `tools/ui/object_inspection_details.cpp` in client core,
allowing BrowserViews to produce the existing read-only presentation without
linking local SmallS property-edit functions. Validated source text already fits
the slice range, so this extracted adapter needs no silent truncation branch.
All output rows retain read-only editors, unset field indices and no edit metadata.
The ordinary UI is unchanged; server handles are not published as local script
objects. Presentation remains caller-owned and must be released on close/reset.

**Linux verification:** 53 protocol/transfer tests, 78 native/profile tests,
96 browser/asset/lifecycle tests and 35 GNS/transport tests passed (262 total).
Two optional CAF corpus tests skipped with `ROLLNW_WORKSPACE_CORPUS` unset. Ten added browser cases cover exact
request correlation, Details adaptation only after receipt, capability/live-parent
requirements, wrong area/kind/sequence, cancellation, replacement, mixed transition
batches, dependent teardown, queue exhaustion and duplicate/lease behavior.
The two BrowserConnection GNS clients independently discover capabilities, open
one server-owned area, request English/French inspections and produce the existing
Details presentation. The first client's applied acknowledgment does not install
the second client's view. Area close releases dependent inspection pins; client
reconnect starts without interests; server loss discards complete inspection
staging. Neither client downloads the authored CAF or creates native replicas.
The real host catalog test also passes with the newly advertised capability.
These are actual loopback GNS connections, not graphical application acceptance.

Client/server and all four focused test binaries built at -j2. The full rebuild
emitted six GCC 16 `-Wnull-dereference` warnings inside vendored Taskflow/std::function
while compiling unchanged `lib/nw/render/viewer/preview_scene.cpp`, alongside
vendored dependency configuration warnings. A test-local shadow warning was fixed;
the final changed-source rebuild emitted no warnings. Logs/XML are under
`tmp/server-client-verification/browser-inspection-*`. The 129-command ledger,
profile boundary guard (now including the extracted adapter), whitespace checks
and retained-history comparison pass. No graphical/GPU/Windows run is claimed.
The unrelated legacy module-save fixture failure remains recorded, not rerun.

**Simplification / self-check / remaining boundary:** one lifecycle, four indexed
rows, one existing presentation adapter and one bounded control queue. Full handles
are opaque server identities, with no native pointers in client staging. Errors
preserve previous presentation or require explicit connection reset. Projection
and adaptation operate on selected rows once per request; no per-frame projection
or measured performance improvement is claimed. This completes the verified opt-in
consumer data boundary, not normal application activation or authoring.

Next: application-owned scene/Details installation and tab/selection lifetimes
for the prepared route. Module-root and list/inventory contracts, normal-route
activation, large-area frame budgets, live gameplay sequence publication and
GPU/Windows graphical parity remain gated in this plan.

<a id="legacy-prepared-viewer-installation-boundary--implementation-plan-2026-10-29"></a>

### Prepared viewer installation boundary — implementation plan, 2026-10-29

Tier 2 continuation. Application inspection found a prerequisite to normal-route
activation: `client_application_frame.cpp:380` publishes viewport handles straight
to local scripts; ViewerSession has no public prepared-scene installation path,
and its programmatic selection/focus and item pointer assistance still read the
native pool. Activating it now would violate identity isolation and the unchanged
workbench requirement. This slice establishes the actual viewer/presentation
handoff first; list contracts and normal shell dispatch remain gated.

**Patterns & Conventions Found:** `nwn_area_scene.cpp:19` validates completed asset
bindings and builds scene batches; prepared scenes have external identities and
no native root ownership. `ViewerSession::set_scene` already replaces scenes,
waits for prior GPU work and initializes camera/frame caches. BrowserViews owns
correlation/receipt/install/close; `build_browser_inspection_details` reuses the
existing read-only rows. Preserve those APIs, existing status enums, indexed scene
rows, snake_case and clang-format. No network protocol enters rendering/core.

**Architecture Decision / data / cost:** one application viewport and one current
inspection batch are genuine singletons. Input is one ready BrowserViews area
request, completed NwnAreaAssets and existing render resources; output is the
installed ViewerSession scene plus an owned presentation binding (area request,
world/catalog/service generations, full server area handle, inspection request
and <=16 Details snapshots). Scene builders retain their plural batch path.
Selection comes from scene records/debug ranges; geometryless placed objects use
the bounded area handle column. Never infer membership from a colliding local ID.
Common input is one stable installed area with occasional selection/replacement;
network/control state changes are volatile, render rows are immutable per capture.
Linux owner thread, synchronous loaders after asset publication, existing GPU idle
barrier on scene destruction. Installation costs existing O(scene rows/model assets)
construction and frame-cache preparation; Details costs O(selected text/rows).
Lifetime checks scan four BrowserViews slots; no extra area snapshot copy or worker.
The scene builder uses the destination Viewer's own render resources.
ASSUMPTION: the caller supplies a dedicated ViewerSession and calls reconciliation
before drawing — affects consumer lifetime.
Normal application activation must enforce this in its composition layer.

**Component Design / contracts:**
- ViewerSession accepts one already-built external area scene, rejecting null,
  native-owned/non-area/root-bearing scenes without replacing the current scene.
  Rendering/picking/camera/clear remain shared. Native-backed refresh/preview
  entry points reject external scenes before any local lookup. Pure supplied
  spatial/animation batches remain shared game/toolset transforms.
- BrowserAreaPresentation owns only binding IDs, generations and Details data;
  it never owns native objects. Installation validates ready request/catalog/asset
  correlation, builds via the existing batch builder, installs the scene, releases
  prior Details, then emits applied/old-close. Controls must be drained first;
  pending uses false plus empty error. Once handoff begins, an exception or failed
  acknowledgment clears the consumer and requires connection reset. Invalid input
  before handoff preserves the previous view.
- Inspection install stages the existing Details batch, validates its live parent,
  replaces owned presentation, then acknowledges. No local script publication.
  Reconciliation clears scene/Details on world/catalog/service change, area close
  or invalidation; inspection-only invalidation clears only its Details. Explicit
  release clears consumers before issuing closes/cache teardown.

**Implementation Map:** extend viewer/session.hpp/cpp for prepared installation
and external-identity guards; add tools/client/browser_area_presentation.hpp/cpp
as the missing consumer owner protocol, linked in rollnw_client_scene. Existing
builders/BrowserViews remain the producers. Add focused presentation tests, extend
area-scene/selection tests and a focused scene-test target to run them without the
entire legacy client test binary. No new editor surface, mutation protocol or
normal application route switch.

**Data Flow / Build Sequence:** first make ViewerSession external-safe; then wire
ready area → asset validation/build → viewer install → applied, and ready inspection
→ owned Details → applied. Add teardown/reconciliation tests using real prepared
scene builders and common receive/receipt paths. Render resources are borrowed
only for calls and must outlive scenes; scene-native internal pointers are existing
renderer borrows, while persistent consumer identity is numeric/owned data.

**Simplification / Critical Details / done:** reuse scene replacement, camera,
common picking, codecs and Details; no second renderer, scheduling queue or copied
snapshot. Fail explicitly on invalid identity, capacity, phase or resource scope.
Verify complete receipt before installation, old scene survival before handoff,
server-handle selection with absent/colliding native objects, native edit rejection,
scene/Details replacement, parent/inspection invalidation and disconnect release.
Run existing native selection tests too; build client/server at -j2 and run audit,
profile guard and retained-history checks. No desktop/GPU launch or performance
claim. Large-area frame timing, normal UI dispatch, module/list inspection and
GPU/Windows parity remain explicit open gates here.

**Implemented / Linux verification:** ViewerSession now accepts a completed
external area through its existing scene replacement/camera/frame initialization.
Programmatic selection checks render rows, debug ranges and the captured handle
column; focus never reads a colliding local spatial component. Item pointer
assistance now uses the same native/external identity policy as triangle picking.
Native load/refresh/preview operations reject an installed external scene before
resolving local objects. Pure render transforms remain shared.

`BrowserAreaPresentation` builds using that Viewer's resource facade, installs
the scene or selected Details, then emits the existing applied/old-close controls.
It owns Details and a small binding record, including the session cache directory
to distinguish reconnects to the same server with reused request numbers.
Area/catalog/world/service/session invalidation releases both consumers;
inspection-only invalidation releases Details. Old presentation survives staging
and preflight failure; post-handoff acknowledgment failure clears it and requires
connection reset. Consumers are cleared before explicit close/cache teardown.
No server identity is published to a local script or native object pool.

Nine added tests exercise complete transfer/receipt → scene/Details installation
→ acknowledgment, replacement and pending-control behavior, invalidation,
disconnect/scope changes, stale lease/wrong parent, post-handoff failure and
server handles absent from or colliding with local objects. The authored CAF is
deliberately not acquired in the presentation fixture. The first identity fixture
encountered an unavailable client marker in the dedicated-server test data;
it now uses a procedural waypoint to test identity without client-only assets.
All 31 headless scene/presentation/native-selection tests and all 96 browser tests
pass (127 total, zero skips). Nine graphics-dependent cases were explicitly
excluded from this headless run, including item-pointer assistance. The new
`rollnw_browser_scene_test` target also registers a headless presentation CTest.

Client, server, browser and focused scene binaries built at -j2; the final
changed-source rebuild emitted no compiler warnings. Logs/XML are retained under
`tmp/server-client-verification/viewer-handoff-*`. The 129-command ledger, expanded
profile dependency guard, whitespace check and byte-for-byte retained-history
comparison pass. No desktop/GPU/Windows launch, live GNS rerun or performance
measurement is claimed for this checkpoint. Existing GNS evidence above remains
separate; the unrelated legacy module-save fixture failure was not rerun.

**Simplification / self-check / next gate:** reuse the scene setter, existing
identity policy, four BrowserViews slots, scene batches and Details adapter;
no second renderer, snapshot copy, worker or network message. The single active
viewer is an explicit singleton; batch producers remain unchanged. Selection
scans contiguous render/handle columns only when requested; lifetime reconciliation
scans four rows, with stable installed state as the common path. Staging temporarily
holds old and new scenes/Details, paying their combined memory during replacement;
existing GPU-idle synchronization remains a possible installation stall, unmeasured
here. Native internal renderer borrows stay within existing resource lifetimes;
persistent consumer identity is owned numeric data. Invalid input/error behavior
and reset requirements are explicit at each added boundary.

Next: connect this consumer boundary to normal application tab/selection lifetimes
without publishing remote handles to local scripts. Define module-root and
list/inventory presentation contracts before switching the unchanged workbenches.
Measure large-area construction/frame budgets and verify prepared-route graphical
parity on GPU/Windows. Normal application activation, live gameplay sequence
publication and authoring remain gated; no editing is enabled by this checkpoint.

<a id="legacy-bounded-collection-inspection--implementation-plan-2026-10-29"></a>

### Bounded collection inspection — implementation plan, 2026-10-29

Tier 2 continuation. Normal-route activation still requires the unchanged lists
and module workbench; the prepared scene/Details boundary alone is insufficient.
This slice defines their data split and implements the first collection producer,
Store inventory, without switching the application or enabling edits. Plan B is
an explicit unavailable/error result, never downloading a containing CAF for stock.

**Patterns & Conventions Found:** `workspace_view.cpp:283` builds Placed Objects
from native handles/names; `object_workbench_view.cpp:1985` validates clicks against
the local pool. `data_object_editor.smalls:139` displays Store stock as four cells
(category, name, ResRef, stack size), currently truncated at its local row cap.
`nwn1/item.smalls:1527` already projects precisely the three item fields.
`core_item.cpp:242` exposes inventory handles and counts without item serialization.
`profile_displays.cpp:117` supplies selected-profile batch validation/owned output;
`ui_v1.hpp:24` supplies the existing four-cell list presentation. Reuse these paths,
owned strings, span batches, staged publication and clang-format. No generic UI
callback, script name, propset path or native pointer belongs in the data contract.

**Data / Architecture Decision / cost:** observed loot fixture has 9 stores and
628 stock items (retained catalog measurements above); area drawing needs none
of that stock. ASSUMPTION: the common request is a selected collection with a small visible
window, stable until an authoritative sequence changes — affects page granularity. Input: <=16 requests,
full owner ObjectHandle, explicit collection surface, language, first row and
1..128 requested rows. Output: exact request, total count and the corresponding
ordered rows, each full member handle and four owned cell strings. Empty-at-end
is valid; offsets beyond total, bad handles/languages/tags, duplicate selections,
short/extra replies, duplicate members within a page, invalid UTF-8/NUL and quota
violations reject atomically. Aggregate output <=1 MiB, per cell <=16 KiB; totals
fit INT32_MAX for the existing VM/list host. These are checked limits, not silent
truncation. The first implemented surface is Store inventory only; other tags
will be added when their producer and consumer contracts are implemented.

Linux owner thread, existing native/VM object storage and synchronous profile
hooks constrain this producer. Counting live stock currently scans the five
existing inventory columns; paging scans up to the requested valid-member offset
and projects only returned items. CPU is O(stock + page rows) per requested page;
owned output and temporary profile rows scale with requested rows, not complete
item graphs. Native/VM borrows stay inside the call; caller pins owner/resources
and supplies authority. No worker, persistent cache or performance claim.
ASSUMPTION: pages are captured at one externally fenced authoritative sequence —
affects later transport assembly. This synchronous producer cannot authorize or
combine pages across changing sequences; transport must enforce that boundary.

**Remaining list contracts (design boundaries, not implemented capabilities):**

| Existing consumer | Requested data / source | Identity and completeness |
| --- | --- | --- |
| Placed Objects | Captured area membership plus profile-resolved labels, in existing category/member order | Full placed handles; independent of stock; pageable labels at the area's sequence |
| Module Home/Details/HAKs | Server module-root inspection plus ordered dependency names | Explicit module grant/root lifecycle; never infer module identity from the local cache |
| Variables | Bounded typed scalar records from native LocalData; existing toolset formatting/warnings remain presentation policy | Full owner handle, exact source sequence, name/type order; no object/location traversal or edit grant |
| Classes/feats/spells/item properties | Selected surface's ordered presentation cells from the profile | Sequence-relative row positions; typed edit identities are a later contract |
| Encounter spawns/Sound resources | Selected owner's existing ordered rows | Sequence-relative rows, no script callbacks or local propset lookup |
| Store inventory | Selected owner's category/name/ResRef/stack cells | Full member handles; bounded pages and total; no nested inventory or item documents |
| Grid inventory/equipment | Selected owner's membership, grid placement, equipped slots and profile-resolved icon/footprint data | Full item handles; grid-specific typed layout, not this text-table envelope |
| Appearance | Current selection plus profile catalogue choices when opened | Profile resource identities; installed assets remain local; no full object replica |

The common collection envelope serves actual text-table rows. Grid/appearance
need their own typed presentation fields; do not force them into strings. The
existing normal application remains active until all relevant consumers preserve
navigation and inspection. Every page/member is read-only presentation, not an
implicit grant to inspect or mutate that member.

**Component Design / Implementation Map / Data Flow:** add `objects/ObjectList.*`
and `core.object_list.smalls` for the explicit owned page contract and syntax/
budget validation. Extend Runtime's selected-profile hook registration and batch
projection; missing/malformed hooks preserve prior output. Add a bounded range
reader beside existing core item readers (reuse the shared valid-item walk), and
`nwn1/object_list.smalls` for category order/labels and item display policy. Extend
the existing item-row producer with a requested-language path while preserving
its legacy default name lookup. Add a pure `tools/ui/object_list_presentation.*`
adapter to existing UiListItem rows: no callbacks, edit metadata or native lookup.
Tests cover pages crossing categories, tail/empty/invalid ranges, multilingual
names, no nested item expansion, output ownership, malformed profile results,
missing hooks and a minimal alternate profile without NWN schemas.

**Simplification / done / verification:** bounded pages avoid copying whole stock
or constructing native client items. Reuse existing list cells and item display
projection; do not add a scheduler, new transport, generic list query language,
mutation command or UUID. Batch input/output must match; a single page is the
same path with count one. Register headless tests, build client/server at -j2,
run focused producer/browser regressions, audit129, profile guard and retained-
history comparison. Wire format, page sequence/admission/receipt lifecycle and
actual application list installation are subsequent explicit gates. No desktop
launch, GPU/Windows claim or unmeasured speed claim in this slice.

**Verification-driven correction before completion:** the real paged producer
exposed a pre-existing array-foreach compiler error. Its ArrayLen intrinsic
allocated only the result register but wrote the argument to result+1 without
reserving it. The emitted code overwrote the live loop index with the collection
(`r18`), then compared that array value to the integer length at pc139. Added
logging changed register allocation and hid the failure; it is not an acceptable
workaround. Use the existing contiguous register allocator for the two-register
call frame, then release both slots. Cost: a two-register temporary call frame, with potentially higher register
high-water under fragmentation; no additional runtime instruction or VM redesign. Keep the
unmodified store projection as an end-to-end regression and run existing VM tests
in a focused executable as well as native/browser checks. Temporary diagnostic
instrumentation must be removed. No broader compiler audit is claimed here.

**Implemented / verification / final self-check:** the selected-profile list
hook now produces owned bounded Store pages with the exact requested range and
full member handles. The native range reader shares the existing compact valid-
item walk and counts, explicitly skipping unresolved/null entries as the local
reader does; catalog-native ownership validation remains responsible for rejecting
incomplete authoritative graphs. Only returned items reach the profile's existing
item-row projection. Its legacy one-argument entry point remains intact for native
UI callers; the shared implementation accepts the explicit inspection language.
The common C++ and UI adapter contain no category labels, item rules, NWN schema
names, local identity resolution or mutation routes. The adapter preserves all
four existing columns and full-handle keys; it does not publish them to scripts.

Eight added tests cover alternate-profile output without NWN schemas, missing/
invalid hooks, malformed/oversized/non-UTF-8/NUL replies, duplicate requests and
members, exact ranges, atomic output, forged/stale full handles, native UI call
compatibility, and source-independent presentation ownership. The synthetic
134-item Store test crosses category boundaries, returns a six-row final page
and an empty-at-end page, resolves French names and authoritative stack size,
and leaves an oversized nested item's name entirely unprojected. Native object
count is unchanged by projection. This test failed with the prior foreach code
and passes with the two-register intrinsic call-frame correction; diagnostic
logging is removed. Existing array/value-type/closure VM tests also pass.

Linux results: **83 native/profile tests, 99 browser/asset/presentation tests and
55 VM tests pass (237 total)**. Two optional real CAF corpus tests skip with
`ROLLNW_WORKSPACE_CORPUS` unset. Client/server and all focused binaries build at
-j2. The first broader rebuild emitted six existing GCC 16 Taskflow/std::function
null-dereference warnings in unchanged renderer code; a test-local shadow warning
was corrected, and the final changed-source rebuild emits no compiler warnings.
Logs/XML and the original failing-bytecode evidence are retained under
`tmp/server-client-verification/list-producer-*`. The 129-command ledger, expanded
profile guard, changed-code formatting/whitespace and retained-history comparison pass.

Simplification reused the existing valid-member walk, item fields, profile-hook
machinery, contiguous register allocator and list renderer data. There is one
batch producer and one batch adapter; no singular duplicate, graph copy, generic
query engine, worker or extra scheduler. Native/VM pointers are call-local source
borrows required by existing storage; consumers use owned rows/full handles.
Page and byte limits reject explicitly, and publication is atomic. The budget
bounds owned output, not total VM heap; the existing profile instruction budget
continues to apply. No performance improvement, compression result, real-loot
page timing, graphical/GPU/Windows or live socket acceptance is claimed here.

**Next gate:** define the versioned collection wire and authorization/sequence
contract, then connect selected pages to the existing bounded transfer/receipt/
installation lifecycle. Keep source revision, requested owner/range and returned
member authorization explicit; no mixed-sequence page assembly or implicit grants.
Module-root grants, remaining list/grid/appearance projections, normal tab/list
activation and large-area graphical acceptance remain gated. This checkpoint
changes no normal application route and enables no authoring.

<a id="legacy-authorized-collection-transfers--implementation-plan-2026-10-30"></a>

### Authorized collection transfers — implementation plan, 2026-10-30

Tier 2 continuation, bounded to the common/server transfer boundary. The input is
an explicit Store owner, surface, language and page range from the previous
producer; the output is an authorized, complete owned snapshot at one requested
source sequence. Normal application list installation is a subsequent gate.
Plan B is an explicit denied/stale/unavailable response, never a containing CAF.

**Patterns & Conventions Found:** `view_protocol.cpp:558` supplies inspection
selection/owned snapshot codecs; `view_transfer.cpp:155` supplies paced compressed
snapshot transfers and final receipts; `view_subscriptions.cpp:153` supplies area
grants, direct binding checks and root pins. `workspace_graphs.cpp:133` describes
native inventory ownership; its complete recursive graph collector is too broad
for checking a returned page. Reuse existing StoreInventory columns directly for
membership checks, without copying nested graphs or moving category policy out
of the selected profile. Preserve span batches, atomic codec output, explicit
status replies, fixed wire primitives and clang-format.

**Architecture Decision / data / cost:** Linux owner-thread native storage, the
synchronous selected-profile VM and bounded GNS queues are the real constraints.
Observed loot has 628 stock items in nine stores. ASSUMPTION: the common request
is one selected Store page at the currently displayed area's sequence — affects
request granularity; no request-frequency distribution has been measured.
Native membership and profile strings remain stable until sequence publication;
peer receipt/install state changes independently. Read only granted roots and
selected owners/stock; write owned rows, transfer buffers and root pins, never
project files or client objects. A page is 1..128 requested rows; a request has
1..16 selections, each exact owner/surface/language/range. Totals fit INT32_MAX,
UTF-8 cells are <=16 KiB without NUL, snapshot wire/owned output <=1 MiB, transfer
batch <=16 MiB. Invalid tags/counts/ranges/UTF-8/identities reject before publication.

**Component Design / Implementation Map:** extend `view_protocol.*` with RNWV v1
kind 4 ListViewSnapshot (context, area, ordered pages). Each page encodes owner:u64,
surface:u8, language/first/count/total/row_count:u32, then member:u64 plus four
u32-length UTF-8 cells per row. Extend `view_interest.hpp`/codec with list-only
RNVI v3: the existing header, source_sequence:u64, selection count:u32 and those
21-byte selections. Open keeps subscription/sequence zero; source_sequence must
match authority exactly, including valid zero. Replies/controls carry no selections
and source_sequence zero. Old area/name v1 and inspection v2 remain unchanged.
Extend `view_transfer.*`'s existing variant/dispatch, not its queue or RNWT format.

Extend `view_subscriptions.*` with capability 16, area grant and direct-owner
binding checks before profile capture. Validate returned members against native
Store ownership using sorted bounded page handles and a linear stock walk; no
category labels/order or gameplay item rules enter the common protocol. This
costs O(stock log(page rows)) per page plus the existing producer scan. Empty
pages do no member scan. Track only owners/returned member identities (<=2064
before deduplication, <=16.2 KiB of handles) for existing stale checks. These are
numeric identities required across network/native pool reuse, not borrowed
pointers. Native references remain call-local; sorted arrays and index traversal
serve membership checks. Capture, sequence comparison and pin publication share
one owner-thread boundary; source mutation requires the existing sequence fence.
A grant suffices without a UI parent subscription, allowing non-UI callers; no
returned member becomes independently authorized for inspection or mutation.

Extend discovery in `transport_gns.cpp` and the browser capability decoder to
advertise bit 16 only when the selected profile provides lists. Existing normal
browsing has no opt-in view discovery. Existing opt-in binaries reject unknown
capability bits and must be rebuilt; no compatibility negotiation is added.

**Data Flow / Build Sequence:** (1) codecs and exact sequence request contract;
(2) shared sender/receiver dispatch; (3) granted capture and member validation,
receipt/install/close/reconcile using existing lifetime states; (4) native,
protocol and two-client GNS tests. Encoded buffers are owned by the sender until
receipt/cancel/expiry; decoded output publishes only on complete correlated
validation. Root pins last until close/resync/disconnect. Returned pages retain
request order; clients must correlate owner/range and cannot combine sequences.

**Simplification / done / verification:** retain one paced sender per peer,
existing Zstd frames, leases and atomic batch codecs. No complete inventory graph,
new worker/cache/queue, delta engine, implicit member grant or UI activation.
Membership checking scans only selected owners and stores bounded page keys;
no whole-stock lookup table is built. Tests must prove round-trip/version/size
checks, malformed/truncated replies and atomic failure, compression/receipts,
denied/foreign/stale owners and members, source sequence mismatch, independent
clients, pin release and unchanged existing view behavior. Build client/server
and focused targets at -j2; run relevant suites, audit129, profile guard, formatting
and retained-history comparison. No desktop launch or GPU/Windows claim, and no
unmeasured throughput/latency claim. Remaining module/list/grid/appearance and
normal consumer activation questions stay in this plan's preceding gates.

**Implemented / verification / final self-check:** RNWV kind 4 and list-only
RNVI v3 now carry exact ordered page selections and the requested source sequence.
The existing RNWT sender/receiver supplies bounded compressed frames, complete
publication, final receipt, cancellation and expiry. Area/name v1 and inspection
v2 codecs remain unchanged. Capability discovery advertises lists only with a
selected-profile producer; old opt-in clients require rebuilding for the new bit.
No automatic collection fetch or application route switch is introduced.

Admission checks area grants and direct owner bindings, exact source sequence,
full live native identities and returned members' native ownership before pinning
or publishing. The native Store component's existing columns are ownership data;
category labels/order and displayed values stay in the profile. The alternate-
profile test runs without NWN ItemStats and proves that a syntactically valid
foreign member rejects while its actual owner succeeds with custom display cells.
Returned stock handles never become inspection grants. Owners/returned members
are deduplicated for existing native-replacement checks, and sequence changes
invalidate pages through the existing resync/unpin path. No native client replicas
are allocated by receiving pages or constructing the existing list presentation.

Nine added tests cover complete/tail/empty-at-end pages, explicit wire layout,
truncation and malformed tags/counts/text, owned/wire limits, atomic batch failure,
source zero and stale/future sequence requests, full owner/member replacement,
foreign membership, independent grants, compressed multi-frame transfer, interrupted
transfer/lease/inner-context corruption, receipt-before-installation, close,
disconnect and cancellation. Two GNS clients request disjoint ranges and different
languages from one native Store, then adapt the received page into existing list
rows without resolving server handles locally. Existing actual-host startup and
browser discovery now check the added capability bit.

Linux results: **58 protocol, 86 native/profile, 99 browser/asset/presentation and
36 GNS/actual-host tests pass (279 total)**. Two optional CAF corpus tests skip
with `ROLLNW_WORKSPACE_CORPUS` unset. Sandbox socket creation was denied; the full
GNS suite passed outside the sandbox. Client/server and focused targets build at
-j2 without compiler warnings. Logs/XML are retained under
`tmp/server-client-verification/list-transfer-*`. On the deterministic repetitive
128-row fixture, the encoded page is **81,353 bytes**, delivered in **four frames**
with **932 bytes** of RNWT part headers plus compressed payloads. This excludes
announcements, requests and receipts; it is not a production compression ratio
or throughput/latency measurement. Real-loot page timing remains unmeasured.

Final self-check: source/ownership/lifetime/range/byte contracts are explicit,
publication failures preserve prior output, and every public transform is a
bounded span batch. Simplification retained the existing compression, transfer
queue and subscription states; bounded sorted page keys avoid copying complete
stock graphs or constructing a whole-stock index. Native borrows remain call-local
and tracked identities are owned full handles. No new profile rules, scheduler,
mutation route, UUID or persistence machinery was added. The 129-command ledger,
profile-boundary guard, changed C++ formatting, whitespace and byte-identical
retained-history comparison pass. No graphical/GPU/Windows result is claimed.

**Next gate:** add selected-list request/correlation and installation to
BrowserViews and the existing read-only list presentation. Match the parent's
sequence and every returned owner/surface/language/range, cancel on selection/tab
changes, and acknowledge applied only after installation. Do not merge pages
across sequences or forward remote item keys to native script handlers. Module-
root grants, other list/grid/appearance producers, normal application activation,
large-area frame budgets and authoring remain gated as already recorded above.

<a id="legacy-client-collection-receipt-and-installation--implementation-plan-2026-10-30"></a>

### Client collection receipt and installation — implementation plan, 2026-10-30

Tier 2 continuation. Finish the selected-page consumer boundary over the verified
collection transfer protocol. Input: one live area request and 1..16 ordered
ObjectListSelections (owner/surface/language/first/count). Output: complete,
correlated owned UiListItem page batches, installed before applied. No normal
application dispatch change or editing. Plan B is an explicit error/close/reset;
never a containing CAF, automatic reopen or native-script fallback.

**Patterns & Conventions Found:** `browser_views.cpp:279` already stages selected
inspection batches, correlates complete replies and separates receipt from
installation; `browser_area_presentation.cpp:82` installs owned Details before
acknowledging; `object_list_presentation.cpp:7` maps validated pages to the existing
four-cell UiListItem. `browser_connection.cpp` already pumps common RNVI/RNWT.
Extend these modules using their span batches, owned values, explicit bool/error
contracts, stable slot indices and clang-format. No new networking/UI framework.

**Architecture Decision / real data / cost:** observed stock fixture has 628 items
in nine stores; drawing an area does not require those items. The implemented
page contract is <=128 rows/page, <=16 pages/batch, <=16 KiB/cell and <=1 MiB
wire/owned snapshot. Linux desktop owner-thread network pumping and synchronous
UI installation constrain the consumer; installed game/HAK assets remain local.
ASSUMPTION: one active collection batch with one replacement is sufficient for
the selected workbench — affects fixed slot count, not wire capacity. Actual
selection frequency is unmeasured; rows are stable until sequence publication,
selection or connection changes. Common work is one selected page replacing the
previous range. Decode/adapter work is O(returned rows + text bytes); lookup scans
six fixed slots. No per-frame copy or whole-stock scan on the client.

**Component Design / Implementation Map:** extend `browser_views.*` with list
slots [4,6), requested selections, open_browser_lists and a pure
build_browser_list_presentations batch adapter. The existing inspection slots
and semantics remain intact. Six total slots bound queued controls to six, so
closing all interests succeeds when the queue is empty; the connection still
emits at most four small controls per pump and retains one bulk transfer at a
time. Two list slots add at most two 1 MiB snapshots plus existing bounded frame
staging. Owned presentation adds up to 2048 UiListItem structs, <=1 MiB of source
cells plus decimal handle keys and allocator overhead. Replacement temporarily
holds old and new presentation. No performance improvement is claimed.

Open requires capability 16, live area parent and no pending transfer; it sends
that parent's exact sequence. Accept checks area/parent sequence; complete receive
checks every selection in order, including language/range, plus context/area.
No mixed-sequence assembly: each reply remains a separate batch. Install checks
the parent is still live at the same sequence. Unsupported/duplicate/oversized
requests reject without consuming an ID or slot; bad current replies require
connection reset. Prior output survives builder/preflight failures. Cancel before
acceptance waits for the assigned identity then closes it; close/resync/area
replacement invalidates child list staging through the existing transitions.

Extend `browser_area_presentation.*` with list request ID and owned page vector,
a singleton installation transition over the batch adapter, and an explicit
list-close transition for selection changes. The latter releases installed pages
and cancels both list slots belonging to this area, including a pending
replacement. Area close/replacement and scope/disconnect reconciliation release
lists with the existing scene/Details consumers. List-only invalidation preserves
the scene and Details. Keep server item keys as presentation data; no native
lookup, edit metadata, script callback or member grant. Persistent identity is
numeric and owned; ViewerSession references are call-local borrows of the existing
single viewport, not a new pointer-heavy hot path.

**Data Flow / Build Sequence:** (1) bounded BrowserViews request/accept/receive/
receipt/build/install/close path; (2) owned presentation handoff and cleanup;
(3) headless malformed-reply/lifetime/queue tests and real two-client GNS pump.
Ready follows emission of the final receipt; applied follows replacement of
consumer rows, and live follows server acknowledgment. Consumers must reconcile
before use and close on selection/tab changes. The normal dispatcher is not
connected yet, so these are explicit consumer APIs, not a claim of automatic UI
event wiring. True-singleton exceptions are connection/view binding transitions;
page transforms remain plural and size-one requests use the same batch path.

**Simplification / done / verification:** reuse existing states, shared transfer,
profile producer and four-cell adapter; no combined page cache, prefetch, worker,
new renderer or new server protocol. Tests cover multiple/large/empty pages,
wrong owner/surface/language/range/order/area/sequence, delayed acceptance, stale
reply, replacement, ready/apply barriers, parent invalidation, selection cancel,
full control-queue bounds, disconnect and native object-count invariance. Build
client/server and focused tests at -j2, run browser/presentation/transport and
protocol regressions, then audit129, profile guard, formatting and retained-history
comparison. No desktop launch or GPU/Windows claim. Remaining module-root,
list/grid/appearance and normal application activation questions stay in the
existing plan gates; do not broaden this slice into them.

**Implemented / verification / final self-check:** BrowserViews now requests
selected list batches at its live area's exact sequence, correlates accepted and
complete replies, and rechecks the parent sequence before building/installing
rows. Every requested owner/surface/language/range and page order must match;
there is no implicit page merging. Receipt precedes ready, consumer handoff
precedes applied, and live still requires server acknowledgment. Old installed
pages remain caller-owned while a replacement is received. Unsupported/invalid
requests consume no identity or slot; malformed current replies require reset.

BrowserAreaPresentation owns the installed list pages alongside existing scene
and Details data. Its list handoff replaces owned UiListItem rows before applied,
without allocating local Item objects or forwarding keys to native script routes.
Selection-close releases rows and closes both current and pending list interests,
including delayed acceptance. Parent close/replacement/resync and connection or
scope reset release child pages. List-only invalidation preserves scene/Details;
reconciliation clears all invalid dependent presentations in the same call.
A full six-interest close is bounded and atomic with an empty control queue;
existing pumps drain at most four messages per call. No additional bulk sender,
new protocol, profile rule, worker, cache or mutation route was introduced.

Eleven added headless tests exercise multiple/large/empty-tail pages, exact ordered
selection and context checks, unsupported/malformed requests, replacement with
owned previous output, pending cancellation, stale packets, parent invalidation,
sequence/lease rechecks, full control queues, installation ordering and post-handoff
failure cleanup. The existing real two-client BrowserConnection test now loads
an area containing one Store and two stock Items on the server. Both clients see
only the Store in the display snapshot, independently request different stock
ranges/languages, build existing list rows and cross installation barriers
independently. Neither client acquires the authored CAF; total native objects
remain the four server objects, and the last area close releases them. Existing
reconnect and server-loss behavior continues to pass with this fixture.

Linux results: **106 browser/asset/presentation tests, 19 headless scene/presentation
tests, 58 protocol tests and 36 GNS/actual-host tests pass (219 total, no skips in
these runs)**. The GNS suite ran outside the socket-restricted sandbox. Client,
server and all focused binaries build at -j2; the final build has no compiler
warnings. Logs/XML are retained under
`tmp/server-client-verification/list-consumer-*`. No desktop/GPU application was
launched; prepared-route GPU/Windows parity and large-area frame costs remain
unverified. No throughput/latency improvement or new compression measurement is
claimed by this consumer change.

Final self-check: input/output shape, stable-versus-volatile data, owned lifetimes,
capacity/error policy and costs are documented above. Transforms remain bounded
span batches; only the existing single-connection/viewport handoffs are singleton
transitions. Six stable slots keep scans and control storage bounded; network
identities remain full server handles, with no retained native pointer. The
simplification pass reused existing receipt/install/close states and list data;
it added no combined page cache, prefetch or generalized UI dispatch. The
129-command ledger, profile-boundary guard, changed C++ formatting/whitespace and
byte-identical retained-history checks pass.

**Next gate:** complete module-root grants and Home/module inspection contracts,
then the remaining selected list/grid/appearance families recorded in the coverage
table. Those require their own concrete producer/consumer design before code.
Normal application event wiring and activation remain gated on preserving all
existing workbench navigation and inspection; this checkpoint supplies consumer
APIs and verified handoff, not that activation. Authoring remains disabled.
