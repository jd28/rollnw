> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-application-viewport-preparation-boundary--evidence-2026-11-04"></a>

### Application viewport preparation boundary — evidence (2026-11-04)

Implemented the split in ClientViewerViewport and the existing renderer forwarders.
The combined entry point invokes the same prepare/draw steps. Preparation returns
only the viewport-owned external session; draw reconciles its bound presentation
before ticking/rendering and rejects a successor/native scene before cleanup.
No protocol or profile declaration changed. The existing scene library now builds
the viewport implementation; both test executables stage its shaders next to their
binaries. The fixture reuses the existing encoded area receiver, paced asset
acquisition and cache mount rather than reproducing those transforms.

Built `rollnw-client`, `rollnw_browser_scene_test`, `rollnw_browser_test` and
`rollnw_test` with -j2, separately from test execution. **320 distinct tests pass,
no skips:** 96 existing browser-scene/selection/body tests, five new actual client
viewport tests, 215 browser tests and four native camera/pointer regressions.
The full scene run took 22.652 s and exposed a new fixture setup error; all five
new checks subsequently passed in 4.768 s. The browser run took 3.415 s. The new
serial `server_browser_viewport_contracts` CTest also passes (4.89 s wall), with
software rendering limited to two threads. These are test times, not frame-budget
or hardware-GPU measurements.

The new checks prepare an encoded received area without a command list, exchange
a Creature visual through the borrowed session, then submit a frame. They verify
unchanged server selection/camera, zero native object creation, no authored CAF
download, no second request/acquisition/acknowledgment on draw, the combined entry
point, null/invalid input, disconnect cleanup, successor/native preservation and
clear/shutdown rejection. Initial fixture compile errors used the wrong namespace
and field for AreaObjectTransformInput; runtime setup omitted the successor render
table and the explicit clear required before switching from remote to native
loading. Those fixture errors were corrected; no production workaround was added.

Artifacts: `tmp/server-client-verification/viewport-preparation-*` contains build
logs, the original failing runs, corrected focused XML/logs, full scene XML/logs,
browser/camera XML/logs and CTest output. Final builds have no compiler warnings.
The profile boundary guard, 129-command ledger, clang-format and `git diff --check`
pass; retained requirements/history match `04f0ccdee` byte for byte.

Simplification/final self-check: one existing viewport singleton, one loading step
and one draw, existing consumers and fixed view table, no new scheduler, queue,
scene owner or native replica. Pointer lifetime and rejection behavior are explicit.
The additional bounded draw revalidation is documented above; performance is not
claimed. **Remaining gate 2 work:** normal application root/connection/frame
composition, Classes/Variables orchestration, nested Item preview, graphical
parity, hardware GPU/Windows validation and large-area frame-budget measurement.
This checkpoint supplies an integration boundary, not completed application wiring
or authorization to begin property editing.

<a id="legacy-selected-classes-lifecycle--design-2026-11-04"></a>

## Selected Classes lifecycle — design (2026-11-04)

**Tier 2 continuation / frame:** the normal-frame audit confirms that Classes has
named-request admission, decoding and existing read-only markup, but no selected
widget lifecycle. Complete that prerequisite before switching the normal area
route. Preserve the existing Classes panel and values; no Classes-specific wire
family, client rules evaluation, native owner lookup or automatic document open.
Variables, nested Item preview and application composition remain required work.

**Patterns & Conventions Found / reuse:** `workbench_information.cpp` selects a
profile-declared name from installed UI bindings. `open_browser_presentations`
and `build_browser_presentations` already correlate named batches with Area and
manifest generations; `build_readonly_class_presentations` builds owned labels
and values. `browser_appearance.cpp` supplies the selected-root/publication,
lease, cleanup and visible-error convention. `creature_workbench_view.cpp` renders
the owned Classes snapshot and disables edits. Reuse these paths and the existing
20-slot BrowserViews table, including its two inspection slots. The older
install_browser_class_presentation helper retains a second class vector in the
area presentation; publish directly into the displayed widget and use the shared
install_browser_views acknowledgment instead, avoiding that duplicate retained copy.

**Architecture Decision / actual data:** one displayed Classes section is a true
singleton, over a count-one named selection batch. Inputs are the live external
Area selection, current root Details publication, tab/resource, language and
installed information manifest/UI binding. The name is declared, never inferred
from labels. Existing fixtures use an alternate `progression` view with text
labels/levels; production row distribution is unmeasured. Protocol limits remain
1..16 selections, 128 inspection rows, 16 KiB text limits and 1 MiB bounded owned
presentation storage. Metadata changes rarely; source/selection/tab changes may
invalidate every frame. ASSUMPTION: the root coordinator owns one controller and
cancels it before replacing UI bindings or destroying consumers.

**Component Design / transforms:** add BrowserClasses in `browser_classes.*`.
Begin validates the complete selection/manifest before cancelling its predecessor,
captures exact identities and publishes read-only loading text. Advance waits for
existing inspection capacity, opens once, decodes a complete matching named batch,
publishes the existing widget snapshot before applied, then retains the interest
for invalidation. Unchanged installed frames perform identity/lease checks only.
Navigation cancels; stale sources, rejection and timeout show an owned error with
no automatic retry. Closing failure requires connection reset. Cleanup closes only
its exact request in the original session, and only clears its own root/widget
publication. Add one monotonic Classes publication counter to the existing widget;
reject exhaustion. Guard direct native Classes rebuilds against read-only rows.

**Cost / platform:** Linux owner thread, bounded reliable transport, no network or
graphics wait. Cold selection/receipt uses contiguous count-one staging and copies
only bounded text into the existing snapshot; no duplicate retained presentation.
Common installed frames perform bounded linear lookups in 20 view slots, then
the shared browser_area_selection_current validator scans the current area's
contiguous member rows to confirm membership: O(area member count), not constant
time. No rows are copied or republished on those frames. This existing validation
cost remains part of required large-area profiling; no optimization is claimed
or introduced without that measurement. No pointers/VM/DOM borrows survive a call. The only
reference-heavy work is access to the existing viewer and displayed widget
singletons; indices remain the transport/table representation. No performance
improvement is claimed. Keep -j2 builds separate from tests.

**Implementation Map / simplification:** add the controller and encoded-receiver
tests; extend the existing widget state/guard, client/test CMake and profile
boundary guard. Do not add a second row store, new markup, rules cache, request
type or generalized section framework. One begin/advance/cancel lifecycle serves
all installed progression names and count-one requests use the batch API.

