> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-unsent-wheel-step-coalescing--verification"></a>

### Unsent wheel-step coalescing — verification

Matching orientation/scale steps now compose into the existing unsent draft's
desired value. The expected baseline, field/owner and capture request are
preserved. Changed field, scene lease or submitted intent reports busy rather
than replacing the earlier edit. No new queue, wire format or allocation for a
matching step. This supersedes the earlier blanket busy limitation only while a
draft remains unsent; steps after intent submission still require refresh.

Client build passed (`workspace-authoring/build-spatial-wheel-coalescing.log`).
All 29 BrowserAuthoringTest checks passed with exact XML names/counts/statuses
and no skips/failures verified, including refinement after capture request and
retention of the submitted digest/desired value on disconnect. Evidence:
`tmp/server-client-verification/workspace-spatial-wheel-coalescing/verification-manifest.json`.
Actual wheel events remain graphically unverified. No latency claim.

<a id="legacy-server-modifier-wheel-transforms--tier-1-integration-contract"></a>

### Server modifier-wheel transforms — Tier 1 integration contract

Input is the existing routed wheel action and installed server ViewObject for the
selected placed object. Output is one orientation or scale assignment in the
existing BrowserSpatialEdit queue. Preserve editor_input's current eligibility
and 15-degree/1.1-factor semantics, baseline expectations and scene lease. Reject
nonfinite/zero steps, nonpositive/overflow scale, stale scene and busy admission;
never consult native objects for an external handle. Unsupported structural
encounter/sound actions report unavailable and do not enter the local path.

Reuse pointer routing, source snapshot, selection lease and captured spatial
versions. No additional wire format or editor controls. Cost is a linear source
lookup and one row allocation per accepted wheel event on the client CPU; no
performance claim. Common case uses the existing orientation/scale math. While a
move is in flight, further steps report busy rather than overwrite that gesture.
Done: client build, spatial controller orientation/scale regression and production
spatial checks; graphical wheel input remains an explicit unverified gate.

<a id="legacy-server-modifier-wheel-transforms--implementation-evidence"></a>

### Server modifier-wheel transforms — implementation evidence

The existing wheel route now reads external viewer selection and sends rotation
and scaling through BrowserSpatialEdit with the source snapshot's orientation or
scale as the expected value. Exact capture versions and the existing scene lease
control admission. Busy edits are retained; an additional wheel event cannot
clear the draft's lease. Encounter spawn-point rotation and sound radius do not
fall through to native editing and remain explicitly unavailable. Existing local
commands are unchanged. The client builds successfully at `-j2`.

All 38 headless checks pass: 28 client-authoring cases (including independent
orientation/scale capture versions), the real-host movement/restart case, and
nine peer admission cases. Exact names/counts/statuses and no skips/failures were
verified in `tmp/server-client-verification/workspace-spatial-wheel/verification-manifest.json`.
Build logs: `workspace-authoring/build-spatial-wheel.log` and
`workspace-authoring/build-spatial-wheel-final.log`. Wheel input and appearance
changes still need graphical acceptance; this pass makes no latency or GPU claim.
Further steps while an edit is in flight report busy; coalescing rapid wheel
steps remains an explicit interaction limitation.

<a id="legacy-production-spatial-restart--tier-1-verification-contract"></a>

### Production spatial restart — Tier 1 verification contract

Extend WorkspaceStartup's real headless host fixture with a native CAF containing
one placed waypoint. Input is three successive connections: move then forced
termination, recovered move then clean shutdown, then capture-only verification.
Use normal area discovery/open/applied handshake and BrowserAuthoring spatial
capture/intent batches of size one; no injected grants or subscriptions. Verify
captured positions before/after restarts and committed outcomes. All project and
cache writes belong to temporary fixtures; no GUI. Cost is three serial host
startups, bounded by existing timeout runner. Reuse removes a separate harness.
This tests production admission, identity bootstrap, compact recovery and clean
checkpoint persistence together; Windows process execution remains unverified.

<a id="legacy-production-spatial-restart--verification"></a>

### Production spatial restart — verification

`WorkspaceStartup.ActualHostSpatialMovesRecoverAfterCrashAndCleanShutdown`
passes against the actual host executable and normal browser handshake. It
captures a placed waypoint from an acknowledged area, commits a position edit,
forces termination, asserts the CAF still has the original position, then verifies
the recovered view and capture contain the committed position. A second move is
committed and cleanly shut down; both the CAF and a third connection show that
position. No injected grants, fake subscription renewal or client native replica.

The new scenario plus all nine WorkspaceAuthoringPeer checks pass (10 total),
with exact XML names/counts/run status and no skips/failures verified. Evidence:
`tmp/server-client-verification/workspace-spatial-production-final/verification-manifest.json`.
Build `workspace-authoring/build-spatial-host-disk.log` completed at `-j2`;
existing unrelated null-dereference warnings in the older parameterized test
remain. Linux CPU/headless only; graphical drag and Windows execution remain
unverified. Temporary fixtures only. This establishes production compact move
recovery and clean-shutdown drain; it does not close broader editing or sparse
scene-update requirements.

<a id="legacy-external-scene-movement-preview--tier-1-verification-contract"></a>

### External-scene movement preview — Tier 1 verification contract

Input is an installed, acknowledged server area with one model-backed door and
one waypoint marker, neither backed by native objects. A two-row spatial batch
moves both render consumers; restoring the original rows must restore model and
marker geometry while leaving the server snapshot unchanged. The existing
BrowserAreaPresentations CPU fixture supplies assets, wire round trips and scene
leases. This adds no production machinery. Cost is one bounded test scene on
Linux CPU. Test scene-generation invalidation as well as normal rollback; no GPU
or pointer-event coverage is claimed. This closes the external-identity preview
evidence gap before expanding viewport authoring.

<a id="legacy-external-scene-movement-preview--verification"></a>

### External-scene movement preview — verification

The new `SpatialPreviewAndRollbackPreserveServerSnapshotWithoutNativeObjects`
check passes with a CPU-only dummy model and waypoint marker. It verifies both
rows move, model roots and marker geometry restore, the received snapshot stays
unchanged, no native objects are created, the lease survives previews, and scene
release invalidates it. All 49 BrowserAreaPresentations checks passed in batches
of at most 25, with exact XML names/statuses and no skips/failures checked.
Evidence: `tmp/server-client-verification/workspace-spatial-preview-cpu/verification-manifest.json`;
build: `workspace-authoring/build-spatial-preview-cpu.log`. Earlier test-fixture
failures (nonexistent accessor, invalid empty model-range offset, and attempted
mesh upload without a graphics context) were corrected; they are not passing
evidence. GPU mesh rendering and complete pointer-event acceptance remain open.

