> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-module-root-inspection--design-and-server-plan-2026-10-30"></a>

### Module-root inspection — design and server plan, 2026-10-30

Tier 2 continuation. Home/module presentation needs the host's actual Module
identity without opening an area or reconstructing a client module. This slice
implements explicit native registration/grants and common/catalog transfer. The
subsequent client slice will bind that verified response to Home/Details. Plan B
is denied/stale/unavailable, never an area load or local metadata replica.

**Patterns & Conventions Found:** `nwn1/inspection.smalls:359` already produces
module Details from the selected profile; `ObjectInspection.cpp:15` already admits
module selections. `Strings::get_authored` supplies the same localized native
Module.name semantics used by that producer, including custom TLK resolution.
`workspace_view.cpp:1048` needs the module title and catalog-backed area browser;
`object_workbench_view.cpp:2093` needs ordered HAK names, already declared by
`ModuleDependencyMessage`. `view_subscriptions.cpp` supplies grants, owner-thread
capture, receipt/install leases and pins; RNWT supplies bounded compression. Reuse
all of these. No property labels, schema names or gameplay policy move to core.

**Architecture Decision / real data / cost:** the sampled Awakening module.ifo.json
is 15,191 bytes, with 40 HAKs and 604 stored area references (the catalog's area
count is a separate measurement). The title is The Awakening and custom TLK is
ta_tlk_v01. This module is already loaded by the server before readiness. The
native Module singleton belongs to the host, not the lazy catalog-area owner.
ASSUMPTION: one explicitly selected module Details language per active Home/module
consumer is sufficient — affects snapshot shape; actual request frequency is
unmeasured. Module metadata/dependencies are stable during this browsing gate;
subscriptions and language/selection change independently. Registration/capture
must not call Module::instantiate/get_area or enumerate native area graphs.

**Batch transform / Component Design:** ModuleViewSnapshot owns ViewContext,
a localized name and one existing ObjectInspection (selection is the full Module
handle, details surface and requested language). The module itself is a true
singleton per host; batches still encode/decode <=16 snapshots and the profile
producer is called with a size-one span. Name <=16 KiB UTF-8/no NUL; Details keeps
its existing <=128 presented rows and <=16 KiB cells; snapshot wire/owned output
<=1 MiB, batch <=16 MiB. Empty name is valid and the UI's existing Module fallback
remains presentation policy. Area counts/properties come from profile rows;
Home's browser hierarchy comes from the in-memory catalog. The client must not
parse a friendly row label to recover identity or title.

RNWV v1 kind 5 encodes context, u32-length name, then the existing selection
(handle:u64/surface:u8/language:u32), row count and three strings per row. No area
handle, nested graph, HAK duplicate or project path is included. RNVI module-only
v4 uses the existing header widths with the scope handle interpreted as module
(explicit separate C++ field, area must be empty), then one inspection selection
on open and none on controls/replies. Other RNVI kinds/versions remain unchanged.
Initial opens capture the current sequence; later refresh is explicit. The
existing RNWT envelope and one paced sender per peer remain unchanged.

**Registration / authority / lifetimes:** ViewAuthority gains one module record
(full handle, registration sequence, pin count); ViewReadGrant gains an explicit
module handle and capability 32. Register/unregister are genuine singleton host
transitions: registration validates full native identity/generation; unregistration
requires the current service generation and refuses pins. They never allocate or destroy the host module. Module interests use a
reserved root index outside the area array, selected by their explicit kind;
shared close/resync/disconnect release the correct pin. Capture requires a matching
grant before native lookup, exact registered identity/current registration
sequence and profile availability. A module grant confers no area, inventory or
name-field access. Native/service/sequence replacement resyncs before applying.
The host keeps the module and its resources alive until transport teardown and
unregistration, then performs existing kernel shutdown.

**Catalog / Home contract:** after dependency readiness and opt-in discovery,
capability 32 permits an explicit browse_module_open(world,generation,request,
language). The server uses its registered module (no client path/resource/handle)
and grants only that root; failures use browse_module_failed(request,status).
Discovery works for module inspection without requiring display/area capability.
HAK order and optional custom TLK come from the already validated startup manifest
for this world; changing dependencies requires a new startup lifecycle in this
gate. Browser capability decoding accepts the added bit; old opt-in binaries
must be rebuilt. Nothing opens on discovery and the normal UI route is unchanged.

**Implementation Map / Data Flow / Build Sequence:** (1) extend view_protocol,
view_interest and view_transfer with the bounded module payload using shared
inspection row helpers; (2) extend view_subscriptions registration/grants/capture
and common pin release; (3) extend browser_protocol/transport_gns opt-in open and
register the loaded module in tools/server/main before readiness; (4) protocol,
native/profile, two-client GNS and actual-host tests, including no-area-loading.
Received module title/Details and world-matched startup dependency names are the
complete input contract for the later owned Home/module presentation adapter.

**Simplification / verification / cost:** one preloaded module replaces catalog
IFO fetch/parse for this new inspection path. Reuse profile Details and startup
HAKs/TLK rather than inventing another metadata schema or sending their copies.
CPU/output storage scale with title/returned Details text, not area count; native
capture borrows the host Module only during the call, retaining numeric identities
and owned strings. No worker, cache, UUID, whole-project database or new queue.
Tests must reject wrong scope/type/language/limits and unsolicited access, preserve
outputs on failure, prove independent receipts/grants/close, custom/localized names,
profile-owned properties and area-count invariance. Build at -j2; run focused
protocol/native/browser/transport checks plus ledger, profile guard, formatting
and retained-history comparison. No GUI launch, GPU/Windows or unmeasured speed
claim. Client Home consumer activation and remaining workbench contracts stay
explicit subsequent gates; authoring remains disabled.

<a id="legacy-module-root-inspection--server-verification-2026-10-30"></a>

### Module-root inspection — server verification, 2026-10-30

Implemented the preceding server contract: a separate host-owned Module
registration, explicit module-only grant and request, RNVI v4 / RNWV kind 5,
shared paced RNWT transfer, and startup/teardown registration in rollnw-server.
The title uses authored localization; Details stays with the selected profile.
HAKs/TLK continue to come from the dependency manifest. Existing area interests
retain their wire format and scope. The application does not request this new
view yet and this checkpoint does not activate prepared rendering or editing.

**Evidence:** client/server and all four focused test targets build at `-j2`.
299 tests pass: protocol 63, native/profile 91, browser 107, GNS/actual-host 38.
Two optional CAF corpus checks skip because `ROLLNW_WORKSPACE_CORPUS` is unset.
Logs/XML are `tmp/server-client-verification/module-root-{protocol,targets,
browser,transport}.{log,xml}`; build log is `module-root-build.log` there.