**Build Sequence / done:** prove alternate-name request selection, complete owned
text and read-only markup before acknowledgment, no native objects/rules reads,
unchanged root Details/title/scene, and no work on stable installed frames. Cover
absent/colliding handles, invalid bindings, stale root/source/manifest/tab/language,
late acceptance, failed/malformed replies, capacity/ack leases, exact cancellation,
reused request IDs and newer widget publications. Run existing class/widget and
browser regressions, guard/ledger/format/history checks. Evidence against the
design is native fallback, stale publication, lost newer UI state, silent retry,
unbounded retained data or acknowledgment before publication. Normal application
activation and graphical/platform acceptance are not claimed by this checkpoint.

<a id="legacy-selected-classes-lifecycle--implementation-and-evidence-2026-11-04"></a>

### Selected Classes lifecycle — implementation and evidence (2026-11-04)

Implemented BrowserClasses begin/advance/cancel through the existing named
inspection protocol, installed information binding, owned class presentation
decoder and existing Classes widget. The widget owns the only retained display
copy; the controller retains its exact identities and interest. A monotonic
widget publication prevents stale cleanup from clearing a newer same-root
consumer. Direct native class rebuilding now preserves read-only snapshots.
No class names, progression rules, new wire messages or native replicas were added.

**286 distinct Linux tests pass, no skips.** The combined focused/UI run passes
71 cases in 55.051 s: 15 new encoded-receiver lifecycle checks, existing root
Details and Appearance lifecycle checks, and six existing Classes UI/control
regressions. The full browser suite passes 215 cases in 3.561 s. The initial
11-case run also passed before adding four ownership/rejection boundary cases.
These are test durations, not frame-time measurements.

New evidence covers alternate `progression` selection, complete owned escaped
labels/text levels before applied, empty results, no authored download, unchanged
root title/publication/scene/object count/undo, and no repeated acquisition or
publication on stable installed frames. Native handle collision and direct
rebuilding cannot overwrite the received snapshot. Invalid bindings and exhausted
publications preserve the current consumer. Section/language/root/tab changes,
disconnect, source/manifest invalidation, late acceptance, malformed grouped rows,
server denial and capacity/ack leases retire or fail visibly without retry.
Reused foreign requests are not closed; newer same-session publications survive
old cancellation; a full close queue releases the widget and requires reset.

Client/main/browser targets build at -j2 with no compiler warnings, separately
from tests. Artifacts are `tmp/server-client-verification/classes-lifecycle-`
`{build,verified-build,focused,verified,browser}` logs and the corresponding test
XML. Profile boundary guard, all 129 ledger entries, clang-format and whitespace
checks pass; retained historical content remains byte-identical to `04f0ccdee`.

Final self-check: the count-one request uses the existing batch path; one selected
widget is the documented singleton; copied values and failures have explicit
limits/ownership and no VM/native/DOM borrow crosses calls. Reusing the decoder
and direct widget publication removes the older second retained class vector.
Installed frames still use the shared O(area member count) membership validation,
which requires the pending large-area profiling; no performance claim is made.
**Remaining:** Variables orchestration, nested Item preview and full normal-frame
composition, followed by graphical parity and hardware GPU/Windows/large-area
validation. The complete plan and gate 2 remain open; authoring stays disabled.

<a id="legacy-selected-variables-lifecycle--design-2026-11-04"></a>

## Selected Variables lifecycle — design (2026-11-04)

**Tier 2 continuation / frame:** finish the missing selected Variables lifecycle
for Module Home and Area/member workbenches. Retain the existing complete-table
virtualized widget and scalar value/warning behavior. Fetch only after explicit
section entry, keep incomplete tables hidden, and do not acquire native documents,
object/location values or nested inventory-member grants. This is required before
normal application composition; nested Item preview remains separate unfinished work.

**Patterns & Conventions Found / reuse:** ScalarVariables already defines owned
typed pages, strict ordering, whole-name type masks and bounded batch validation.
`open_browser_variables`/`build_browser_variable_presentations` correlate receipt
with live Module/Area parents. `browser_lists.cpp` stages pages before intermediate
applied, closes each retired request and publishes only complete selected content.
The existing ObjectVariableSnapshot and virtualized widget already display all
scalar types and disable mutations. Reuse these contracts, the two Variables slots,
existing close/lease machinery and invalidate_object_variable_render.

**Real data:** a read-only scan of The Awakening's 610 authored CAF/module JSON
files found 17,762 locals tables, 415 nonempty, 1,027 scalar rows overall, at most
31 rows/table, and only two tables over 16 rows. The 99th percentile is two rows.
Largest table text is 397 bytes, longest name 27 bytes and string 102 bytes.
The LocalData serializer confirms the scanned integer/float/string keys. Evidence:
`tmp/server-client-verification/variables-lifecycle-authored-sample.json`.
These are authored values, not a bound on future modules or runtime-created locals.
Existing wire bounds allow 128 rows/page, 16 KiB names/strings, finite floats,
INT32_MAX totals and 1 MiB owned/wire batches. Most sampled selections are empty.

**Architecture Decision / batch contract:** add BrowserVariables in
`browser_variables.*`. One displayed table is a singleton over the existing batch
API. Request one 16-row page per batch: even sixteen maximum-length names plus
strings occupy 512 KiB before small row/header overhead, within the existing
1 MiB contract; a 128-row request is not guaranteed to fit. After the first page,
request only the remaining range. Validate contiguous ordering, identical owner,
total and parent source sequence across pages. Stage intermediate pages before
applied, await live then close/closed before the next open. Publish all rows into
the existing widget before the final applied and retain the last interest for
invalidation. Empty replies publish an empty complete table. Never truncate.

**Ownership / scope:** begin requires ready external Details in the active
read-only Variables section and an explicit live Module or Area parent request.
Module ownership must equal that Home parent; Area ownership must be the Area or
an admitted member, with matching catalog/tab resource. Capture the parent key,
scope, world/catalog/service generations, session directory, root publication,
tab/resource and owner. Parent snapshots are immutable at an installed context;
validate membership once, then check the exact live parent key/scope and root
publication on subsequent frames. No renderer dependency is needed for a data
panel, and changing its displayed root cancels it. ASSUMPTION: the normal root
coordinator releases its children before replacing/destroying the root consumer.

**Bounds / failures:** cap charged retained table storage at 16 MiB, matching the
existing selected-collection budget; count reserved row capacity and owned string
capacities. Reject an excessive advertised total before reserve; reject text that
exceeds the budget during staging. The limit is a client working-memory bound,
not a loss of server data: show an error, never partial/truncated rows or a save.
Missing/invalid replies, changed totals/order, stale parents, expired capacity/
receipt/ack/close leases and allocation failures release staging and show an owned
diagnostic without retry. Close only exact original-session requests. Close queue
failure requires reset. One monotonic widget publication protects newer consumers;
exhaustion rejects before mutation. Navigation clears only its own publication.

