> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-server-owned-client-workspace--authoritative-plan"></a>

# Server-owned client workspace — authoritative plan

**Area latency correction (2026-11-04):** model dependency acquisition now advances
in time-bounded batches. A normal-shell guild Area open installed its scene in
2.081 s on software Vulkan; 114 regression tests and two real-area measurements
pass. See [latency evidence](028-application-viewport-preparation-boundary-evidence-2026-11-04.md#legacy-area-latency-results-2026-11-04). This does not close
the remaining server-client plan gates.

Updated 2026-11-13. Tier 2. Read-only browsing is committed in `a64e57aa4`.

**Live editing status (2026-11-12):** production local-owner hosts enable
profile-declared localized names, descriptions, waypoint map notes and StrRefs,
plus the Plot checkbox for items, doors and placeables and Fortitude/Reflex/Will
bonus integer controls for doors and placeables. Items also expose Additional Cost, Stack Size,
Charges, Identified, Cursed and Stolen. Doors/placeables also expose Lockable,
Locked, Key Required, Lock/Unlock DC, Trapped, Detect DC and Disarm DC. Creature
Strength/Dexterity/Constitution/Intelligence/Wisdom/Charisma now use the same
batch path with fixed-array element selectors. Placeable Usable/Static/Has Inventory,
waypoint map-note flags, trigger trap flags/DCs and sound Active/Continuous/Looping/
Random Playback/Volume/Priority/Interval/Interval Variation now use that same path.
Store Black Market uses that path too. Door State cycles Closed/Open 1/Open 2
through that path and projects the matching pose. Encounter Active, Player Only
and Reset now use the existing checkboxes and durable batch path. Maximum/Recommended
Creatures, Respawns and Reset Time use integer controls on that path. These edits apply to
directly bound CAF objects and native
JSON standalone blueprint roots. The normal inspector requests an exact capture
and submits through the durable server path; Undo/Redo use server compensations.
The latest 61 focused Linux checks include 45 actual-host scenarios covering
Area/item/door/placeable/creature/waypoint/trigger/sound edits, undo/redo, forced
termination, compact recovery and restart. The preceding ability/control pass
retains its 107-check evidence. Changed-resource views still reopen after accepted edits; unrelated
resources retain their live views. Referenced inventory editing, broader
property controls, sparse updates and graphical acceptance remain open. This
supersedes older disabled-production/standalone-read-only notes below.

**Persistent identity decision (2026-11-11):** [document paths and area-object UUIDs](041-declared-text-and-mixed-server-admission-verification-2026-11-11.md#legacy-persistent-targets-and-clean-shutdown--user-decision-2026-11-11) now replace the earlier UUID deferral. Live identity remains `ObjectHandle`; clean shutdown must flush every accepted edit before releasing native state. The [area identity bootstrap](041-declared-text-and-mixed-server-admission-verification-2026-11-11.md#legacy-area-identity-bootstrap--verification-2026-11-11) passes 142 headless checks, including temporary-store restart recovery. Production bootstrap admission remains open. Actual-host recovery now binds existing UUIDs without stamping new identities; live dirty-state checkpoint capture remains a later gate.

**Compact storage gate (2026-11-11):** [recovery journal and frozen checkpoints](042-compact-recovery-journal-and-frozen-checkpoints-verification-2026-11-11.md#legacy-compact-recovery-journal-and-frozen-checkpoints--verification-2026-11-11) now pass 95 headless cases and the new fault sweeps. Storage can retain compact records independently of undo history and checkpoint a fixed commit cut while later edits remain pending. The [stable operation/replay prerequisite](042-compact-recovery-journal-and-frozen-checkpoints-verification-2026-11-11.md#legacy-stable-typed-operations-and-native-replay--verification-2026-11-11) passes 273 headless checks. [Actual-host recovery](042-compact-recovery-journal-and-frozen-checkpoints-verification-2026-11-11.md#legacy-actual-host-compact-recovery--verification-2026-11-11) now passes 159 headless checks: typed startup replay, source-preserving checkpoints and refreshed catalog publication precede readiness, and staged files drain before native teardown. The [prepared source-update gate](043-prepared-update-implementation-refinements-2026-11-11.md#legacy-prepared-checkpoint-updates--verification-2026-11-11) now passes 182 headless cases, including exact reservations and instrumented allocation-free publication. Production admission, live checkpoint scheduling/capture and client authoring remain disabled or unimplemented.

<a id="legacy-durable-host-spatial-subscription-integration--tier-1-contract-2026-11-14"></a>

## Durable host spatial subscription integration — Tier 1 contract (2026-11-14)

Observed data/path: WorkspaceSpatialStartup already runs a real rollnw-server
child across SIGKILL recovery, clean shutdown and restart, using a temporary native
CAF containing a Waypoint plus an Encounter with spawn points. Its four modes
currently require full resync because they edit dependent spawn geometry. Add a
Waypoint-only opt-in mode rather than another host harness or synthetic cut.

First UUID bootstrap calls publish_cut without spatial continuity and publishes a
catalog patch; accept the required resync for that first edit. Later edits to the
already identified Waypoint must preserve the subscription, deliver exact deltas,
and admit undo/redo after each install acknowledgement. The Encounter/spawns must
remain unchanged. Modern JSON remains on the server; cache state must not imply
acquisition of the authored CAF. Root, context and expected position are checked.

Cost/platform: Linux CPU-only child processes and bounded GNS transfers; one new
parameter case with three child lifetimes, no GUI and no production allocation
change. Existing 10-second per-wait/60-second process bounds remain. Common case
under test is one owner/position slot. Unknown/invalid outcomes fail explicitly;
no sleeps are used to infer completion. Reuse the fixture's observed process and
protocol completion handles. No performance assertion.

Done: initial bootstrap resync is explicit; subsequent durable move plus undo and
redo each deliver and install spatial deltas without changing subscription ID;
SIGKILL recovers the first move, clean shutdown flushes the final JSON, and restart
loads it. Actual checkpoint publication runs at bootstrap/shutdown; the host has
no periodic checkpoint scheduler or save-command hook, so this test does not
invent one. A simultaneous live checkpoint on a later source-adoption boundary
remains a separate integration case if needed.

<a id="legacy-durable-host-spatial-subscription-integration--verified-2026-11-14"></a>

### Durable host spatial subscription integration — verified (2026-11-14)

All five actual-host spatial modes passed after adding the Waypoint-only opt-in
case. The new case observes UUID bootstrap's expected resync, then after restart
moves the Waypoint and performs undo/redo through spatial deltas on one unchanged
subscription. The Encounter/spawns remain unchanged, the authored CAF is not
acquired by the client, SIGKILL recovery restores the first move, and clean shutdown
plus restart preserves the final JSON values. No injected authority cuts in this
case. Built rollnw_workspace_transport_test and rollnw-server at -j2; exact
JSON/XML cases and no skips verified in
`tmp/server-client-verification/workspace-durable-spatial-subscription/verification-manifest.json`.
No graphical execution or periodic live-checkpoint scheduling is claimed.

<a id="legacy-production-spatial-update-activation--tier-2-contract-2026-11-14"></a>

## Production spatial-update activation — Tier 2 contract (2026-11-14)

Observed path: normal Area loading uses BrowserMessage.area_open, while RNVI 17
opt-in currently exists only for direct native opens. Application browser frames
already have drag rollback, selection retention/rebinding, panel reconciliation
and the tested in-place installation barrier. Reuse those paths.

Wire contract: browser version 6 adds required boolean spatial_updates to
area_open only; v5/unknown versions and non-boolean/missing flags reject. Keep the
existing coordinated client/server version policy, without trial fallback. Host
catalog admission forwards this explicit flag into the existing RNVI open.
Client open permits opt-in only after discovery advertises RNVI >=17; default
API consumers remain full-snapshot unless they explicitly opt in. Normal Area
loading opts in after that discovery. Permissions remain independent of support.

Transform: ready pending Area cut -> cancel/rollback active drag preview and
cancel unsubmitted spatial capture -> retain selected object/text -> existing
in-place presentation installation -> wait in applying -> correlated ack ->
existing rebind/refresh. Already submitted durable operations are not cancelled.
The current scene stays visible; no automatic opening, asset download or native
replica. Matching session/service/catalog/scene identity checks remain mandatory.

Platform/cost: owner-thread client frame loop uses the existing bounded 32-row
lookup and checks the two Area slots; actual work only for ready updates. Existing <=16-row transform and
bounded control queues do the work. Browser JSON adds one boolean per Area open,
not per object. No measured latency claim. Desktop/GPU launches remain excluded.
Simplification: reuse existing gesture rollback and refresh intent; no second
selection lifetime, renderer, editor or networking layer.

Implementation map: browser_protocol.hpp/cpp and protocol tests bump coordinated
version/validate flag; transport_gns.cpp forwards admission; browser_views open
stores requested mode; browser_area_loading opts in after support discovery;
client_application_browser installs before authoring/presentation reconciliation.
Verify focused codecs, negotiated catalog admission, client loading, existing
CPU scene/install lifecycle and actual GNS connections. Graphical runtime remains
unverified. Done for activation: the normal production route requests and consumes
updates with permission/identity checks and scene installation before applied.

<a id="legacy-production-spatial-update-activation--verification-2026-11-14"></a>

### Production spatial-update activation — verification (2026-11-14)

Normal Area loading now requests catalog spatial_updates after advertised RNVI 17
support. The required boolean is carried by browser v6; server catalog admission
forwards it to the common native subscription. Browser v5/unknown versions reject
at the existing coordinated-version boundary. Clients using open_browser_area
directly must explicitly opt in; discovery alone never changes their mode.

client_application_browser now installs ready updates before authoring and panel
reconciliation. It rolls back active drag previews before the authoritative pose,
resets only unsubmitted spatial capture, retains object/text selection, then uses
the existing acknowledged-context rebind path. Pending submitted edit outcomes
remain intact. The scene/presentation stays installed while acknowledgement is
pending. This supersedes prior notes saying production opt-in is disabled.

Built rollnw-client, rollnw-server and all three focused test targets at -j2.
An initial new transport-fixture field-name error was corrected; the final full
target build exited successfully. Existing workspace transport test compiler
null-dereference warnings remain; new scene-test shadow/conversion warnings were
removed. All 176 distinct checks passed in bounded sequential CPU batches:
89 browser protocol/views, 51 scene/presentation, 1 real catalog-client scenario,
2 direct spatial GNS scenarios, 2 discovery scenarios, 4 actual-host spatial
edit/recovery scenarios, 13 browser cache revision and 14 revision transport cases.
Exact JSON/XML names, success, <=25-case batches and absence of skipped tests were
independently verified in
`tmp/server-client-verification/workspace-production-spatial-updates/verification-manifest.json`.

The real catalog-client case now opens with explicit opt-in and delivers two native
spatial cuts to two independent BrowserConnections. One client installs each cut
while the other retains its old baseline; both then acknowledge and continue to
read Details without downloading authored files. Cuts in this transport fixture
are injected into the native authority, not journalled. Existing durable-host
recovery tests remain separate evidence. The normal loader test verifies the
actual discovery -> catalog-open -> scene-install path using CPU fixtures.

Catalog audit: browser_session only holds invalidation barriers for published
resources. Unacquired CAF changes update catalog metadata without publishing into
the ResourceManager, and server_area_open changes only on explicit opens. Existing
cache/revision tests passed. A dedicated actual-host durable spatial edit exercising
this production opt-in together with its checkpoint patch is still a useful next
integration check; this pass does not claim that combined scenario or a graphical
application run. No GUI/GPU launch, Windows runtime acceptance, installation into
bin, or measured latency result is claimed. The complete editing-coverage plan
remains active.

<a id="legacy-client-spatial-installation-barrier--tier-2-contract-2026-11-14"></a>

## Client spatial installation barrier — Tier 2 contract (2026-11-14)

Patterns/conventions: apply_area_spatial_deltas already resolves <=16 owners into
fixed index scratch before changing any snapshot. Extract that validation for
preflight reuse, preserving the existing batch codec/error-context conventions.
BrowserViews retains installed snapshots and two pending Area slots; existing
install_browser_views permits only one installed view per kind. The scene helper
updates existing model roots and debug ranges without acquiring assets.

Data flow: pending ready delta -> exact baseline/owner/geometry validation ->
scene and retained-source transforms -> installed CPU snapshot/sequence -> queued
applied control -> correlated server acknowledgement. The UI has one current
Area; the two slots support replacement. The plural installation API accepts
0..1 requests for that constraint, not arbitrary multi-Area commits. No object
identity remapping or model downloads. Optional objects with no render models are
valid; invalid owners/geometry/baselines reject before scene mutation.

Ownership/lifetime: owner-thread BrowserViews, ViewerSession and presentation own
all outputs. Input spans borrow only during each call. Snapshot validation scans
at most 4096 owners for each of <=16 changed rows; fixed index scratch and no
full Area copy. Repeated preflight at installation protects each boundary; no
latency improvement is claimed. Native resources and durable storage are untouched.

Component map: view_protocol validates without applying through the same resolver;
browser_views installs pending snapshots and stages bounded controls before
publication, closes obsolete children and supports repeated delta acknowledgement;
browser_area_presentation installs existing scene transforms and updates its
retained source/context. Tests cover repeated independent cuts, malformed binding,
queue pressure and CPU scene retention. Apply remains after final receipt.

Failure contract: validation/queue failures preserve installed state. As with full
scene installation, failure after scene handoff clears scene/presentation and
requires connection reset; no applied control is emitted for a failed handoff.
Explicit read scopes/permissions and native authority remain server-owned.
Simplification: reuse the existing delta resolver and scene transform; no new
transaction object, callback protocol, or copied multi-megabyte snapshot. Mode
negotiation/catalog opt-in and application gesture reconciliation follow after
this barrier passes headless tests. All work remains CPU-only; GUI acceptance is
unverified. Done: actual spatial values advance in place, unchanged assets remain
owned, stale/invalid data cannot advance sequence, and repeat updates work.

<a id="legacy-client-spatial-installation-barrier--verification-2026-11-14"></a>

### Client spatial installation barrier — verification (2026-11-14)

Implemented shared non-mutating baseline/owner/geometry validation and explicit
pending-delta installation. The presentation validates retained scene identity,
owner membership, model instance handles and debug/selection ranges before using
the existing batch spatial transform. Installed snapshot and retained source
advance in place; obsolete selected consumers close. The Area stays `applying`
until its exact delta acknowledgement, blocking new parent-dependent opens and
edit selection during that interval while keeping its scene available. Duplicate
acknowledgements are idempotent; the next retained cut can then begin.

Built rollnw_browser_test, rollnw_browser_scene_test and
rollnw_workspace_protocol_test at -j2. All 156 distinct CPU checks passed in seven
sequential <=25-case batches (87 browser, 50 scene/presentation, 19 wire/transform),
independently checked against exact runner JSON/XML names with no skips/failures:
`tmp/server-client-verification/workspace-area-spatial-installation/verification-manifest.json`.
The new scene case applies two cuts to a modeled Door and unmodeled Waypoint,
proves the scene/model instance/model-buffer addresses remain stable, checks both
CPU representations and no native object creation, and rejects an unknown owner
before changing the scene. Browser tests reject unknown owners and full outgoing
queues without snapshot publication, require the delta acknowledgement rather
than a normal Area acknowledgement, and close old inspector interests before
allowing new selected queries. No GUI/GPU launch or latency claim.

Next: wire this installation function into client_application_browser before
presentation reconciliation, cancel/rollback local drag previews before applying
authoritative changes, retain/rebind selection and refresh selected panels after
the acknowledged cut. Extend catalog Area opens to carry explicit negotiated
opt-in (they currently use BrowserMessage.area_open, not direct RNVI opens), then
exercise the actual host/client route and catalog revision coexistence. Production
opens still do not opt in; this verification establishes the installation boundary,
not end-to-end application activation or completion of the full plan.

<a id="legacy-client-pending-spatial-reception--tier-2-contract-2026-11-14"></a>

## Client pending spatial reception — Tier 2 contract (2026-11-14)

Patterns/conventions: browser_views.cpp owns 32 flat view slots, Area indices 0/1,
RNWT receiver state, bounded outgoing controls and lease checks. Reuse those
receivers and codecs. AreaSpatialDelta already limits payloads to 16 owners and
756 decoded bytes. Preserve the installed BrowserView.snapshot during receipt.

Input -> output contract: correlated accepted delta controls and ordered RNWT
parts -> one pending ViewSnapshot per Area slot. The owner-thread BrowserViews
owns both slots for the connection lifetime. Request, world, subscription, Area,
toolset and strictly newer sequence must match the opted-in live Area. Complete
payloads must match the installed baseline. Invalid replies return diagnostics;
never change installed snapshot or accepted key. Readiness follows final receipt
emission, never merely final chunk receipt. No applied control is sent by receipt.

Platform/cost: client CPU, owner-thread sequential dispatch, bounded linear lookup
of <=32 rows; two cold pending slots, each at most one bounded delta and receiver
buffer already accounted by the existing row. Payload decoding uses existing
bounded allocation. Common expected input is a single moved owner; actual traffic
frequency is unmeasured. Installed assets are stable; pending transforms change.
No asset/model copies or measured performance claim. No pointer-heavy hot path.

Architecture/component map: browser_views.hpp adds a two-row pending table
(key, phase, progress, snapshot); browser_views.cpp correlates controls, stages
parts and drains receipt requests with existing APIs. Close/resync releases pending
storage; duplicate controls do not renew leases. tests/server_browser_views.cpp
covers transfer, duplicates, malformed identity/baseline, cancellation and timeout.
No protocol or resource-library redesign. Simplification: reuse row.receiver and
existing phases rather than another receiver/scheduler or a per-view fat field.

Build sequence: implement receiving/ready staging, run headless regression,
then connect explicit scene installation and acknowledgement in the following
integration. Production catalog opens remain non-opted-in until both are complete.
Done for reception: full snapshot remains byte/value-identical through transfer;
only final receipt exposes pending readiness; malformed/expired input never
advances installed sequence; cancellation releases the staged data. Whole-plan
completion still requires scene installation, catalog revision coordination and
production activation. ASSUMPTION: same owner-thread installation remains the
application boundary — affects later renderer integration, not receipt correctness.

<a id="legacy-client-pending-spatial-reception--verification-2026-11-14"></a>

### Client pending spatial reception — verification (2026-11-14)

Implemented two Area-only staging rows, reusing the existing transfer receivers.
The installed Area remains live and unchanged; final receipt alone advances the
pending row to ready. No applied acknowledgement or installed sequence change
occurs. Cancellation/resync releases staging; duplicate acceptance does not renew
either receipt or installation leases. Baseline failures include error-context
breadcrumbs. The complete payload's owner/geometry binding checks remain part of
the next installation step, using the existing apply_area_spatial_deltas contract.

Built rollnw_browser_test and rollnw-client at -j2; no GUI/GPU launch. All 85
browser protocol/view checks passed in four sequential <=25-case CPU batches,
independently verified against exact JSON/XML test lists with no skips/failures:
`tmp/server-client-verification/workspace-area-pending-reception-final/verification-manifest.json`.
Five new cases cover unchanged encoded installed snapshots, no premature applied
control, duplicate controls, wrong subscription/sequence/baseline, pending close,
resync, installation timeout and receipt timeout. Production opt-in is still off;
the negotiated test fixture seeds it explicitly to isolate reception validation.

Remaining integration: browser_area_presentation owns a retained ViewArea source
as well as the ViewerSession scene. Both must advance with BrowserView.snapshot
before acknowledgement. Its context and selected-workbench consumers must rebind
to the same cut. The existing preview transform helper skips missing render models
and updates roots/debug ranges incrementally; optional invisible owners are valid,
so render-model counts cannot alone determine installation success. Catalog opens
currently use BrowserMessage.area_open without an opt-in field: connect negotiated
catalog admission only after the scene installation barrier is implemented/tested.
No new protocol extension or production activation was claimed in this step.

<a id="legacy-client-area-update-mode-correlation--tier-1-contract-2026-11-14"></a>

## Client area update-mode correlation — Tier 1 contract (2026-11-14)

Patterns and conventions: browser_views.cpp `interest` correlates kind/mode before
receiver publication; BrowserView.accepted retains request metadata. Reuse that
field rather than adding another mode flag. Current catalog Area opens request
full snapshots, even when discovery advertises RNVI 17 support.

Input/output: bounded incoming interest batches, at most 32 client rows; correlate
spatial_updates against the requested/accepted mode before changing receiver,
subscription counter, phase, or lease. Reject unsolicited mode changes with the
existing diagnostic return. Discovery support does not grant implicit opt-in.
Common case is an unchanged false mode today; distribution in live traffic is
unmeasured. Modes are stable per subscription while controls arrive over time.

Cost/platform: one boolean comparison per matched control on the client CPU,
no added allocation, storage, thread or wire format. Existing bounded linear row
lookup remains. Simplification: use retained metadata once; no second capability
state or permissive fallback. Scope is correlation, not enabling spatial updates;
client staged reception and scene installation still follow this prerequisite.

Implementation: extend browser_views.cpp's existing kind/mode check; exercise
opening and repeated acceptance/applied controls in server_browser_views.cpp.
Done: an unsolicited RNVI 17 acceptance cannot change state or renew a lease,
normal full-snapshot installation still succeeds, and later mode changes reject.
Verify with the headless browser suite; no GPU performance claim or GUI launch.

<a id="legacy-client-area-update-mode-correlation--verified-2026-11-14"></a>

### Client area update-mode correlation — verified (2026-11-14)

Focused browser target built successfully at -j2. All 80 browser protocol/view
checks passed in four sequential CPU-only batches, independently checked against
runner JSON and XML (no skipped cases). Evidence:
`tmp/server-client-verification/workspace-area-mode-correlation/verification-manifest.json`.
The new case advertises revision 17, rejects unsolicited opt-in both before
acceptance and after installation, preserves phase/lease/subscription identity,
and completes ordinary full-snapshot installation. No GUI/GPU validation claimed.

Next integration finding: `update_area_object_spatial_states` intentionally skips
invalid/missing scene entries and updates matching entries incrementally. Network
installation must validate the whole received batch against the installed CPU
snapshot before scene mutation/acknowledgement; optional objects with no visual
model must not be mistaken for a failed transfer. Pending delta reception must
retain the installed Area snapshot. These remain implementation work; production
client opens still use full snapshots.

<a id="legacy-spawn-version-restoration--tier-1-contract-2026-11-13"></a>

## Spawn version restoration — Tier 1 contract (2026-11-13)

Patterns/reuse: `object_assignments.cpp` already stages text/spatial cold seeds;
ObjectGeometryEdits captures bounded existing spawn arrays. Extend that same
binding transform, with no new identity, protocol or storage abstraction.
Input: trusted spawn owner/version rows, versions 2..INT64_MAX, sharing the
100000-selector cap with text/spatial seeds. Output: sorted owned version rows
for one runtime/world/schema epoch. Reject duplicates, absent/dead components,
invalid arrays and over-budget input without replacing any output partition.
Stable metadata is restored at binding time; ordinary capture reads it thereafter.
ASSUMPTION: restoration runs on the existing exclusive server owner thread.
On Linux/Windows CPU, sorting costs O(n log n), staging O(n) rows; native array
validation uses batches of <=16 owners, each <=1024 points. No timing claim.
Common case is unique valid rows. Reuse capture validation once during binding;
keep version-1 implicit and avoid any per-frame restoration work.
Modify object_assignments.hpp/.cpp and its tests. Done: cold-seed failures are
atomic, restored counters survive capture, exhausted counters allow no-ops but
reject changes, and aggregate limits include every native partition. Build the
focused target and run headless assignments/history checks. Durable spawn replay
and recorded history remain separate unfinished integrations.

<a id="legacy-spawn-version-restoration-evidence"></a>

### Spawn version restoration evidence

Focused target build passed (`workspace-authoring/build-spawn-seeds.log`).
All 70 headless checks passed: 40 ObjectAssignments and 30 ObjectHistoryTest,
verified against exact requested XML names in batches of at most 25; manifest:
`tmp/server-client-verification/workspace-spawn-seeds/verification-manifest.json`.
New coverage rejects duplicate/out-of-range seeds, absent native components,
nonfinite points and aggregate-cap overflow; captures restored INT64_MAX,
accepts a no-op and rejects a changed array without mutation. Existing mixed
publication, inverse packing and history regressions pass. No graphical or
Windows validation was performed. Durable spawn replay and recorded history
remain unfinished; this does not enable encounter movement.

<a id="legacy-recorded-spawn-history--tier-1-contract-2026-11-13"></a>

## Recorded spawn history — Tier 1 contract (2026-11-13)

Extend ObjectHistory's existing spatial partition pattern with spawn-array guards
and sorted owner indices. Inputs are admitted batches of <=16 owners and <=1024
finite points per side; output retains exact effects and after-version guards in
the requesting stream. Reuse prepared native publication and merge-based rebase;
no separate undo engine. Invalid or revoked grants reject the whole operation.
Count vector capacities and both point arrays against existing stream/global
retention limits. On Linux/Windows CPUs this adds linear payload accounting and
sorted-slot merge work; no timing claim. History owns values until expiration;
borrowed descriptions remain valid only during exclusive preparation/publication.
ASSUMPTION: existing owner-thread exclusion applies to geometry and history.
Modify object_history.hpp/.cpp and tests; durable workspace codecs remain gated.
Done: exact signed-zero arrays survive chained undo/redo, guards rebase only
matching own-stream slots, revocation prevents compensation, and existing history
regressions pass. No new protocol abstraction or gameplay-specific policy.

<a id="legacy-recorded-spawn-history-evidence"></a>

### Recorded spawn history evidence

Client, server and focused test target builds passed; logs in
`tmp/server-client-verification/workspace-authoring/build-spawn-history*.log`.
126 headless checks passed (40 assignments, 31 history, 35 adapters, 20 operations),
with exact requested names verified against XML in batches <=25; manifest:
`tmp/server-client-verification/workspace-spawn-history/verification-manifest.json`.
The new history case exercises exact signed-zero arrays, own-chain guard rebasing,
undo/redo, revoked grants, foreign-stream overwrite conflict and owner expiry.
Owned point-vector capacities and guard/order storage count toward retention.
Native history now accepts spawn rows; workspace history still explicitly rejects
unsupported durable spawn metadata rather than omitting it. Durable replay,
checkpoint encoding and production encounter admission remain open. No GPU or
Windows runtime checks were performed. No performance result is claimed.

<a id="legacy-durable-spawn-operations--tier-1-contract-2026-11-13"></a>

## Durable spawn operations — Tier 1 contract (2026-11-13)

Reuse RNOP owner indices/path+UUID targets, bounded Writer/Reader rows and native
mixed preparation. Add v4 after the existing string/spatial sections: nonempty
spawn rows (<=16), each u32 owner and two counted arrays (<=1024 points each),
with position xyz and orientation as four finite f32 values per point. Require
unique owners and exact-bit changes. Empty arrays are valid removals. Existing
v1-v3 records keep their encoding. Reject malformed input atomically before
publishing output; preserve the 4 MiB record/32 MiB batch budget.
On Linux/Windows CPU this requires linear point serialization and owned copies;
no measured speed claim. Stable targets rebind on recovery; fresh slot versions
come from the live ledger without replacing recorded expected values. No live
handles persist. Reuse bounded sorted grants instead of a second replay engine.
ASSUMPTION: replay uses the existing exclusive owner-thread interval.
Modify workspace_operations.hpp/.cpp, view_protocol.cpp and tests. Checkpoints
remain explicitly gated until native-JSON spawn updates are supported. Done:
roundtrip exact bits, invalid/truncated input rejection and UUID-rebound replay
pass alongside legacy operation tests. Production encounter admission stays off.

<a id="legacy-durable-spawn-operation-evidence"></a>

### Durable spawn operation evidence

Focused target build passed (`workspace-authoring/build-spawn-operations-final.log`).
128 headless checks passed: 22 operations, 40 assignments, 35 adapters, 31 history.
Exact requested XML test names and batch sizes <=25 verified in
`tmp/server-client-verification/workspace-spawn-operations/verification-manifest.json`.
RNOP v4 roundtrips signed-zero point arrays and empty desired arrays; rejects every
truncated prefix, duplicate/unknown owners, unchanged arrays, nonfinite values and
row/point overflows without replacing outputs. Replay resolves the persisted UUID
to a different live handle, publishes the exact array and rejects stale replay.
Existing v1-v3 tests pass. Checkpoint preparation explicitly rejects spawn updates
pending its JSON patch implementation; durable history remains gated too. This is
not yet an actual-host restart acceptance result. Application executables were not
rebuilt in this pass; no GPU/Windows runtime validation or performance claim.

<a id="legacy-spawn-checkpoint-updates--tier-1-contract-2026-11-13"></a>

## Spawn checkpoint updates — Tier 1 contract (2026-11-13)

Observed native JSON uses components.spawn_points: counted objects with position
xyz and orientation. Reuse PreparedWorkspaceCheckpointUpdates::State::field and
replace for the selected array only. Input is validated RNOP v4 (<=16 owners,
<=1024 finite points per side); compare exact native expected bits before staging,
or desired bits for the existing post-replay overlay. Output owns replacement
arrays until allocation-free publication into private source DOMs. Empty desired
arrays persist as [] and preserve unrelated component/source members.
Linux/Windows CPU cost is linear in selected point counts plus existing field
measurement; bounded copies, no full-area serialization per preparation. No timing
claim. ASSUMPTION: existing exclusive source/native owner-thread interval applies.
Reject stale arrays, missing components, budget/depth violations atomically.
Modify workspace_checkpoints.cpp and tests; reuse existing native capture rather
than another geometry validator. Done: live/cold overlays agree, exact float bits
survive encoding, failed replacement retains a prior token, and regression checks
pass. Durable history and production admission remain separate gates.

<a id="legacy-spawn-checkpoint-evidence"></a>

### Spawn checkpoint evidence

Focused target build passed (`workspace-authoring/build-spawn-checkpoints.log`).
59 headless checks passed: 37 checkpoints and 22 operations; exact requested XML
names and <=25-test process bounds verified in
`tmp/server-client-verification/workspace-spawn-checkpoints/verification-manifest.json`.
Spawn replacement uses the existing field staging/measurement/publication path.
The new case verifies unchanged source before publication, failed replacement
preserving a ready token, exact signed-zero encoding, matching post-replay overlay,
reservation metrics and empty-array clearing without unrelated source changes.
This supersedes the earlier checkpoint rejection gate. Durable history metadata
and actual-host encounter admission/restart checks remain unfinished. No graphical
or Windows runtime acceptance, application rebuild or timing measurement this pass.

<a id="legacy-durable-spawn-history-envelopes--tier-1-contract-2026-11-13"></a>

## Durable spawn history envelopes — Tier 1 contract (2026-11-13)

Reuse encode-only RNHS/RNHI metadata for the current live history lifetime, not
restartable undo authorization. v4 extends RNHS header to 88 bytes (spatial count
at 80, spawn count at 84), RNHI to 36 bytes (string/spatial/spawn counts at
24/28/32). Spawn guard/before-version columns follow spatial columns in original
effect order. <=16 spawn rows; active versions 2..INT64_MAX, before versions
1..INT64_MAX-1 with after=before+1. Existing v1-v3 bytes remain unchanged.
Input is the borrowed prepared history plan; output is owned bounded strings.
Reuse existing slot rebase patches, retirement and metadata quotas. Linear column
encoding on Linux/Windows CPU; no timing claim. ASSUMPTION: existing exclusive
owner-thread interval applies. Failure preserves output, without native writes.
Modify workspace_history.hpp/.cpp and tests. Done: exact header/count/offsets,
own-chain rebase/retirement and legacy regression checks pass. Journal replay
continues using RNOP; no second recovery or undo authority is introduced.

<a id="legacy-durable-spawn-history-evidence"></a>

### Durable spawn history evidence

Focused target and client/server application builds passed; logs:
`workspace-authoring/build-spawn-history-envelope.log` and
`workspace-authoring/build-spawn-durability-apps.log` under the verification root.
89 headless checks passed (36 adapters, 31 history, 22 operations), with exact XML
names and <=25 tests/process verified in
`tmp/server-client-verification/workspace-spawn-history-envelope/verification-manifest.json`.
New coverage checks RNHS/RNHI v4 header counts/offsets, RNOP embedding, before
versions, own-chain guard rebases, compensation arrays and exact retirement
metadata. Existing v1-v3 envelope tests pass. Spawn history encoding no longer
rejects supported rows. Actual-host transaction/restart and client admission remain
unfinished; this does not enable encounter movement. Mixed spawn+spatial metadata
and production transport still require integration coverage. No GPU/Windows runtime
acceptance or timing claim. Historical evidence below remains unchanged.

<a id="legacy-mixed-spawn-history-integration--tier-1-verification-contract"></a>

## Mixed spawn history integration — Tier 1 verification contract

Existing local movement translates encounter spawn positions by the object's
position delta (`tools/client/object_edits.cpp`). The modern server must admit and
persist the dependent change with the position edit. Before production admission,
verify all six history partitions together: primitive, localized, StrRef, plain
string, spatial and spawn. Reuse the existing mixed fixture and encoded metadata
checks, adding bounded native spawn capture (one owner/point) to its preparation.
Input is two successive mixed batches; output is RNHS/RNHI v4 plus compensations.
Require exact counts/column offsets, every guard rebased to the accepted inverse
version, preserved RNOP payload, and restoration of every native partition.
Cost: tests only, no production layout/work added; ordinary fixture paths remain
unchanged. Run existing adapters/history/operations groups. No runtime performance
claim. Production dependent-transform policy and transport admission remain open;
client-uploaded spawn arrays are not necessary for an ordinary movement request.

<a id="legacy-mixed-spawn-history-evidence"></a>

### Mixed spawn history evidence

Focused target build passed (`workspace-authoring/build-mixed-spawn-history.log`).
90 headless checks passed (37 adapters, 31 history, 22 operations), exact requested
XML names and <=25 process bounds verified in
`tmp/server-client-verification/workspace-mixed-spawn-history/verification-manifest.json`.
The combined primitive/localized/StrRef/string/spatial/spawn test verifies all
12 guard offsets in RNHS v4, all 12 before-version offsets in RNHI v4, exact
expected metadata across two chained compensations, and restored native spawn
positions, object position and tag. Earlier partition-specific regression checks
remain green. Production dependent movement derivation/admission and actual-host
restart acceptance remain open; no executable behavior changed in this test pass.

<a id="legacy-server-derived-movement-dependencies--tier-1-contract"></a>

## Server-derived movement dependencies — Tier 1 contract

Input remains a bounded RNWI position assignment; client spawn arrays remain
rejected. For an owner with world-space spawn points, its position permission
also admits translating those dependent points by desired-minus-expected position.
This is generic component behavior, with no encounter/profile enum in server core.
Existing local encounter movement supplies the observed coordinate convention.
Capture dependent arrays only after matching the exact position grant; use current
spawn slot versions and retain exact expected arrays. Prepare position and points
through one ObjectHistory batch; persist RNOP/history/checkpoint updates together.
Compensations use recorded arrays, not recalculated deltas, and recheck current
position grants. Receipt retries do not derive or apply a second translation.
<=16 changed owners/1024 points each; reject invalid/nonfinite results via existing
native preparation. No new wire payload or peer-controlled dependent-array grant.
Common movement without points borrows the original assignment batch. Only moves
with points copy the batch; cost linear in selected arrays on Linux/Windows CPU,
no measured timing claim. Existing owner-thread exclusion is required.
Modify workspace_authoring.cpp and a temporary native-project fixture seeded with
spawn points before serialization. Verify atomic native/durable publication,
checkpoint contents, retry idempotence, undo and permission revocation. Actual-host
automatic encounter scope and viewer enablement remain gated on restart evidence.

<a id="legacy-server-derived-movement-evidence"></a>

### Server-derived movement evidence

Transport target and client/server builds passed (`workspace-authoring/` logs
`build-derived-spawns-final.log`, `build-derived-spawns-failure.log`).
27 headless checks passed: 2 spawn-authoring, 16 authoring, 9 peer cases; exact
requested XML names and <=25-test process limits verified in
`tmp/server-client-verification/workspace-derived-spawns-verified/verification-manifest.json`.
A position-only intent moves a native-profile Item with world-space spawn points,
proving the transform contains no NWN Encounter type policy. One commit retains
position+array effects, duplicate retry does not move twice, checkpoint JSON
contains both, and undo restores both after checking current position permission.
Injected recovery-record SQL failure preserves native/source/history and fences
the owner. The initial test incorrectly attempted retry after that fence; it was
split into a separate failure case, with the failure evidence retained under
`workspace-derived-spawns-final`. Geometry owners now participate in dirty/source
tracking. Existing ordinary peer edits pass. Automatic encounter scope and viewer
admission remain disabled pending actual-host crash/clean-restart verification.
No graphical/Windows runtime verification or timing claim.

<a id="legacy-production-encounter-movement--tier-1-acceptance-contract"></a>

## Production encounter movement — Tier 1 acceptance contract

Reuse ActualHostSpatialMovesRecoverAfterCrashAndCleanShutdown: real child hosts,
ordinary dependency/view/authoring protocol, acknowledged live area scope, native
CAF fixture with waypoint plus encounter/spawn point. Remove the obsolete blanket
encounter spatial-scope rejection now that server movement expands dependent
points atomically. Send a two-owner position batch, never point arrays; assert
recovered positions and view spawn coordinates after SIGKILL, then after clean
shutdown/checkpoint. Disk must retain baseline immediately after forced termination
and contain both updated position and points after clean shutdown.
Existing subscription/grant membership checks remain authoritative. Costs are the
existing bounded movement path plus one dependent point in this fixture. No timing
claim. No new protocol or profile enum policy. Client dragging is enabled only
after this production recovery evidence; spawn-point rotation stays unsupported.
Build server/transport target, run actual-host spatial and authoring peer checks,
then build the client. Graphical and Windows runtime checks remain unverified.

<a id="legacy-production-encounter-movement-evidence"></a>

### Production encounter movement evidence

Server/transport and client/scene builds passed (`workspace-authoring/` logs
`build-production-spawns.log`, `build-encounter-drag.log`). 12 production/authoring
checks and 49 CPU presentation checks passed; exact XML names and <=25 process
bounds verified in `workspace-production-spawns/verification-manifest.json` and
`workspace-encounter-drag/verification-manifest.json` under the verification root.
Actual host test uses three child lifetimes and ordinary acknowledged area scopes:
a two-owner position batch moves waypoint+encounter; SIGKILL leaves original CAF
position/points on disk, next startup projects recovered positions/points from the
compact journal, clean shutdown writes both, and third startup projects both again.
Point orientation is unchanged. No injected grants or local project client reads.
Obsolete encounter scope rejection removed; ordinary authority checks remain.
Whole-encounter client dragging now uses the established position draft path;
selected individual spawn markers remain blocked, as does spawn-point rotation.
CPU preview/rollback checks include encounter geometry and preserve received spawn
arrays/native object count. This supersedes earlier blanket-disabled notes for
whole-encounter translation. Graphical pointer/keyboard acceptance and Windows
runtime remain unverified; individual point edits and sparse refresh are unfinished.

<a id="legacy-spawn-captureassignment-wire--tier-1-contract"></a>

## Spawn capture/assignment wire — Tier 1 contract

Extend existing RNWI/RNWQ/RNWC with v4; retain v1-v3 bytes and identities. Queries
append <=16 unique full ObjectHandles after the spatial count. Assignment/reply
rows append owner u64, version u64, two u32-counted arrays of xyz/orientation f32,
<=1024 finite points each. Shared owner bound remains 16; message bound 64 KiB
rejects oversized atomic batches rather than splitting them. Canonical receipt
identity keeps its existing 4 MiB cap. Exact baseline bits must agree on ready
capture; denied replies contain no values; compensation carries no assignment.
Reuse existing Owners, bounded readers/writers and all-or-nothing batch transforms.
Linux/Windows CPU cost linear in encoded points, with owned arrays on decode;
no timing claim. No schema/profile enums added. Direct spawn authoring remains
explicitly rejected at the server until grants and transport selectors are wired;
server-derived movement stays supported. Modify intents.hpp/.cpp and codec tests.
Done: roundtrip identity and bits, query/reply shape checks, malformed/truncated
and oversized atomic rejection, unchanged outputs on failure; legacy tests pass.

<a id="legacy-spawn-wire-evidence"></a>

### Spawn wire evidence

Focused, transport, client and server builds passed (`workspace-authoring/` logs
`build-spawn-wire.log`, `build-spawn-wire-apps.log`). 79 adapter/assignment checks
and 12 admission/actual-host recovery checks passed; exact requested XML names and
<=25 process bounds verified in `workspace-spawn-wire/verification-manifest.json`
and `workspace-spawn-wire-gates/verification-manifest.json` under verification root.
RNWI/RNWQ/RNWC v4 preserves exact float bits and canonical receipt identity;
truncated intent prefixes, malformed/duplicate targets, invalid values, changed or
failed capture payloads and oversized atomic batches reject without output changes.
Legacy codec checks pass. Transport explicitly denies spawn queries pending grants;
authoring rejects explicit spawn assignments before movement expansion. Tests prove
these temporary gates preserve native state and do not fence the owner. Existing
whole-encounter translation still passes three real host lifetimes/recovery.
Next: explicit spawn grants, capture forwarding and admission, then client gestures.
No graphical/Windows runtime acceptance or performance claim.

<a id="legacy-explicit-spawn-authoring-grants--tier-1-contract"></a>

## Explicit spawn authoring grants — Tier 1 contract

Extend WorkspaceAuthoringGrant with sorted unique spawn-array owner handles and
forward them through existing capture/admission. Direct assignments require those
exact grants; position grants only admit derived world-space translation. Undo
may derive point permission from a position effect recorded for the same owner,
never merely from an unrelated current position grant. Explicit array edit plus
derived translation of that same owner rejects atomically (no ambiguous ordering).
Input bounds/versions reuse native admission; host grants <=4096, per-edit owners
<=16. Output remains one prepared history/commit/checkpoint publication. Validate
explicit host grants before merging so sorting never hides malformed duplicates.
Common case reuses original batch; derived rows append without dropping explicit
rows for different owners. Cost is bounded grant validation/sorting and selected
array copies on server CPU; no timing claim. Modify authoring.hpp/.cpp and tests.
Done: direct capture/edit/undo needs explicit permission, position permission alone
cannot undo a standalone point edit, whole-object movement remains green. Transport
spawn queries remain denied until peer grant storage/forwarding is implemented.

<a id="legacy-explicit-spawn-authoring-evidence"></a>

### Explicit spawn authoring evidence

Server/transport target build passed (`workspace-authoring/build-spawn-grants-final.log`).
29 headless checks passed: 3 spawn-authoring, 16 authoring, 9 peers, 1 actual-host
three-lifetime spatial recovery case. Exact requested XML names and <=25 process
bounds verified in `workspace-explicit-spawn-grants/verification-manifest.json`
under the verification root. Explicit host grants now capture/admit point edits;
position-only permission rejects direct edits and their compensation. Restoring
explicit permission allows undo; overlapping direct array+position edits reject
without mutation. Derived arrays append rather than overwrite other explicit rows.
Recorded position effects constrain derived compensation permission. Transport
spawn queries remain denied until peer grant ownership/forwarding is implemented.
The first compile caught a missing updated friend signature; corrected build passed.
Client was not rebuilt in this pass; no graphical/Windows runtime/timing evidence.

<a id="legacy-peer-spawn-grants--tier-1-integration-contract"></a>

## Peer spawn grants — Tier 1 integration contract

Extend WorkspacePeerFields with owned sorted unique spawn handles, reusing staged
batch grant installation and native capture validation. Capture forwards requested
spawn selectors only after explicit peer permission or local toolset live placed
scope checks; local grants sort <=16 queried owners. Assignment scope revocation
clears all grant partitions; compensation reconstructs exact spawn owners from the
recorded effects and rechecks their live placed scopes. No new message/profile UI.
Input: authenticated dependency-ready peers, <=8 grant rows, existing <=16 capture
owners/64 KiB message bounds. Output: exact bounded capture or typed denial, and
existing atomic durable edit result. Failed grant batches preserve old grants.
Owned vectors live with Connection and clear on disconnect. CPU cost linear in
bounded selectors plus existing scope checks, no timing claim. Modify transport
header/source and real two-peer tests. Done: authorized capture/edit/retry/undo,
unauthorized peer rejection and revocation prevent array mutation; ordinary whole
movement crash-recovery remains green. Client point gestures follow separately.

<a id="legacy-peer-spawn-grant-evidence"></a>

### Peer spawn grant evidence

Server/transport and client/browser builds passed (`workspace-authoring/` logs
`build-spawn-peer.log`, `build-spawn-peer-final.log`, `build-spawn-peer-client.log`).
44 headless checks passed: 4 spawn authoring/peer, 9 ordinary peers, 1 actual-host
movement recovery, 30 browser authoring; exact XML names and <=25 process limits
verified in `workspace-spawn-peer/verification-manifest.json` under verification root.
New two-peer test uses current epochs for both, with spawn permission on only one:
capture, edit, retry, updated version, revocation, denied undo and regrant undo pass.
Transport owns spawn grants and forwards selectors; local toolset scope/compensation
checks include placed spawn owners. Temporary blanket query denial is removed.
Client capture correlation now checks spawn counts and exact owner order; wrong or
extra owners fail the client before a draft can consume them. Spatial-only drafts
also reject point-array payloads. Direct point gesture UI and actual-host direct
point restart acceptance remain unfinished. No GPU/Windows runtime/timing evidence.

<a id="legacy-direct-spawn-production-recovery--tier-1-verification-contract"></a>

## Direct spawn production recovery — Tier 1 verification contract

Parameterize the existing real-host spatial recovery test for whole-object moves
and direct point edits. Same native CAF fixture, dependency handshake, live area
subscription, production toolset grants and client capture/submit pump; no injected
permissions. Direct mode changes point position/orientation but leaves encounter
and waypoint positions unchanged. Input is a single selected owner/point; output
is RNOP/history/checkpoint state plus recovered ViewToolset coordinates.
Each mode runs three child lifetimes: accepted edit then SIGKILL (disk baseline),
recovery then another edit/clean shutdown (disk latest), restart (view latest).
Reuse one fixture/control flow rather than duplicate server-process infrastructure.
Costs are test startup and bounded single-point transfer; no runtime performance
claim. Modify transport test and headless runner filter. Done: both modes pass
with exact baseline/latest disk and view assertions, peer permissions still pass.
This is headless actual-host evidence, not graphical gesture acceptance.

<a id="legacy-client-spawn-drafts--tier-1-contract"></a>

## Client spawn drafts — Tier 1 contract

Extend BrowserSpatialEdit with bounded spawn-array rows; reuse one scene lease,
capture request, suspension/cancellation and pending-intent lifecycle. Input is an
owned gesture baseline/desired array, <=16 owners/1024 points per side. Capture
selects exact owners; compare entire expected array and every float bit against
the displayed baseline before filling only desired values into captured versions.
No native object writes, no invented version, no submission after a stale scene.
Existing wire size limits reject oversized gestures. Common object gestures retain
the same path with an empty spawn partition; memory/copy cost is proportional to
selected points on client CPU, no timing claim. Modify browser_authoring.hpp/.cpp
and tests. Done: version-preserving submission, stale baseline rejection, stale
scene cancellation, and existing client authoring regressions pass. Widget wiring
is subsequent integration, not another protocol/controller.

<a id="legacy-direct-point-recovery-and-draft-evidence"></a>

### Direct point recovery and draft evidence

Transport and client/browser builds passed (`workspace-authoring/` logs
`build-direct-spawn-host.log`, `build-spawn-drafts.log`). 15 actual-host/peer checks
and 31 client authoring checks passed; exact XML names and <=25 process bounds
verified in `workspace-direct-spawn-host/verification-manifest.json` and
`workspace-spawn-drafts/verification-manifest.json` under verification root.
Production host test is now parameterized as
`Production/WorkspaceSpatialStartup.ActualHostMovesRecoverAfterCrashAndCleanShutdown/*`:
whole-object and direct-point modes each run three lifetimes. Direct mode keeps
object positions fixed while point position/orientation recover after SIGKILL,
flush on clean shutdown and project correctly after restart. Both use automatic
live-scope grants and normal BrowserAuthoring messages, with baseline disk checked
before recovery. BrowserSpatialEdit now carries optional bounded point rows through
the existing lifecycle. Captured version 9 survives submission; a +0/-0 baseline
mismatch rejects and stale scene cancellation sends nothing. Widget drag/rotation
wiring remains unfinished; no graphical or Windows runtime/timing evidence.

<a id="legacy-empty-component-lifetime-correction"></a>

### Empty component lifetime correction

The first new host run failed modes 2/3 at capture: set_spawn_points(empty)
removed the geometry row, and native instance serialization omitted empty arrays.
Prepared publication already retains geometry when clearing its points. Align
explicit setter/serialization with that lifetime: an explicit spawn-array setter
retains/creates geometry even for an empty array; native instance/savegame output
writes spawn_points: [] for a retained geometry row. Explicit remove_geometry
still removes the component. This preserves allocation-free prepared publication
and distinguishes absent geometry from an explicitly present empty array, without
an NWN object-type check. Cost: one existing geometry row for each explicitly
empty spawn component, plus an empty JSON array; no timing claim. Native archives
that omit geometry entirely still do not declare a spawn destination. Verify real
host recovery plus native geometry regression tests; preserve failed-run evidence.

<a id="legacy-client-spawn-history-correction"></a>

### Client spawn history correction

Actual-host undo failed before sending: changed_assignments omitted the spawn
partition, so committed array changes never entered client history or discarded
redo branches. Add exact-bit array equality (count, position xyz, orientation) to
that existing detector and reuse it for capture baseline matching. Linear bounded
comparison only on submission/outcome/capture, no allocation or frame work. Add
controller cases for no-op, insertion, removal, signed-zero position and signed-zero
orientation with an existing redo entry. No-op retains redo; changed arrays discard
it only after commit and create one undo entry. Retain failed host evidence.

<a id="legacy-spawn-cardinality-compensation--tier-1-verification-contract"></a>

## Spawn cardinality compensation — Tier 1 verification contract

Extend the two actual-host empty/nonempty cases with personal undo/redo before
each crash/clean shutdown. Preserve the pre-edit point array; after each edit,
verify undo is rejected while its area scope is invalidated, then reopen/install
the current area view and recapture. Undo must restore the exact pre-edit array;
redo must restore the accepted array. Reuse existing history submission and
view lifecycle, no new API. Inputs are one owner/zero-or-one point and its stream;
outputs are server history phases plus exact captures and restart state. Cost is
bounded additional network round trips in four edit lifetimes, CPU-only temporary
fixtures. Done requires committed compensations after current scope installation,
rejection with stale scope, and all four recovery modes passing. Graphical shortcut
acceptance remains independent.

<a id="legacy-spawn-compensation-evidence-2026-11-13"></a>

### Spawn compensation evidence (2026-11-13)

Initial host run failed both cardinality modes before sending undo because the
client had no history entry. Failure artifacts remain under
`workspace-spawn-compensation-host`. The client now includes exact spawn-array
changes in changed_assignments; the same bounded comparison validates captured
baselines. No-op arrays preserve redo, while length/position/orientation changes
create history and invalidate redo only on confirmed commit.

Client, browser-test and transport-test builds pass at -j2; log:
`tmp/server-client-verification/workspace-authoring/build-spawn-history-client-fix.log`.
36 checks pass: 4 actual-host recovery modes and 32 client-authoring cases.
Verified exact requested XML names and terminal outcomes in
`tmp/server-client-verification/workspace-spawn-compensation-fixed/verification-manifest.json`.
The new controller case covers insertion, removal, unchanged arrays and exact-bit
signed-zero position/orientation changes with an existing redo entry. Host cases
reject undo against invalidated scopes, reinstall current area views, capture
exact before/after arrays, commit undo/redo and recover the resulting journal after
SIGKILL or clean shutdown. Graphical shortcuts and Windows runtime remain unverified.

<a id="legacy-spawn-cardinality-recovery--tier-1-verification-contract"></a>

## Spawn cardinality recovery — Tier 1 verification contract

Extend the existing production host fixture with empty->one->empty and
one->empty->one array sequences. Reuse its three child lifetimes, native CAF
fixture, current view grants and BrowserAuthoring capture/intent path. First edit
must recover after SIGKILL while disk retains the original array; second edit
must checkpoint on clean shutdown and reappear exactly on the third startup.
Compare complete arrays in capture, sparse toolset projection and native JSON;
empty projection ranges may omit an otherwise empty toolset row. Keep existing
whole-object and point-transform modes. No production protocol change or new
fixture framework. Cost is two additional three-startup CPU integration cases,
sequential and bounded by existing process/request timeouts. Temporary projects
only; no GPU or user-project writes. Any failure is an unfinished authoring gate,
not a reason to weaken the expected empty-array behavior.

<a id="legacy-spawn-cardinality-recovery-evidence-2026-11-13"></a>

### Spawn cardinality recovery evidence (2026-11-13)

Initial `workspace-spawn-cardinality` evidence contains two real failures:
first-point capture and capture after recovering last-point removal both rejected
because empty geometry was discarded. The component setter now retains explicit
empty spawn arrays, and instance/savegame JSON emits their empty arrays. Native
roundtrip coverage verifies both profiles, reinsertion, clearing and explicit
component removal. Archives with no geometry declaration remain a separate case.

Client, server, transport-test and main-test builds passed at -j2; log:
`tmp/server-client-verification/workspace-authoring/build-empty-spawn-lifetime.log`.
27 focused headless cases passed: 4 production host modes, 7 encounter/component,
12 native spatial/geometry edits and 4 server spawn admission/peer cases. Manifest:
`tmp/server-client-verification/workspace-spawn-cardinality-fixed/verification-manifest.json`.
All requested XML names, batch bounds and terminal return codes were verified.
Each production mode runs three child lifetimes. New modes compare complete
empty/nonempty arrays in captures, projected toolset views and disk, exercising
SIGKILL recovery, clean flush and subsequent startup. Existing whole-object and
point-transform modes still pass. No GPU or graphical/Windows check was performed;
this verifies the production operation lifecycle, not actual Shift-click/Delete.
