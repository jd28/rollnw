> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-more-normal-inspector-controls--tier-1-contract-2026-11-12"></a>

## More normal inspector controls — Tier 1 contract (2026-11-12)

Input: existing profile Details rows for PlaceableState useable/static/has_inventory,
WaypointState map_note_enabled/has_map_note, TriggerState is_trapped and trap DCs,
and SoundState active/continuous/looping/random/volume. These are existing integer
propset fields, normally one changed value per gesture; the existing batch capture,
admission, journal and compensation paths already support them. Output: editable
normal inspector controls, durable server updates, and conditional Undo/Redo.

Ranges follow existing controls: flags 0..1, trigger DCs 0..250, sound volume
0..127. Reject other values on the server. Profile declarations remain the only
eligibility source; no C++ NWN field list or new wire contract. Sound's specialized
volume slider is retained through the optional scalar-editor metadata above. Stable
schema/field names are resolved once into manifest indices; each gesture uses the
existing exact capture. Placeable flags do not create or remove inventory contents.

Platform/cost: Linux owner thread and client UI, existing bounded batch/transport
queues; thirteen additional manifest fields, no new round trips or owner state.
No performance claim. Simplification: enable existing controls and transforms,
without adding widgets, mutation messages or another cache. Singleton session
orchestration remains unchanged. Done: profile/Details tests prove all controls
are exported; actual-host tests for each field prove rejection outside bounds,
accepted edit, exact unrelated source preservation, undo/redo and crash recovery.
GUI and other platform checks remain open.

Verification: `rollnw-client`, `rollnw_workspace_targets_test` and
`rollnw_workspace_transport_test` build successfully at `-j2`. All 61 checks
pass: 2 profile-schema, 8 authored-record, 45 actual-host edit/recovery and 6
peer-authoring tests. Each of the thirteen new fields has its own host case,
including upper-bound/flag edit, invalid rejection, undo/redo, exact preservation
of other JSON data and forced-stop/restart recovery. The authored-record test
proves each existing Details control carries its schema, field, bounds and scalar
selector. Evidence: `tmp/server-client-verification/workspace-more-controls/`.
No network protocol or generic C++ eligibility policy changed. GUI/platform
acceptance, richer property types and structural/spatial editing remain open.

<a id="legacy-retain-unchanged-area-scenes-during-authoring-refresh--tier-2-contract-2026-11-12"></a>

## Retain unchanged area scenes during authoring refresh — Tier 2 contract (2026-11-12)

Input: one installed area render projection and a replacement validated complete
projection after a same-resource resync. Current code destroys its scene before
comparison, repeating acquisition/scene construction for name and numeric edits.
Output: a newly acknowledged root binding using the existing scene only when all
render data is equal; otherwise the normal acquire/build/install path. Sparse
network deltas remain required later; this does not claim reduced transfer size.

Contract: retain one owned ViewArea description with the installed presentation
and a resource-manager generation. On same-world/catalog/service/session-directory
refresh, move this description and exact scene-generation identity into loading;
close all old property/list interests and disable active scene interaction while
waiting. Only a ready replacement with equal complete ViewArea, same resource,
unchanged resource manager and exact resident scene may reuse. New context is
installed before applied. Any mismatch follows normal rebuild. Disconnect,
resource change, failed refresh or ordinary navigation releases retained state.
No comparison of resource/model names as a policy, no byte hashing, no native
replica; equality compares every render member including overlays and weather.

Cost on Linux UI thread: one extra bounded ViewArea copy per installed active
area, O(tiles+objects+models+overlay rows) equality once per refresh, and the same
full network snapshot as today. Counts stay within existing view limits. Common
nonvisual edits skip acquisition and scene construction only after equality;
no latency improvement is claimed without measurement. Simplification: reuse
ViewerSession ownership and existing loading/install acknowledgments; add no
GPU scene ownership layer or cache identity protocol. Handles remain native
identity; flat view arrays use their existing indices.

Done: CPU scene tests prove same pointer/generation for equal replacement,
changed data takes the rebuild path, stale service/resource/session identity
cannot reuse, old inspection bindings close, failures release retention, and
new acknowledgment uses only the new context. GUI/GPU and measured end-to-end
latency remain explicitly unverified.

Verification (2026-11-12): `rollnw-client` and `rollnw_browser_scene_test`
build successfully at `-j2`. All 48 CPU `BrowserAreaPresentations` checks pass
in `tmp/server-client-verification/workspace-area-reuse/`. New cases verify
identical replacement retains the scene pointer/generation without asset
acquisition; thirteen render/lifetime mismatches reject reuse; failed refresh
releases the detached scene. Existing presentation, selection and loading checks
also pass. The comparison includes PLT palette values through value equality.
The application draw path requires a current presentation, so the detached scene
is not drawn while awaiting its replacement binding. GUI/GPU behavior and
end-to-end timings remain unverified; no network-transfer reduction is claimed.

Singleton exception: this transform manages the one active viewport; its render
payload is the existing bounded tile/object/model batches. No additional scene
owner is introduced. The plan's remaining sparse-delta and graphical acceptance
gates are unchanged.

<a id="legacy-fixed-array-inspector-edits-and-creature-abilities--tier-2-contract-2026-11-12"></a>

## Fixed-array inspector edits and creature abilities — Tier 2 contract (2026-11-12)

Frame/data: existing CreatureStats.abilities is int[6], with local inspector
rows carrying element 0..5 and range 0..255. Server capture/assignment/history
already carry first/count and per-element versions; received Details currently
drops element identity and accepts scalar fields only. Extend that existing
metadata/gesture path, then enable this profile field. No new mutation protocol.

Batch contract: Details adds optional integer scalar_element (-1 scalar/unbound,
0..extent-1 fixed-array slot). Existing 4/5/8/10-column records remain supported;
11-column records add the selector. Manifest schema/member/type/extent validate
before publishing a snapshot; reject wrong shapes and out-of-range selectors.
Client queued gestures keep owner/schema/member/element, publication and exact
old/new integer; capture first=element,count=1 and require the same reply slot
before submitting. All other array slots remain untouched. Dynamic arrays and
structural array operations remain a separate gate.