**Cost / platform:** Linux owner-thread processing, no network/graphics waits.
Cold begin scans Area membership once; Module scope is a singleton. Client page
work costs O(returned rows/text) and uses the existing paced compressed transfer.
Server capture retains its existing O(K log K) scalar-name traversal/sort per
page; this change adds no server-side sorted-table cache. Most measured authored
tables need one request, and the two tables above 16 rows need two.
Stable installed frames use fixed 20-slot request lookups and identity checks;
they do not rescan area membership, acquire pages or rebuild rows. At most 16 MiB
staged/displayed table data plus existing bounded receipt and one-page temporary
presentation; final publication moves the table. Request/ack/close latency is paid
per 16-row page. No speedup or frame-budget claim. No pointers/VM/DOM borrows cross
calls; synchronous parent/widget references borrow existing singletons.

**Implementation Map / simplification:** add controller/tests, one persistent
widget publication counter, CMake sources and the profile boundary guard. Reuse
the existing render invalidator and make Variables tab matching use the existing
external resource-aware match. No new wire family, server capture, native fallback,
new pagination UI, full graph, scheduler, configurable page policy or second
retained table. The first page doubles as total discovery; no count-only request.

**Build Sequence / done:** verify encoded Module/Area/member replies, empty and
multi-page tables, mixed types/duplicate warnings across page boundaries, complete
publication before final applied and no prefix exposure. Check absent/colliding
handles, unchanged native state/root/undo, no document acquisition, page/total/
order correlation, byte bounds, stale source/tab/root/session, delayed acceptance,
leases, queue-full reset and stale cancellation/newer publication protection.
Run existing native/read-only Variables UI and browser regressions, guard, ledger,
formatting and retained-history checks with -j2 builds separate from tests.
Partial publication, unbounded allocation, implicit retry or closing another
consumer would disprove this design. Graphical parity, normal frame wiring and
hardware GPU/Windows/large-area acceptance remain required and unclaimed here.

<a id="legacy-selected-variables-lifecycle--implementation-and-evidence-2026-11-04"></a>

### Selected Variables lifecycle — implementation and evidence (2026-11-04)

Implemented BrowserVariables begin/advance/cancel with the existing scalar-page
batch API, complete-table widget, paced transfer and parent-source validation.
Each 16-row page is staged before intermediate applied; retired interests close
before the next request. The final complete table moves into the read-only widget
before final applied. The last interest remains live for invalidation. No new
protocol, profile-specific field, native object lookup or authored document fetch.
Module Home, Area roots and admitted Area members use the same controller.
Cancellation preserves newer publications and closes only the matching original
session request. Server rejection retains its diagnostic and never auto-retries.
The persistent Variables publication counter rejects exhaustion. Existing tab
matching now also checks the displayed external resource, preventing stale rows
when a tab ID is reused for another resource.

**Verification:** `rollnw-client`, `rollnw_test` and `rollnw_browser_test` built
with two jobs. The first test build caught a fixture initializer missing the
Module snapshot name; it was corrected before runtime verification. All **265
distinct tests passed, no skips**:

- 19 new Variables lifecycle cases in 14.775 s: empty Home, Area/member tables,
  exact mixed scalar values and duplicate warnings across page boundaries,
  complete publication before final applied, local-handle collision isolation,
  invalid owner/parent/exhaustion preflight, changed totals/order, excessive row
  counts, maximum text pages and the 16 MiB table budget, source invalidation,
  delayed acceptance, tab replacement, stale cancellation/reconnect, capacity/
  receipt/ack/close leases, foreign-request/close-queue reset and server denial.
- 31 existing Variables native/read-only widget and edit tests plus Classes and
  Details lifecycle regressions in 21.520 s.
- All 215 browser protocol, transfer, parent-scope, presentation and lifecycle
  regressions in 3.409 s.

The profile display boundary guard, all 129 command-ledger entries, clang-format,
`git diff --check` and byte-for-byte retained-history comparison passed. Evidence
is in `tmp/server-client-verification/variables-lifecycle-{focused,regressions,
browser}.{log,xml}`, `variables-lifecycle-rebuild.log` and the authored-sample
artifact referenced above. Test duration is verification evidence, not a runtime
latency claim.

**Simplification / self-check:** reused the existing scalar protocol and widget;
one selected table is the documented singleton over a count-one batch. No new
count-discovery call, pagination UI, sorted server cache, retry scheduler or
second complete table. Parent membership is checked once while binding; stable
frames use bounded request lookups and exact identities. Errors reject and clear
staging without partial publication or authoritative writes. Normal frame/root
coordination, nested Item preview, graphical parity, hardware GPU, Windows and
large-area cost measurements remain open and unverified; these tests do not claim
normal application integration or finish the overall plan.

<a id="legacy-nested-item-details-admission-and-lifecycle--design-2026-11-04"></a>

## Nested Item Details admission and lifecycle — design (2026-11-04)

**Tier 2 continuation / frame:** nested Item previews first need a displayed Item
root with an admitted lifetime. Existing native navigation rejects read-only
inventory (`object_workbench_view.cpp:3229`) and native previews resolve local
ObjectManager handles (`item_preview.cpp:65`). Named requests already admit Items
from one installed inventory page (`view_subscriptions.cpp:558`); plain Details
does not. Move the selected Details controller onto the existing named protocol
and allow an explicitly selected page member. Keep the normal widget, area
selection and server authority. Native click/back composition, child panels and
preview rendering remain subsequent work, not claimed by this prerequisite.

**Patterns & Conventions Found:** `browser_details.cpp` already stages title and
Details before publishing/acknowledging and retires temporary interests.
`open_browser_inventory_presentations` and `open_browser_records` already fence
the page, manifests and source sequence. `nwn1.inspection.project_object_inspections`
produces the exact existing Details rows; call it from a named toolset declaration.
Extend `workbench_information.*`'s installed surface-to-name binding rather than
hardcode a profile name or add a new transport family/controller. Existing shared
`inventory_item` summaries and game audiences remain unchanged.

**Actual data / contract:** the UI displays one Details table and one title.
Inputs are the current Area selection, optional live page request and Item handle,
installed title/Details bindings and manifests. A direct selection has no page or
Item override. A nested selection requires exactly one page selection belonging
to that Area member; its complete page/equipment rows must contain the full Item
handle. The caller retains the page while its nested consumer is displayed and
cancels children before closing/replacing it. No recursive inventory grants or
native lookup. Capture membership once at begin and the page's accepted context;
stable frames check that exact live parent. Existing limits remain 16 selections,
128 presentation rows, 16 KiB text and 1 MiB owned inspection data. An invalid or
unsupported selection fails preflight without disturbing the previous consumer;
stale scope, reply or generation clears only the owning publication and shows an
error. No automatic retry, partial publication or fallback to local objects.