<a id="legacy-server-viewport-movement--implementation-evidence"></a>

### Server viewport movement — implementation evidence

The application pointer wrappers now capture placed ObjectHandles and transforms
from the installed server scene, preview through the renderer spatial batch API,
and enqueue position assignments on release. Workbench capture is suspended while
this gesture/draft owns the authoring path. Release restores the original preview;
accepted edits use the existing authoritative resource refresh. Scene/tab release
cancels unsent drafts, and current scene leases are rechecked before capture and
submission. Existing pending edits cannot be overwritten by release.

Linux client and browser test targets build successfully with `-j2`. All 75
headless checks passed (27 BrowserAuthoringTest, 48 BrowserAreaPresentations),
with exact XML test names/counts, run status and no skips/failures verified:
`tmp/server-client-verification/workspace-spatial-viewport/verification-manifest.json`.
These cover the reused admission and scene-lifetime components, not simulated
SDL/RmlUi drag events. Graphical pointer acceptance, GPU and Windows runtime
checks remain unverified. No GUI launched, installed files changed, or user
project data written. Door snapping, navigation constraints, rotation/scale
controls and sparse authoritative scene deltas remain outstanding. The full
server-client plan remains active.

<a id="legacy-boolean-field-domains--tier-1-implementation-contract"></a>

## Boolean field domains — Tier 1 implementation contract

Patterns and scope: `types.cpp::set_field_edit_metadata` is shared by both
TypeTable construction paths; profile synthesis and describe_edit_fields consume
its FieldDef values. Bare edit annotations currently leave bool at int32 bounds.
Input is resolved field types plus static annotations; output is existing
Runtime-owned FieldDef metadata. Boolean values have only false/true; no observed
value-frequency assumption is needed. Type metadata changes only at compilation.

Transform: resolve aliases/newtypes and fixed-array element types, derive bool
bounds 0..1, then retain existing annotation extraction and compiler diagnostics.
Integers retain int32 defaults or explicit bounds. Invalid annotations still fail
compilation. No eligibility default switch or persisted field migration here.
Reuse the existing helper and flat field layout; no additional abstraction,
allocation, or hot-path reflection. Cost on Linux/Windows CPU is type-chain lookup
per compiled field; performance is not a target or measured claim.

Done: compiler tests cover scalar/newtype/fixed-array boolean domains and bare
integer defaults through both construction paths; selected-profile synthesis and
native inspector reflection agree. Build at -j2 and run focused headless tests.

Verification: boolean-domain compiler, synthesis, assignment-schema and NWN-schema
suites passed 31 test executions (overlapping suite filters), CPU/headless Linux.
Both build targets passed at -j2. Evidence:
`tmp/server-client-verification/workspace-bool-domains/verification-manifest.json`.
Server binding compilation accepts bool 0..1 and rejects 0..2; existing default
sentinels remain accepted for legacy declaration hooks. Windows runtime unverified.

<a id="legacy-assignment-bindings-independent-of-read-projections--tier-1-contract"></a>

### Assignment bindings independent of read projections — Tier 1 contract

Observed: declare_propset_views builds storage bindings only from read-view fields,
then rejects assignments absent from those exports. Input is bounded profile view
and assignment batches; output is one Runtime-generation-bound field table plus
independent view audience and assignment rules. The common case overlaps both;
assignment-only fields must receive no view membership or audience implicitly.

Reuse the existing sorted export table: validate read duplicates/limits, append
missing assignment fields using searches of the sorted read prefix, sort once,
then compile bindings and view rows as before. Keep explicit read-array limits.
Cost on Linux/Windows CPU: O(A log R + (A+R) log(A+R)) bootstrap work and at most
4096 unique field rows; no per-edit scan or new persistent representation.
Invalid names/types/caps reject before publishing. Test assignment-only fields,
zero-view declarations, preserved explicit audiences, and atomic failure.
This removes the read-export prerequisite; it does not yet flip schema defaults
or infer toolset layout. No performance claim or new generic layer is needed.

Verification: assignment-schema (16), NWN-schema (4), primitive-assignment (31)
tests passed: 51 CPU/headless Linux executions. Evidence:
`tmp/server-client-verification/workspace-assignment-views-final/verification-manifest.json`.
The first run exposed an obsolete fixture that treated an unexposed existing
field as invalid; it now uses a missing field to preserve the atomicity assertion.
Assignment-only bindings have no view membership/audience, and zero-view assignment
declarations compile. Existing overlapping fields retain their read limits.
Build passed at -j2; diff whitespace checks passed; Windows runtime unverified.
Self-check: existing batch APIs/layout reused, 4096 combined-field cap enforced,
invalid inputs preserve prior bindings, no per-edit work or UI exposure added.
Full default schema assignment and transient/durable separation remain pending.

<a id="legacy-explicit-read-views--tier-1-removal-contract"></a>

### Explicit read views — Tier 1 removal contract

Observed transport: capture requests receive owner-scoped authoring grants and use
assignment bindings independently of view membership. NWN Details already receives
explicit authored_object_details_v2 records; its automatic 65-field raw projection
is not the assignment authority. Remove core.replication.View.include_assignments
and its Runtime expansion, leaving explicit view.fields as the only raw selection.
Input remains bounded profile read-view declarations; output excludes any implicit
assignment rows. Existing owner grants and capture requests are unchanged.

This removes one script flag and the expansion pass, without introducing a second
list of editable fields. Cost: no added storage or per-edit work; no timing claim.
Build selected Runtime/server/client test dependencies and verify selected-profile
views, NWN declarations, authored records, and actual-host item edit/undo/restart.
An editing regression is evidence that a consumer still relies on the removed
coupling and must be repaired before considering this step complete.

Verification: removed include_assignments from core View, Runtime expansion and
NWN declaration; no source/test references remain. Selected-profile synthesis (9),
NWN schema (4), authored records (12), workbench (40), actual-host Additional Cost
edit/undo/redo/SIGKILL recovery (1): 66 passing CPU/headless Linux executions.
Evidence manifests under `tmp/server-client-verification/`:
`workspace-explicit-read-views`, `workspace-explicit-read-workbench`,
`workspace-explicit-read-host-final`.

The first host run exposed a test-only field-ID reconstruction from read declarations;
it now includes the assignment declarations just like the production server. The
workbench parity fixture was updated for the same contract. No production consumer
needed a new projection. Builds at -j2 and whitespace checks passed. Windows and
interactive GUI unverified. The selected profile's explicit view fields now solely
control raw read projection; assignment support cannot implicitly enlarge it.