Profile prerequisite: get_ability_score caches six derived scores but currently
checks only effect/progression epochs. Keep exact cached raw scores plus race in
transient CreatureCombat and compare before reusing derived values. This stays
in NWN profile scripts; no NWN field knowledge in C++ or wire. Cost: seven ints
per resident CreatureCombat plus at most six raw-score comparisons on a cache
hit; no performance improvement claimed. Existing effect/progression checks stay.

Linux owner-thread/UI costs: one additional metadata integer per Details row,
one selector per queued gesture, no added round trips. Common case one selected
slot through existing batch APIs. Handles identify native generation-checked
objects, while rows/field selections remain indexed arrays. No new owner or
pointer graph. Simplification: reuse element_index already in ObjectDetailsRow,
existing fixed-array manifest extent, and current sparse slot history machinery.

Done: alternate-profile metadata tests reject bad selectors atomically; client
capture tests retain nonzero indices; each of six host edits passes bounds,
undo/redo and crash recovery with other scores unchanged; cached derived ability
values respond to edits without manual invalidation. Build and headless tests;
GUI/GPU/Windows and broader authoring remain open.

Verification (2026-11-12): all 107 focused checks pass (2 profile schema,
8 authored records/cache, 39 workbench metadata, 20 client authoring, 6 peer
admission, 32 independently executed host scenarios). All six creature ability
slots accept 42, reject 256, undo/redo, and survive forced termination/recovery
with exact source equality apart from the chosen element. An unrelated area
remains live. Alternate-schema tests accept endpoints 0/5, reject -2/-1/6 and
wrong scalar/dynamic shapes without replacing prior output. The client queue
captures/submits slot 5 with its captured version and value. Existing scalar
metadata layouts still pass. Cached effective ability values now follow raw
score changes/restoration for all six slots and race changes without manual
invalidation. Build-tree client/server compile with -j2; diff check clean.
Evidence: tmp/server-client-verification/workspace-ability-controls/verification-manifest.json.
Performance, graphical/GPU and Windows checks remain unverified; no installation
or user-project writes. Dynamic/structural arrays and broader edits stay open.

<a id="legacy-doorplaceable-lock-and-trap-editing--tier-1-contract-2026-11-12"></a>

## Door/placeable lock and trap editing — Tier 1 contract (2026-11-12)

Input: existing profile Details rows for lockable, locked, key_required, lock_dc,
unlock_dc, is_trapped, trap_detect_dc and trap_disarm_dc on DoorState and
PlaceableState. Existing local controls use flags 0..1 and DCs 0..250. These are
raw authored settings; no game lock/unlock action or trap activation is invoked.
Output: the same checkbox/integer gestures admitted by profile assignment schema,
compact durable edits and personal inverse history. Add missing placeable Key
Required display beside its lock controls. Reject invalid desired values without
changing state; retain the normal permission/capture checks.

Common case: one field in the existing bounded batch. Linux owner-thread cost:
16 more declaration rows, existing bounded Details scan; no extra wire messages
or new core-engine profile policy. Simplification: derive object_details exports
from the existing explicit profile assignment list once during registration so
new editable fields cannot be omitted from the read schema. Authoring remains
explicit opt-in, not every propset field. No performance claim.

Done: all 16 fields appear in profile metadata with correct bounds and actual
host tests prove admitted edits, rejected invalid values, undo/redo and exact
source-preserving crash recovery. Split the host scenarios into parameterized
cases so each process remains under the existing 60-second bound. No GUI/GPU or
installed promotion; graphical acceptance remains open.

Verification (2026-11-12): all 99 focused checks pass: 2 profile schema,
7 authored record, 39 workbench metadata, 19 client authoring, 6 peer admission
and 26 independently executed actual-host scenarios. Each new door/placeable
flag/DC passes valid edit, invalid-bound rejection, undo/redo, forced server stop,
restart recovery and exact unrelated-source preservation, while a separate area
remains installed. Both types publish all eight Lock/Trap controls with the
expected schema and bounds. Profile Details exports now derive from the same
30 assignment declarations. Client/server builds pass with -j2; diff check clean.
Evidence: tmp/server-client-verification/workspace-lock-controls/verification-manifest.json.
GUI/GPU, Windows and installed-binary promotion remain unverified/not performed.

<a id="legacy-visible-server-edit-outcomes--tier-1-contract-2026-11-12"></a>

## Visible server edit outcomes — Tier 1 contract (2026-11-12)

Input: the existing single connection authoring phase, pending intent, diagnostic
and correlated server outcome. Output: one plain-text session notice in the
existing workspace banner. Checkbox/integer outcomes currently lack the text
editor's feedback; do not imply success before a committed reply. Confirmed edits
say "Last edit saved on server"; disconnected/unknown outcomes remain explicitly
unconfirmed. Diagnostics are escaped before RML insertion. This is a singleton
connection status, not a new operation protocol or per-object status table.

Linux UI-thread cost: constant-time state projection returning a borrowed string
view; cache the rendered message and update the existing element only on change.
No new persistence or authoring states. The common ready state causes no DOM
mutation. Reuse BrowserAuthoring and workspace_notice_layout; leave unsupported
mutations blocked. Done: real client protocol tests prove submitting, committed,
rejected, disconnected and unresolved states produce distinct truthful feedback;
client build succeeds. Graphical layout is unverified under CPU-only constraints.

Verification (2026-11-12): build-tree client and browser tests compile; all 19
client authoring tests pass. Existing correlated submission/commit tests verify
saving versus saved; reconnect/rejection and expired/unknown-outcome tests verify
that unconfirmed edits never display success. The session notice reuses the
workspace banner, escapes diagnostic text, and updates only when its text
changes. Resource-open messages no longer label every server resource read-only;
unsupported-field tooltips now identify that field's limitation. Mutation gates
are unchanged. Evidence: tmp/server-client-verification/workspace-edit-feedback/
prepared-client-authoring-0.xml. GUI/GPU and Windows remain unverified.

<a id="legacy-item-quantity-and-flag-editing--tier-1-contract-2026-11-12"></a>

## Item quantity and flag editing — Tier 1 contract (2026-11-12)

Frame/input: the current Item Details displays Stack Size as text and omits
Charges/Identified/Cursed/Stolen controls, although ItemStats stores each as an
integer. Extend normal Details through the existing declared assignment rows,
exact capture, compact durable batch and inverse-history path. Common gesture:
one field, batch size one; existing larger batch limits remain unchanged.