- Wire tests cover exact layout, truncated/trailing data, invalid scope/type/
  surface/language/UTF-8/NUL, oversized text/rows/snapshots and unchanged batch
  output after rejection. Shared receive tests cover completion, context
  mismatch, interruption/cancel and lease expiration.
- Native tests cover separate two-peer receipt/install/close, missing/foreign
  grants, no descendant access, pin protection, failed capture, stale full handle
  and sequence changes in receiving/installing/live phases. Releasing a view
  leaves the host Module alive; registration and capture leave stored area
  references uninstantiated. An alternate profile with no display hooks supplies
  its own rows without importing NWN policy. Custom TLK and French/English titles
  resolve through the existing authored-string API.
- Two GNS clients independently request the same host Module in different
  languages, without opening areas. Their two uncompressed module snapshots total
  **2,696 bytes** for the small native test fixture. Later area open/cancel leaves
  module grants/pins intact; module close/cancel/disconnect releases only its own
  interests. Missing dependency acknowledgement, missing discovery, stale catalog
  generation and an unregistered module are rejected. The actual server child
  advertises the new capability, serves module inspection before area inspection,
  shuts down normally and creates no workspace database for browsing.
- The synthetic repetitive compression fixture measures **65,819 raw bytes →
  394 framed bytes** across three paced frames. This is codec evidence, not an
  Awakening transfer estimate or a latency claim. Capture does not transfer area
  graphs or repeat the HAK manifest.
- `git diff --check`, changed-file clang-format comparison, the profile-boundary
  guard and all 129 command ledger entries pass. The retained-history suffix
  remains byte-identical to `04f0ccdee`.

**Final self-check / simplification:** reused profile rows, authored strings,
startup dependencies, frame codec, sender pacing and pin lifecycle. Only a single
host root record and one snapshot/request kind were added; no module replica,
area traversal, additional queue or protocol-specific resource loader. Module
registration is the documented singleton exception; capture/codecs use existing
batch paths. Native borrows last only for owner-thread capture; retained data is
owned strings and full numeric handles. Error behavior and limits are explicit.
No speedup or graphical parity is claimed. No desktop/GPU process was launched;
Windows execution and the client Home consumer remain unverified.

**Next gate:** add an independent module slot to BrowserViews, correlate module
opens/failures/receipt/install/cancel, and bind owned title/Details plus the
world-matched startup HAK/TLK manifest to the existing Home/module presentation.
Keep this distinct from area selection; selecting/closing an area must not release
module inspection. Normal application dispatch, other inspection families and
large-area frame-budget checks remain subsequent gate 2 work. Authoring is still
closed.

<a id="legacy-module-root-inspection--client-design-2026-10-30"></a>

### Module-root inspection — client design, 2026-10-30

Tier 2 continuation of `837ce9308`: receive and install the server-owned Module
response into owned Home/module presentation data. Normal application event
wiring remains gated on remaining workbench coverage; this slice completes the
module consumer contract without changing the normal UI or enabling authoring.
Plan B is an explicit rejection/invalidation with no native object fallback.

**Patterns & Conventions Found:** `browser_views.cpp:25` partitions bounded
current/replacement slots; `:142` correlates interests and `:208` receives paced
frames. `browser_area_presentation.cpp:53` installs consumer data before applied,
and releases old data before close. `object_inspection_details.cpp:26` builds the
existing read-only Details snapshot. `workspace_view.cpp:1048` uses a title and
catalog-backed area rows; `object_workbench_view.cpp:2093` reads
ProjectModuleSummary.haks. Reuse these formats and lifecycle, existing codecs,
span batches, owned strings, diagnostic returns and clang-format conventions.
A separate module consumer is needed because the existing area consumer requires
a ViewerSession and destroys its Details when an area closes.

**Real data / platform / cost:** Linux C++ owner-thread client, synchronous UI
consumers, existing <=64 KiB frames / 256 KiB transport queues. Module snapshots
have one full server handle, requested language, localized title and bounded
profile rows (<=1 MiB, <=128 presented rows, <=16 KiB text cells). The measured
small two-language fixture was 2,696 bytes total; Awakening declares 40 HAKs.
The startup manifest permits <=128 ordered names of <=128 bytes and an optional
TLK. Catalog hierarchy remains in BrowserSession; no cache scan or area traversal.
ASSUMPTION: the common case is one unchanged module presentation while area
selection varies; language replacement is infrequent — affects the two-slot
current/replacement partition. Actual request frequency is unmeasured. Costs are
linear in returned text and HAK names at installation, plus scanning eight small
state rows when pumping; no performance improvement is claimed.

**Architecture Decision / Component Design / batch contracts:** extend
BrowserViews to eight slots (module [6,8)); keep one receiving transfer per
connection and <=8 queued controls. Explicit open_browser_module is a singleton
connection transition using the existing batch catalog encoder. It records only
the language until acceptance supplies the Module handle; no area parent or
resource ID. Match kind, world, catalog generation, request, full accepted handle,
subscription/context, language and Details surface. Stale unrelated worlds are
ignored; malformed/uncorrelated replies require connection reset. Close-before-
acceptance, rejection, replacement, lease and duplicate rules reuse the current
machine. Area close/replacement must leave module rows untouched, and vice versa.

Add BrowserModulePresentation in client core: request/context, catalog generation,
session directory, owned title, ObjectDetailsSnapshot, ProjectModuleSummary and
custom TLK. build_browser_module_presentations accepts <=2 unique ready/applying/
live module requests and equal output capacity; validates all inputs and publishes
all outputs atomically. Preserve exact title text; any empty-title fallback is UI
policy. Reuse dependency encoding for bounded syntax validation once per batch;
never recheck/download HAK files here. install is a singleton handoff over that
batch builder and queues applied only after publication. Failure before handoff
preserves the old presentation; failure afterward clears it and requires reset.
Reconcile clears on disconnect, scope/directory/context/identity invalidation;
close releases installed/pending module consumers before queuing closes. Owned
text has no local resource-service dependency, so resource replacement alone need
not invalidate it. Retain full numeric identities; native pointers are never used.

**Implementation Map / Data Flow / Build Sequence:** (1) extend browser_views
open/receive/correlation/install, with explicit child-kind checks; (2) add
browser_module_presentation.hpp/.cpp to rollnw_client_core and restrict existing
area-list cleanup to its own partition; (3) headless lifecycle/presentation tests
and two BrowserConnection GNS consumers, then client/server builds at -j2. The
flow is explicit module open → accepted identity → complete RNWT + final receipt →
validated owned Home/Details/HAKs → applied → live, with independent cancellation.