<a id="legacy-type-derived-assignment-support--tier-2-implementation-contract"></a>

### Type-derived assignment support — Tier 2 implementation contract

Resolved propset fields (selected profile only, including transient schemas) are
input; compiled scalar/fixed-array primitive and TextRef assignment definitions
are output. FieldDef eligibility now denotes supported native assignment shape,
not an annotation permission. Primitive type chains determine defaults; optional
integer bounds narrow them. Unknown/unsupported types remain rejected by the
mutation contract until their structural/string operations are implemented.
Runtime owns field metadata; callers own declaration vectors; generation checks,
4096 fields and 1-MiB metadata budgets remain. UI fields remain explicitly chosen.

Legacy fixture hooks may override reflected destinations; validate their own
rows first, retain their declared bounds/aliases, and omit duplicate reflected
slots. Sorted flat destination pairs support bootstrap lookups; no hot-path
reflection or pointer ownership is added. Cost is O(F log H + F log F) bootstrap
work plus bounded flat hook keys; there is no latency claim.

Transient policy evidence: WorkspaceOperations::SerializerFields rejects transient
and serializer-omitted propsets before a durable operation can be published;
CaptureRejectsSerializerOmittedPropsetsWithoutChangingOutput covers native prepare
success followed by durable rejection. Generic assignment remains separate.
Verify compiler metadata, synthetic-profile default/override behavior, transient
reflection, real NWN schema volume, native and durable mutation, existing Details
records/workbench controls and actual-host edit/undo/restart. Unsupported shapes
must not be advertised as implemented. Preserve existing integer constraints.

Verification: default supported assignment shapes now derive from resolved types,
including transient propsets. Bare [[edit]] markers removed from NWN propsets;
explicit integer bounds retained. Default integer domain is int32; bool is 0..1.
Selected-profile declarations remain isolated from unrelated/imported schemas.
Legacy hooks override their matching destinations without duplicating reflected
slots; duplicate rows within hooks still reject. Temporary hook keys own strings
so declaration-vector reallocation cannot invalidate bootstrap lookups. Their
additional temporary storage is bounded by hook count and identifier budgets;
lookup construction adds O(H log H) work to the contract above.

Observed NWN inventory: 17 propsets, 364 fields, 91 transient fields; 277 primitive
assignments plus 9 TextRefs, 4 intrinsic text destinations, 13 text sources and
24 record exports. FieldDef remains 32 bytes. These are supported-shape counts,
not a claim that every structural or string field has a mutation implementation.
No additional raw read fields are projected by default.

Builds passed at -j2 for client, server and test targets. 176 focused headless
Linux test executions passed (compiler, profile synthesis, schema inventory, text
sources, authored records, primitive/mixed assignments, history, durable operations,
workbench); actual-host Additional Cost edit/undo/redo/SIGKILL recovery also passed.
Evidence manifests: `tmp/server-client-verification/workspace-default-fields-final/verification-manifest.json`
and `tmp/server-client-verification/workspace-default-fields-host/verification-manifest.json`.
Initial failures were stale opt-in fixture expectations (counts, unannotated
eligibility and hook collisions); updated tests retain missing-field, duplicate-
hook, type/domain, atomicity and generation rejection checks. Transient native
preparation followed by durable rejection is covered by WorkspaceOperations.
Windows and interactive GUI remain unverified; no timing improvement is claimed.

Remaining within this design: implement unsupported string/ResRef/structural-array
mutation shapes and migrate boolean-as-int profile fields with JSON/journal
compatibility. Default type support is not a grant and does not bypass domain or
coordinated-operation validation. Full editing coverage remains incomplete.

<a id="legacy-native-boolean-controls--tier-1-implementation-contract"></a>

### Native boolean controls — Tier 1 implementation contract

Observed: propset mutations and wire columns support bool, but workbench_text.cpp
requires integer primitive metadata and advance_browser_integer_edit always writes
the integer column. Existing checkbox controls already produce UI values 0/1.
Input: explicit Details rows plus one captured selected field (scalar or fixed
array element). Output: the existing WorkspaceIntent preserving field/version and
writing the captured primitive's column. No wire format or profile-name logic.

Accept native bool only with boolean control and 0..1 bounds; reject inappropriate
integer editors, invalid boolean values, changed captures and mismatched columns.
Use the existing count-one batch path and authoritative captured type. State and
pending-intent ownership remain unchanged. CPU cost is one type branch per gesture;
no new metadata or allocations beyond the existing owned intent copy.
Verify alternate-profile boolean presentation, preserved output on invalid rows,
boolean scalar/array gestures, invalid desired values and existing integer edits.

Lootable migration remains separate: current JSON uses integer 0/1 and primitive
journal descriptors retain integer type chains. A declaration-only bool change
would break those inputs; generic JSON ingestion remains strict. Profile-owned
conversion/recovery design must cover both before changing the NWN field.

Verification: native bool scalar/fixed-array Details rows now use the existing
checkbox control. Captured boolean fields submit into expected/desired boolean
columns, preserving target, selected element and version; integer gestures retain
their existing column. Invalid bool domains, values outside 0/1 and changed captures
reject before intent submission. No new protocol message, widget or profile name.
65 CPU/headless Linux checks passed (24 authoring, 41 workbench), client and browser
test builds passed at -j2, whitespace check passed. Evidence:
`tmp/server-client-verification/workspace-native-bool-controls/verification-manifest.json`.
Interactive GUI and Windows runtime not exercised. Lootable remains integer until
profile JSON and durable-history conversion is designed and implemented; no user
project data or stored history was modified.

<a id="legacy-spatial-assignment-admission--tier-1-integration-contract"></a>

### Spatial assignment admission — Tier 1 integration contract

Input: <=48 position/orientation/scale rows plus exact sorted host spatial grants,
versions and before/after vec3 values, sharing <=16 owners with primitive/text
batches. Output: one mixed prepared native token, changed spatial effects and
reserved sparse ledger updates. Owner-thread publication is atomic across all
native partitions and counters; discard or failure preserves values/versions.
Reuse PreparedObjectFields and ObjectFieldVersions; no new identity or transport.

Validate grants before capture, require current slot versions, finite coordinates
and strictly positive scale. Compare float bits so signed-zero changes match native
CAS semantics. Missing version is 1; changed slots increment to INT64_MAX, no-ops
retain versions. Text+spatial retained counters share the 100000 limit. Stage sorted
insertions and reserve capacity before publication; cold ledger merge costs O(V)
when new slots are introduced, retained-slot updates cost O(S log V) preparation
and O(S) counter publication, S<=48. No performance claim.