Policy: NWN profile declares stack_size 1..65535, charges 0..255 and the three
flags 0..1. These are explicit authoring limits, consistent with existing NWN
quantity storage; no base-item stack cap is inferred. ASSUMPTION: authoring may
set a stack larger than gameplay's base-item stack limit — affects this profile
policy only. Reject out-of-range desired values at server admission; preserve
existing repair behavior for captured old values outside the declared range.
Stable schema/limits and volatile per-object values remain distinct.

Platform/cost: existing Linux C++ owner-thread/GNS path, five more declared
scalar fields and five inspector controls, O(selected rows × 14 declarations)
in the existing profile Details projection. No wire format, core RPG policy,
new storage engine or extra per-edit round trip. No performance claim.
Simplification: reuse integer/checkbox rendering and existing before/after
batches; do not add bespoke item commands. Sources: replication.smalls,
inspection.smalls and existing profile/native/host tests. Done: metadata names,
values and bounds roundtrip; host edits reject invalid bounds and preserve
unrelated source fields through undo/redo and forced termination recovery.
Graphical acceptance remains unverified in this CPU-only work.

Verification (2026-11-12): 73 focused checks pass (2 profile schema, 7 authored
records, 39 workbench metadata, 18 client authoring, 6 peer admission and 1 actual
host test with ten edit modes). All five added item fields are edited through the
host, reject invalid values, undo/redo, survive forced termination and restart,
and preserve unrelated source content. Stack Size accepts 65535 and rejects 0;
Charges accepts 255 and rejects 256; flags accept 1 and reject 2. An unrelated
area remains installed during these edits. Details metadata roundtrips names,
quantity values and bounds. Build-tree client/server and test targets compile;
no installed promotion or GUI/GPU/Windows verification performed.
Evidence: tmp/server-client-verification/workspace-item-controls/verification-manifest.json.

<a id="legacy-preserve-unrelated-views-across-edits--tier-2-contract-2026-11-12"></a>

## Preserve unrelated views across edits — Tier 2 contract (2026-11-12)

Problem/data: WorkspaceAuthoring advances one durable commit cut and carries all
resident roots/module to that cut, but subscription staleness currently compares
every snapshot directly with the global cut. A field edit therefore invalidates
unrelated roots and their editing scopes. Limit: keep unchanged roots usable;
changed-root resync and full scene rebuild remain until sparse updates land.

Platform/cost: Linux owner-thread server and GNS client, <=64 resident roots,
existing bounded peer subscriptions. Add one uint64 last-change fence per root
and module; retain existing linear reconciliation and indexed root access. No
performance result claimed. A two-root test must demonstrate that the unrelated
subscription and its exact source-sequence dependent requests remain usable.

Batch transform contract: accepted native edit effects identify changed root
indices; after durable/native publication advance global cut and all root
publication cuts, but advance last-change fences only for affected indices.
Registration initializes both cuts. Snapshot validity requires last_change <=
snapshot.sequence <= authority.sequence and root.sequence == authority.sequence,
plus existing lifetime, grant, generation and native-handle checks. Untracked
global advances retain their conservative resync behavior because roots have not
been carried forward. Changed/native membership must advance the affected fence.
Module is unchanged by current supported edits; its fence remains stable.

Root/module snapshots use their canonical last-change cut, including fixed
inspections. Derived requests must match that cut exactly; future/stale source
cuts reject. Immutable metadata is fenced by world/schema/rules generations, not
by comparing its global capture cut with an unrelated root cut. Propset capture grants and
preview retention use that same validity window. Root indices are stable while
pinned; ObjectHandles remain necessary for native generation-checked identity.
Ownership/lifetime and transport byte limits do not change. No new wire layout.

Implementation: view root/module metadata, subscription admission/reconciliation,
authoring publication, preview retention, and explicit live edit-scope checks.
Tests: two roots across receive/apply/live phases, old dependent source requests,
changed-scope revocation, untracked advancement, existing subscriptions/catalog
and actual-host authoring. Simplification: reuse published root proof and batch
changed indices; no per-peer dirty map or new subscription service. Done requires
unchanged roots stay usable without weakening changed-root or grant fences.
Open later work remains in this plan: sparse same-root updates and overlapping
multi-client edits. This step does not claim those milestones complete.

Verification (2026-11-12): 174 focused headless checks pass: 54 subscription,
72 browser-view, 41 catalog/preview, 6 authoring-peer and 1 actual-host test
covering five edit modes. The host test retains an unrelated area while editing
standalone item names/descriptions/Plot and door Fortitude, including undo/redo
and forced-termination recovery. Area edits retain their original standalone
host coverage; the two-root subscription test covers independent area readers.
The client intentionally replaces its active area on installation, so the host
fixture does not claim two simultaneously installed areas in one client.
Future last-change cuts reject without publishing. Newer immutable metadata can
describe an older unchanged root. Removed an obsolete test expectation that
rejected this case; fixed a nested-information fixture that mixed fixed and
named inspection selectors. No input validation was relaxed for mixed selectors.
Client/server and affected test targets build with -j2; git diff --check passes.
Evidence: tmp/server-client-verification/workspace-root-refresh-complete/verification-manifest.json.
No GUI/GPU, installed-binary promotion, Windows, or performance measurement was
performed. Changed-root full rebuild and remaining editing families stay open.

<a id="legacy-bounded-integer-inspector-controls--contract-2026-11-12"></a>

## Bounded integer inspector controls — contract (2026-11-12)

Tier 1. Reuse the Plot capture/assignment/history pipeline and the existing
integer spinner/Enter controls for door/placeable Fortitude, Reflex and Will
bonuses (observed native/profile range 0..250). These are direct stored integer
properties with no additional authored writes. Profile assignment declarations
supply both eligibility and displayed bounds; Details production resolves these
declarations rather than maintaining another field-name whitelist.

Input: <=16 object selections, <=128 Details rows each, nine selected-profile
scalar declarations. Output: schema/member/value/minimum/maximum metadata and
existing client controls; exact capture -> count-one batch -> durable outcome.
Declarations are stable, values change on user gestures; real edit frequency is
unmeasured. Invalid metadata rejects publication; out-of-range requested values,
stale UI/owner, unavailable captures and expected-value mismatch cannot publish
writes. Enter applies the draft, +/- applies one step, Escape cancels as before.