**Simplification / done / verification:** reuse startup dependencies and the
existing property snapshot instead of another schema or local Module; extend
current controls rather than another queue. Keep module data out of renderer
ownership and avoid per-frame text building. Tests must prove title/Details/HAK
order, read-only rows, no native object creation, two independent clients,
no automatic open, wrong identity/language rejection, bounded replacement,
receipt/install ordering, cancellation, disconnect/reconnect and area/module
independence. Run browser, headless scene, protocol and GNS suites, the profile
boundary guard, command ledger, formatting and retained-history comparison. No
desktop/GPU launch. Graphical integration, Windows and remaining workbench
families stay explicit subsequent gates.

<a id="legacy-module-root-inspection--client-verification-2026-10-30"></a>

### Module-root inspection — client verification, 2026-10-30

The independent module consumer is implemented. BrowserViews now has bounded
current/replacement module slots and handles catalog open/failure, RNVI identity
and language correlation, paced receipt, install, close, resync and cancellation.
The new BrowserModulePresentation supplies owned title, existing read-only Details,
ProjectModuleSummary HAK rows and custom TLK for Home/module presentation. Its
batch builder validates all rows before publishing; its singleton installer
publishes before applied and releases previous data before closing that interest.
Area/list cleanup cannot cancel a pending or installed Module.

**Evidence:** client/server plus browser, headless scene, protocol and transport
targets build at `-j2`. All **236 focused tests pass**: browser 114, headless scene
20, protocol 63, GNS/actual-host 39. Logs/XML are
`tmp/server-client-verification/module-client-{browser,scene,protocol,transport}.{log,xml}`;
build log is `module-client-build.log` in that directory. The scene filter is
`BrowserAreaPresentations.*:PreparedArea*.*:NwnAreaScenes.Rejects*:NwnAreaScenes.Empty*:NwnAreaScenes.ViewerSession*:NwnAreaScenes.Geometryless*`;
it creates no graphical context. No desktop/GPU process was launched.

- Browser tests verify explicit opt-in/capabilities/language, no automatic opening,
  final receipt before ready and installed data before applied; complete snapshot
  language/full handle/context matching; duplicate controls, rejected/cancelled
  opens, replacement, leases and atomic eight-slot close/queue capacity.
- Presentation tests verify exact title/Details and ordered dependency names,
  including duplicates; owned data survives staging-source changes. Every Details
  row is read-only. Invalid dependencies/identity/size/duplicate request/capacity
  preserve the entire output batch. Preflight failure preserves the old consumer;
  failure after publication clears it. Scope/directory/identity/resync/disconnect
  invalidation clears presentation, and a repeated reconcile is a no-op.
- Two actual BrowserConnection consumers inspect the same host Module in different
  languages and install independently. The native object count remains one host
  Module above the fixture baseline; no client Module or area graph is created by
  module inspection. No additional resources are acquired after discovery for
  inspection; the existing legacy startup IFO acquisition still exists and is not
  removed by this checkpoint. Area open/close preserves module pins and consumers;
  module close/cancel-before-acceptance/disconnect release only their own interests.
  Reconnect leaves discovery and inspection disabled until explicitly requested.
- Existing area/list presentation regressions pass, including cleanup when no area
  is active. The 129-entry command audit, profile-boundary guard, formatting and
  `git diff --check` pass. The retained-history suffix matches `04f0ccdee` exactly.

**Final self-check / simplification:** reused the common receiver, control queue,
read-only Details builder and startup dependency data. Added two state slots and
one owned module consumer, without a ViewerSession, local native object, resource
loader or second queue. Text/HAK building occurs at installation, not each frame.
The bounded batch builder is atomic; connection open/install/close are documented
singleton transitions. Linear array lookup borrows rows only during each call;
retained identities are full server handles and retained UI values are owned.
No profile policy moved to core and no speedup or graphical parity is claimed.

**Next gate:** complete the remaining selected inspection/collection contracts,
starting with Variables shared by Module and object workbenches, then the remaining
list/grid/appearance families in the coverage table. Each needs its concrete data
and producer/consumer design before implementation. Normal application event
wiring/activation and large-area frame-budget measurement remain gated; the new
module consumer is exercised by tests but not yet called by the normal Home view.
Prepared-route GPU/Windows and graphical parity remain unverified. Authoring is
still disabled.

<a id="legacy-variables-inspection--typed-input-and-presentation-design-2026-10-30"></a>

### Variables inspection — typed input and presentation design, 2026-10-30

Tier 2 continuation. First complete the native capture and existing presentation
adapter gate; then add scoped module/area wire and client lifecycle in the next
gate. Normal application activation and editing remain closed. Plan B is an
explicit invalid/oversized/stale page error preserving prior output. No whole
object serialization or automatic document opening.

**Patterns & Conventions Found / design refinement:** the earlier collection table
grouped Variables with profile-produced text rows. Inspection of the actual
consumer (`object_edits.cpp:3008`, `object_workbench_view.cpp:312`) shows typed
integer/float/string records, exact value formatting, duplicate-name warnings and
numeric-string warnings. LocalData can hold multiple types for one name; its JSON
serializer currently collapses some of them, so it cannot be used for capture.
The Store list requires Item members, which Variables do not have. Preserve typed
data instead of inventing member handles or parsing friendly type labels. Engine
capture exposes only existing LocalData primitives; labels, formatting and warning
policy remain in the existing toolset functions, never core. This refines the
collection data contract without changing the agreed UI or profile boundaries.

**Real data / platform / costs:** sampled Awakening module and z_loot_gen CAF are
15,191 and 4,291,754 bytes respectively. Their 639 LocalData tables include three
nonempty tables, at most three names per table, five integer values and one string
value. The Module contains HAK_VERSION=3, mod_dev=1 and the ILLEGAL_CHARACTERS
string. These samples do not establish a universal maximum. Existing regression
fixtures also contain float values, same-name multiple types, numeric-looking
strings and non-finite floats. ASSUMPTION: most requested local tables are empty
or small and stable for the capture sequence — affects using a sorted temporary
index per capture rather than maintaining a cache. Linux owner-thread capture;
no VM callback, object creation or resource access. Sorting costs O(K log K) and
O(K) borrowed descriptors for K scalar-bearing names; copying costs O(returned
text). Native table size is bounded by the existing owner allocation, not a new
arbitrary metadata cap; totals must fit INT32_MAX before allocating scratch.
At most 16 requests, 128 returned rows/page, 16 KiB per name/string and 1 MiB owned
output across the batch. Empty tables avoid sorting/copying values.
Atomic publication stages one additional batch while the caller's previous
output remains alive. Hash-table traversal and key comparisons use borrowed
entries; selected output rows are written linearly. The API is intended for
on-demand selection capture. No latency or allocation-speed improvement is claimed.