Spatial wire admission, history packing and durable operations remain explicitly
rejected until their formats and placement rules integrate. Test exact grants,
version conflict/exhaustion, no-op/signed-zero, invalid values, mixed atomicity,
and rejected unsupported history export. This gate does not enable client dragging.

Verification: exact spatial grants now admit <=48 rows into the existing mixed
native preparation/apply paths. Changed slots produce owned before/after effects
and version increments; no-ops retain counters. Sparse ledger insertion/update is
reserved before publication. Mixed text+position writes publish atomically.
Tests cover denied grants, stale versions, NaN, changed native receivers, moved
tokens, signed-zero effects, INT64_MAX no-op/exhaustion, shared 100000-row capacity,
and merging new rows between tracked slots. Unsupported spatial history/durable
packing explicitly rejects and preserves output; wire admission remains gated.

140 CPU/headless Linux test executions passed: 32 assignments, 27 history,
17 durable operations, 32 adapters, 32 mixed native fields. Client, server and
workspace targets built at -j2. Evidence:
`tmp/server-client-verification/workspace-spatial-admission-final/verification-manifest.json`
and `workspace-authoring/build-spatial-admission-final.log` under the same root.
Whitespace checks passed; Windows and interactive movement remain unverified.
This proves native server admission only, not connected move/rotate/scale UX.
Next: spatial inverse/history and durable descriptors/recovery, then versioned
transport, placement/door/encounter semantics and client gesture integration.

<a id="legacy-spatial-effect-reversal--tier-1-integration-contract"></a>

### Spatial effect reversal — Tier 1 integration contract

Input: accepted spatial effects (<=48 unique valid slots, consecutive versions,
finite before/after vectors, positive scale), combined with existing text/primitive
effects for <=16 owners. Output: owned forward/reverse ObjectAssignmentBatch,
retaining order and exact float bits; inverse expects the accepted after-version
and after-value. Metadata-only transform: no native lookup, writes or permissions.
Admission remains responsible for current grants/live owners/version/value CAS.

Reuse batch effect packing and owner bounds. Validate shape, duplicate targets,
float domains and actual bitwise change before publishing output. Cost is bounded
O(S squared) duplicate checking for S<=48 plus linear copies, existing small fixed
scratch buffers and one output vector; no performance claim. Native prepare/apply
remains the only mutation path. Add an explicit workspace durable-capture rejection
before lifting the packing guard, so new spatial effects cannot be silently dropped.
Verify exact-bit forward/reverse, inverse application and redo, bad versions,
duplicates, nonfinite values, invalid slots, no-op effects and unchanged failure
output. Personal history integration follows using this checked transform.

Verification: spatial effects now pack forward and inverse batches with exact
float bits and recorded before/after guards. Inverse apply followed by inverse-of-
inverse redo passes; stale versions reject. Malformed versions, no-op effects,
nonfinite values, zero scale, invalid slots/owners, duplicates and oversize batches
reject atomically. Durable operation capture has its own explicit spatial gate,
so lifting the generic effect-packing gate cannot discard spatial changes.
110 CPU/headless Linux tests passed: 34 assignments, 27 history regressions,
17 operations, 32 adapters. Build passed at -j2 after correcting an explicit
ObjectHandle initializer in a new test; whitespace checks passed. Evidence:
`tmp/server-client-verification/workspace-spatial-inverses/verification-manifest.json`.
Personal-history spatial guards/rebases, durable persistence, connected transport
and interactive gestures remain incomplete. Windows runtime remains unverified.

<a id="legacy-personal-spatial-history--tier-1-integration-contract"></a>

### Personal spatial history — Tier 1 integration contract

Input: existing admitted spatial batches and exact grants (<=48 slots, shared
16 owners) plus a registered personal stream/request or compensation selection.
Output: atomic native effects, per-slot undo guards, sorted slot indices and
same-stream guard patches. ObjectHandles remain live identity. Lifetime and
exclusive owner-thread publication rules match existing history partitions.

Reuse checked spatial inverse packing and history merge transforms. Track spatial
owners for expiry and charge effects/guards/indices against existing history memory
caps. Rebase only matching slots within the requesting stream when versions and
restored float bits match; foreign edits never rebase guards. Revoked grants,
changed values/versions and invalid selections reject without advancing history.
Costs: <=48 guard/index rows per entry and sorted matching within the existing
128-entry stream cap; no unbounded retention or performance claim. No wire changes.

Guard durable history encoding/retirement explicitly while its format lacks this
partition. Verify same-stream chained undo/redo, disjoint slots across peers,
same-slot conflicts, revocation, owner expiry and borrowed change metadata.

Verification (2026-11-13): 113 CPU/headless Linux checks pass: history 30,
assignments 34, operations 17, durable adapters 32. Spatial history covers chained
undo/redo with signed-zero preservation, independent peer position/orientation
slots, foreign overwrite and change-away-and-back conflicts, revoked grants,
owner expiry and exposed guards. Unsupported durable capture and retirement
reject without publishing partial output. Evidence:
`tmp/server-client-verification/workspace-spatial-history-final/verification-manifest.json`.
The focused target and client/server applications build at -j2 (application log:
`tmp/server-client-verification/workspace-authoring/build-spatial-history-apps.log`).
Spatial durable operation/history encoding,
restart replay, connected gestures and graphical acceptance remain open. No
performance or Windows runtime claim.

<a id="legacy-durable-spatial-rows--tier-1-codec-contract"></a>

### Durable spatial rows — Tier 1 codec contract

Reuse RNOP's owned path/UUID table, bounded binary Writer/Reader and transactional
batch publication. Input is <=8 durable records, each <=16 owners and <=48 unique
spatial slots. Output is RNOP v3: existing v2 sections (string count may be zero),
then a nonempty spatial count and 29-byte rows (u32 owner index, u8 field,
three before f32 values and three after f32 values). Preserve v1/v2 bytes.
Position/orientation must be finite; scale must additionally be positive on both
sides. Reject unknown fields, invalid owners, duplicates, no-ops, oversized counts
and malformed/truncated bytes without changing output. Signed zero is meaningful.