Cost: two integer columns per Details row plus a bounded profile declaration
scan (nine rows) while producing Details; no new native lookup, transport codec,
UI subsystem or per-field C++ branch. Client keeps one unsent gesture and existing
captures. Linux CPU/headless tests are available; GPU/Windows checks remain open.
Simplification: eligibility and bounds share one profile declaration; local input
and spinner gestures use one queue helper. ObjectHandle remains server identity.

Done: actual server integer edit, bounds rejection, undo/redo and restart recovery;
headless +/- and Enter routes, stale controls and boundary rejection, metadata
parity with another profile. Only these six new fields are enabled in this step.

Verification: all 83 focused Linux headless checks pass in
`tmp/server-client-verification/workspace-integer-controls/`: ten panel cases,
18 client authoring, 39 workbench metadata, seven authored records, two NWN
schema, six peer admission and the actual host case (five source/edit variants).
The door variant rejects 251, captures unchanged 0, saves 42, undoes/redoes after
switching capture fields, is forcibly terminated and recovers 42 on restart.
Whole-source comparison verifies preservation of every other native JSON leaf.

The integer panel test exercises +, Enter, out-of-range rejection, disabled lower
bound, stale publication rejection and unchanged local mutation epoch. Alternate
profile metadata retains a negative lower bound and rejects unknown destinations.
The queue helper handles the one active inspector gesture (a true UI singleton);
server transforms remain existing batches. Build and tests ran at -j2/headless
with approved loopback access. No user project, installation or GPU session was
touched. Final self-check: profile names/bounds stay in profile code, single
admission contract reused, explicit failure behavior, no performance claim.
Actual graphical gestures and separate Placeable restart runs remain unverified;
this does not complete broad property editing or the overall plan.

<a id="legacy-plot-checkbox-editing--end-to-end-contract-2026-11-12"></a>

## Plot checkbox editing — end-to-end contract (2026-11-12)

Tier 1 extension: profile declarations identify ItemStats/DoorState/PlaceableState
plot integer fields with desired range 0..1. Existing Details information records
add optional scalar schema/member/value columns; the installed toolset role maps
those columns to existing checkbox controls. This is typed field metadata, not
server-rendered UI. Other profiles supply their own fields. No new wire codec.

Common path: one checkbox gesture -> exact server capture -> compare displayed
before value -> generic batch assignment -> durable outcome -> refreshed view.
Existing root scope fences every capture, edit and history compensation. Client
history must include primitive changes and discard redo after changed edits.
Unsent gestures are dropped on publication/owner/connection change. Expected-value
mismatch is visible and never silently reapplied. Server desired bounds reject
out-of-range input atomically. Arrays retain the existing batch contract; this
control submits count=1. Cost: three extra bounded Details columns, one queued UI
gesture and one capture round trip per click; no native client write or new hot
lookup. Linux headless is the available validation platform; UI rendering and
Windows runtime remain unverified.

Reuse: existing profile metadata, BrowserAuthoring, PropsetAssignmentBatch,
ObjectHistory, inspector checkbox and native checkpoint/recovery. Modify those
integration points and their tests. Simplification removes bespoke Plot protocol
and direct native callbacks. Done requires actual-host toggle/undo/redo/recovery,
headless control route and stale input rejection; no broader scalar control claim.

Verification (2026-11-12): 82 focused checks pass: nine headless text/checkbox
panel cases, 18 client authoring cases, 39 workbench metadata cases, seven authored
records cases, two NWN declaration cases, six peer admission cases and the actual
host case (four runs: Area name, item name, item description, item Plot). Evidence
is in `workspace-scalar-controls-verified` for nonnetwork suites and
`workspace-scalar-network-final` for loopback suites, under
`tmp/server-client-verification/`. The initial sandbox denied local listeners;
the approved headless runner passed with loopback access. Initial five-column
binding-loader failures were fixed; rejected-run logs remain retained.

Actual host rejects Plot=2 without changing its captured value or history, then
accepts 0->1, undoes/redoes after changing inspector capture, survives forced
termination and recovers 1 while preserving all other JSON. The headless control
test queues the existing checkbox, captures its server target, submits only after
matching before value, rejects an old publication and verifies no local mutation.
Alternate-profile metadata and changed-capture rejection pass. Compilation used
-j2; no GPU, graphical session, installation or user project was touched.

Final self-check: declared integer bounds and live scope remain server-owned;
client navigation carries no authority; existing batch wire/persistence is reused.
Compensation grants coalesce server-owned effects into bounded field ranges, with
no per-element grant table. UI gesture is a singleton, edits remain batches.
No performance gain claimed. Graphical checkbox use and separate actual-host
Door/Placeable runs are unverified; broader integer/float/array controls and sparse
refresh remain unfinished. These results do not complete the overall plan.

<a id="legacy-scalar-inspector-editing--integer-admission-contract-2026-11-11"></a>

## Scalar inspector editing — integer admission contract (2026-11-11)

Tier 1 step within the full scalar inspector path. Patterns: core.replication
Assignment already declares profile-owned eligibility; PropsetAssignmentChanges
validates whole batches before native staging. NWN inspector boolean flags are
integer propset slots, so admitting the entire int32 domain would be incorrect.
Architecture decision: extend existing Assignment declarations with inclusive
integer bounds, compiled once alongside eligibility. Bounds are server-local,
not GUI or wire instructions. Existing unconstrained declarations keep full
int32 bounds. Non-integer fields reject nondefault integer bounds at compilation.

Input: <=4096 profile declarations, <=128 requested ranges and existing bounded
primitive columns; output: fully validated staged mutations or rejection with
context. Common edit is one scalar, arrays use the same range loop. Schema is
stable, values volatile; observed edit frequency is unknown. Native full-domain
expected values remain valid so malformed source values can be repaired; desired
values must satisfy bounds, including compensation. No silent clamps.