**Batch transform contract / Component Design:** add objects/ScalarVariables.hpp
and .cpp. Selection = full owner ObjectHandle, first row, requested count. Pages
own exact selection, total and typed rows. Each row owns name plus integer/float/
string value, and a three-bit mask describing which scalar types exist at that
name in the source (including types outside the current page). This is a native
fact needed for duplicate warnings across page boundaries, not a warning policy.
Sort by name bytes then integer/float/string type, matching the current UI. No
stable UUID, row object handle, object/location variable target or edit identity.
Full object/location values remain outside this existing scalar Variables view.

validate_scalar_variable_pages checks syntax, UTF-8/no NUL, finite selected floats,
canonical inactive value fields, valid type masks, strict ordering/uniqueness,
exact page length and cumulative owned limits. Out-of-range offsets fail;
first==total is a valid empty page. capture_scalar_variables accepts equal span
capacities and a native ObjectManager; all owners must match full handles.
Module locals come from its own storage, other supported workbench objects from
existing components without allocating missing components. Capture is read-only
and batch publication is atomic. Selected oversized/invalid values fail; unselected
values are not copied or validated as page contents. Temporary pointers borrow
entries of the existing flat hash table only during the synchronous capture;
indices cannot address that storage without such an index. No borrow survives.

**Presentation / Implementation Map / Build Sequence:** reuse the existing
ObjectVariableRecord/Snapshot and warning helpers in tools/client/object_edits.
Add a pure batch builder of ObjectVariablePagePresentation (selection, total,
read-only snapshot). Preserve complete duplicate flags using the source type
mask and existing numeric-string classification. Add a read_only snapshot bit
and have the existing variable row renderer disable actual mutation controls;
normal local snapshots retain their existing behavior. No server/profile labels
or numeric parsing are introduced in core. Phase 1: contracts/native capture;
phase 2: adapter and read-only rendering; phase 3: native/browser parity and
malformed-batch tests, appropriate client tests, client/server build at -j2.

**Subsequent transport gate:** typed versioned page codec, capability/grants for
Module and bound area objects, exact source sequence, independent Variables
consumer with receipt/install/cancel and bounded compression. Do not advertise
Variables merely because its native capture exists. No new core resource protocol.

**Simplification / done:** reuse native LocalData and existing UI value/warning
functions; never round-trip JSON, copy object graphs, invent Item identities or
add a second policy implementation. Tests compare with existing local snapshots,
including all scalar types, ordering, duplicate names spanning pages, numeric
warnings, full stale handles, no native/component allocations, atomic failures,
limits and ownership after source destruction. Run the profile guard, ledger,
formatting and retained-history comparison. No GUI/GPU launch or speedup claim;
Windows, live remote Variables and graphical integration remain unverified.

<a id="legacy-variables-native-input--presentation-gate--implementation-2026-10-30"></a>

### Variables native input / presentation gate — implementation, 2026-10-30

Implemented `objects/ScalarVariables` as the typed batch contract above and the
owned `ObjectVariablePagePresentation` adapter in `object_edits`. Native capture
checks full handles, reads Module or existing component locals, orders scalar
rows, and copies selected values only. Same-name int/float/string rows remain
distinct; the source type mask preserves duplicate warnings across page edges.
The adapter reuses existing warning and value formatting policy without profile
dependencies in core. Invalid batches leave all prior output intact.

The existing Variables renderer now disables mutation controls for read-only
snapshots/workspaces, including Add buttons in static workbench templates. The
render key includes read-only state, so a permission transition cannot leave old
enabled controls when row count and viewport are unchanged. Captured clicks are
rechecked at dispatch, and synthetic text commits are rejected. Ordinary local
snapshots keep their existing editable behavior. These are presentation guards;
the later server grant/operation contract remains the authority boundary.

Linux evidence: client/server and affected test targets built at `-j2`.
`rollnw_browser_test`: 121/121 pass, including seven new scalar capture/adapter
tests. `rollnw_workspace_targets_test`: 92 pass and two optional corpus skips;
the new alternate-profile test captures Module/Area locals with no display or
inspection hooks and no NWN propsets loaded. The null-renderer workbench filter
`ClientObjectWorkbench.*:ClientObjectEdits.*Variable*` passes 43/44, including the
new read-only test. The existing module-save fixture first hit the sandbox's
read-only cache; an outside-sandbox rerun then reproduced the previously recorded
`ModuleNameRefreshesHomeDetailsAndSaves` setup failure: its unconfigured
`build/tests/rollnw-client` executable cannot be canonicalized. Its synchronous
local project-open/save assumption still needs migration at the authoring gate.
It was not disabled or counted as passing. Across the three suites: 256 tests
pass, two optional corpus tests skip, and this one existing fixture fails.

Evidence is in `tmp/server-client-verification/variables-input-{browser,targets,ui}.{log,xml}`;
the cache-access rerun is `variables-input-ui-cache-recheck.{log,xml}`.
The successful final build log is `variables-input-build-recheck.log`. The initial
incremental test build exposed a test-only use of `std::holds_alternative` on
the project's `Variant`; corrected to its existing `.is<T>()` API. The final
build has no new compiler warnings. Profile boundary guard and the 129-command
coverage ledger pass; retained history remains byte-identical to `04f0ccdee`.

Final self-check / simplification: all transforms are bounded plural paths,
publication is atomic, and temporary hash-entry borrows have explicit lifetimes
and cost. No extra profile hook, JSON snapshot, object graph, cache or per-frame
variable capture was added. Fixture tests cover exact local values/warnings,
ownership after source destruction, missing components, empty/tail pages,
duplicate names split across pages, stale handles, invalid UTF-8/NUL/non-finite
data, ordering, inactive fields, capacity/aggregate bounds and atomic failures.
No speedup is claimed. No desktop/GPU process was launched; Windows and graphical
parity remain unverified. Next: versioned typed Variables transfer, explicit
Module/area-object grants, exact source sequence, and independent bounded client
receipt/install/cancel. Normal application activation and authoring stay closed.

<a id="legacy-variables-transfer--scope--client-lifecycle--design-2026-10-30"></a>

### Variables transfer / scope / client lifecycle — design, 2026-10-30

Tier 2 continuation of `aa641e123`. Finish the selected Variables transfer gate
through the existing BrowserViews consumer API. Application dispatch, the other
workbench families and authoring remain separate gates. Plan B is a visible
rejection or resync preserving the previous complete presentation; no fallback
to a complete native graph or local project access.

