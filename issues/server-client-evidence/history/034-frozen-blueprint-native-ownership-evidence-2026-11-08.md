> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-frozen-blueprint-native-ownership--evidence-2026-11-08"></a>

## Frozen blueprint native ownership — evidence, 2026-11-08

Implemented `CatalogBlueprints`, `load_catalog_blueprints` and explicit batch
release. The owner retains at most 64 document/handle/count slots and a fixed
layout receipt. Frozen source shape, bytes, ordered references, expanded costs
and current layouts are rechecked before native creation. All native nodes are
recorded before propset initialization, deserialized from one temporary parsed
source per unique row, bound to prepared child handles, then instantiated with
children preceding parents. Complete graph capture before/after rejects ownership
changes. Publication is last; partial failures destroy recorded full handles in
reverse plan order. Existing resident document handles are reused. Consumers must
stop using a root before releasing it; subscription pin policy is not introduced
by this owner API.

The selected profile's lifecycle execution status now propagates through Runtime,
ObjectManager and Creature/Item/Placeable/Door instantiation. Failed hooks leave
instantiated_ false. Existing NWN Item-compatibility warnings retain their prior
soft behavior; this step does not make that named compatibility helper mandatory
for other profiles or complete the separate profile-isolation issue. Failure
messages carry resource/source/handle context, measured costs, corresponding
limits, and recorded/current layout sizes. Root UUID behavior follows ordinary
file loading; dependency UUIDs are cleared as in ordinary reference loading.
Identity throughout the owner and binding plan remains full ObjectHandle.

**Verification:** final `-j2` build succeeded. The final sequential, CPU-only
`timeout 60s` cohort passed **68 tests in 9.802s**, zero failures/errors/skips/
disabled: 24 WorkspaceGraphs, 23 CatalogAreaLoading, 14 CatalogBlueprintReading,
5 CatalogBlueprintLoading and 2 focused ProfileDisplays cases. The existing
optional real-CAF corpus case remains explicitly excluded. Evidence proves:

- All nine legacy blueprint types and native Drorry serialize identically to
  ordinary local loading after server-owned materialization.
- Nested repeated dependencies create distinct native children while their bytes
  are acquired once. Removing every captured fixture source/dependency file does
  not prevent loading; the mounted dependency-read counts do not increase.
- Identically named exact roots stay separate; repeated opens reuse handles;
  explicit release removes descendants and preserves other resident roots.
- Failed native deserialization and a failing selected-profile hook after another
  hook succeeded preserve published output/roots and restore object, component and
  tag counts. Recorded destroyed handles are invalid and their propsets are absent.
  Retry succeeds with fresh versioned handles. All four lifecycle callers reject
  repeated failures and can instantiate after the hook recovers.
- Root 65 rejects. Four valid large-comment documents charge **54,531,196** source
  bytes; a fifth (**13,632,799** bytes) rejects against the 67,108,864-byte resident
  limit before native creation, retaining the first four. This uses valid native
  JSON rather than an ignored extension field.
- Corrupt pools, stale generations, false costs, changed layouts and invalid release
  batches leave prior state intact. A fresh input pool cannot bypass a resident
  layout change; releasing all roots clears that receipt and permits the new layout.

Measured whole-cohort child-process peak RSS was **442,924 KiB**, including the
kernel, VM, fixtures and tests; wall time was 10.206s. This is a test-process
measurement, not a native blueprint allocation ceiling or a speedup claim. The
admission columns intentionally do not represent process RSS. Native allocator
failure injection and arbitrary trusted-hook external side effects were not
verified; the existing native destruction/lifecycle contracts still apply.

The initial compile failed on aggregate defaults and was corrected. The first
67-case run caught a genuine binding omission for empty equipment variants; the
binder now handles the same empty states as the native graph reader. Three test
fixtures were corrected to the native serializer contract (declared propsets,
transient layout change and an allowed large comment). The repaired 7-case cohort
and both subsequent 68-case cohorts passed; only the last cohort is final evidence.
The unavailable `/usr/bin/time` command ran no tests; final measurements use Python
subprocess/resource accounting. Earlier failing logs remain available.

Profile-boundary, **129-command** ledger, clang-format and whitespace checks pass.
All **13** baseline fixture hashes remain unchanged, and the historical suffix
still matches `04f0ccdee` byte-for-byte. Logs/XML/measurements and source/binary/
fixture hashes are retained under `tmp/server-client-verification/blueprint-native-*`,
with `blueprint-native-verification.json` as the manifest.

**Simplification / final self-check:** reused native serializers, ownership
validation, destruction and selected-profile hooks. Planning is indexed and
contiguous; native pointers are short borrows required by those existing APIs.
No per-object reparsing, recursive dependency reads, extra editor UI, allocator
framework, source writes or new network messages were added. Only per-source DOMs
are temporary; publication and release boundaries are explicit. The written
native-loading criteria pass within the trusted lifecycle contract; network/client
integration and authoring are not implied by that result.

**Next gate:** complete the explicit standalone-object admission design using the
existing authority/query/subscription machinery, then route standalone client
views to these server-owned handles and requested display/inspection data. Do not
impersonate an Area or transfer complete native graphs as display payloads. Existing
local view presentation and local installed asset resolution remain the baseline.
No install/promotion, GUI or GPU launch occurred. The desktop-freeze investigation,
Windows/GPU/graphical checks, gate 2 and the rest of the full plan remain open.

<a id="legacy-standalone-authority-roots--implementation-contract-2026-11-08"></a>

## Standalone authority roots — implementation contract, 2026-11-08

**Tier 1 / Frame:** the native blueprint owner is complete, but `ViewRoot` still
stores an Area-specific source. Register standalone native roots explicitly in
the existing authority before adding their wire admission. This step establishes
ownership boundaries; it does not enable new client requests. Plan B is to retain
the current client document route until the subsequent protocol gate passes.

**Patterns & Conventions Found:** `view_subscriptions.cpp:272` stages bounded
registration and publishes only after capture/binding succeeds;
`workspace_targets.cpp:12` validates and sorts full native handle bindings;
`catalog_areas.cpp:206` sweeps unpinned owned allocations. Reuse those operations,
ERRARE/error-context conventions and indexed root slots. Module remains the
existing separately registered singleton. No new registry or identity allocator.