**Data questions / cost:** scope identities and schema are stable during a live
source sequence; section/item navigation is explicit and volatile. Typical input
is one owner/title/Details request; no new distribution or frequency is assumed.
Linux owner-thread GNS transport uses existing paced/compressed buffers. Server
work and transfer remain O(selected Details rows/text); client construction is
O(returned rows/text), with cold membership checking O(page cells + equipment)
and fixed slot checks thereafter. The existing Area selection check still scans
Area members; no frame-budget improvement is claimed. One displayed controller
is a true singleton over count-one batch APIs. No persistent pointer-heavy path;
ObjectHandles retain their required server identity semantics.

**Implementation map / build sequence:** extend the profile named declaration
and projection, installed UI binding, `workbench_information.*`, and
`browser_details.*`; update their existing fixtures and add nested lifecycle and
profile parity/admission cases. Use existing slot/ack/close ownership. Run focused
controller, profile, UI/binding and browser regressions, then boundary/ledger,
format and retained-history checks. Compile at -j2 separately from tests.

**Simplification / done:** one selected Details controller and one named row
decoder serve direct and nested selection; title is already page-capable. No new
schema, endpoint, native replica, document download, parent cache or UI framework.
Prove ordinary Area/member parity, owned nested title/rows before applied, exact
page membership and lifetime, unchanged viewer/native state, stale page/session/
publication cancellation, preflight preservation and alternate profile names.
Unbounded descendant admission, closing a retained parent, locally resolving a
remote Item or publishing mismatched rows would disprove this design. Actual
click/back integration, nested preview parity and platform acceptance remain open.

<a id="legacy-presentation-only-declaration-correction-2026-11-04"></a>

### Presentation-only declaration correction (2026-11-04)

The first encoded controller run exposed an actual contract gap: both
`smalls/profile_displays.cpp:173` and `server/view_protocol.cpp:1677` require raw
fields or records, even when presentation_clients is declared. Details needs only
owned display rows. Do not invent a raw field or duplicate a title record to
satisfy that unrelated constraint. Permit field-free profile declarations only
when a valid presentation audience is present; declarations with no fields,
records or presentation remain invalid.

Use RNPS v5 only when at least one presentation-only view exists. Its layout is
identical to v4 (including the record-enabled byte per view), so no new payload
family or capability is added. Existing v1–v4 writes remain byte-identical.
Readers accept v5 only with a presentation-only view and reject that shape under
older versions; older peers reject v5 explicitly. This adds a bounded version
selection/check, with no new per-object request work. Extend manifest round-trip,
malformed/downgraded-version and empty-declaration tests, plus profile registration
and replica regression coverage. The earlier no-new-protocol statement means no
new transport family; this evidence requires an explicit manifest version change.

<a id="legacy-nested-item-details--implementation-and-evidence-2026-11-04"></a>

### Nested Item Details — implementation and evidence (2026-11-04)

The existing BrowserDetails controller now uses the installed Details-to-name
binding and named presentation decoder for both direct and nested targets.
BrowserDetailsTarget retains the placed selection plus an optional inventory page
and Item; begin validates one matching installed page and full handle membership
before replacing the prior consumer. The nested title and Details share that
parent. The area highlight stays on the inventory owner, temporary child requests
retire after publication/applied, and cancellation never closes the caller's page.
Installed values remain tied to the exact page context and Area/metadata/session.

The NWN profile declares `object_details` for the toolset audience and batches the
existing Details projection. It preserves names, language, values and source data;
the common client code contains no NWN information name. Field-free presentation
declarations are accepted at the script reader, shared declaration validator and
manifest codec. RNPS v5 uses the v4 shape, with no new request family/capability.
Empty declarations, invalid audiences, older-version presentation-only shapes,
and raw-field requests against presentation-only views reject. An older peer
rejects v5 rather than interpreting it as an older manifest.

**Verification:** client, standalone server and all relevant test targets built
with -j2. Final checks passed **465 distinct tests with no skips**:

- 44 client/UI checks in 39.418 s, including the original direct Details lifecycle,
  nested carried/equipped Items, alternate names, local native-handle collisions,
  unpublished receipt pairs, stale scope/metadata/session/publications, retained
  page ownership and existing Classes widget bindings.
- 41 profile/declaration/admission checks in 13.330 s: exact named/native Details
  row parity and unchanged authored Item/Creature data, rejected game audience,
  presentation-only registration, alternate-profile/raw-field regressions, and
  independent two-peer inventory-page grants for summary and full Details.
- All 157 protocol/replica tests in 0.485 s, including v1-v4 fixture preservation,
  v5 round-trip/truncation/downgrade checks and rejected raw access without fields.
- All 215 browser regressions in 3.554 s and five installed/alternate-name binding
  checks in 0.017 s.
- Three actual-host/two-client GNS checks in 0.847 s. The sandbox initially denied
  listen sockets; the approved rerun outside it passed. The actual host advertises
  14 named views in a 2,956-byte manifest, 24 bytes above the previously recorded
  13-view/2,932-byte manifest. This is metadata size evidence, not a latency claim.

Early verification caught a fixture field-order error, an unsorted fixture
manifest, and the field-required constraints in both manifest validation and the
script declaration reader. These were corrected before the final checks. Artifacts:
`tmp/server-client-verification/nested-details-{client,server,protocol,browser,
bindings,transport}.{log,xml}` and `nested-details-final-build.log`.
The profile display boundary, all 129 audited command IDs, clang-format,
`git diff --check` and byte-identical retained history passed.

**Simplification / self-check:** reused the existing Details controller, row
producer, widget and named/page request paths. No dummy raw fields, copied rule
evaluator, recursive Item grants, document acquisition, native replica or second
controller. Page membership is checked at binding, with bounded identity checks
afterward. Batch limits/errors/lifetimes remain explicit. The caller must retain
the page and cancel child controllers before root replacement; normal application
coordination, click/back navigation, nested Variables/Appearance/collections,
preview rendering and GPU/Windows/large-area parity remain open. This checkpoint
does not complete the overall plan or enable normal nested navigation yet.

<a id="legacy-normal-prepared-area-application-composition--design-2026-11-04"></a>

## Normal prepared-area application composition — design (2026-11-04)

**Tier 2 continuation.** Inspection on 2026-11-04 confirms the isolated consumers
are available but `browser_commands.cpp:198` still acquires complete authored
areas and `client_application_frame.cpp` still invokes the native document
renderer. Wire the actual route now; nested Item navigation/preview remains
required work, rather than a reason to postpone all normal application use.