**Patterns & Conventions Found:** `view_protocol.cpp:641` already encodes bounded
typed selections; its Writer/Reader check counts and strings before allocation
and publish batches atomically. `view_transfer.cpp:131` dispatches complete
snapshots after paced compressed receipt. `view_subscriptions.cpp:225` provides
trusted scopes, pinning, exact-sequence list capture and separate receipt/install
barriers. `browser_views.cpp:364` provides replacement slots and owned list
presentation. Extend these paths and reuse `ScalarVariables` capture/validation
and `build_object_variable_presentations`; do not add a transport or profile VM
API. Follow existing span batches, flat owned rows, explicit little-endian
fields, diagnostics and clang-format. Scope handles remain server ObjectHandles.

**Real data / platform / cost:** use the scalar distributions and native contract
recorded above (639 sampled local tables, three nonempty; not a universal bound).
The common request is one selected owner/page, with batches up to 16. Local tables
are stable during synchronous owner-thread capture; user selections/cancellation
and authoritative sequence changes are volatile. ASSUMPTION: a Variables page
belongs to an already installed Module or Area view — determines the explicit
parent request and sequence used by the client API. Linux C++/GNS owner-thread
loop, existing <=64 KiB transport messages and 256 KiB send queues; reuse bounded
Zstd frames, one outstanding transfer per peer and the 64-MiB host sender budget.
Codec work is linear in returned rows/text, with predictable type-tag dispatch;
native hash traversal/sorting costs remain as previously documented. Wire and
owned snapshot storage are each <=1 MiB; batch <=16 snapshots/16 MiB. Atomic
decode stages new output alongside old caller-owned values. Two additional
Variables client slots retain one current batch and one replacement (up to two
1-MiB snapshots plus existing staging and separate UI copies). No per-frame
capture, prefetch, cross-session cache or performance improvement claim.

**Architecture Decision / batch contract:** add `VariableViewSnapshot` = context,
scope ObjectHandle, owned ScalarVariablePage array. RNWV v1 kind 6 carries context,
scope:u64, page count:u32; each page has owner:u64/first/count/total/rows:u32. Each
row has name:u32-length UTF-8, scalar type:u8, source-type mask:u8, then exactly
one i32, IEEE f32 or u32-length UTF-8 string. Inactive native fields decode to
zero/empty. Retain 1..16 pages, <=128 rows/page, <=16 KiB strings, finite floats,
strict name/type order, canonical masks and exact page lengths. No object/location
values, UUIDs, authored files or UI warning policy enter the wire.

RNVI v5 is Variables-only, leaving versions 1–4 unchanged. Reuse the scope-handle
position for either a Module or Area (its full handle type distinguishes them),
then source_sequence:u64 and 1..16 owner/first/count selections on open. Controls
carry zero source_sequence and no selections. Reject mixed scopes/other selection
families, duplicates, wrong tags/versions, noncanonical values, lengths, bounds,
trailing bytes and malformed batches without publishing partial output. RNWT v1
adds kind 6 using the existing compression/pacing/expiry machinery.

**Admission / ownership:** add read_variables capability bit 64. It is independent
of display/profile hooks. Module scope permits only that registered/granted
Module's locals; area scope permits only that registered/granted area and its
direct bound objects. No inventory-member, object-variable-target or descendant
grant. Require exact source_sequence for both scopes before capture. Pin the
existing module or area slot and observe selected owner handles; destruction,
service/sequence change, cancel, disconnect and expiry use existing resync/unpin
paths. Receipt never implies installation. Catalog discovery advertises the
capability only with a ready catalog view authority; explicit Module/Area opens
establish the respective trusted scopes.

**Component Design / Implementation Map / Data Flow:** extend view_protocol,
view_interest, view_transfer and view_subscriptions; update browser capability
mask and transport discovery/grants. Native capture -> validated typed snapshot
-> common paced compressed transfer -> fully decoded/correlated BrowserViews row
-> existing owned read-only Variables adapter -> explicit install acknowledgement.
BrowserViews gains slots [8,10), requested scope instead of an area-only field,
and a Variables selection batch. Its live parent may be Module or Area; exact
scope/selection/context checks precede presentation/install. Parent close,
replacement or invalidation closes only its dependent pages. Existing module,
area, inspection and list behavior is retained. The BrowserViews row table stays
index-addressed; no new native pointers or filesystem lookups on the client.

**Build Sequence / simplification / done:** implement codec/common transfer first,
then native admission and GNS grants, then client receipt/presentation/lifecycle.
Reuse one native capture path for both scopes; single selections use the batch
path. Tests cover typed byte/value fidelity, bounds/invalid replies, atomicity,
large multi-chunk compressed pages, stale exact sequences, foreign and stale
owners, module/area pin independence, cancellation/expiry/resync, client
replacement/parent teardown and two independent GNS clients. Measure fixture
encoded/compressed byte counts, not an invented speedup. Build affected targets
at -j2 and run relevant native/protocol/browser/GNS suites, profile boundary guard,
ledger, formatting and retained-history comparison. No desktop/GPU launch;
Windows and normal application route activation remain unverified. Any unresolved
failure or design change stays in this plan before checkpointing.

<a id="legacy-variables-transfer--scope--client-lifecycle--implementation-2026-10-30"></a>

### Variables transfer / scope / client lifecycle — implementation, 2026-10-30

Implemented the contract above through the existing common codecs, transfer,
subscription and BrowserViews APIs. RNWV kind 6 carries typed scalar pages;
RNVI v5 carries the explicit scope, source sequence and page selections. Earlier
interest versions retain their layouts. Variables discovery uses capability 64;
explicit catalog Module/Area opens establish that scope. Native capture and
admission work without profile inspection/display hooks. No profile policy was
added to core.

Module and Area Variables use the same capture and transfer path. Admission
rejects missing grants, foreign or nested inventory owners, stale full handles,
wrong source sequences and malformed/budget-exceeding data before publishing
subscriptions. Scope pins are tracked independently of the requested view kind.
The existing paced Zstd frames, receipt/install barriers, cancellation, expiry,
resync and disconnect cleanup apply unchanged.

BrowserViews now holds ten bounded slots, including one Variables batch and its
replacement. Variables require a live Module or Area parent and correlate every
page's complete selection, scope and context before presentation. Owned read-only
rows preserve integer/float/string values, same-name type warnings and partial
page bounds. Receiving or formatting rows does not acknowledge installation.
Closing/replacing a parent closes its dependent pages; closing an Area preserves
the independent Module and its Variables.