Linux/Windows CPU cost: bounded row scans, <=1128 pair comparisons for uniqueness,
29 bytes per spatial row plus count and existing envelope; existing 4 MiB record
and 32 MiB batch budgets apply. No new identity or descriptor table, no measured
performance claim. Runtime values vary per gesture; schema/field tags are stable.
ASSUMPTION: the existing native spatial enum remains append-only — affects v3 tags.
Capture/replay/checkpoint/history admission remains explicitly gated until each
consumer implements spatial rows. No silent omission is permitted.

Done: spatial-only and mixed records roundtrip exact bits; old records retain
versions; invalid rows, truncation and late batch failures preserve outputs.
Build -j2 and run operation/adapter regressions before enabling any durable edits.

Verification: focused target build passed at -j2; 116 CPU/headless Linux checks
passed (19 operations, 32 adapters, 30 history, 35 checkpoint regressions).
Evidence: `tmp/server-client-verification/workspace-spatial-codec/verification-manifest.json`.
Spatial v3 roundtrips spatial-only/mixed records and signed-zero bits; malformed
rows and truncations preserve outputs. Existing v1/v2 suites pass. Native capture,
replay and checkpoint consumers explicitly reject spatial operations pending
integration; this is a codec prerequisite, not durable movement acceptance.
Windows and graphical checks remain unverified.

<a id="legacy-spatial-capture-replay-and-checkpoint-integration--tier-1-contract"></a>

### Spatial capture, replay and checkpoint integration — Tier 1 contract

Observed native serialization: ObjectComponentSystem emits instance position and
orientation in components.location and optional components.scale. Reuse stable
path/UUID owner binding, exact-bit assignment CAS, and prepared JSON field updates.
Input: validated <=48 spatial rows across <=16 owners. Output: durable RNOP rows,
prepared native replay, and disjoint JSON replacements owned until publication.
Keep owner-thread/service-generation fences and existing memory/event budgets.

Capture retains values and stable identities, replay resolves current handles and
current slot versions while retaining recorded expected values. Checkpoints batch
capture native slots, compare before (or after for replay overlay) exactly, then
replace only selected three-number arrays. Require existing components/location
objects, preserving extensions and area identity. Invalid/missing targets, source
shape, expectations or budgets reject atomically. History admission stays gated
until spatial guards and inverses have a durable history representation.

Cost on Linux/Windows CPU: bounded slot/version lookups and <=48 small JSON arrays;
no whole-file serialization in preparation, no added persistent identity table.
Common case is a single position/orientation edit; it uses the same batch path.
No performance claim. Verify restart with new handles, signed-zero fidelity,
repeat-replay conflicts, source preservation and live/cold checkpoint parity.

Verification: 152 CPU/headless Linux checks pass: operations 20, checkpoints 36,
assignments 34, adapters 32 and history 30. The focused target builds at -j2.
Evidence: `tmp/server-client-verification/workspace-spatial-replay/verification-manifest.json`.
A spatial batch captures into RNOP, rebinds UUIDs after service restart with new
handles and reordered objects, replays exact vectors, rejects repeated replay,
and preserves signed zero and scale through JSON reload. Live checkpoint
preparation preserves sources until publication, rejects a late expectation
failure without losing its prior token, and matches post-replay overlay output.
This supersedes the preceding codec-only capture/replay/checkpoint gates.
Durable personal history remains gated; client movement and graphical/Windows
acceptance remain open. No performance measurement or claim.

<a id="legacy-durable-spatial-history--tier-1-contract"></a>

### Durable spatial history — Tier 1 contract

Reuse existing bounded RNHS metadata/RNHI inverse envelopes and WorkspaceStore's
opaque expected-metadata comparison. Input is prepared history effects/guards,
<=48 spatial slots in original operation order, and existing stable RNOP owners.
Output owns versioned bytes; no live handles or pointers enter durable rows.
RNHS v3 adds u32 spatial count at offset 80 (84-byte header); RNHI v3 includes
string count then spatial count at offsets 24/28 (32-byte header). Append spatial
guards/before-versions after existing columns. Empty-spatial entries keep v1/v2
bytes. All rebase offsets use the selected entry's actual header size.

Reject mismatched effect/guard counts and retain 1 MiB metadata, 32 MiB inverse,
64 MiB preparation budgets. Reuse existing row ordering and stream matching;
no new state machine or identity mapping. Linux/Windows CPU cost is linear in
bounded encoded columns, with <=384 additional guard bytes plus header per
spatial entry. No performance claim. Done: exact v3 counts/bytes, embedded RNOP,
chained compensation rebases, retirement metadata and unchanged v1/v2 regressions.

Verification: 120 CPU/headless Linux checks pass: adapters 34, history 30,
operations 20 and checkpoints 36. The focused target builds at -j2.
Evidence: `tmp/server-client-verification/workspace-spatial-durable-history/verification-manifest.json`.
Spatial RNHS/RNHI v3 counts, embedded RNOP and exact guards are checked. Mixed
primitive/localized/StrRef/string/spatial compensation checks every shifted guard
and before-version offset. Chained undo and retirement retain exact expected
metadata. Existing v1/v2 regressions pass. This removes the durable history
encoding gate; connected wire intents, spatial grants, journal acceptance through
the production command path and viewport gestures remain open. Windows/graphical
runtime checks remain unverified; no performance claim.

<a id="legacy-spatial-capture-and-intent-messages--tier-1-contract"></a>

### Spatial capture and intent messages — Tier 1 contract

Extend existing RNWQ/RNWC/RNWI codecs, preserving v1/v2 bytes and canonical retry
identities. v3 query rows are u64 ObjectHandle/u8 spatial field; v3 assignment
rows add u64 version and six exact f32 values. Each section has u32 count and
<=48 unique slots, sharing the existing 16-owner and 64 KiB message caps.
Assignment v3 retains the string count, even when zero; compensations stay v1.
Capture baselines require equal before/after bits. Finite vectors and positive
scale are mandatory; malformed types, counts, owners and duplicate slots reject
atomically. Untrusted messages never establish grants.

Input varies per gesture; field tags and layout are stable. Reuse existing batch
codecs, receipt hashing and bounded owner table. Linux/Windows CPU cost: bounded
validation/encoding, 41 bytes per assignment row or 9 per query row plus count;
no additional native lookup during codec work. No performance claim. Verify exact
roundtrip/identity, malformed/truncated frames, unchanged legacy identities and
no ignored spatial query columns while production grants remain unimplemented.