**Data / platform / cost:** synchronous Linux owner thread; a registration batch
has 0..16 document/handle/revision rows, at most 64 resident slots and 100,000
direct bindings. Existing fixtures cover Areas and all nine blueprint types.
Production registration-size distribution is unmeasured. The expected common
case is one selected document; Area direct membership is captured once, standalone
registration binds only its root. Inventories are deliberately not traversed.
ASSUMPTION: trusted owners keep native objects and membership stable throughout
registration and while pinned — affects lifetime and duplicate detection.
ASSUMPTION: only the catalog Area owner unregisters its allocated slots; foreign
owners unregister their own roots — preserves its existing parallel allocation
receipts. These APIs do not defend against arbitrary trusted-host metadata writes.
Documents/revisions are stable between registrations; pins vary with interests.
Only authority metadata is written; native objects, project files and client data
are untouched. Duplicate checking uses a temporary contiguous array of <=100,000
packed handles (<=800,000 bytes), sorted once per nonempty registration. Cost is
O(B log B) over resident plus new direct bindings, not complete inventory graphs;
there is no new per-frame work or measured speedup claim.

**Architecture Decision / Component Design:** introduce flat `ViewRootSource`
with full ObjectHandle, catalog document, revision and Area overlay selection.
The generic batch registration accepts Area plus the nine existing standalone
native document types. Document is 1..browser_catalog_limit; revision is
1..INT64_MAX; handles must be current and live. Standalone roots reject overlay
selection. Unknown types, invalid generations, repeated documents/handles,
overlapping direct ownership or capacity failures reject the whole batch without
publication. Existing Area-source calls use a bounded conversion wrapper over this
same transform. No native object is allocated or destroyed by registration.
Unregistration validates the complete batch/current service generation and refuses
pinned, duplicate or unknown roots before clearing any slot. Handles are required
at the ObjectManager boundary; root indices and temporary arrays organize all
bookkeeping, and native pointers are short validation/capture borrows only.

**Implementation Map / Data Flow:** modify `view_subscriptions.hpp/.cpp` for
generic sources, partitioned Area capture, root-only standalone bindings and
atomic shared publication. Keep current Area grants explicitly Area-only so this
prerequisite cannot silently authorize standalone requests. Update
`catalog_areas.cpp/.hpp` and the transport's Area-grant cleanup for the source
field; Area release must act only on its own allocation receipts, preserving
standalone/borrowed registrations. A catalog ID already registered by another
owner must reject, not be mistaken for a cached Area. Extend existing authority
and catalog tests; no new CMake target or network format is needed.

**Simplification / Build Sequence / Define Done:** use one stable root table and
one staged batch path, with a thin Area compatibility wrapper. Do not capture a
standalone graph, synthesize an Area, add speculative object kinds or send native
graphs. Verify all nine root types, mixed batches, no descendant binding, atomic
failure, overlapping ownership, root/binding limits, stale generations, pinned
release and owner-specific cleanup. Existing Area subscription tests must pass.
Any implicit standalone grant, leaked/cleared foreign root, changed Area snapshot
or partially published failed batch disproves the implementation. Build at -j2
and run sequential bounded CPU-only cohorts; preserve the ledger and historical
suffix. GUI/GPU/Windows validation and the November 7 freeze remain unresolved.

**Next admission gate:** specify a versioned explicit standalone scope in the
existing interest/query protocol, preserving per-kind capabilities, manifests,
selected-profile projections, installed-page descendant membership and pin
lifetimes. Then compose catalog loading/registration/grants/release and existing
client views. No standalone wire contract or client migration is claimed here.

<a id="legacy-standalone-authority-roots--evidence-2026-11-08"></a>

## Standalone authority roots — evidence, 2026-11-08

`ViewRootSource` now registers an Area or one of the nine existing standalone
native document types with its full ObjectHandle, document and revision. The
existing Area-source API is a thin conversion over the same bounded batch path.
Area capture is partitioned from root-only standalone binding; registration never
walks inventories or creates native objects. Direct bindings cannot overlap
between documents, including an Area member also offered as a standalone root.
All validation/allocation precedes publication into stable slots. Unregistration
rejects stale services, pinned roots and invalid batches atomically. Existing
Area grants remain explicitly Area-only; no standalone wire access is enabled.

The catalog Area sweep now releases only slots carrying that owner's allocation
receipt. Borrowed Area and standalone registrations survive the sweep. A document
registered by another owner rejects instead of being returned as a cached Area.
This retains the documented trusted-owner lifecycle: external callers must not
unregister/reuse an Area owner's allocated slots behind its allocation table.

**Verification:** all `-j2` builds completed, including `nw-server-gns`, the
native test target and the transport test target/server/client-core dependencies.
The sequential CPU-only cohort passed **165 tests in 30.771s**, with zero failures,
errors, skips or disabled tests. It covers the new seven regression cases plus
Area/Module subscriptions, nested grid/Store membership and invalidation, propsets,
rule catalogues, profile information/records, catalog Area ownership and native
blueprint loading. The new cases prove all nine root types, no descendant binding,
mixed-batch slot ordering, rejected implicit Area access, duplicate/stale/invalid
input, shared 64-root capacity, synthetic 100,000-binding accounting boundaries,
pinned/invalid release atomicity and preservation of foreign registrations.

Four headless two-client GNS checks additionally pass in **0.356s**: independent
Area/name installation, exact catalog opens/shared handles/last-close cleanup,
legacy Area projections with independent pins, and Module inspection without Area
opens. The first sandboxed transport attempt failed during socket creation
(`EPERM`); the approved rerun outside that restriction passed all four. These are
existing-route regressions, not standalone network admission evidence.

The initial build caught one invalid test aggregate assignment. The initial
53-case run passed 52; the remaining new fixture lacked its placed Item's Area
membership field and was corrected to the native placement contract. Final results
above supersede those attempts; their logs remain retained. The full native
cohort measured **31.184s wall time / 598,748 KiB child peak RSS**, including kernel,
profile VM and all fixtures, not a root-registration latency or allocation bound.
No performance improvement is claimed.

Profile-boundary, **129-command** ledger, formatting and whitespace checks pass.
All **13** recorded native fixtures are unchanged; the historical suffix remains
byte-identical to `04f0ccdee`. Evidence and source/binary/fixture hashes are in
`tmp/server-client-verification/standalone-authority-*`, with
`standalone-authority-verification.json` as the manifest.

**Simplification / final self-check:** one root table, one atomic registration
transform and existing binding/pin machinery; the Area wrapper performs only
bounded conversion. Standalone registration omits graph capture and descendant
traversal entirely. No alternate editor, new wire fields, profile-specific rules,
native identity allocator or per-frame work was introduced. Native handles and
short pointer borrows are confined to existing ObjectManager/capture boundaries;
registration bookkeeping uses indexed slots and contiguous arrays. The written
registration criteria pass within the trusted-owner contract. Explicit standalone
wire scope/admission, owner/transport composition and client routing remain next.
No GUI/GPU run, installation or promotion occurred. The November 7 desktop freeze,
graphical/GPU/Windows validation, gate 2 and the full plan remain open.