**Linux evidence:** affected client/server, protocol, native, browser, GNS and
scene targets build at `-j2`. Logs/XML are under
`tmp/server-client-verification/variables-transfer-*` (local evidence artifacts).

| Check | Result |
| --- | --- |
| Common codec/interest/transfer suite | 70 passed |
| Native targets/profile suite | 95 passed, 2 optional CAF corpus tests skipped |
| Browser lifecycle/presentation suite | 124 passed |
| Headless scene/consumer selection | 20 passed |
| GNS suite | 40 passed after updating one old capability expectation from 31 to 95 |
| Profile boundary / coverage ledger / formatting | Passed; all 129 static command IDs retained |

The GNS Variables tests pass for independent Area pages and independent Module
BrowserViews consumers. They verify separate receipt/install barriers, typed
partial pages, explicit grants, exact sequences, parent close/cancel/disconnect
cleanup and unchanged native object/download counts. Codec tests cover malformed
UTF-8/NUL, wrong versions/tags/counts, truncated/trailing data, non-finite floats,
oversized/reserved-capacity input and atomic output. Transfer tests cover paced
multi-frame receipt, duplicate pulls, stale context, cancellation, expiry and
corrupted inner context while preserving prior output.

A deliberately repetitive 131,536-byte Variables fixture transfers in six
compressed parts totaling 720 bytes, including the 48-byte header per part.
This is a fixture compression result, not a measured real-module ratio or
latency claim. No whole document, object graph, asset download or project scan
is needed to deliver those selected pages.

**Simplification / final self-check:** capture once at the admitted sequence and
transfer only requested pages; reuse the existing FIFO/pacing and installation
states. Scope determines pin ownership, so Module Variables need no separate
subscription implementation. Single-page requests use the same batch path.
No cache, worker, lookup table or approximation was added: none is needed for
this bounded typed transfer. The client row table remains index-addressed;
server handle lookups retain the documented native generation/ownership checks
within synchronous capture, with no borrowed native pointers crossing calls.
Contracts, ownership, costs, failure behavior and assumptions are recorded above.
The retained historical suffix is byte-identical to `04f0ccdee`.

**Next gate / remaining limits:** complete the remaining selected text-table,
grid/equipment and appearance contracts in the collection ledger before switching
normal application workbenches. Prepared-route application dispatch, large-area
frame-budget measurements, GPU/Windows graphical parity and authoring remain
gated. This checkpoint provides the callable Variables consumer API; it does not
activate that route in the normal application. No desktop/GPU application was
launched for this verification.

<a id="legacy-encountersound-collection-pages--design-2026-10-30"></a>

### Encounter/Sound collection pages — design, 2026-10-30

Tier 2 continuation of `42d73c288`. Complete the ordered value-list contract for
Encounter spawns and Sound resources through the existing list consumer API.
Normal application activation and authoring stay gated. Plan B is an unavailable
page with prior presentation retained; do not load referenced creatures/sounds
or give value rows invented object identities.

**Patterns & Conventions Found:** `ObjectList.hpp:17` and `ObjectList.cpp:11`
provide bounded selections and atomic validation; `smalls/profile_displays.cpp:210`
invokes the selected profile. `nwn1/object_list.smalls:38` already projects Store
pages. `toolset/data_object_editor.smalls:71`/`:114` display ordered Encounter
and Sound rows; their fields come from EncounterState/SoundState. Reuse that
profile interpretation, common list codecs, exact sequence admission, paced
Zstd transfer and BrowserViews correlation. Follow owned flat rows/span batches,
explicit errors and clang-format. No new transport, cache or native field reader.

**Real input / platform / cost:** read 609 Awakening CAF JSONs. Encounter owners:
3,512; list lengths 0:9, 1:2,730, 2:512, 3:192, 4:58, 5:7, 6:4. Sound owners:
340; lengths 1:238, 2:22, 3:20, 4:29, 5:5, 6:11, 9:5, 10:9, 25:1. A repository
Encounter fixture contains two identical spawn entries, both CR 399; duplicate
values must retain separate positions. Common case is one small selected list.
ASSUMPTION: source arrays remain stable within the owner-thread capture and any
later reorder/edit advances the authoritative sequence — determines row lifetime.
Linux C++/VM/GNS owner thread; existing arrays allow direct indexed paging.
Projection work/output scale with requested rows and their text, not referenced
object graphs. Existing propset initialization may materialize source arrays;
this slice adds no second source cache. Keep <=16 selections, 1..128 rows/page,
INT32_MAX totals/offsets, <=16 KiB/cell and <=1 MiB owned/wire snapshot, with the
existing batch/frame/queue limits. Keeping the current row layout costs 12 extra
uncompressed bytes per Encounter row and 20 per Sound row (invalid member plus
unused cell lengths), plus the existing four-string owned row. This avoids a
second wire layout for these bounded pages. No throughput or latency improvement
claim.

**Architecture Decision / batch transform contract:** extend ObjectListSurface
with encounter_spawns=2 and sound_resources=3. Keep the RNWV kind-4/RNVI v3
layouts; new surface tags define new cases, and old unsupported tags reject.
Store rows retain full Item handles. Value rows require the canonical invalid
member handle; identity is the selected owner/surface plus first+row index at
the enclosing exact sequence. Repeated values are valid; returned object handles
on value rows reject. Encounter cells are resource reference, CR, single-spawn;
Sound has one resource-reference cell. Unused cells must be empty. Profile code
owns values/formatting; structural column counts and owner types belong to the
explicit presentation schema. No edit identity or implicit reference grant.