Cost on the native Linux server: flat rule metadata grows from one byte per
exported field to two int32 bounds plus eligibility (at most 4096 rows), and one
linear bounds pass over integer elements before existing staging. No performance
claim. Simplification: use existing profile declarations and admission, no new
callback, protocol, per-widget validator or lookup map. Owner handles remain the
existing native identity. C++ style follows adjacent batch validation.

Implementation map: core replication declaration/helper, smalls declaration
reader/validator, compiled PropsetBindings and assignment admission; tests cover
profile extraction, invalid declarations and atomic scalar/array rejection.
Done for admission requires valid endpoints, invalid desired values rejected
without native/version/effect publication, and default compatibility. This is
not completion of scalar editing: production scope admission, Details controls
and client compensation tracking still need connection and end-to-end proof.

Verification: `workspace-integer-bounds` passes 87 focused headless tests
(11 declaration/schema, 31 primitive assignments, 21 mixed assignments, 24 history).
The new range test verifies atomic native/version/effect preservation for invalid
values, both endpoints, malformed-source repair, sparse selection rejection and
rejection of an inverse restoring a forbidden value. Profile extraction survives
runtime replacement with bounds intact; reversed ranges and noninteger bounds
reject. Existing default-domain edits/history pass. Built focused target at -j2.
No UI or production host enabling in this step; scalar inspector connection is
still pending. Final self-check: existing bounded batch path and profile-owned
policy retained, no wire change, no performance claim, failures reject explicitly.

<a id="legacy-keep-the-text-inspector-open-after-a-save--tier-1-contract-2026-11-11"></a>

## Keep the text inspector open after a save — Tier 1 contract (2026-11-11)

Patterns & conventions: `client_application_browser.cpp` already retains and
rebinds the selected ObjectHandle across a same-resource server refresh;
`object_workbench_view.cpp` clears stale capture state and publishes new Details.
Architecture decision: retain the existing BrowserTextSelection as navigation
only, scoped by the same root/resource/generation rebind. Restore its declared
field and language only after new Details for the same owner arrive. Never carry
old text, row indices or edit permission into the replacement publication.

Input/output: one active inspector selection -> matching row in refreshed
Details -> fresh read/capture. This is a true UI singleton, not a batch data
transform. Common case is a save followed by one refresh; actual rates unmeasured.
Missing owner/field, invalid language or failed root rebind drops navigation;
resource/tab/connection release clears it. Existing capture rejects stale edits.
Cost: one bounded field-name copy per refresh and one linear scan of <=128 Details
rows on Linux client. No new network work beyond the existing capture/read path.
No performance claim. Simplification: reuse selection and root rebind; no retained
DOM, snapshot, permissions or new protocol. Handle use matches server identity.

Implementation: existing application state/lifecycle and workbench helper plus
headless panel tests. Done: restore language/field after row reorder, discard
stale values/permission, reject wrong owners/missing fields/invalid language,
and issue a new capture. Existing scene reload remains; sparse updates are later.
Graphical smoothness remains unverified; this change only preserves navigation.

Verification: `workspace-text-navigation` passes all eight headless
ClientReceivedTextPanel tests. The new case restores a reordered field and French
feminine/StrRef navigation, verifies old text/capture permission are discarded,
requests a fresh capture, and rejects wrong-owner, missing-field and invalid
language selections. Production caller retains navigation only during same-root
refresh and waits for successful root rebind and new Details. Client and tests
built with `-j2`; no graphical run or installation. Final self-check: no new wire
state, no copied authority, explicit drop behavior; actual rendered post-save
interaction remains unverified. Scene rebuild cost is unchanged.

<a id="legacy-description-and-map-note-editing--tier-1-contract-2026-11-11"></a>

## Description and map-note editing — Tier 1 contract (2026-11-11)

Patterns & conventions: `nwn1/authored_text.smalls:10` declares native text
assignments; its Details rows select existing localized-string controls.
Architecture decision: reuse those declarations and the exact-capture batch
mutation, journal and compensation path for five description fields and waypoint
map notes. No new C++ protocol, control, ownership or allocation scheme.

Input: existing profile TextRef slots on creatures, items, doors, placeables and
waypoints; output: authored translations/StrRefs, durable server records and
refreshed inspector values. Common case is one selected translation on blur;
actual user edit frequency is unmeasured. Schema is stable; values vary per edit.
Existing text byte/language bounds, peer scope and expected-value checks reject
invalid edits without publication. Module descriptions remain outside this scope.

Cost/platform: Linux native client/server, existing owner-thread admission and
SQLite durability; six additional schema entries, existing bounded batch work.
No latency improvement claimed. Simplification: reuse controls, transforms and
history; no per-widget wire messages. Handles remain necessary for server object
identity; no new hot-path lookup is introduced.

Implementation map/data flow: profile assignments and Details mapping -> existing
client capture/edit -> server validation/journal -> existing refresh and history.
Modify profile script and focused record/actual-host tests. Build existing targets,
then test record parity and real-host description edit/undo/redo/crash recovery.
Done requires source preservation and recovered values; graphical use remains
unverified. Failure of generic TextRef persistence blocks enabling these controls.

Verification: all 19 focused Linux headless cases pass in
`tmp/server-client-verification/workspace-description-final/`. All ten declared
text fields resolve and match existing read records; Details mapping retains all
11 owner types. Actual host exercises Area names, standalone names and item
descriptions, including undo/redo, forced termination, restart and full JSON
preservation outside the edited leaf. Client/server and focused tests built at
`-j2`. No graphical check or install performed. Final self-check: existing batch,
validation and lifetime contracts retained; no new protocol or unmeasured speed
claim. Other description types/map notes have binding/read parity coverage, not
separate end-to-end UI validation.

<a id="legacy-standalone-blueprint-root-authoring--implementation-contract-2026-11-11"></a>

## Standalone blueprint root authoring — implementation contract (2026-11-11)

Tier 2 extension of existing native authoring, not another editor/protocol.
Patterns & Conventions Found: catalog_blueprints retains exact root source bytes;
catalog_views owns standalone native graphs; workspace identities/checkpoints
currently require CAF instances; component/propset JSON stores standalone root
fields in the same object/propset sections used by CAF children. Standalone
inventory references are separate blueprint resources, not inline authored nodes.