**Patterns & Conventions Found.** Reuse BrowserAreaLoading/Presentation, the
prepare/draw split in `viewer_viewport.cpp:280`, BrowserDetails and the existing
section controllers. Installed `toolset.ui` declarations already select named
views and record/catalogue bindings. BrowserViews owns transport; widgets own
complete publications. The root application owns ordered frame/teardown calls.
Use the existing error context, formatting, batch requests and -j2 build policy.

**Architecture Decision / frame.** One active pinned area and one inspector are
actual UI singletons. Add a client composition record for those existing section
controllers, not a network abstraction. Normal CAF opens create the existing tab
without downloading its document. The frame prepares a scene, updates the
selected read-only workbench, then draws. Existing legacy ARE/GIT browsing and
other document kinds keep their current route pending projection migration;
inspection found the prepared catalog loader only admits CAF today. Preserving
that compatibility is temporary, not completion of the display-transfer contract.
Plan B for failed demand is a visible diagnostic and normal navigation/cancel;
there is no automatic native-object fallback or retry loop.

**Data / platform / cost.** Inputs are the active tab/catalog ID, full server
ObjectHandle, selected section/page, installed manifests and complete received
batches. Outputs are the existing scene and owned UI rows. Linux desktop owner
thread, asynchronous GNS, synchronous renderer and finite transfer slots constrain
ordering. Stable frames dominate (ASSUMPTION: users spend more frames inspecting
than selecting — affects amortization only); selection frequency has not been
measured. Catalog discovery is once per area demand; bindings load once per
service generation. Only one displayed section acquires data, except Appearance
and its body preview. Existing bounds/rejection policies remain. Cost is bounded
controller state and current acquired data on the client, plus existing scoped
server captures; this is not a measured performance improvement. Some retained
selection checks still scan area membership, an existing measurement obligation.

**Component Design / contracts.** A BrowserWorkbench composition owns its
controller values and selected-section identity; the application owns immutable
binding batches for one service generation. It borrows the connection, current
viewer, workspace and widgets only during owner-thread calls. All underlying
network/row transforms use their existing batch paths, including count one.
The renderer exposes a synchronous session borrow for cancellation before scene
replacement; no pointer survives the call. ObjectHandles are required server
identities, never client lookup keys. Child consumers cancel before root/scene
replacement; resource teardown releases consumers before deleting the cache.
Invalid metadata, stale selections, unavailable views and transfer failures
produce owned diagnostics. A failed cleanup resets the connection.

**Implementation Map / data flow.** Add `browser_workbench.hpp/.cpp` for existing
section composition and binding batches, and `client_application_browser.hpp/.cpp`
for root frame/teardown wiring. Modify backend area-open/session access,
application state/frame/release, and renderer borrow forwarding. Extend existing
client lifecycle and actual-host tests; register sources in existing CMake targets.
Explicit tab demand -> area request/assets -> prepared scene -> named Details ->
selected section -> complete widget publication -> draw. Leaving the area closes
children/root/area before native or Home consumers can replace the viewport.

**Build Sequence / done.** Implement composition and actual routing; build client
and focused test targets serially; verify no authored area transfer, selection,
section changes, stale roots, cancel/reconnect teardown and native isolation.
Then exercise the normal shell graphically with bounded software rendering.
Hardware GPU/Windows, complete object-list parity, nested navigation/previews and
other authoring gates remain explicit obligations. Any native lookup of an
external owner, repeated request on stable/failed frames, or scene release after
cache deletion disproves this integration.

**Simplification / critical details.** Reuse all receipt, assets, paging,
publication and cancellation machines. Do not add another renderer, protocol,
capability negotiation framework, global object map or deferred-action queue.
Single-section demand removes background work. No new concurrency or shared
writable cache. Maintain read-only command/drag/script barriers; no speculative
performance optimization. Report tests and remaining graphical failures below.

<a id="legacy-normal-prepared-area-application-composition--implementation-and-evidence-2026-11-04"></a>

## Normal prepared-area application composition — implementation and evidence (2026-11-04)

`ToolsetBackend::open_server_resource` now creates the normal CAF tab immediately
and records an explicit open revision, including same-resource retries. It does
not acquire authored area bytes. Legacy ARE/GIT opens retain their previous
document path until catalog projection supports them. This is an explicit
remaining migration, not a claim that every resource now uses projections.

The root owns BrowserAreaLoading/Presentation and a BrowserWorkbench composition
of the existing Details, Sheet, Classes, Variables, Feats, Spells, collection,
Inventory, Appearance and body-preview controllers. Installed UI bindings load
as one owned batch per service generation. Only the selected section requests
its data; Appearance can retain its separate body preview. Inventory already
owns page changes, so duplicate orchestration was removed. Stable/failed demands
do not reopen. Selection or section changes cancel the previous consumers before
replacement. Complete rows remain owned by the existing widgets.

The actual frame now prepares the external scene, advances the selected consumers,
and draws afterward. Hidden data sections retain the last viewport dimensions.
External handles never enter native item-preview or body-preview refresh calls.
Tab/resource release cancels children, root and area before renderer/cache teardown;
lost scenes clear inspector rows in the same frame. Failed cleanup invalidates the
connection. Loading uses the existing area placeholder. Full errors go to output;
the workspace shows their first line. No transport family, profile rule or core
resource-library network behavior was added.

**Verification:** client, server dependencies, main test executable and browser
scene executable build at -j2. No build ran concurrently with tests. Across
`application-composition-{client,host,recheck,scene}.xml`, the latest outcomes are
**252 distinct passing tests, no skips**. The broad client run covered 234 tests
in 189.261 s; three initial failures were resolved by the targeted runs. Two were
the sandbox denying the existing real-project tests' application cache; the third
was missing installed-UI setup in the new binding test. The privileged host run
covered 23 tests in 36.979 s, including all eight new composition checks and all
12 local-server tests. One older click test still expected pending document
download; its updated immediate-tab expectation passed in the 2.508 s recheck.
Five software-rendered viewport tests passed in 4.951 s. Test times are not frame
performance measurements.

New/updated checks prove: no authored CAF download or client Area document on a
normal open; explicit same-area retry identity; preserved legacy archive browsing;
selected named Classes/Variables admission; stable-frame request counts; unsupported
sections without repeated requests; selection replacement; leaving an Area; stale
parent cleanup; installed binding-batch ownership; and existing connection,
minimap, owned-server/attached-server and read-only widget behavior. Other selected
section controllers retain their broader isolated regression coverage; complete
normal-shell Creature/Item parity has not been asserted.