<a id="legacy-standalone-subscription-scope--implementation-contract-2026-11-08"></a>

## Standalone subscription scope — implementation contract, 2026-11-08

**Tier 2 / Frame:** registered standalone roots need explicit read admission in
the same gameplay/toolset query, compressed-transfer and subscription machinery.
Implement the wire and trusted-host admission contract before exposing catalog
opens or client tabs. Failure must preserve existing snapshots/interests and never
grant descendants merely because a root is registered. Plan B keeps existing
client document routing until this and the subsequent composition gate pass.

**Patterns & Conventions Found:** `view_interest.hpp:ViewInterestMessage` already
separates explicit Area/Module scopes; `view_protocol.cpp:validate/read/write`
implements bounded atomic batch codecs. `view_subscriptions.cpp:open_view_subscriptions`
admits whole selections before profile providers, reuses indexed authority roots,
and retains inventory ancestry through installed same-peer pages. Reuse these
paths, full ObjectHandles, ERRARE diagnostics and existing profile-owned schemas.
RNWT framing/compression, metadata manifests and serializers remain shared.

**Actual data / constraints / cost:** interests contain 1..16 selected owners
(icons <=128; propset fields <=128), <=32 interests per peer and <=64 registered
roots. Nine native standalone document types are now registered; their descendants
remain server-owned. The expected common case is one selected root and one visible
section; production selection distribution is unmeasured. Linux owner-thread
admission and capture are synchronous. Stable schema/rules/catalog generations
fence values; request/source sequences, grants and native lifetimes can change
between calls. ASSUMPTION: host owners keep registered graphs immutable while
pinned and publish sequence changes before further capture. The new explicit
object scope costs one ObjectHandle in each in-process interest; trusted object
grants add a vector header and share the existing combined 64-root bound (<=512
bytes of handles across Area/object grants). No new wire bytes, per-object lookup
tables, per-frame scans or additional document/inventory transfer are required.
Registration lookup remains <=64 slots and membership uses existing sorted tables.
No latency improvement is claimed; measure tests separately from operation latency.

**Architecture Decision / batch contract:** add `object` to the existing interest,
mutually exclusive with Area/Module. It accepts only live-shape full handles of the
nine registered standalone types, with host liveness/registration checked during
admission. Add a shared scope selector, and rename the four historical snapshot
`area` members to `scope` (named inspection already uses Module there). This is a
member-name migration, not another payload or UI. Add explicitly trusted sorted
object grants alongside Area grants; the combined count is <=64, no duplicate or
wrong-type handles, current registered root sequence required. No new capability
bits: each selected family keeps its existing capability and audience checks.

RNVI **v14** denotes standalone scope in the existing scope-handle position;
the 50-byte common prefix and kind-specific row layouts stay unchanged. It supports
names, lists, variables, inventory pages, icons, propset baselines, typed records
and named inspections. Inspection v14 always means named/profile information;
legacy fixed inspection selections remain Area-only. Area, Module and connection
metadata interests retain their prior versions. Old versions containing standalone
scope, v14 containing Area/Module scope, mixed scopes, unknown kinds/types and
unexpected selections reject atomically. No new GUI schema or NWN rule field.

RNWV **v3** marks standalone scope for inspection/list/variable/inventory/icon/
record snapshots, using their existing newest payload layout. Named inspection
and inventory already use v2 for Area/Module; the other older variants remain v1.
The decoder requires v3 exactly when scope is standalone, preventing version
downgrades or reinterpretation. Names and propset baselines have no scope field
in their payload and keep existing versions; exact accepted subscription identity
correlates them. Shared metadata and RNWT framing are unchanged. Byte/owned-memory,
page, string and batch limits remain those already enforced by each data family.

**Data Flow / lifetime:** trusted host registers and explicitly grants roots;
decode request -> validate all scope/capability/generation/selection constraints ->
resolve the same root slot -> capture selected values -> publish one pin/interest
-> existing receipt/install barrier -> close/resync/revocation releases the pin.
Standalone scope binds only the root. Nested Items require an installed same-peer
grid/Store page in that exact scope; ancestors and container-root context use the
same retained chain. A directly granted standalone Item may request its own icon
without opening a containing page; other icons retain existing page membership
requirements. Closing a page invalidates its dependents, not independent root
inspection; grant/native/schema/rules/source changes invalidate as before.

**Implementation Map / Build Sequence:** modify view_interest, view_protocol,
view_subscriptions and the trusted record-capture/transport reply sites; update
existing snapshot field consumers mechanically in client adapters/tests. Reuse
the native and protocol/transport test targets. Prove codecs first, then explicit
host grants and native capture, then two-peer delivery/cleanup. No catalog-open
advertisement, loader composition, client standalone routing, authoring, native
object allocation or filesystem write is enabled by this gate. Those composition
steps remain required before a normal standalone tab uses this path.

**Simplification / Define Done:** one existing request family and one subscription
machine, no per-type endpoints, native graph snapshots, extra transfer queues or
inventory rescans. Generic scope selection removes repeated Area/Module choices;
all bookkeeping remains indexed/contiguous. Native pointer borrows are confined
to existing ObjectManager/provider calls; no pointers cross the wire or outlive
capture. Tests must prove atomic version/scope/corruption rejection, legacy byte
compatibility, explicit grants before providers, root-only scope, nested membership
and parent context, independent peers, exact generations, receipt/install barriers,
revocation/close/unpin and standalone root icons. Cross-root disclosure, implicit
descendant grants, leaked pins, stale values or changed old wire bytes disprove the
design. Build at -j2; sequential <=60s CPU-only cohorts, no GUI/GPU runs or install.
Preserve the 129-command ledger and historical suffix. Desktop-freeze cause and
graphical/GPU/Windows evidence remain unresolved; the full plan stays open.

<a id="legacy-standalone-subscription-scope--evidence-2026-11-08"></a>

## Standalone subscription scope — evidence, 2026-11-08

Implemented the preceding contract: RNVI v14 explicitly selects a standalone
ObjectHandle; scoped RNWV v3 snapshots retain the existing per-family payloads.
Area/Module payload bytes remain unchanged. Names and raw propsets retain their
existing envelope versions and correlate through the admitted subscription.
Trusted object grants share the existing combined 64-root limit with Area grants;
capabilities, generations, selected fields/audiences, receipt/install barriers and
pin cleanup remain in the common subscription machine. Root registration alone
never grants its descendants. Direct standalone Item icons need no containing
page; other Item access still requires installed same-peer membership.