Architecture Decision: extend existing source proof, retention, root identity,
checkpoint/recovery and text admission to native JSON standalone roots. Durable
root identity is the trusted relative file path with nil UUID; no UUID is assigned
to the root or its referenced inventory graph. Referenced children remain outside
this editing scope. CAF descendant identity behavior remains unchanged.

Batch contract: <=4 catalog roots per load and <=16 adopted documents under the
existing 16 MiB read/64 MiB resident bounds; capture/edits retain current protocol
limits. Source proof hashes the exact acquired root bytes before registration,
not a reread. Adoption compares a bounded reread to that proof. Checkpoint DOMs
own whole source documents but map only the standalone root's editable leaves;
references/unknown source fields remain preserved. Recovery reloads through the
same loaders, validates proof and replays existing compact operations before
readiness. All owner-thread borrows end before native release.

Implementation Map: catalog_views records standalone digests and honors retention
in release/accounting; workspace_identities/checkpoints accept supported JSON
blueprint roots without binding referenced descendants; workspace_authoring
selects the existing root profile, source proof and retention path;
workspace_recovery loads mixed area/standalone batches; transport text policy
accepts the exact live granted standalone root; client refresh reopens invalidated
standalone views. Existing text controls and history protocol are reused.

Data Flow: explicit browser open -> owned native root -> live root scope -> exact
text capture -> durable typed edit -> native/update publication -> client refresh;
checkpoint/clean shutdown -> source-preserving JSON, crash restart -> compact replay.
Common case is one selected root field; no authored document is downloaded to edit.
Out-of-range input rejects atomically under existing limits. Native referenced
children never gain grants or persistence bindings through their root.

Cost on Linux owner thread: one linear SHA-256 over each newly loaded blueprint
root; existing per-slot digest storage; existing whole-source checkpoint DOM and
bounded graph preflight on adoption. No per-frame native lookup or new threads.
Root-only persistence removes UUID stamping and descendant source matching for
blueprint references. No timing claim. Pointer borrows remain necessary for the
existing immutable DOM/native preparation interval; durable operations use paths
and field identities, not pointers.

Build Sequence / Done: implement complete loader-to-recovery path, CPU-build with
-j2, test source proof/retention and root checkpoint identity including referenced
inventory, then actual host root edit/undo/redo/shutdown/restart and recovery.
No legacy server GFF authoring, GUI/GPU run, install or user-project write.
ASSUMPTION: current standalone inspector already supplies profile-declared text
assignments — verify using its existing tests/metadata before enabling admission.
Unfinished coverage beyond root names stays in this plan, including inventory
editing, generic primitive controls, sparse updates and graphical acceptance.

<a id="legacy-standalone-blueprint-root-authoring--verification-2026-11-11"></a>

### Standalone blueprint root authoring — verification (2026-11-11)

Connected the complete existing path for native JSON standalone root names:
exact acquired-source digests, independent authoring retention, path-based root
identity, source-preserving checkpoint DOM, compact replay, live standalone scope
admission and normal-client invalidated-view reopening. Existing profile-declared
text assignments supply the controls; no per-blueprint edit wire type was added.
Nil-UUID durable targets now allow standalone types as well as Area roots;
resolution still checks the trusted document table and exact expected type.
The RNOP layout/version and SQLite schema are unchanged.

Referenced blueprint inventory remains separate: it receives no UUID stamp,
parent-root persistence binding or implicit edit grant. CAF descendants still
use their existing UUID mappings. A mixed identity test proves that Area UUID
bootstrap does not stamp a standalone root or its referenced inventory. Root
source proof is preserved on resident reuse; retained standalone roots survive
reader release and are evicted only after the authoring hold is released.

The actual-host test now covers both an Area and a standalone item. It captures,
edits, undoes and redoes through BrowserConnection, verifies native values, kills
only its temporary blueprint test server with SIGKILL before clean drain, then
restarts and reads the recovered value. Final JSON equality proves that only the
name changed: inventory references and an unrelated source marker are preserved.
Recovery now resets an empty blueprint cache before replacing resource services;
otherwise its stale resource generation prevented reopening after recovery.

153 final Linux checks pass: 18 identities, 41 catalog/preview, 34 checkpoint,
14 operation, 6 authoring-peer and 40 transport/startup cases. Each process runs
at most 25 cases with a 60-second timeout; transport/checkpoint cases run singly.
Client, server, workspace-target and workspace-transport binaries build with -j2.
Evidence: `tmp/server-client-verification/workspace-blueprint-final/`.
Earlier failures remain recorded, including the overly narrow root-type checks,
stale recovery cache generation and reference-node checkpoint count mismatch.

Self-check: existing batch contracts and byte/node limits remain in force;
standalone checkpoint mapping contains only its authored root, while native
reference-graph validation and full allocation accounting are retained. Error
paths reject before acceptance; dirty native roots remain held until drain.
No added threads, GUI payloads, invented live IDs, user-project writes, installation
or performance claims. The normal client refresh path compiles but has no new
GUI/GPU evidence. Actual authoring is directly proven for Area and item roots;
other profile-declared standalone name controls still need runtime/graphical
coverage. Catalog label refresh retains its existing policy; no sparse update or
complete collaborative editor acceptance is claimed.

<a id="legacy-undo-admission-independent-of-inspector-selection-2026-11-11"></a>

## Undo admission independent of inspector selection (2026-11-11)

Tier 1. Patterns & Conventions Found: `transport_gns.cpp` local-owner text policy
already checks full-handle membership against live granted Area subscriptions;
`WorkspaceAuthoring::history()` exposes immutable accepted field effects, while
`accept_workspace_intents` performs receipt lookup, epoch, conflict and schema
validation. Reuse these; no permissions originate from client history payloads.

Architecture Decision / Component Design: for local-owner text compensation only,
build a temporary exact text grant from the referenced entry belonging to the
already authenticated stream. Every effect owner must pass the existing live
scope check. Primitive effects are not enabled by this text policy. Missing,
expired, foreign or out-of-scope entries get empty grants and the normal correlated
server rejection. Previously committed receipt recovery remains available.
The connection's last inspector capture grant remains unchanged.

Input: one compensation reference and <=128 recorded text effects, all server
owned. Output: a borrowed exact grant for the duration of synchronous acceptance.
Stable history changes only on accepted operations; scope can change each request.
Cost: fixed 128-selector stack buffer and bounded linear scope checks on the
server owner thread per compensation, no new persistent state or heap allocation.
Singleton request admission wraps the existing batch acceptance; ObjectHandles
are required for full generational identity, not a new indirection table.