**Component Design / Implementation Map:** extend objects/ObjectList validation
and core.object_list tags, nwn1/object_list producers and the existing selected-
profile result reader. Extend subscription member checks/observed handles to
retain only the owner for positional pages. Extend tools/ui/object_list_presentation
to existing three/one-column rows and page-relative numeric keys (absolute source
index, scoped by the presentation's selection and enclosing view sequence).
Keep Store keys unchanged. Add native/alternate-profile, codec/interest, browser
and two-client GNS tests in the existing suites. Document the additive wire tags.

**Data Flow / ownership / errors:** selected owner/surface/range -> exact-sequence
scope admission -> selected-profile indexed projection -> owned validated page
-> existing paced compressed transfer -> correlated BrowserViews page -> existing
owned read-only list rows -> explicit installation. Reject wrong owner/surface,
range, forged member, nonempty unused cells, malformed text and budget violations
atomically. Observe full owner handles for invalidation; there are no live member
objects to pin. All native/VM borrows stay inside capture because existing kernel
and VM APIs use handles; persistent rows are owned contiguous data and indices.

**Build Sequence / simplification / done:** implement the schema/profile/adapter,
then admission and end-to-end tests. Reuse existing list state/transfer machinery
and batch paths; project once on explicit request, never per frame. No lookup
tables, workers or approximation are needed. Verify duplicate/order preservation,
offset/tail/empty/bounds, parity with existing fields, no referenced-object loads,
alternate-profile policy, stale/foreign rejection, installation/close/resync and
independent clients. Build at -j2; run affected suites, profile guard, ledger and
retained-history checks. No desktop/GPU launch. GPU/Windows and normal route
activation remain outside this gate; record results and open failures here.

<a id="legacy-encountersound-collection-pages--implementation-2026-10-30"></a>

### Encounter/Sound collection pages — implementation, 2026-10-30

Implemented surfaces 2/3 in the existing list protocol. The selected profile
projects only the requested Encounter spawn or Sound resource rows. Store member
identity and its existing layout remain unchanged. Positional rows require the
canonical invalid member, preserve duplicates/order, and reject hidden unused
cells. Server admission retains exact-sequence/owner checks and observes only
owners for these pages. The existing BrowserViews consumer presents three/one
columns with absolute source-position keys; no new subscription or transfer state
was added. Keys remain scoped to the live owner/surface/sequence and carry no edit
authority. Native and alternate-profile tests verify that presentation policy
stays in the selected profile.

**Startup regression and correction:** the user launched an installed in-progress
script and caught `else if` syntax in `nwn1.object_list`. Smalls requires `elif`;
the profile compile error caused the reported SIGABRT. Corrected source and both
installed object-list scripts under `bin/stdlib`. An isolated headless run using
that installed script directory compiled the profile, passed the existing native
inventory presentation check, and shut down normally. The empty resource-folder
diagnostics were not the cause. No graphical application was launched by the
agent. This check does not establish full graphical startup parity.

**Verification:** logs/XML are under
`tmp/server-client-verification/value-lists-*`. Client/server and all affected
test targets build at `-j2`. The first build needed a missing GffBuilder include
in the new fixture test; the final build passes. Six previously recorded GCC 16
Taskflow/std::function warnings appeared in unchanged preview renderer code.

| Check | Result |
| --- | --- |
| Codec/interest/common transfer suite | 72 passed |
| Native targets/profile suite | 97 passed, 2 optional CAF corpus tests skipped |
| Browser lifecycle/presentation suite | 125 passed |
| Installed-script headless startup check | Passed |
| GNS suite | 41 passed |
| Profile boundary / reviewed command ledger / C++ formatting | Passed; all 129 static command IDs retained |

Tests cover source-field parity for the shipped Encounter/Sound GFFs, 131/129-row
synthetic source arrays, bounded pages across row 128, duplicate values with
distinct positions, empty-tail/empty-source pages, invalid offsets, forged
members and nonempty unused cells. Malformed output retains previous consumers.
The alternate-profile check returns custom labels without loading NWN propsets;
replacing the native owner's full handle invalidates its subscription. Browser
receipt/install/parent close preserves owned prior rows and correct column masks.
Two GNS clients independently receive the first and tail pages of the same
130-entry sources without creating referenced objects. They retain independent
receipt/install barriers, reject stale sequences and foreign owners, and release
their own area pins on close/disconnect.

**Simplification / final self-check:** reused the existing bounded four-cell row,
list selection, codecs, compression/pacing, grant and consumer lifecycle. No new
state machine, transport, worker or cache. Single-owner reads use the same batch
path. Positional pages neither look up nor retain member objects, and source
references are formatted without acquiring their resources. Costs, ownership,
input/error contracts, measured corpus distribution and sequence assumption are
explicit above. No runtime speedup is claimed. The retained historical suffix is
unchanged from `04f0ccdee`.

**Next gate:** selected Classes/feats/spells/item-property tables, followed by
grid/equipment and appearance contracts. Normal application activation,
large-area frame-budget measurements, prepared-route GPU/Windows parity and
authoring remain gated. This slice supplies the read-only list consumer API;
it does not switch normal workbench dispatch.

<a id="legacy-applied-item-property-pages--design-2026-10-30"></a>

### Applied item-property pages — design, 2026-10-30

Tier 2 continuation of `1b8cd4265`. Inspection of the remaining consumers changes
the implementation order: Classes use typed slot/level/bounds, Feats combine a
rule catalogue with assigned IDs and sorted names, and Spells carry class and
metamagic choices plus known/uses state. They must retain those contracts, not be
flattened into the four-string list. Installed catalogue data must remain local
where possible; their split and correlation require a completed design before
implementation. This slice completes applied item-property pages, which do use
the existing four-cell list, including per-cell availability. Available-property
catalogues/options, other character families and normal UI activation stay gated.

**Patterns & Conventions Found:** `tools/client/item_editor.cpp:346` displays
property/subtype/parameter/cost cells, using profile flags to select '-' and cell
availability. `nwn1/item.smalls:1649` already produces that policy but materializes
all properties. `smalls/native/core_item.cpp:313` converts native property spans;
its existing Store range reader at :765 supplies the bounded-read pattern.
`objects/ObjectList.*`, `profile_displays.cpp:210`, list codecs and BrowserViews
already provide batch validation, scoped capture, paced transfer and installation.
Reuse those paths and the shared item-property formatter. Preserve the legacy
one-argument UI call, owned flat rows, span batches, explicit errors and formatting.

**Real input / platform / cost:** 1,460 Awakening item blueprints contain 8,481
property rows: median 4, maximum 40; 318 lists empty and 247 contain one row.
Most frequent type IDs/counts are 16:1380, 20:1312, 52:674, 0:576, 13:534, 37:518.
All sampled tags are empty; IDs, definitions and labels remain profile data,
not selection rules. Common case is one selected item's small page. ASSUMPTION:
properties are stable during owner-thread capture and changes advance the same
authoritative sequence — determines positional identity lifetime. Linux C++/VM/
GNS owner-thread execution and existing synchronous lookups constrain the path.
Count is O(1); indexed native copy/profile formatting/codec work scales with
returned rows and text. Native values copy only requested numeric fields and
empty tags; no appearance, inventory, options or unselected tag strings are read.
Keep <=16 pages, 1..128 rows/page, INT32_MAX totals/offsets, <=16 KiB/cell and
<=1 MiB owned/wire snapshot. The additional byte in the owned row may incur
alignment padding; budget checks include sizeof(row). Wire adds one byte only
for this new surface. Existing uncompressed invalid-member overhead is retained.

**Architecture Decision / batch contract:** add item_properties=4, Item owners,
canonical invalid members and sequence-relative row positions. Four display
cells retain existing labels/fallbacks. Add enabled_mask:u8 to native rows (zero
for surfaces 1..3); surface 4 requires bit 0 and permits only bits 0..3. This is
presentation availability, never edit authorization. In RNWV v1 kind 4, the new
surface tag introduces a row variant with enabled_mask immediately after member,
before the four cells. Existing surface layouts remain byte-identical; unknown
surface tags reject. RNVI v3 and subscription/transfer state stay unchanged.
Selected-profile core.object_list.Row gains the mask field, used as availability
for surface 4 and required to be zero otherwise. Validation rejects other-surface masks, missing base cell, high bits,
forged members, bad ranges/text/budgets and incomplete pages atomically.

**Component Design / Implementation Map / Data Flow:** extend ObjectList schema,
view_protocol row variant, profile result validation and existing list adapter.
Extend core.item with item_property_count (invalid/stale/overflow -> -1) and
item_property_values(item, first, count) (invalid range/owner -> empty array;
1..128 rows; first==total valid). Reuse the native span converter with explicit
tag-copy policy: existing item_properties retains tags; the new values reader
does not acquire them. Refactor nwn1.item's existing formatter into a batch of
raw properties plus first index, and reuse it from both the legacy complete
read and the new nwn1.object_list page producer. Native values -> profile cells/
mask -> validated common page -> existing scoped compressed transfer -> correlated
BrowserViews -> owned four-column rows -> explicit install. Full native handle
checks stay inside the read; no pointer escapes capture and no reference grant
follows a returned row. The batch captures at most 16 owners, then walks each
selected contiguous range linearly; native count/range accessors address that
one component. Full handles are required at the owner boundary for lifetime and
authority checks; row traversal uses indices. Tag-copy choice is constant for a
range; formatter branches follow property definitions. Add tests to native/profile,
codec/interest, browser and two-client GNS suites; no new module or resource protocol.

**Build Sequence / simplification / done:** implement schema/reader/formatter,
then codecs/adapter and end-to-end tests. The list protocol's existing surface
tag is sufficient; no new message family/state machine. The same batch formatter
serves one page and the legacy full list. Tags/catalogues/appearance do not enter
the transfer. Reuse existing bounded queues; no caches, workers or approximation.
Verify matching native binaries/scripts before checkpointing (the preceding
startup regression established this need). Test legacy label/mask parity,
duplicates/order, unknown IDs, empty/tail/invalid pages, absent/large tags,
alternate-profile policy, forged masks/members, stale/foreign owners, receipt/
install and independent client cleanup. Build at -j2, run affected suites and
guards, retain evidence. No desktop/GPU launch or performance speedup claim;
Windows/graphical parity and application dispatch remain unverified.

<a id="legacy-applied-item-property-pages--implementation-and-evidence-2026-10-30"></a>

### Applied item-property pages — implementation and evidence, 2026-10-30

Surface 4 now supplies the selected item's applied property rows through the
existing list path. The native reader accesses only the requested numeric span;
selected and unselected tags are excluded. NWN's shared formatter supplies the
same property/subtype/parameter/cost labels and availability used by ItemEditor.
The legacy one-argument full-list function retains its indices and tags. Labels
retain the existing active-TLK locale behavior; this does not add per-request TLK
language switching. The client owns validated cells, mask and positional keys,
scoped to full owner handle, surface and source sequence.

No new subscription lifecycle, worker, cache, document replica, mutation route or
editor UI was introduced. The new tagged row adds one mask byte; Store,
Encounter and Sound wire rows retain their layouts. The selected profile owns
all labels/flags, including unknown-property presentation; core validates shape,
identity, ranges, budgets and mask bits. Tests with an alternate core-only profile
pass without NWN propsets.

**Linux verification:** client/server and four test targets built with `-j2`.
The initial build caught an explicit-handle construction error in the new test
fixture; it was fixed before execution. A test-only conversion warning was also
fixed and the final target rebuild is warning-free. The broad initial rebuild
retains the six previously recorded GCC 16/Taskflow `std::function` warnings in
unchanged preview code. Matching native code and packaged scripts compiled and
bootstrapped through the native suite without the earlier startup regression.

- Protocol: **74/74 passed**. Added the surface-tagged mask layout, legacy-layout
  compatibility, malformed/truncated/forged replies and atomic rejection. The
  common pacing/compression test now runs both Store and item-property variants.
- Native/profile: **100 passed; 2 optional real-CAF tests skipped**. Verified
  existing formatter/legacy tag parity, known/unknown/duplicate rows, empty/tail
  pages, 128-row reads, out-of-range rejection, stale/forged owners, selected
  1 MiB tag omission and alternate-profile labels/masks.
- Browser: **126/126 passed**. Verified owned row positions, four columns,
  profile masks independent of text, complete installation and parent close.
- GNS: **42/42 passed**. Initial run passed 41 tests and rejected the new
  bare-item area fixture during registration. After loading the existing serialized
  `cloth028.uti`, matching native area tests, the entire suite passed. Verified
  independent pages, scoped grants, exact sequence, owner-only observation,
  receipt/install separation and close/disconnect pin cleanup. No native objects
  are created by the page request.
- Profile boundary guard, all **129** audit-ledger command IDs, C++ formatting
  and `git diff --check` pass. The retained historical suffix remains byte-for-
  byte identical to `04f0ccdee`.

Deterministic repetitive property fixture: **80,457 raw bytes → 455 framed bytes
in 4 paced frames**. This tests the existing compression path; it is not a
production compression ratio or latency claim. The raw fixture contains 128
rows with 600-character labels to force multiple frames.

Evidence: `tmp/server-client-verification/item-properties-{protocol,native,browser,gns}`
logs/XML, the retained `item-properties-gns-initial` failure logs/XML, and
`item-properties-build*.log`. Total: **342 passed, 2 optional skips**. No graphical/GPU or Windows run was
performed. Installed `bin` contents were not overwritten with mismatched scripts.

**Simplification/final check:** reused the existing batch producer, formatter,
codec, queues and list presentation. The pacing test covers both variants in one
loop rather than duplicating the harness. No tag strings, property catalogue,
appearance or nested inventory enter the result. Native handle checks protect
component lifetime; subsequent row traversal is indexed. Range/mask/member/text
failures preserve prior output. Written data, ownership, costs and bounds above
match the implementation; unverified platform/UI gates remain explicit.

**Next gate:** complete typed Classes/Feats/Spells selection contracts and the
split between server character state and locally installed rule catalogues,
followed by remaining grids/appearance. Normal application dispatch, prepared
route graphical parity, large-area frame budgets and editing remain gated.