**Graphical evidence:** `gui-prepared-composition-final/` and
`gui-prepared-composition-navigation/` under `tmp/server-client-verification/`.
Inspected screenshots show the existing shell/module name/tree, module-owned
checker texture/model, owned Area Details, empty Variables, Home/Area switching,
command palette and clean disconnected Recent Projects. Both self-contained runs
closed the client with exit 0. The navigation probe records byte-identical hashes
for the fixture's six shared files and no session cache directories remaining.
The driver records confirm software Vulkan (`libvulkan_lvp`, `LP_NUM_THREADS=2`);
this is not hardware GPU or Windows evidence. The first interactive probe expired
while desktop input permission was pending; after its terminal timeout was verified,
the existing harness was reused with reviewed, bundled input and normal close.
No second client was started while that process was live.

Artifacts also include `application-composition-{final-build,test-build}.log`,
the test logs/XML, and `run_prepared_gui.py` with its `actions.json/actions.log`
and `cleanup.json`. The profile-boundary guard, all 129 audited command IDs,
clang-format, diff whitespace and byte-identical retained-history checks pass.

**Simplification / self-check:** one actual inspector and viewport singleton;
existing plural request/row transforms; owned binding arrays and controller
values; only synchronous renderer borrows for composition/cleanup. No second
request queue, native replica or rule evaluator. The active-section path avoids
requesting hidden sections; no unmeasured performance improvement is claimed.
Error and resource lifetimes use the existing contracts, with explicit rejection
of exhausted open revisions and reset after cleanup failure.

**Remaining / next:** restore the placed-object list over server handles/names,
then connect nested inventory Item click/back navigation and its selected child
panels/preview. Extend normal-shell graphical coverage to placed Creature/Item
sections and large authored areas. Complete legacy ARE and other document
projection migration, measure large-area membership checks/frame budgets, and run
hardware GPU/Windows checks. The original editing, identity, connected-world and
measured-concurrency gates remain active at their recorded design boundaries.
Do not mark the overall goal complete from this checkpoint.

<a id="legacy-area-opening-latency-investigation-2026-11-04"></a>

## Area opening latency investigation (2026-11-04)

Tier 1, scoped to the existing loading path. The user reports excessive Area
viewer latency. Input is a received Area projection, selected SET/MDL roots and
installed game/HAK resources; output is the same complete prepared scene. The
current model graph advances one resource and one dependency work item per UI
frame, even for local sources. Measure this before changing scheduling.

- **Frame / platform:** Linux x86-64 Ryzen AI 9 HX 370, owner-thread resource APIs,
  frame-paced UI, bounded network queues. Preserve input/cancel responsiveness;
  no worker/service rewrite. Plan B is to retain scheduling and report the actual
  dominant stage if this hypothesis is disproved.
- **Data:** inspect The Awakening's actual CAF projections and installed assets.
  Observed authored inputs include 53,525-byte `pl_krooks` (2x2 tiles),
  4,291,754-byte `z_loot_gen` (2x2), and 2,091,682-byte `rad_guild_002` (5x5).
  Authored file size is not visual projection size. Common local installed winners
  need no download. Measure unique assets, work calls and elapsed CPU-stage wall
  time; record rather than assume the dependency distribution.
- **Ranges / lifetime:** reuse existing view, 128-key admission and 256-MiB read
  bounds. Jobs own names/source arrays, edges are indices; borrows last one call.
  Unknown/malformed/stale sources fail, missing optional assets keep importer
  fallback. Selection changes are volatile; a job's session/generation is fixed.
- **Transform / cost:** received rows -> selected roots -> dependency closure ->
  publication -> scene construction. Local linear work queues dominate scheduling;
  resource lookups are indexed. Measure active work and frame-turn count separately.
  No new protocol, project writes or asset cache is needed to remove frame waits.
- **Simplification:** first try doing ready work in bounded batches rather than
  spending a frame on each mesh/texture edge. Do not add parallel loading or
  persistent caching without evidence. Waiting resources must yield without spin.
- **Done:** comparable before/after real-input counts/timings, unchanged acquired
  resources, passing loading/fallback/staleness/cancel tests and a bounded UI check.
  Single-resource decode and synchronous scene construction remain non-preemptible;
  measure their costs separately instead of claiming a hard frame-time bound.

ASSUMPTION: the report concerns time before the area appears, using the CAF
server route — affects initial instrumentation; the user subsequently confirmed that all areas are slow.

<a id="legacy-area-latency-implementation-blueprint"></a>

### Area latency implementation blueprint

**Patterns & Conventions Found:** `nwn_model_assets.cpp:250` already owns an indexed
FIFO dependency graph, `browser_assets.cpp:128` provides bounded resource reads,
and `server_nwn_model_assets.cpp:389` verifies admission batching. Existing APIs,
RAII source arrays, steady_clock, GTest corpus opt-ins and clang-format suffice.

**Architecture Decision:** reuse that graph; one advance runs at most 128 pairs
of resource/work attempts, stops after a 2 ms cooperative budget, and yields once
a full pending queue rotation makes no progress. One admission batch remains at
the end. The time budget excludes non-preemptible decode overshoot and bounded
admission/final validation; this is not a hard 2 ms frame guarantee.

**Component Design / Implementation Map:** modify `nwn_model_assets.cpp/.hpp`
scheduling and its contract; adjust the Area loader's contract. Extend existing
model acquisition tests for batched local edges, pending fairness and bounds.
Extend `server_nwn_area_assets.cpp` with an optional installed-corpus measurement
using the existing ROLLNW_WORKSPACE environment convention. No new public API,
protocol state, per-job allocation or owning pointer is needed.

**Data Flow:** same loading -> ready/failed states; rotate pending indices, read
available sources, process dependency edges, admit bounded requests, check cycles.
Same-thread borrows remain call-scoped. Ready assets still publish atomically.

**Build Sequence:** measure unchanged scheduling; implement bounded loop; build
with -j2; run model/tile/area and cancellation checks sequentially; repeat corpus
measurements and inspect normal UI. No tests overlap fixture-copy builds.

**Critical Details:** baseline Krooks: 60 assets / 30 models, 647 advances,
41.748 ms work; guild: 342 assets / 151 models, 3,435 advances, 136.786 ms work.
Both transferred zero chunks. These are headless acquisition-stage measurements,
not complete UI latency. At 60 Hz, frame-count delays alone imply 10.8 / 57.3 s.
Queue edges remain indices into owned arrays, admission limits do not change,
and no GPU/network worker or persistent cache is introduced.

<a id="legacy-area-latency-results-2026-11-04"></a>

### Area latency results (2026-11-04)

The measured frame-count bottleneck is corrected in `advance_nwn_model_assets`.
The existing graph now processes ready work in bounded batches, rotating pending
resources fairly and yielding without retrying a wholly blocked queue until its
time budget expires. Existing batch admission, precedence, validation, source
ownership and scene publication barriers are unchanged. Area loading now logs
opening/receipt/assets-ready/installed at INFO verbosity (`-v 0`) with resource
identity and row counts; normal warning-level logging is unchanged.