The snapshot member migration from `area` to `scope` is complete in built client
adapters and tests; native Area identities retain their original names. No new
NWN rules, per-type endpoints, GUI schema, native graph transfer, protocol queues,
catalog-open advertisement or client standalone route was added. Profiles still
provide the selected data. Native tests include an alternate record-only profile,
trusted parent/container-root context, raw propset fields, Store page Details and
all nine registered standalone document types.

**Verification:** sequential Linux CPU-only cohorts with external 60-second
limits passed **463 distinct tests**:

| Cohort | Passing tests | Test runtime |
|---|---:|---:|
| Complete workspace protocol/transfer/replica/catalogue target | 162 | 0.480 s |
| Native subscriptions, alternate profiles, catalogs and ownership | 170 | 32.206 s |
| Existing browser view, nested-page and presentation lifecycle | 108 | 0.071 s |
| GNS native subscriptions plus Area/Module catalog regressions | 23 | 1.797 s |

The new two-client GNS case verifies v14 admission and rejection correlation,
v3 inventory/variable/icon delivery over existing transfers, independent install
barriers, nested values denied to the other peer, direct root icons, transitive
close/resync and disconnect unpinning. Loopback sockets required approved sandbox
escalation; no GUI or offscreen GPU was used. The protocol target, native target,
transport target, browser target, scene target and normal client built at `-j2`.
The affected large client-workspace test source also passed a standalone syntax
check; its GUI tests were not run. A pre-existing int-to-char test-loop warning
remains in the protocol build; no new compiler warnings remain.

Initial runs exposed two test assumptions, corrected before the passing cohorts:
the loaded Item fixture already contains sorted variables, so the new assertion
must select the added variable by name; an older malformed-scope case used Creature,
which is now explicitly supported, and now uses unsupported Player instead. The
new codec tests separately reject standalone handles under old wire versions.
Migration compile failures and initial failed-test logs are retained as evidence.
Cohort timing is verification cost, not an admission latency claim. The sequential
protocol/native/browser run reached a cumulative child peak RSS of **609152 KiB**;
that is the entire native test process, not per-root resident cost.

**Simplification/self-check:** reused codecs, batch capture, metadata, installed
membership and indexed authority roots. The common scope selector replaces
repeated Area/Module choices; no extra resolver, cache, endpoint or update loop.
Bounds and rejection preserve prior output; close/revocation/disconnect release
only affected pins. No new pointer-heavy path was introduced. The 129-command
ledger, profile-display boundary, formatting and whitespace checks pass. All 16
native/Area fixture hashes and the historical suffix remain unchanged. Detailed
logs, XML, timings, source/binary/fixture hashes and the integrity result are under
`tmp/server-client-verification/standalone-scope-*`; the manifest is
`standalone-scope-verification.json`.

**Next gate:** compose captured blueprint ownership with authority registration,
explicit catalog open/close, grants and last-reader release under the same resident
limits. Define that ownership/publication contract before implementation, then
connect normal standalone tabs to the shared selected-view lifecycle. Standalone
client tabs still use the previous local document route at this checkpoint.
Installed applications remain at `2730ba0cf`; no installation/promotion occurred.
The confirmed whole-desktop freeze remains unexplained. Graphical/GPU/Windows
validation, gate 2 integration and the complete plan remain open.

<a id="legacy-catalog-object-lifetime--implementation-contract-2026-11-08"></a>

## Catalog object lifetime — implementation contract, 2026-11-08

**Tier 2 / Frame:** standalone subscriptions now work only after trusted manual
registration. Connect real catalog selection to the existing native loader and
common subscription lifetime. A tab must retain its root independently of the
currently visible section. Keep the normal document route until host and then
client composition pass; do not replace the UI or send native graphs. Failure
must preserve earlier roots, subscriptions and output. No authoring is enabled.

**Patterns & Conventions Found:** `catalog_areas.cpp:load_catalog_areas` already
owns per-authority-slot source/node charges and registers exact catalog roots;
`catalog_blueprints.cpp:read/load/release_catalog_blueprints` already preflights,
materializes and rolls back frozen native ownership. `view_subscriptions.cpp`
provides generation checks, peer-local grants, install barriers and pin release.
`transport_gns.cpp:process_catalog_view` already connects explicit catalog IDs to
subscriptions, and `view_transfer.cpp` owns paced compressed delivery. Extend these
paths; keep ERRARE, full handles, indexed slots and existing batch bounds.

**Data / costs / platform:** Linux native-owner thread, <=4 catalog IDs per load,
<=64 root slots, <=100000 owned nodes and <=64 MiB source charges shared across
Area and standalone allocations. Existing blueprint decoded/fixed/structural
budgets additionally remain enforced. Source charges are conservative admission
accounting, not a process RSS bound. Most expected opens select one document;
production distribution is unmeasured. Cached opens must reuse a resident handle
without rereading its source or walking its graph. Cold opens read the selected
root and required dependency winners, never the whole module. Cold admission
costs the existing parse/materialize work plus <=64 slot scans; stable reads cost
bounded slot/profile-layout validation. A blueprint ownership table adds <=64
flat receipts to the existing catalog owner; no per-frame graph scans.
ASSUMPTION: catalog/ResourceManager/profile generations and native ownership remain
stable during owner-thread load/capture/release, as required by existing loaders.
Resource changes reject load; service changes reject release rather than treating
old handles as current native objects.

**Architecture Decision / batch contract:** promote the existing `CatalogAreas`
owner to `CatalogViews` in `catalog_views.hpp/.cpp`, retaining its authority and
indexed allocation columns and adding the existing `CatalogBlueprints` owner.
Area loading retains its API semantics. Add a <=4-ID blueprint catalog load path:
validate IDs/formats/generations and reusable registrations -> acquire only missing
frozen sources -> check shared source/node/root budgets before native allocation
-> stage blueprint ownership -> atomically register new roots -> publish receipts
and output. Registration failure destroys only newly loaded graphs. Reused and
foreign registrations are never destroyed by rollback. One common release sweep
releases only owned unpinned roots; blueprint graphs are destroyed through the
existing release batch. Area and blueprint charges share the same authority slots;
neither family gains a second 64-root/100000-node allowance.

A small **object-root subscription** retains the tab lifetime in the existing
machine: `ViewKind::object` (15), trusted `read_object_views` capability and explicit
standalone scope. RNVI v15 is the ordinary common prefix plus an empty selection
count, exclusively for this kind. Controls preserve the full scope/context;
metadata, selections, overlays and supplied source sequence are invalid. Existing
v14 selected-data requests remain unchanged. RNWV v1 kind 15 contains the 32-byte
context plus full object handle:u64, catalog document:u32 and revision:u64 (52
bytes total). IDs/revision must be nonzero and bounded by existing catalog/sequence
limits; unsupported types and stale scopes reject atomically. This is identity
and lifetime data, not GUI data, profile properties or a native graph. It uses the
same transfer receipt/install barrier, timeouts and one native pin per interest.