Implementation Map / Data Flow: transport process_intent -> local text policy ->
recorded effects + live scope -> existing acceptance. Simplification removes the
need to reopen a specific field or retain a growing union of inspector grants.
Build Sequence / Done: build server and transport tests with -j2; actual-host test
must reject undo while scope is invalid, then succeed after reopening the Area
even after a different field was captured, with exact values verified and redo
persisting across restart. Existing peer tests must retain revoked/cross-peer
rejection. No UI/protocol/storage-schema changes, installation or GPU runs.

<a id="legacy-undo-scope-admission--verification-2026-11-11"></a>

### Undo scope admission — verification (2026-11-11)

Implemented temporary compensation grants from server-owned history effects under
the existing local-owner text policy. The original authenticated stream, current
world/schema, full generational owner handles and live granted Area membership
remain required. A changed inspector field no longer revokes access to a previous
edit's inverse. Primitive history receives no implicit text-policy permission.
Explicit/manual-grant hosts retain their previous behavior, and connection field
grants are not expanded or persisted by compensation.

Seven Linux headless checks pass: the actual host edit/undo/redo/restart scenario
plus all six WorkspaceAuthoringPeer cases. The host test now first attempts undo
while its Area is invalidated and receives a correlated rejection, preserving the
client history cursor. After reopening it captures the different StrRef slot,
then successfully undoes the localized text, verifies the original value, redoes
and verifies native persistence on restart. Peer checks retain denied scope,
revocation and foreign-stream coverage. Server and transport-test builds pass.
Evidence: `tmp/server-client-verification/workspace-history-scope/`.

This supersedes the earlier limitation requiring the user to reopen the specific
editable field before undo. The Area must still be open and live. Current command
coverage: command.undo/command.redo now route confirmed text history through server
compensation; their retained historical ledger row is not the current behavior.
`python3 issues/server-editor-audit.py --check-ledger` confirms all 129 static
command IDs remain represented; that static check is not permission verification.
No GPU, installation, user-project writes or schema/protocol change. Full editor
coverage and graphical verification remain open. Self-check: fixed bound, owner
thread lifetime, no growing grant union, explicit fail-closed scope policy and
no unmeasured performance claim.

<a id="legacy-client-name-edit-undoredo--implementation-contract-2026-11-11"></a>

## Client name-edit undo/redo — implementation contract (2026-11-11)

Tier 1 integration within Tier 2 authoring. Patterns & Conventions Found:
`browser_authoring.cpp` owns exact pending intents and confirmed receipts;
`object_history.hpp` identifies an entry by stream/original request sequence and
its latest transition sequence/phase. `toolset_backend.cpp` registers existing
Ctrl+Z/Ctrl+Y commands. Reuse those commands and the existing compensation wire.

Architecture Decision: retain at most 128 metadata-only history selections for
confirmed changed text assignments in this client session. The server owns the
inverse values and validates conflicts/grants. No inverse documents, new wire
format or client journal. Inputs are the pending typed text batch and correlated
committed outcome; exact before/after differences determine whether the already
specified server history entry exists. Rejected/not-committed operations do not
move the cursor. No-op text assignments add no history. Explicit expired entries
are removed. New edits discard undone references via the existing intent batch.
This first UI integration covers the enabled text path, not primitive/spatial UI.

Component Design / Implementation Map: BrowserAuthoring retains a bounded vector
of history selections; submit_browser_history selects newest applied for undo or
oldest undone for redo and uses submit_browser_intent. Outcome processing stages
metadata before publication and changes transition only after commit. Commands
route to this helper for server workspaces; local workspaces retain their undo
path. Read-only server connections fail visibly when no editable stream exists.
World/schema changes clear native-lifetime history; exact pending receipt recovery
remains independent and must not recreate stale history after restart.

Data Flow: command -> idle stream + retained selection -> compensation -> server
admission/conflict check/durable outcome -> update history -> existing view refresh.
Frequency is explicit user gestures/receipts, not frames. Cost on Linux client:
<=128 small reference records, linear bounded scans/copies per receipt/gesture,
no retained edited strings. Server grants remain required; a closed scope or
changed field may reject undo. Errors retain cursor and display diagnostic.

Simplification: use one phase-tagged reference vector instead of inverse payloads
or local workspace undo closures. Singleton session command operates on existing
batch edit/compensation protocol. Build Sequence: implement session and commands,
run headless receipt/undo/no-op/rejection/restart tests and real-host compensation.
Done is usable existing command routes with server-confirmed undo/redo and no
cursor movement on rejection. Graphical keyboard interaction remains unverified.
No user-project writes, installation or GPU runs; builds use at most two jobs.

<a id="legacy-client-name-edit-undoredo--verification-2026-11-11"></a>

### Client name-edit undo/redo — verification (2026-11-11)

Existing `command.undo` / `command.redo` routes (Ctrl+Z/Ctrl+Y bindings) now send
server compensations for server workspaces and keep the existing local history
path for local workspaces. The command bus no longer blocks those two routes
solely because the workspace is server-owned; each handler explicitly chooses
the appropriate path. Unavailable/busy authoring rejects without local mutation.
Confirmed outcomes are also reported once in the existing shell output panel,
including failures when the text editor is closed.

Client history retains references only, capped at the server's 128-entry bound.
Committed text changes append references; undo/redo update transition/phase only
on committed replies. Rejections preserve the selection. No-op edits neither add
history nor discard redo. A changed edit carries undone references through the
existing discard batch. Explicit expiry removes named references; native epoch
changes clear local history without losing pending-outcome reconciliation.

All 56 selected Linux headless checks pass: 17 client authoring, 38 workbench
text, and one actual host subprocess scenario. The host scenario now reads back
the original area name after undo, redoes the change, cleanly shuts down and reads
the saved edited value after restart. Initial fixture failure and intermediate
passing results are retained; final evidence is
`tmp/server-client-verification/workspace-client-history-verified/`.
Client/browser-test/transport-test builds pass with -j2. No storage schema,
protocol format, inverse-document cache or new server permission was introduced.