| Installed Area | Assets / models | Before advances | After advances | Before / after acquisition work (ms) | After longest advance (ms) |
|---|---:|---:|---:|---:|---:|
| `pl_krooks` | 60 / 30 | 647 | 9 | 41.748 / 9.015 | 2.225 |
| `rad_guild_002` | 342 / 151 | 3,435 | 31 | 136.786 / 28.957 | 6.625 |

Both runs acquired the same resource/model counts and transferred zero chunks.
These are headless measurements with the installed game and 40 HAK dependencies,
not complete client latency. Filesystem caches were not controlled, so the work
figures do not establish a CPU throughput speedup. Frame counts remove the
observed compulsory delay; 60-Hz delay estimates are not graphical measurements.
The larger non-preemptible read/decode still exceeds the cooperative budget.

Verification: **57** asset acquisition tests and **51** area/viewport tests passed,
no skips, including new batching/count-bound/pending-fairness tests and existing
fallback, malformed data, partial transfer, stale generation, cancellation,
replacement, disconnect and offscreen drawing cases. Both real-area opt-in runs
passed. No tests ran concurrently with builds. Formatting, diff checks, profile
display boundary and the 129-command audit pass; retained evidence is byte-identical.
Evidence: `tmp/server-client-verification/area-latency-{before,after}-*.{log,xml}`,
`area-latency-measurements.json`, `area-latency-assets.{log,xml}`,
`area-latency-scene.{log,xml}`, and the two `area-latency-*-build.log` files.

Self-check: framing/data/cost and bounds are above; the common installed-asset path
uses existing indexed queues, no new persistent state or protocol is introduced,
and simplification removes one-frame-per-edge waits. All work still uses the
plural model graph and existing batch admission. Service borrows remain scoped to
one call. Hardware GPU/Windows and worst-case synchronous decode/construction
latency remain unverified. The full server-client plan is not completed by this
performance fix.

<a id="legacy-diagnostic-startup-correction"></a>

### Diagnostic startup correction

The first graphical probe terminated before opening a window: enabling `-v 0`
lets Loguru compact argv, while `nw::init_logger(int argc, ...)` does not propagate
its shorter count. The client later constructed a string_view from a null argv
entry. The client entry point now derives the compacted count before either CLI
or GUI argument handling. Existing `ClientCli` subprocess tests cover logging
flags with help, missing module argument and an incomplete blueprint command.
This is a bounded singleton argument-array scan and does not change the shared
logger ABI. Other tool entry points using this wrapper retain a separate audit
question; a shared logger API migration is outside this Area latency fix.
The failed probe is retained in `gui-area-latency-logging-failure/`; it exited
before creating a client window or server, and checked project hashes and the
empty session cache were unchanged. The successful replacement probe is recorded below.

The diagnostic correction passes all **6 ClientCli subprocess tests** (114 total
regression tests in this fix, plus two installed-corpus measurements). Client and
server were installed using their existing CMake install scripts into the repo's
`bin/`; the installed client's build-info and `-v 0 --help` both succeed. Existing
shared runtime libraries remain alongside the executables. Evidence:
`area-latency-cli.{log,xml}`, `area-latency-cli-build.log`,
`area-latency-install-{client,server}.log`, `area-latency-installed-help.log`.

<a id="legacy-area-latency-graphical-verification"></a>

### Area latency graphical verification

The final normal-shell probe opened `areas/rad_guild_002.caf.json` by clicking
its actual tree row after The Awakening finished startup. Software Vulkan,
`LP_NUM_THREADS=2`, X11 window on the Wayland desktop. INFO timestamps measure:

- Open to received projection: **1,054 ms** (includes request scheduling/server
  loading/transfer; this is not a network RTT measurement).
- Received to assets ready: **573 ms**.
- Assets ready to scene installed: **454 ms**.
- Total open to installed scene: **2,081 ms**.

This is one live run, separate from module startup, not a first-pixel latency
benchmark or hardware GPU result. Inspected `area.png` shows the normal scene and
owned server Details; `palette.png` and `disconnected.png` confirm shell navigation
and disconnect. Close exited zero. The project config, module metadata and selected
CAF retained their hashes; no session cache directories remained. Importer warnings
for six empty meshes and one missing texture were observed; full visual parity is
not claimed by this latency check. Evidence: `gui-area-latency/` actions, screenshots,
client stage log, driver, cleanup and `timings.json`. All tool/process handles ended.

The intermediate `gui-area-latency-startup/` probe sent its open command before
startup completed; its Home/disconnect check passed but is not area-open evidence.
The final probe supersedes that incomplete check. Together with the regression and
real-input results above, this completes the scoped scheduling fix. Remaining
synchronous decode/construction costs are measured separately and remain future
work if further latency or responsiveness requirements demand it.

<a id="legacy-server-placed-object-list--design-2026-11-04"></a>

## Server placed-object list — design (2026-11-04)

Tier 2 continuation, scoped to the existing Objects workbench. The loading fix is
checkpointed as `2fceeb52b`; further latency tuning is deferred by user agreement.

**Patterns & Conventions Found:** `workspace_view.cpp:276` currently builds the
list from a client native Area. `object_workbench_view.cpp:2015` already renders
flat category-ordered rows and captures selection/back events. The server's
`workspace_views.cpp:78` emits the same category/member order. Reuse
`workbench_titles.cpp` named title bindings, `open_browser_records`, existing
receipt/install/close barriers, BrowserAreaSelection and ViewerSession picking.
No new protocol or profile-specific producer is required.

**Frame / platform / data:** inputs are the installed immutable Area projection
(up to 4,096 full ObjectHandles), active Objects section, language and live
information/rules manifests. Outputs are existing name/type buttons, scene
selection and on-demand Details. Linux desktop owner thread and asynchronous GNS
require owned rows and cancellation before scene/cache release. The measured
guild area has 149 placed objects; Krooks has 26. Names change with Area source
sequence or language, while handles/order stay fixed within that snapshot.
ASSUMPTION: stable inspection frames dominate clicks — affects caching only.

**Architecture Decision:** one list consumer per active Area. Copy the already
received handle batch once; use existing type labels while names load. Acquire
only titles, in existing batches of at most 16, while the Objects list is visible.
Selecting an object pauses/cancels unfinished list demand and gives its Details
priority. Keep completed names for back navigation within this Area; replace them
on source/metadata/language changes. Rows remain clickable during name loading.
Names update only their completed batch of existing DOM labels without recreating
the scrolling list. Indexed child access avoids repeated per-row DOM searches;
out-of-range or mismatched DOM batches are ignored.