Browser protocol **v3** adds explicit `object_open` and `object_failed`, using
existing world/catalog generation/request/resource correlation. Discovery loads
nothing. Only authenticated dependency-ready clients may open supported JSON/GFF
standalone catalog rows; metadata/profile inspection is not required just to hold
a root. The server grants the exact object and available existing query families,
then opens its identity subscription. Requests never supply filesystem paths or
native identities. An unsuccessful open releases its new unpinned graph. Closing,
cancelling or expiring the last identity interest for that peer removes that
peer's catalog object grant and reconciles dependent selected views, even while
another client retains the same root. The last host pin releases the native graph.
Trusted non-catalog hosts retain explicit grants without requiring a catalog lease.

**Implementation Map / Build Sequence:** rename catalog owner files/references,
compose blueprint acquisition/registration/release and add native tests; extend
common view codecs/transfer/subscription admission and their bounded tests; extend
browser codec, host open/discovery/pruning and real two-peer transport tests; wire
the production host's cleanup. Existing client compiles against v3 but normal
standalone tab routing remains the subsequent client integration gate. Update the
same plan with actual evidence after verification, not inferred acceptance.

**Simplification / Define Done:** one native owner and one existing subscription
machine; no new lease manager, request queues, persistent cache, profile-specific
root payload or eager document transfer. Shared charge columns remove competing
residency limits. Metadata/query providers remain independent of root lifetime.
Root/document lookup scans <=64 cold rows; existing native pointers are borrowed
only during synchronous ObjectManager operations. Tests must prove cached opens,
shared bounds in both load orders, atomic rollback/foreign-root protection, stale
service/resource/catalog rejection, all supported native types, strict wire
identity/corruption/version checks, discovery without allocation, independent
peers, selected values after installation, cancellation/close/revocation/disconnect
and last-reader release. Leaked graphs/pins, cross-peer grants, source rereads on
cached opens or changed prior payload bytes disprove the design. Run -j2 builds
and sequential <=60-second CPU/loopback cohorts. Preserve source fixtures,
129-command ledger and historical suffix. No GUI/GPU run or install/promotion;
the desktop-freeze cause, graphical/GPU/Windows and full plan remain open.

<a id="legacy-catalog-object-lifetime--evidence-2026-11-08"></a>

## Catalog object lifetime — evidence, 2026-11-08

Implemented the preceding host contract. `CatalogViews` composes the existing
Area owner and frozen blueprint owner, sharing 64 authority slots, source charges
and owned-node limits. Cold opens acquire only selected roots and their required
dependency winners; cached opens reuse native handles without source reads.
Atomic registration failure rolls back newly loaded graphs. Foreign registrations
and other readers survive failures and cleanup. All nine supported standalone
native document types pass loading/reuse checks against existing fixtures.

Browser v3 adds explicit catalog object open/failure messages. The root identity
uses RNVI v15 controls and a 52-byte RNWV snapshot through the existing compressed,
paced transfer path. It sends no native graph, profile rules or GUI schema.
Selected queries require an installed same-peer identity on catalog hosts; trusted
non-catalog hosts retain explicit grants. Last-identity close, cancellation,
invalid lease, capability/sequence reconciliation and disconnect release affected
pins/grants; the last reader releases native ownership. Production host cleanup
uses the same owner. Normal standalone client tabs still use their previous route.

**Verification:** sequential Linux CPU-only cohorts, each bounded externally to
60 seconds, passed **489 distinct tests**:

| Cohort | Passing tests | Test runtime |
|---|---:|---:|
| Complete workspace protocol/transfer/replica/catalogue target | 165 | 0.499 s |
| Native subscriptions, alternate profiles, catalogs and ownership | 177 | 32.540 s |
| Browser protocol, selected views and presentation lifecycle | 113 | 0.071 s |
| GNS native subscriptions and complete catalog transport cohort | 34 | 2.853 s |

New checks cover exact lease boundaries before/after receipt, live readers staying
pinned, duplicate same-peer readers, two clients sharing a root after its temporary
source is removed, install-gated selected queries, cancellation, disconnect and
transitive revocation. Shared capacity is exercised with 63 standalone roots and
one Area in both load orders; source/node admission, stale owners and registration
rollback preserve output and native counts. Tests return native ownership to their
initial baseline. No authored fixture or project data was changed.

Client, server, browser/scene, protocol, native and transport targets built at
`-j2`; scene/client binaries were compiled only. Initial compile failures (missing
include, resource enum conversion and test namespace ambiguity) are corrected.
The first duplicate-reader expiry test incorrectly treated process-relative zero
as already expired; the corrected transport test uses the existing clock-regression
expiry rule, while the native test verifies the actual elapsed lease boundary with
an explicit clock. Initial failure logs remain in the evidence directory. The
existing protocol test int-to-char warning remains; no new warnings remain.

**Simplification/self-check:** one owner and the existing subscription machine;
no lease manager, eager document transfer or separate update queue. Grant cleanup
scans at most 64 granted roots against 32 peer interests, with at most two passes
per reconciliation; it never traverses native graphs. Native pointer borrowing is
confined to existing synchronous ObjectManager operations. Timings above measure
test cost, not open latency. The native cohort's child peak RSS was 608356 KiB,
not a per-root bound. Formatting, whitespace, the profile boundary and 129-command
ledger checks pass; all 16 fixture hashes and the historical suffix are unchanged.
Logs, XML, timings and hash manifests are under
`tmp/server-client-verification/catalog-object-lifetime-*`.

**Next gate:** design and implement normal standalone tabs retaining this identity
while their existing workbench sections request selected values/visuals, then prove
client cancellation, switching and close without local native document ownership.
No editing, installation or promotion occurred. Installed applications remain at
`2730ba0cf`. The user confirmed the November 7 whole-desktop freeze required a
restart; the previous boot journal and crash index still identify no cause or
core dump. No GUI/GPU process was launched. Desktop-freeze diagnosis, graphical
parity, Windows checks, gate 2 integration and the full plan remain open.

<a id="legacy-standalone-client-scopes--implementation-contract-2026-11-08"></a>

## Standalone client scopes — implementation contract, 2026-11-08

**Tier 2 / Frame:** the host can now retain catalog objects, but `BrowserViews`
rejects their controls and still treats selected-data parents as Area/Module only.
Complete that client data path before switching normal standalone tabs away from
local document objects. Tabs need independent retained roots; visible workbench
sections keep their existing selected-data lifetimes. Do not change the shell,
add a parallel editor, manufacture Areas or send native document graphs.