Self-check / remaining boundaries: this is text history for the currently enabled
name controls, not full editor history. Server grants and a live scope are still
required; switching fields/closing scopes may require reopening the relevant
editable field before compensation. Expired history and conflicts remain server
rejections. Graphical shortcut/focus behavior and post-refresh editor reopening
have not been verified. Full coverage, sparse updates and the rest of the plan
remain open. Build-tree client updated; no install, commit, GPU or user-project
write was performed.

<a id="legacy-preserve-selection-across-accepted-edits--implementation-2026-11-11"></a>

## Preserve selection across accepted edits — implementation (2026-11-11)

Tier 1 within the authoring milestone. Patterns & Conventions Found:
`client_application_browser.cpp:144` releases invalidated Area scenes;
`browser_area_presentation.cpp` already validates full handles against received
membership and exposes captured selection intents. Reuse those checks and the
existing viewer selection API; no native lookup or new network messages.

Architecture Decision / data: retain one active viewport selection during a
same-resource refresh, then rebind it to the replacement publication. Input is
one full ObjectHandle plus the old world, catalog/service generation, session
path and catalog resource ID. Output is a current selection or no selection.
Ordinary frames do no restoration work. Changes occur on server invalidation;
tab changes, reconnects and removed objects discard the retained selection.
ASSUMPTION: preserving selection during the current full scene rebuild is useful
before sparse updates land — affects only client interaction, not admission.

Component Design / Implementation Map: extend browser_area_presentation's
selection helpers with a rebind operation; retain an optional existing
BrowserAreaSelection in ClientApplicationState; capture it before releasing an
invalidated scene and consume after replacement installation. This is a singleton
viewport event, using the existing batch-built scene. UI-thread ownership only.
The same-session checks and current received membership reject stale/foreign
handles. Scope grants and editing baselines are acquired again normally.

Data Flow: invalid installed root -> retain intent -> release old consumers ->
install replacement -> validate stable context and new membership -> restore
highlight -> normal inspector acquisition. Navigation/release clears intent.
Cost on Linux client: one optional selection record and its copied session path
per refresh, one existing linear membership lookup on restore, no per-frame
network work. Full scene rebuilding remains; no latency improvement is claimed.

Simplification: reuse the selection record and capture validation rather than
adding another identity mapping or restoring stale inspector data. Plan B for a
missing/changed object is the normal unselected view. Build Sequence: implement,
CPU-build client and scene tests with -j2, then run bounded headless selection
regressions. Done requires restored selection under a new subscription/sequence
and rejection after world, session, resource, service or membership changes.
Graphical behavior remains unverified; no GUI/GPU run or installation here.

<a id="legacy-selection-refresh--verification-2026-11-11"></a>

### Selection refresh — verification (2026-11-11)

Implemented in the existing presentation helpers and normal client Area path.
The retained intent is consumed only when the replacement subscription is live,
not merely installed/applying. New publication IDs are acquired; old inspector
values and edit captures are never carried forward. Tab/resource changes clear
the retained intent through normal release. Missing members produce no selection.

Both rollnw-client and rollnw_browser_scene_test build with -j2. All 45
BrowserAreaPresentations cases pass in two sequential batches (25 + 20), each
under a 60-second timeout. New cases prove rebinding across a changed sequence,
subscription and scene, waiting for applied acknowledgment, and rejecting changed
world/catalog/service/session/resource/path or absent membership. Existing tests
cover native-handle collisions and stale generational identities. The first run
exposed two obsolete legacy-GFF success fixtures: those now exercise native CAF
replacement/cancellation and explicit rejection of GFF/ARE inputs. No production
format policy changed. Evidence: `tmp/server-client-verification/workspace-selection-refresh-final/`;
initial failed evidence remains in `workspace-selection-refresh/`.

Self-check: bounded singleton UI intent, existing received-membership validation,
no identity allocator, native mutation, network protocol, new threads or per-frame
allocation added by restoration. No measured performance claim. Full Area reload,
editor-control reopening and graphical acceptance remain unresolved; selection
restoration alone does not satisfy sparse-update or full editing coverage gates.
The Linux build-tree client is updated; no installation or user-project writes.

<a id="legacy-resident-area-source-proof--implementation-contract-2026-11-11"></a>

## Resident area source proof — implementation contract (2026-11-11)

Tier 1 prerequisite within Tier 2 live authoring. Input is the existing batch
of at most four native CAF sources, with at most 16 MiB read per call and 64 MiB
resident source accounting; output is the same native handles plus exact-load
SHA-256 digests aligned with their authority slots. The common case reuses a
resident handle without reading its source. Sources may change outside the server;
size and modification time cannot prove that reread bytes match loaded objects.

Patterns and reuse: `catalog_views.cpp:166` already stages reads and publishes
registered roots atomically; `workspace_files.hpp` supplies `workspace_digest`.
Keep cold digests separate from allocation counters in `catalog_views.hpp`.
Hash newly loaded sources before native publication, move their digests into slots
on success, and clear on release or rollback. Existing resident loads preserve
the original proof. No new protocol or identity allocator is required.

Cost on the Linux owner thread: one linear hash of each newly loaded source,
64 string headers plus one hexadecimal digest per resident area, and no retained
source buffer beyond the existing load. No timing claim is made. Later first-edit
adoption must reread bounded source bytes and compare this proof before preparing
identities or checkpoint DOMs. This change alone does not enable adoption/writes.
UUIDs identify descendants within the trusted project-relative document path;
ObjectHandle continues to identify live objects.

Simplification: retain a digest instead of retaining up to 64 MiB of source
strings; reuse existing slot indices and hashing. No extra per-frame work.
Owner-thread lifetime is identical to the registered root. Existing batch limits,
error context and atomic output rules remain unchanged; hashing/allocation failure
must leave old roots/proofs intact and release any newly registered roots.

Implementation map and verification: modify `catalog_views.hpp/.cpp`, add tests
in `server_catalog_areas.cpp` for exact source proof, resident reuse despite source
replacement, release and failed-batch rollback. Build CPU targets with at most two
jobs, then run bounded headless catalog regressions. First-edit mismatch rejection,
authoring retention, durable acceptance and checkpoint publication remain separate
integration requirements. No GUI, installation, or user-project writes.