**Component Design / batch contract:** add BrowserAreaObjects lifecycle state and
owned placed-row presentation in ObjectWorkbenchViewState. The controller captures
Area/session/catalog/service/scene/schema/rules generations, owns request selections,
and borrows connection/viewer/widget only during a call. Rows preserve source order;
all external handles stay server identities and never enter ObjectManager/Smalls.
One complete validated title batch publishes before applied acknowledgement and
then closes its temporary interest. Bounds and malformed/stale/error policies use
the existing record protocol. Failure stops automatic retry, retains selectable
fallback rows only while their Area remains current, and reports a diagnostic;
failed cleanup requires connection reset. Disconnect/replacement removes rows
before cache release. Cold event capture copies full scoped selection before SDK
release and validates again afterward, including same-handle reconnects.

**Cost / access:** O(placed objects + owned title bytes) client storage; up to
ceil(N/16) title requests only when the list is visited. This preserves the current
flat list, rather than adding pagination or a second UI. Sequential row publication,
small indexed request batches, bounded scope checks on stable frames. Each label
publication locates the list once and visits at most 16 indexed children; stable
frames do no DOM name synchronization. Native Area
pointer arrays remain server-owned; renderer/session borrows are call-scoped, and
network identities must be full handles rather than local indices. No measured
latency improvement is claimed for this feature.

**Implementation Map / Data Flow:** new `browser_area_objects.hpp/.cpp`; extend
owned workbench presentation and existing list markup/click helpers; integrate
lifecycle into `client_application_browser.cpp` and scoped list/back handling into
`client_application_release.cpp`. Add sources to existing CMake targets and extend
the existing browser Details/controller and RmlUI fixtures. Objects entry -> flat
handle rows -> named title batches -> label updates; select -> scoped renderer
selection -> existing Details controller; Back -> retained list. Properties and
Tiles do not open the list or fetch titles.

**Simplification / Build Sequence / Done:** reuse title records, category order,
list markup, read-only barriers and existing controllers. Do not download documents,
create native replicas, request Details for every member, or add a name protocol.
Build -j2 and test sequentially. Verify batching/order, custom/escaped names,
empty/loading/error states, selection/back, native-handle collisions, malformed
replies, generation/language replacement, cancellation and stable-frame behavior.
Graphically check the normal guild list and selected object Details; record all
remaining platform/parity limits. Native fallback, repeated hidden-section requests,
stale selection after SDK release, or list scroll resets would disprove this slice.

<a id="legacy-server-placed-object-list--implementation-and-evidence-2026-11-04"></a>

## Server placed-object list — implementation and evidence (2026-11-04)

The normal server CAF Objects section now renders the existing Placed Objects
list from the installed Area projection, retaining server handles and source order.
Names use the installed UI's named record binding in batches of up to 16. Selecting
an object cancels unfinished name demand, opens the existing Details controller
and focuses the existing scene selection. Back resumes the list with its completed
names retained. Hidden lists request nothing. No new wire message, profile schema,
authored-document download, native replica or mutation route was added.

Source, metadata, language, session and scene replacement invalidate owned rows;
malformed replies and timeouts retain selectable type-label fallbacks and stop
retrying. Cleanup failure requires reconnection. Root event handling validates the
displayed source before capture and again after SDK release. Placed-row activation
now requires an actual row press, matching the existing Home-card rule, so a
scrollbar drag released over a row cannot select an object. Name batches preserve
the existing list container, row nodes, scroll and focus.

Verification: **122 distinct tests passed** (32 focused controller/UI and
90 existing Area presentation, Classes, Variables and collection regressions), no
skips. The new controller fixture uses alternate `heading/caption/locale` bindings,
35 members split 16/16/3, and checks hidden demand, cancellation, empty/failure
states, atomic rejection, language/source replacement, reconnect/request reuse,
timeouts and cleanup failure. Existing scoped-selection tests include collisions
with native handles. The RmlUI fixture checks escaped labels and retained row/focus/
scroll identity. All 32 focused tests passed again after the press guard and
batch-label changes, including untouched suffix rows during partial publication.
Evidence: `area-objects-{tests,final-tests,regression}.{log,xml}`
and `build-area-objects*.log` under `tmp/server-client-verification/`.

The first successful normal-shell check (`gui-area-objects-live/`) displayed all
149 guild members, selected Priestess and a Bunk Bed into their existing Details
panels, returned to the list, scrolled, used the command palette, disconnected and
closed with exit zero. Linux X11 on the Wayland desktop, software Vulkan with two
threads. Checked project configuration, module metadata and guild CAF hashes are
unchanged; its session cache is empty. This is functional evidence, not a hardware
GPU performance or full visual-parity claim. An earlier harness launch
(`gui-area-objects/`) received EOF before any actions and terminated its own client;
that run supplies no application-acceptance evidence.

The final rebuilt application repeats that complete workflow in
`gui-area-objects-final/`, additionally dragging the list scrollbar and releasing
over a row. `scrollbar-release.png` retains the list without selecting an object;
subsequent deliberate clicks still open Priestess and Bunk Bed Details. Back,
palette, disconnect and close pass; exit zero, checked hashes unchanged and session
cache empty. No tests overlap builds. Both tools are installed in the repo's
`bin/` using the existing CMake install scripts; installed build-info and diagnostic
help succeed. Evidence includes actions, screenshots, driver/cleanup JSON,
`area-objects-install-{client,server}.log` and `area-objects-installed-help.log`.
This completes the scoped placed-object list continuation, with the remaining
plan gates below still open. All build/test/GUI sessions have terminated.

**Remaining presentation question:** the guild Priestess title matches the CAF's
inline name `Priestess`, while the current Details panel displays `Female Blackrose
Elf`. The source has both inline English text and custom strref 16808898. Resolve
inline/TLK precedence consistently across the existing title and Details producers
and compare local-loading fixtures in the presentation-parity work; this slice does
not change that policy. The selection highlight also needs normal visual-parity
review. Nested inventory Item navigation/child panels/previews, legacy ARE and
other document projections, worst-case areas, hardware GPU and Windows remain open.
Do not treat this list slice as completion of gate 2 or begin authoring from it.

Self-check: framing/data/cost, explicit lifecycle and batch bounds are above.
The simplification pass reused title records, rendering, selection and cancellation,
removed per-frame/hidden requests and full-list label refreshes, and added no
speculative generality. Network handles are necessary server identities; loops use
contiguous owned rows and indices, with call-scoped service borrows. No performance
speedup is asserted. The single plan retains unresolved work; the historical suffix
remains byte-identical. The profile boundary guard and all 129 command-ledger IDs
pass; the new consumer is included in that guard.