**Patterns & Conventions Found:** `browser_views.cpp:slots/vacant_slot`,
`interest/part`, `install/close_browser_views` already own bounded slots, receipt
and install barriers, exact correlations, cancellation and transitive cleanup.
`live_parent`, `require_inventory_parent` and `build_browser_inventory_owners`
retain nested ownership chains without native lookup. Existing profile metadata,
raw values, typed records and named presentation requests supply workbench data.
`browser_commands.cpp:open_server_resource` currently downloads standalone sources;
`browser_workbench.cpp` and `browser_area_presentation.cpp` still require an Area
scene. Those normal application consumers must migrate after this data boundary
works; this checkpoint alone cannot prove normal-tab integration.

**Data / cost / platform:** Linux owner thread; one pending transfer per connection,
32 total interest rows, <=32 queued controls, <=16 selected owners (icons <=128),
<=4 outgoing messages per pump. Existing twelve overflow rows currently retain
nested grid/Store ancestors. Standalone roots share that same pool, consuming one
row per open root and reducing remaining ancestor capacity accordingly. Capacity
exhaustion is an explicit error; no dynamic expansion or additional protocol queue.
Catalog rows and installed metadata are stable within generation; active tabs,
selected sections and transfer phases change on user input/network delivery.
ASSUMPTION: the normal application continues serializing document-open gestures
through its one active transfer. Root-open is one such connection transition over
the existing batch codec; selected data, receive, install and close retain their
batch APIs. Expected common case is one active tab/section, with other roots
retained; production distributions are unmeasured. Slot scans remain <=32; no native
lookup, authored source reads, filesystem writes or per-frame graph traversal.

**Architecture Decision / components:** extend `BrowserView` with the requested
catalog ObjectType, preserving its exact resource ID before the server handle is
known. `open_browser_object` validates catalog ID/format/type, readiness and free
shared capacity, then sends existing v3 object_open. Root identities occupy free
overflow slots and remain until explicitly closed; installing one does not replace
other roots. A cold `browser_object` borrow exposes only complete, correlated
ready/applying/live identity; its lifetime ends on the next controller mutation.
No native object ownership is added. Reuse `server::view_scope` and one root-kind
predicate for Area/Module/object parents. Fixed legacy inspections remain Area-only;
standalone Details use existing named information. Lists, Variables, grid pages,
icons, raw propsets, records and named information carry explicit standalone scope.
A standalone Item's own icon needs no containing page; nested Items still require
installed same-peer membership and their complete retained ancestor chain.

**Data flow / failure contract:** catalog selection -> bounded object-open control
-> type-checked full-handle acceptance -> exact document/handle/context identity
transfer -> receipt -> consumer installation -> applied -> live selected requests.
Each later control preserves the full object handle. Wrong catalog ID/type/scope,
changed generations, oversized replies and malformed identities reject before
publication and require the existing connection-reset behavior. Closing before
acceptance retains only the cancellation tombstone and closes the arriving identity;
closing/resync of a root invalidates only its descendants. Other roots, Area/Module
views and shared metadata remain. No hidden retry or resource fallback.

**Implementation Map / Build Sequence:** extend `browser_views.hpp/.cpp` and the
browser connection's catalog response routing if required; add bounded controller
and real two-client GNS coverage in existing browser/transport tests. Then migrate
normal workbench selection/presentation consumers and standalone tab routing under
an explicit follow-up contract, preserving all current resource views and previews.
Do not enable a tab route before its existing consumers can display it correctly.

**Simplification / Define Done:** reuse the existing 32 rows, transport, dependency
chain, profile values and install/close transitions. No per-type endpoint, extra
root registry, placeholder native object or source download. Slots/indices retain
ownership; snapshot pointers are cold borrows only. Tests must prove independent
roots, shared capacity with retained pages, cancellation before/after acceptance,
identity/sequence/type/resource rejection, exact install barriers, all selected
families including nested pages/Store ancestry, standalone Item icons, disconnect
and reconnect. Compare Area/Module regressions and alternate-profile records too.
No leaked native graphs, grants or cross-root publication; cached document files
must remain absent in real two-client tests. Build at -j2 and run sequential bounded
CPU/loopback tests; no GUI/GPU launch or install. The freeze cause, normal UI migration,
Windows and the complete plan remain open until independently verified.

<a id="legacy-standalone-client-scopes--evidence-2026-11-08"></a>

## Standalone client scopes — evidence, 2026-11-08

`BrowserViews` now accepts explicit catalog object opens, verifies their catalog
type, full ObjectHandle, document ID and context, and publishes only complete
identities. Independent roots share the existing twelve overflow rows with retained
grid/Store ancestors. Installation preserves other roots; cancellation, resync and
close invalidate only the affected descendants. No native client allocation,
authored-file acquisition, new queue or per-profile endpoint was added. The existing
serializer type mapping supplies catalog validation; profile data still comes from
the installed information/rules manifests.

Variables, named Details, raw propsets, typed records, lists, grid pages and Item
icons use the existing selected-data APIs with an explicit standalone scope.
Standalone Items can request their own icon; nested Items still require installed
page membership and retained ancestry. Fixed legacy inspections remain Area-only.
The connection already dispatches these controls, so no routing change was needed
there. All access remains read-only.

**Verification:** the full headless browser suite passed 242 tests, with one
optional installed-corpus test skipped because its input was not supplied. Its
GoogleTest runtime was 3.517 s (3.966 s process wall time); peak child RSS was
272,068 KiB for the full suite, not a per-root memory bound. All 35 catalog/native
transport tests passed in 3.052 s: 277 distinct passing tests across the two
cohorts. Seven new browser tests cover all nine supported native blueprint types,
independent retention, shared capacity, rejected IDs/types/formats/generations,
wrong document/handle/control identities, cancellation, install barriers,
standalone icons, alternate-profile values and Store/grid ancestry cleanup.

The new real two-client GNS case installs shared host identities, reads Variables,
icons and named Details, retains a second independent root, closes one reader,
disconnects/reconnects and returns native object counts to baseline after the last
reader closes. Both caches retain zero acquired bytes and no authored Item files.
This fixture bypasses graphics/resource-mount finalization: it proves the transport
and client controller, not normal standalone tabs or graphical presentation.

The first browser run exposed two test-fixture mistakes: a resync control omitted
its required stale status, and a synthetic Store page used selection bounds that
did not match its rows. Correcting those fixtures made the complete rerun pass;
the initial failing log/XML remain alongside the verified results. Production
code did not change after the passing transport run. The browser, transport,
normal client and browser-scene targets built at -j2 without compiler warnings.
No graphical executable was launched, and nothing was installed or promoted.