Verification: focused test target and nw-server-gns build at -j2; 119 headless
Linux checks pass (35 adapters/codecs, 34 assignments, 30 history, 20 operations).
Evidence: `tmp/server-client-verification/workspace-spatial-intents-final/verification-manifest.json`.
All three v3 frames preserve spatial rows and exact float bits. Intent identity
changes with signed-zero differences; existing legacy digest fixtures pass.
Every prefix truncation of the new intent/query/reply examples preserves output;
invalid selectors, duplicate slots and combined owner overflow reject. Transport
explicitly denies spatial queries pending grants rather than ignoring columns;
this branch is build-checked, not yet exercised in a connected runtime test.
Production spatial grants, journal acceptance and viewport gestures remain open.

<a id="legacy-spatial-authoring-coordinator--tier-1-contract"></a>

### Spatial authoring coordinator — Tier 1 contract

Reuse WorkspaceAuthoring's prepared history/checkpoint/SQLite publication sequence.
The trusted host grant gains a borrowed span of exact ObjectSpatialTargets; capture
accepts a bounded spatial request span and forwards both separately. Mutation and
compensation use current grants, never grants inferred from supplied values.
Input is <=8 intents, each <=48 spatial slots/16 owners; common single-object moves
use the same batch path. Output is durable receipt plus native/history/source
publication, or existing explicit conflict/rejection/unavailable behavior.

Include spatial effect owners in the existing sorted unique owner batch so source
adoption, UUID bootstrap, memory reservations and dirty-document tracking apply.
Cost on Linux/Windows CPU is <=48 additional owner rows and existing bounded sort;
no new persistence layer or whole-file write in commit. Grant spans live through
the owner-thread call only. Test wire-decoded intent acceptance, exact retries,
undo/redo, revoked grants, SQL rollback and checkpoint content. Connected peer
scope derivation and viewport gestures remain subsequent integration steps.

Verification: 25 Linux headless checks pass: authoring coordinator 16, connected
peer 7, connected authoring 2. Transport-test/server targets build at -j2 (existing
unrelated null-dereference warnings in server_workspace_transport.cpp remain).
Evidence: `tmp/server-client-verification/workspace-spatial-authoring/verification-manifest.json`.
A wire-decoded move commits through SQLite with native publication and retained
source ownership; duplicate retries do not recommit. Revoked spatial grants deny
capture and produce a durable undo rejection; restored grants permit undo/redo.
Checkpoint output contains the final vector and catches up to the accepted cut.
Injected SQLite failure preserves the native position, source and empty history.
This establishes coordinator admission, not connected-client spatial scope policy
or viewport editing. Windows/graphical acceptance remain open.

<a id="legacy-connected-explicit-spatial-grants--tier-1-contract"></a>

### Connected explicit spatial grants — Tier 1 contract

Extend WorkspacePeerFields with owned exact ObjectSpatialTarget rows; reuse the
existing <=8-peer staged grant publication and native capture validation. Grant
inputs are trusted spans valid during the call; connections own copies afterward.
Peer queries/intents carry selectors only. Capture verifies every spatial selector
against the current grant, and coordinator mutation/undo receives those same rows.
Disconnected/replaced peer grants clear spatial rows with the existing table.

Cost on Linux/Windows CPU: <=48 retained target rows per validated capture grant,
bounded membership checks and unchanged shared owner limits. No new session or
permission protocol. Automatic toolset scope grants remain denied for spatial
queries pending placement policy; explicit host grants are tested independently.
Done: two authenticated clients, one exact granted slot; denied capture/forged edit
for the other peer, committed move/version advance/retry, revoked undo rejection,
restored undo/redo and no-op regressions. No performance claim.

Verification: server/transport test build passes at -j2; 26 Linux headless checks
pass (8 peer, 2 connected authoring, 16 coordinator). Evidence:
`tmp/server-client-verification/workspace-spatial-peer-grants/verification-manifest.json`.
Two real client connections verify exact slot capture, denial of another slot,
other-client capture denial and durable rejection of a forged move. The granted
move commits, retries return the same commit and fresh capture reports version 2.
Revocation denies capture and undo; restoring the grant permits undo/redo.
Automatic toolset spatial scopes remain disabled until area placement policy is
wired; viewport gestures and graphical/Windows acceptance remain open.

<a id="legacy-automatic-toolset-spatial-scope--tier-1-contract"></a>

### Automatic toolset spatial scope — Tier 1 contract

Observed ViewRoot.bindings contains only the area root and directly placed
objects; native Area attachment sets each placed spatial component's area ID.
Reuse the live subscription epoch/root/grant checks used by property authoring.
Spatial eligibility additionally requires a live native spatial component, matching
area ID, non-root handle and direct binding membership. Standalone views and nested
inventory objects grant no spatial editing. Capture stores only requested exact
slots; mutation rechecks current scope, and compensation derives exact recorded
slots only after checking current spatial scope for every affected spatial owner.

Input: <=48 selected slots, existing bounded live subscriptions and current
kernel-owned handles; output: transient exact grant spans/copies. Existing owner
thread and native generation rules apply. Cost: existing subscription/binding
searches plus a native spatial lookup, no new graph traversal or persistent cache.
No measured performance claim. Revoked, stale, missing and wrong-area membership
deny; old receipts remain queryable. Verify local-policy capture/move, stale-scope
undo rejection, renewed scope undo, no scope leakage to another peer/root.

Verification: transport/server builds pass at -j2; 27 Linux headless checks pass
(9 peer, 2 connected authoring, 16 coordinator). Evidence:
`tmp/server-client-verification/workspace-spatial-toolset-scope-final/verification-manifest.json`.
Automatic policy denies the second peer, area root and wrong-area object; grants
a valid placed target, preserves capture order while sorting grant copies, commits
a move, denies stale-scope capture/undo, and permits undo after scope renewal.
The fixture inserts a fresh live subscription for renewal rather than repeating
the separately tested handshake. Initial test failure corrected a fixture that
assumed invalidated subscription rows were retained; actual invalidation removes
them. These checks do not constitute graphical acceptance. Viewport gesture
submission and normal-shell refresh remain to be integrated and verified.

<a id="legacy-client-spatial-gesture-admission--tier-1-contract"></a>

### Client spatial gesture admission — Tier 1 contract

Observed legacy viewport drag reads native client spatial/navigation components;
server scenes instead retain presentation snapshots. BrowserAuthoring currently
omits spatial rows from capture matching and changed-assignment detection. Reuse
the session's existing capture/submit/reconcile machine before connecting gestures.
One pending spatial gesture owns <=48 ObjectSpatialAssignment rows, an area handle
and local publication identity; all live authority comes from server capture.

Transform: current UI lease -> exact spatial query -> correlated matching baseline
-> exact-bit expected-value check -> copy server versions and desired vectors into
one intent. Stale UI/disconnect drops unsent gesture; failed/mismatched capture
never submits; ambiguous submitted intents retain existing reconciliation behavior.
Client does no native object lookup or mutation. Existing codec validates bounds,
finite values, positive scale and 16 combined owners. Compare float bits, including
signed zero, when deciding whether the gesture changes anything.

Linux/Windows CPU cost: <=48 owned rows, bounded vector copies/comparisons at gesture
completion; no per-frame network request. No performance claim. Verify matching,
unsolicited rows, stale/different baseline, captured versions, disconnect and retry
retention. Viewport adaptation remains required; this does not enable dragging.

Verification: browser-test target builds at -j2; 27 Linux headless client-authoring
checks pass. Evidence:
`tmp/server-client-verification/workspace-spatial-client-gesture/verification-manifest.json`.
Spatial capture matching now rejects different/unrequested counts/targets. Gesture
tests verify captured versions, stale draft cancellation, changed-server-baseline
rejection, retained pending identity on disconnect and signed-zero-only edits
invalidating redo branches. Existing text/integer lifecycle regressions pass.
No client native-object mutation is introduced. Viewport integration, projection
preview lifetime and graphical acceptance remain open; no performance claim.

<a id="legacy-schema-domains-and-default-assignment--revised-user-direction-2026-11-13"></a>

## Schema domains and default assignment — revised user direction (2026-11-13)

Reverification (2026-11-13): 35 focused Linux headless checks pass: 4 compiler
annotation cases, 9 assignment synthesis cases and 22 durable operation cases.
Exact requested XML names and terminal return codes are recorded in
`tmp/server-client-verification/workspace-default-field-review/verification-manifest.json`.
This checks unannotated supported shapes, bool/int defaults, explicit bounds,
transient reflection and serializer admission rejection. Default assignment
support is already implemented; no new opt-in/read-only annotation is introduced.
Dynamic structural arrays remain unsupported, rather than advertised as writable.


Decision: fields are assignable by default. The toolset chooses which controls to
expose; static edit eligibility must not duplicate that presentation choice.
Transient describes persistence, not whether gameplay or an authorized operation
can assign a field. Do not introduce a blanket readonly annotation to preserve
the old opt-in model. Permissions, supported value shapes, type/domain validation,
CAS versions and coordinated-operation invariants still apply at admission.
This supersedes the earlier proposal to exclude transient fields from assignment.

Observed source: CreatureStats save bonuses have Smalls int storage (int32), while
legacy creature GFF import uses signed int16. Door/placeable legacy save values use
uint8. No save annotations were widened. Smalls presently has int/float/bool
primitive kinds, not declared int16/uint8 types. Resolve meaningful domain typing
rather than pretending reflection can infer a narrower type that is absent.
Boolean flags should use bool with its inherent domain; explicit integer bounds
remain where the profile currently needs a narrower domain than int32.

Tier 2 migration contract: selected-profile resolved fields -> typed assignment
bindings; explicit presentation selections -> view projections and toolset rows;
authorized batches -> validated native mutation, replication and appropriate
persistence. TypeTable metadata lives for the Runtime generation; compiled bindings
retain current generation checks and bounded flat field tables. Unknown targets,
unsupported shapes and invalid values reject atomically. Transient assignments must
not enter durable workspace history merely because the generic mutation engine
supports them. ObjectHandle remains live identity; durable paths/UUIDs are unchanged.

Observed coupling to remove before switching defaults:
- Resolved: types.cpp derives FieldDef support from the native value shape;
  [[edit(min,max)]] only supplies explicit numeric constraints.
- Resolved: assignment bindings are independent of read exports, and the
  include_assignments expansion has been removed. Explicit view fields alone
  control raw projections; object_details uses its existing records.
- Resolved: profile field discovery and describe_edit_fields include transient
  schemas; durable workspace admission still checks serializer persistence.
- authored_text.smalls uses reflected eligibility to enable controls for existing
  inspector rows. It must retain an explicit presentation choice, without making
  that choice the engine's assignment capability.
- propset_assignments.cpp rejects dynamic-array writes because structural version
  tracking is not implemented. Default assignability does not mean pretending
  those writes are implemented; retain an explicit unsupported-shape error until
  structural operations land.

Implementation sequence:
[x] Separate presentation field selection from the complete assignment schema;
    preserve existing workbench controls and avoid sending every assignable field.
[x] Derive supported scalar/fixed-array/TextRef bindings from actual field types,
    remove opt-in eligibility gates, and retain profile domain constraints.
[x] Separate transient mutation from durable authoring admission; preserve runtime
    gameplay assignment capability without journaling caches or simulation state.
[x] Remove redundant bare [[edit]] markers and update schema/inspection tests.
[x] Verify unannotated supported fields, intentionally unexposed fields, transient
    assignment/persistence separation, denied grants, unsupported arrays, and
    existing edit/undo/restart workflows. No UI exposure expansion is implicit.

Cost and simplification: compilation scans the selected profile's flat field table
once; assignment metadata grows with supported fields. Existing 4096-row/1-MiB
limits remain explicit and must be checked against the resulting schema inventory.
No performance improvement is claimed. This removes per-field opt-in declarations
and keeps UI selection independent instead of adding another policy annotation.
Supported-shape default assignment is implemented and verified above. Unsupported
mutation shapes remain explicit follow-up work, not annotation-based restrictions.

Boolean migration must update profile declarations, script consumers and data
migration together. Existing native JSON fixtures store lootable as integer 0,
and generic bool JSON ingestion currently requires JSON booleans; a declaration-
only change would break loading. Keep legacy conversion in the profile/import
boundary, preserve existing projects, and verify journal/schema compatibility.
Reflected boolean defaults now use 0..1, verified through compiler, profile and
server bindings. Boolean mutation values remain independently restricted
to 0/1. Type-domain reflection must agree with the actual bool representation.

<a id="legacy-placed-object-transforms--tier-2-implementation-contract-2026-11-13"></a>

## Placed-object transforms — Tier 2 implementation contract (2026-11-13)

**Scope and data.** Make existing move/rotate/scale commands and area gestures use
server authority, compact autosave and personal undo. Do not enable local writes
for connected objects. Native ObjectSpatialState stores position/orientation/scale
as three vec3 values and area as ObjectID. Orientation is the existing heading
vector, not an invented Euler-angle representation. Native JSON instance/savegame
serialization persists location and optional scale; blueprint serialization does
not. Therefore admit placed, UUID-bound objects under an authorized CAF root,
not standalone blueprint roots. Scale is finite and strictly positive; position
and heading components must be finite. Preserve exact IEEE bits in expected and
replacement values; do not silently normalize, clamp or convert orientations.