**Simplification / self-check:** reused the fixed slot array, common scope helper,
receipt/install barriers and existing descendant cleanup. Roots add no separate
registry or native ownership; the only pointer returned is a cold snapshot borrow
valid until controller mutation. Root-open remains one connection transition over
the batch codec; selected requests, receive, install and close retain batch APIs.
Capacity and identity failures are explicit. No latency improvement is claimed.
Formatting, whitespace, profile-boundary and 129-command ledger checks pass;
all 16 recorded source fixtures and the retained historical suffix are unchanged.
Evidence and hashes are under
`tmp/server-client-verification/client-object-scope-*`.

**Next gate:** migrate the existing standalone tab/workbench consumers under an
explicit composition contract. `open_server_resource` still takes the authored
document path for these tabs; selection/presentation validity and Details currently
require an Area scene, and Creature preview handoff is Area-specific. Separate the
root identity checks from actual Area picking/scene checks, reuse the existing
prepared preview builders, and preserve current resource views before changing
the normal route. Do not manufacture an Area or enable an incomplete preview.
Installed applications remain at `2730ba0cf`. The whole-desktop freeze still has no
identified cause; GPU/GUI, Windows, normal standalone integration and the complete
server-client plan remain unverified/open as applicable.

<a id="legacy-standalone-workbench-identity--implementation-contract-2026-11-08"></a>

## Standalone workbench identity — implementation contract, 2026-11-08

**Tier 2 / Frame:** the standalone transport/controller is complete, but the normal
workbench requires an installed Area scene to validate any selection. Separate
identity from Area picking in the existing presentation path, then exercise the
existing Details, Variables and workbench composition against standalone roots.
Normal tab routing stays on its current path until all existing preview consumers
can be installed correctly. This is implementation of that shared consumer
boundary, not standalone graphical acceptance.

**Patterns & Conventions Found:** `browser_area_presentation.cpp:current/selection_area`
already checks world/catalog/service/session generations and the exact catalog
path; Area selection additionally checks scene identity and placed membership.
`browser_details.cpp:current_root/begin_browser_details` composes these checks with
metadata/publication fences. `browser_variables.cpp` independently validates Home,
Area and retained-page owners. `publish_object_workbench_inspections` already
accepts normal preview tabs and publishes owned external rows. Existing headless
Details/workbench tests use `PreviewRenderResources{nullptr}` and synthetic wire
responses, so they can prove consumer behavior without opening a graphics device.

**Data, platform and cost:** Linux owner-thread transitions over the existing 32
interest rows, one displayed workbench and one copied session directory. A root is
one full server ObjectHandle, document ID and context; a selected nested Item also
retains its installed page chain. Catalog/metadata remain stable per generation;
selection, tabs and resource-service lifetime can change every frame. Common case:
a live unchanged root/section, with bounded row scans and no IO/native lookup.
Production distributions are unmeasured. Standalone identity checks require no
scene; Area checks retain scene generation, source and spatial membership. No new
array, network message, cache, native object or frame-time graph traversal.
ASSUMPTION: consumers are cancelled before changing the one active presentation;
this affects binding preconditions and is already the application's Area order.

**Architecture Decision / Components:** extend the existing presentation/selection
contract to Area or standalone scope, using the accepted root kind and full handle
as the discriminator. Keep existing internal Area-oriented names for now instead
of a mechanical rewrite of 48 files; document the expanded meaning of their root
fields. Add one explicit standalone binding transition: accept a complete ready
identity or rebind a live retained identity into an empty presentation. Publish the
binding before acknowledging installation; failure after handoff clears it and
requires reset. Live rebinding sends no controls. Standalone bindings carry no
scene generation and never mutate a viewer. Area picking stays Area-only.

**Data flow / boundaries:** installed catalog identity -> current root/path check
-> captured selection -> existing external Details placeholder -> selected title
and Details batches -> complete owned widget rows -> existing child demands.
Standalone direct selection must equal the root full handle; nested selection must
lead back to that root through installed pages. Preview tabs require standalone
roots and Area tabs require Area roots. Reject stale handles, paths, generations,
metadata or page ancestry before replacing valid consumers. Keep full root leases
independent of the active presentation. Releasing a standalone binding must not
clear an unrelated viewer; preview owners retain their existing cleanup duties.

**Implementation Map / Build Sequence:** extend `browser_area_presentation.hpp/.cpp`,
`browser_details.cpp`, `browser_classes.cpp`, `browser_variables.cpp` and
`browser_workbench.cpp`; reuse the
existing type/snapshot/metadata helpers. Add headless coverage in current
Details/workbench and Variables fixtures, including retained roots, nested Item
navigation, tab/source invalidation, and unchanged Area/Home behavior. Compile
normal client, controller tests and scene tests at -j2. Run only inspected CPU
cohorts sequentially under external 60-second limits; no graphics or installation.

**Simplification / Done:** do not fabricate an Area, require a model to inspect
properties, or add separate standalone workbench state. Reuse exact root identity
and existing child state machines; the only new transition binds one active
consumer over existing batch installation (true singleton viewport/workbench).
Pointers remain cold borrows; scope lookup is bounded/linear. Done requires owned
read-only title/Details/Variables and nested inspection on standalone roots, no
native reads or writes, no extra root opens on stable frames/rebinding, and Area
regressions passing. No performance improvement is claimed. Creature/object
preview composition, normal tab routing, graphical/Windows checks and the complete
plan remain open; a passing consumer fixture does not close those requirements.

<a id="legacy-standalone-workbench-identity--evidence-2026-11-08"></a>

## Standalone workbench identity — evidence, 2026-11-08

The existing presentation binding now accepts a complete standalone identity or
rebinds an already-live retained root. The former publishes before applied; the
latter sends no controls. Both require an empty active binding and current catalog
identity. Standalone selection validates the exact root full handle, path, world,
subscription, sequence, catalog, service and session lifetime without requiring or
mutating a scene. Area selection retains its source, scene and placed-membership
checks. Direct fixed inspections remain Area-only.

Existing Details, Classes and Variables controllers now accept the corresponding
preview tab. Details/title publication uses the existing named/typed profile data;
Variables uses existing bounded pages. Nested Item Details and Variables still
require their installed source page and a chain leading to the selected root.
Returning to that root retains the page without an Area pick. Source invalidation
releases displayed values, and unrelated roots/metadata remain installed.
Standalone presentation cleanup, including repeated close, does not clear an
unrelated viewer. Area handoff failures still explicitly clear their own scene.

**Verification:** eight new tests cover installation-before-applied, live rebinding
without controls, busy/expired/corrupt-ack failure behavior, preservation of an
unrelated scene, stale handles/paths/catalog/service/session state, nested Details
and Back, composed Details/Classes/Variables demand, multi-page Variables and
nested owner/source rejection. They use the existing external widgets and
alternate `heading`/`traits` profile views, no local native ownership, and no
acquired authored document bytes.