**Patterns and reuse.** ObjectComponentSystem already owns dense spatial rows and
native setters; ObjectTransformEdit supplies before/after transforms. Existing
local apply_object_transform_edit also validates area placement/door hooks and
translates encounter spawn points. Those are required semantics, not optional UI
checks. ViewObject already carries the three vectors for gameplay/toolset readers.
Use existing ObjectAssignmentBatch -> prepared mixed native mutation -> compact
WorkspaceObjectOperations -> SQLite acceptance -> native publish -> subscriptions.
No separate transform journal, EntityId, file replacement per gesture or NWN
propset pretending to own engine spatial data.

**Contracts / sequence.**

1. Native field capture/preparation: flat {ObjectHandle, position|orientation|scale,
   expected vec3, desired vec3} rows, at most 48 unique slots across 16 owners.
   Empty batch is valid. Native owner thread owns all access. Capture stages fixed
   arrays and preserves output on any failure. Preparation checks all targets,
   values and area membership stability; publication revalidates the entire batch
   before writing any row and never creates a component or allocates. Each vec3
   is one conflict slot, so position and orientation can change independently.
   Fixed token storage owns input copies; re-resolve native handles at publication
   instead of retaining pointers into a relocatable component vector. Token moves
   invalidate the source; service-generation replacement invalidates the token.
2. Extend the existing mixed assignment/effect columns, grants, counters and
   compensation path with spatial slots. Admission validates full generational
   area/object identities and serializer reachability. Capture query/reply and
   intent codecs get an explicit new version; existing text/primitive versions
   remain unchanged. Durable records use the existing root path/descendant UUID,
   component slot and exact before/after vectors, never persisted live handles.
   Include spatial selectors in existing owner/byte limits and receipt identity.
3. Move placement/door-hook admission into reusable authority-side code, retaining
   profile policy outside generic field copying. Expand encounter movement into
   its dependent spawn-point changes before durable acceptance. These changes
   must share the same atomic preparation, journal, recovery and compensation;
   do not enable encounter movement without that support. Shared gameplay
   transforms remain usable independently of editor grants/history.
4. Adapt existing command/gesture producers to batch capture then submit once per
   completed gesture. Local preview may display a ghost but cannot mutate the
   received authoritative row. Cancel discards the preview. Rejection restores
   authoritative display and leaves undo position unchanged. No new editor UI.
5. Add sparse ObjectHandle-keyed spatial updates using existing ViewObject data.
   Validate subscription/base generations and ordering before atomic install;
   gaps request a baseline. Apply through existing scene update APIs. Accepted
   spatial edits must not close/reopen the whole area or transfer its tile grid.

**Costs and simplifying decisions.** Native batches use bounded linear scans and
existing O(1) handle lookup; at most 48 rows/16 owners makes duplicate checks
bounded without a map. The fixed prepared token adds a few KiB on the owner thread,
not per object or subscription. Scalar copies are O(changed slots); disk cost is
compact operation bytes plus the existing coalesced checkpoint. Rendering costs
must be measured on affected-object updates; no latency promise yet. No speculative
rotation algebra, cross-area travel, new placement UI or all-object graph cloning.
Linux CPU verification precedes Windows/graphical checks; these are distinct gates.

**Build / acceptance gates.**

- [x] Native batch capture/CAS/publication with atomic failures, invalid values,
  duplicate/over-limit requests, dead handles, service replacement, independent
  field edits, exact float expectations, moved-token safety and empty batches.
- [ ] Mixed edits and undo across two objects/fields; rejected/failed durable
  acceptance leaves all native fields unchanged. Crash/restart restores exact
  path/UUID-bound values and JSON checkpoints preserve unrelated fields.
- [ ] Actual-host two-client move/rotate/scale via normal command and gesture
  routes; disjoint edits/undo remain independent and same-slot conflict rejects.
- [ ] Placement policy, door hooks and encounter spawn translation retain local
  fixture behavior, including compensation and restart. No client policy bypass.
- [ ] Sparse updates preserve camera/tab/selection, update the correct object and
  avoid tile/model retransfers for a position-only edit. Measure representative
  and 4096-object fixtures; interrupted/reordered updates recover via baseline.
- [ ] Graphical interaction, Windows runtime and direct UI/script mutation audit.

Unresolved work is listed here rather than hidden in code: extraction of current
placement/door policy, atomic spawn-point mutation, and spatial delta integration
are required before enabling connected transform controls. Native preparation
alone does not count as working server movement.

<a id="legacy-shared-native-field-versions-and-spatial-capture--tier-1-contract"></a>

### Shared native-field versions and spatial capture — Tier 1 contract

The current TextVersions stores a world/schema/runtime epoch and sorted text
selector counters. Extend that same lifetime as ObjectFieldVersions, with separate
flat text and spatial row vectors sharing the existing 100000-counter budget;
primitive counters retain their separate existing cap. No third epoch-bearing
version subsystem. Seeded counters are 2..INT64_MAX; missing counters read as 1.
Spatial keys are (full ObjectHandle, position|orientation|scale). Rebinding requires
a new world or greater schema generation; pruning removes only dead full owners,
not missing components, closed views or revoked permissions. Cold seed validation
checks existing native storage; output replacement remains atomic.

Add spatial capture to the existing mixed capture API: at most 48 unique slots
across the same combined 16 owners. Host spatial grants must be explicit, sorted,
unique and bounded at 4096; no grant is inferred from visibility or a live handle.
Validate grants/request membership before native reads. Output owns expected ==
desired vectors and the current version. No mutation, receipt or history entry is
created by capture. Existing callers supply empty spatial spans.

This introduces a new assignment column, so every existing unsupported write/wire
boundary must reject a nonempty spatial column explicitly until versioned encoding
and write admission are implemented. In particular mixed preparation, intent
identity/encoding and capture-reply encoding must never drop it. This is a staged
integration requirement, not a claim that old frames support spatial edits.

Cost: one additional vector header per shared version table, plus only retained
spatial counters; lookup is binary search in sorted rows. Native captures stage
bounded row buffers. Startup seed checking is linear in supplied rows, paid on the
server owner thread. No latency improvement is claimed. Verify seeded/default
versions, exact grants, duplicates/limits, combined owner cap, stale generations,
atomic output failure, pruning and explicit unsupported-codec/write rejection.
Then extend write admission/effects and the journal/history path before enabling
connected transforms. Existing text/version/recovery tests must remain green.