| Headless cohort | Passing | GoogleTest runtime, summed |
| --- | ---: | ---: |
| Details, Classes, Variables, navigation and composition | 149 | 117.625 s |
| Existing Appearance, inventory, collection, Feats, Spells and Sheet regressions | 172 | 135.592 s |
| Existing Area presentation/selection/loading regressions | 43 | 0.253 s |

All 364 distinct tests passed, with no skips or failures. Tests ran sequentially in
13 batches of at most 30 cases under an external 60-second process limit; the
longest verified batch process took 25.625 s. The initial unsplit 149-case invocation
hit that limit with no reported test failures; it is retained as incomplete
evidence, not counted as a pass. Peak child RSS across the verified invocation
was 550,212 KiB, a cohort measurement rather than a per-root bound. The client,
main test binary and scene-test binary built at -j2 without compiler diagnostics.
No graphics device, GUI client, offscreen render or installation was run.

**Simplification / self-check:** no separate standalone editor, selection registry,
cache or model-dependent property loader was introduced. Existing binding names
remain documented as root/scope fields, avoiding a 48-file naming rewrite. One
active presentation is a true singleton; selected requests and installation retain
the existing batch paths. Only cold snapshot borrows and bounded row scans were
added; no performance improvement is claimed. Error paths reject before publication
or clear a failed handoff, and existing metadata/receipt/close ownership remains
explicit. Formatting, whitespace, the profile boundary and 129-command ledger
checks pass. Source fixtures and the retained historical suffix remain unchanged.
Logs, XML, timings and hashes are under
`tmp/server-client-verification/standalone-workbench-*`.

**Next implementation:** remove the remaining Area-selection assumptions in
Appearance, lists/Store inventory, grid inventory, Feats and Spells; their existing
controllers still consult the Area pick or Area-tab flag. Migrate Creature Sheet's
fixed Area inspection to the existing profile-declared named information contract.
External inventory navigation controls also retain an Area-tab check in
`object_workbench_view.cpp`; update and verify that alongside the consumers.
Then complete standalone Creature/object preview installation and normal preview
routing, including switching/closing retained roots and complete existing section
coverage. Item previews already have a separate prepared scene handoff, but their
normal standalone composition still needs verification. The new controller fixture
does not establish normal-tab or graphical acceptance. No installed application
was changed; desktop-freeze diagnosis, GPU/GUI/Windows checks and the full plan
remain open.

<a id="legacy-standalone-section-composition--implementation-contract-2026-11-08"></a>

## Standalone section composition — implementation contract, 2026-11-08

**Tier 2 / Frame:** complete the existing read-only section consumers for standalone
roots, including nested Item navigation. They already use bounded selected-data
protocols, but several still require an Area pick/tab. Creature Sheet also uses a
fixed Area inspection request. Move it to the existing named-information path;
keep its presentation and profile calculations unchanged. Do not introduce a new
UI, native client objects, protocol fields or authored-file downloads. Normal tab
routing and prepared standalone previews remain the following integration gate.

**Patterns & Conventions Found:** the shared presentation now validates standalone
identity without a scene. `browser_appearance/lists/inventory/feats/spells.cpp`
compose that check with `viewer.active_object()`, which is inappropriate without
an Area viewport. Details/Classes already have explicit standalone cases. Existing
`ObjectWorkbenchTarget` derives tab/ownership flags for markup and command capture;
external inventory controls currently require its Area flag. `workbench_information`
selects declared names for three supported UI surfaces; `nwn1.information` already
batches profile-produced text. `nwn1.inspection` supplies existing Creature Sheet
rows. Reuse these transforms rather than adding a Sheet-specific network message.

**Data / cost / platform:** Linux owner thread, fixed 32 interests, 1 active
workbench, selected owner batches <=16 and existing bounded page/row/text limits.
Root/metadata generations are stable; selected sections and page ancestry change
on user input. Common case is an installed unchanged section; exact production
frequencies remain unmeasured. Add one cold selected-owner accessor: return the
standalone root or the Area's selected member/root, then retain the existing scope
validation. It replaces repeated Area-vs-standalone branches, adds no traversal,
queue or allocation. An explicit derived preview-tab flag joins the existing
workbench target flags so local edit routes can retain their current restrictions.

**Architecture Decision / Data Flow:** root/Area selection -> current owner ->
existing section demand -> validated complete values -> existing read-only widget.
Nested demands still require exact page membership and the retained root chain.
Area picker state matters only for Area bindings; a standalone binding ignores an
unrelated viewer. External preview-tab inventory actions inspect the selected
server Item and Back returns through retained parents; mutation routes remain
rejected. Nested Item header/Back uses the existing UI and received parent titles.

Sheet becomes `manifest + locally declared name + owner/language` -> existing
named inspection -> existing Sheet row/bridge adapters -> applied. Store its exact
manifest context/generation and selection; metadata replacement invalidates it.
Register `creature_sheet` only in the NWN profile and bind `sheet` only in installed
toolset UI declarations. Append that profile view so existing declared order stays
stable. Increase the local supported-surface bound from three to four, exactly for
this fourth implemented consumer. No new wire layout or capability bit. Unsupported
owners/names/audiences or malformed/oversized rows reject without partial UI or
native reads; failure after publication clears the consumer and requires reset if
acknowledgement cleanup cannot complete.

**Implementation Map / Build Sequence:** extend shared presentation selection,
section controllers, workbench target/render/capture and existing tests. Replace
the Sheet controller's fixed-inspection path, update installed UI/profile bindings,
and add profile parity plus transport coverage. Keep Area/Home/local authoring
regressions and alternate-profile declarations. Build client/test/server targets at
-j2, then run inspected CPU/DOM/loopback cohorts sequentially in batches under an
external 60-second limit. No GUI, graphics device, offscreen renderer or install.

**Simplification / Define Done:** reuse the same controllers, rows, manifests,
protocol and widgets for both scopes; remove repeated selection special cases and
Sheet's fixed network dependency. Singleton workbench transitions use existing
batch APIs; pointers remain cold borrows. Verify standalone Appearance, inventory,
Store/other lists, Feats, Spells and Sheet, nested inspection/Back, stale source and
metadata rejection, no native mutation and stable frames without repeated demand.
Verify identical profile Sheet text through old native production and new named
production. Normal preview routing, body/object scene installation, graphical and
Windows validation remain open; controller and DOM checks do not prove those gates.
No performance improvement is claimed. ASSUMPTION: prepared standalone previews
will use separate ownership from this data selection; normal routing stays gated
until that handoff and release contract is implemented and verified.
