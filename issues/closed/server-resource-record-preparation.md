# Source-backed record authoring

> **Closed 2026-12-16.** Encounter blueprint drops passed the production two-client test with exact saved area JSON and unchanged source data. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2. Design, 2026-11-23. Parent: [server client plan](../server-client-plan.md).
First consumer: creature-blueprint drops into the existing Encounter spawn list.
Implementation is partial; evidence and remaining integration gates are below.

## Frame and observed data

The local drop in `tools/client/project_resource_drag.cpp` loads one native
Creature, reads appearance/CR/ResRef, snapshots the destination list and appends
one row. `make_encounter_spawn_records` currently names the NWN schemas in C++.
The destination is ordered, allows duplicate rows and has a 1024-row limit.
Single Spawn initializes to zero. Empty ResRef and nonfinite CR reject.

Received Remove/Single Spawn already use complete record capture, field revisions,
profile policy, durable history and source-preserving checkpoints. Their integer
query arguments cannot express a typed blueprint source or its provenance.
Do not reinterpret an integer as a filesystem path, resource identity or object.

`prepare_workspace_blueprint_previews` already resolves resource precedence,
loads bounded template graphs, overlays accepted authored state through
`compose_workspace_placement_archives`, and releases temporary objects before
publishing. Source cuts track world/catalog/services/runtime/resource generation,
catalog publication and adopted document changes. Reuse that source handling;
do not reuse viewport ghosts, placement poses or Area-only destination policy.

ASSUMPTION: the common gesture appends one blueprint to one Encounter. This
affects the UI only; the server accepts a bounded batch. Actual larger drop
distributions have not been measured.

Linux/Windows CPU constraints: server object ownership is single-threaded;
resource loaders are synchronous; current transport frames cap at 64 KiB.
Source graphs can include inventories/dependencies. Preserve existing byte/node
budgets before parsing, and never infer cost from the small final spawn row.

## Chosen contract

Add a profile-declared resource-to-record preparation action. A declaration binds
a stable action name, one destination schema/field, and one typed profile provider.
It expresses data preparation, not widget layout. The installed toolset binding
selects the action; the server resolves it against its compiled profile generation.
NWN profile code owns the Creature-to-EncounterSpawn mapping and append policy.

One new exclusive intent kind carries flat destination rows and resource keys:

| Input | Meaning and bounds |
| --- | --- |
| Existing store token, stream, sequence, world/generation | Existing admission/idempotency context; none is a new grant |
| Destination rows | Owner ObjectHandle, schema/field, expected whole-field revision, stable action name (1..256 UTF-8 bytes), first/count into resource keys; 1..4 unique targets |
| Resource keys | Existing name/type representation; 1..4 total source-order keys, no paths; duplicate keys allowed and preserve multiplicity |

Ranges must be nonempty, contiguous, disjoint and cover every supplied resource.
Reject unknown actions, mismatched destination fields, stale generations/revisions,
invalid resources, unauthorized destinations, unsupported source types, full lists
and aggregate budget overflow. No partial append, truncation or native fallback.
Older servers reject this versioned operation; the client advertises no enabled
drop without the action metadata and protocol revision.

The request contains no client-computed appearance, CR, desired records, source
archive or source handle. The host resolves the winning source at processing time.
An earlier hover is not a promise that the blueprint has stayed unchanged.

## Batch transform and ownership

1. **Receipt/admission:** validate the bounded request and current peer scope.
   Resolve completed sequence retries before source loading. A retry returns its
   original outcome even if the source has subsequently changed.
2. **Capture destinations:** compare exact live field revisions; capture complete
   before values into existing owned RecordPages. No mutation or history yet.
3. **Resolve sources:** read precedence winners, compose accepted overlays and
   load detached source graphs under existing catalog/graph budgets. Source cuts
   and graph ownership remain host-private. No clean source adoption or checkpoint
   is required merely to derive a record.
4. **Profile preparation:** group requests by compiled provider. Pass destination
   owner batches, source-order detached handles and explicit source ranges. Return
   owned `ProfileRecordCandidate` before/after values matching the declared field.
   No client input chooses a VM function or native layout. Validate exact output
   cardinality, identity, schema, row/cell/byte bounds and unchanged captured before.
5. **Commit:** validate source cuts and destination revisions, then feed the
   resulting ordinary record assignments through the existing atomic durable
   operation, receipt and history path. Prepared append is permitted only through
   this admitted source-backed path; ordinary arbitrary record assignments do not
   acquire forward insertion permission. Inverse history still uses structural
   validation of retained rows.
6. **Release/publication:** release detached source graphs on every exit. Publish
   the accepted delta/invalidation only after durable acceptance. The existing
   workbench restoration and selection rules consume the refreshed list.

Request/record buffers are owned for one request; compiled declarations live for
one Runtime generation. Resource/object pointers are call-scoped under existing
owner-thread graph pins. Live ObjectHandles are necessary at the authority/profile
boundary; provider loops consume flat indexed arrays. No pointer graph is sent.

Cost is source parsing/composition plus linear copying of the destination records,
paid on the server owner thread. There is no measured latency claim. Measure a
real blueprint with nested inventory before describing this as interactive-fast.
If that cost is excessive, stage bounded source preparation separately; do not
preemptively add worker ownership or a retained-token lifecycle.

## Simplification and implementation map

Reuse catalog source resolution, accepted overlays, source cuts, RecordPages,
record admission/history, receipts and list refresh. Extract the shared source
materialization part of `workspace_authoring.cpp` only when both callers exist;
keep preview-specific Area/path/visual policy outside that helper. Do not move
network concepts into Smalls or resource libraries.

- Runtime/profile metadata: compile bounded resource preparation declarations and
  typed provider signatures once; export action identity/target in the existing
  authoring metadata family. Reject duplicate names/targets and invalid providers.
- NWN scripts: implement ordered append from detached Creature sources; preserve
  appearance, CR and ResRef, initialize single_spawn=0, retain duplicate sources.
- Workspace protocol/intents: add the exclusive versioned request with flat
  source ranges; extend compatibility and rejection tests.
- Authoring/transport: scope admission, receipt-before-preparation, destination
  capture, shared source composition, profile derivation and ordinary durable
  publication. Keep source-backed forward permission private to this path.
- Toolset bindings/resource drag: arm using server resource identity and received
  destination/publication; commit through the new intent. Never open source JSON
  or instantiate a client Creature. Cancellation/navigation invalidates the gesture.

## Gates

1. Profile derivation: exact ordered rows, duplicate inputs, zero source mutation,
   wrong source/destination types, full list, invalid ResRef/CR and atomic failure.
2. Host preparation: installed HAK/base-game winner and native module JSON,
   accepted uncheckpointed blueprint changes, dependency overlays, stale target,
   changed source cuts, denied scope and complete temporary-graph cleanup.
3. Durable integration: duplicate retry after source changes returns original
   receipt; undo/redo, checkpoint, crash recovery, unrelated source bytes preserved.
4. Actual existing list drop: blueprint and placed Encounter, two clients, retained
   scene/section, stale/cancelled gesture rejection and no native client allocation.
5. Graphical/Windows acceptance stays explicitly unverified until performed.

Do not enable the drop or loosen ordinary record insertion policy before gates
1–3 pass. Extend existing lifecycle cases where they cover this new behavior;
avoid another process test for every parameter. Sound lists and inventory
ownership are different transforms and are outside this slice.

## Implementation evidence

The NWN-only `encounter_spawn_insert_candidates` transform is implemented in
`information_records.smalls`. It accepts bounded owner/source batches with
contiguous first/count ranges, preserves ordered duplicate sources, copies
existing rows, and appends appearance/CR/ResRef with Single Spawn zero. Empty
batches, repeated owners, bad ranges, non-Creature sources, empty ResRefs and
overfull destination lists reject. Source handles remain trusted preparation
inputs, not an information query or exposed peer capability. Shared record
validation must still reject nonfinite values before admission.

The existing `NwnPrimitiveValidation.EncounterCandidatesPreserveOrderedDuplicatesWithoutMutation`
case now checks insertion derivation alongside removal/toggle: exact integer,
real and ResRef columns, duplicate input preservation, malformed batches and
unchanged native source/destination JSON. It passes in
`/tmp/encounter-insert-profile-tests.log`. Main/client and workspace-target builds
pass at -j2 (`/tmp/encounter-insert-profile-build.log` and
`/tmp/encounter-insert-targets-build.log`). The initial main-executable filter
matched zero tests because CI deduplication assigns this source to
`rollnw_workspace_targets_test`; only the subsequent one-case run is evidence.
No additional test case, runtime performance claim or enabled drop.

Compiled preparation action declarations and typed provider binding now exist.
`core.replication.ResourcePreparation` binds an action name, source provider and
destination schema/field. Runtime compiles the optional selected-profile hook
once at bootstrap into generation-owned metadata, capped at 256 declarations and
four 1..256-byte identifiers per declaration. It reuses `describe_propset_records`
to reject unsupported/nonpersistent destinations, requires exact owner/source/
first/count array parameters and destination record-array results, and rejects
duplicate names or targets. No provider executes while compiling declarations.
The NWN declaration forwards to the tested Encounter append transform.

The added `ProfileDisplays.ResourcePreparationsValidateDeclarationsAtBootstrap`
case checks a non-NWN profile, absent declarations, a valid declaration, duplicate
declarations, wrong provider arity, a scalar destination and wrong hook return
type. The existing Encounter case checks the shipped compiled action/target.
Both pass; the encompassing 114 profile/record/primitive/array regression cases
also pass (47.123 seconds test time). XML evidence is retained under
`tmp/server-client-verification/encounter-resource-declarations/`. The workspace
target builds at -j2. An initial compile failed because error-context arguments
used owned strings; using string views fixed that failure. No GUI was launched.

Declaration tests alone do not prove the integration gates or every range/budget
failure listed above. Bootstrap cost remains unmeasured;
declaration compilation allocates owned metadata once, not per drop.

`Runtime::prepare_profile_resource_records` now consumes 1..4 Runtime-local action
selections and 1..4 trusted source handles. It checks live sources, exact range
coverage and unique destinations, captures complete before values, groups owners
by compiled action, invokes typed providers and captures complete desired arrays.
It recaptures destinations to detect unexpected provider writes before publishing
owned candidates. This is a trusted profile transform, not a sandbox or rollback
mechanism for malicious profile code. Host admission and source ownership remain
outside Runtime. The candidate publication helper is shared with primitive-derived
records and enforces the combined 1 MiB retained-output budget; existing complete
captures enforce 8192 cells per side. Cost includes two destination captures and
one result capture; no latency claim has been measured.

The existing Encounter test now exercises this C++ boundary instead of constructing
VM argument arrays itself: duplicate inputs, two destination owners, exact result
columns, unchanged source/destination JSON, invalid actions/ranges/owners/sources,
duplicate destinations and preservation of prior output on rejection. The existing
bootstrap test also rejects a provider's wrong result cardinality. The focused
two-case run and all 114 profile regressions pass (47.109 seconds test time), with
XML in `tmp/server-client-verification/encounter-resource-candidates/`. Build -j2,
format and diff checks pass. These results cover profile preparation, not the
broader host/network/UI acceptance gates.

Host preparation now reuses the extracted resource acquisition/composition step
from placement previews. `prepare_workspace_resource_records` resolves winning
resource keys, composes accepted root/dependency overlays, releases template graphs,
preflights instance identities, materializes detached sources and invokes the
Runtime transform. It validates the private source cuts and releases all instances
before publishing candidates/cuts. No Area, viewport visual projection, source
document adoption or checkpoint is required. This is an internal trusted call;
peer grants, field revision checks and receipt-before-source-loading belong to
the intent coordinator rather than this resource transform.

`WorkspacePlacementSources.ResourceRecordsUseAcceptedBlueprintValuesAndReleaseTemporaryGraphs`
passes with duplicate native-module sources, accepted uncheckpointed scalar edits,
unchanged source disk bytes, stale-cut rejection, missing sources and a failure
after temporary materialization. Object and tag counts return to their original
values, and failed calls preserve candidates/cuts. All seven placement-source
cases pass after the extraction, including accepted root/dependency overlay and
preview cleanup cases. XML and the successful -j2 build log are retained under
`tmp/server-client-verification/encounter-resource-host/`. Format/diff checks pass.
The initial test compile failed on an ambiguous namespace; qualifying the file
reader fixed it. No graphical run or performance claim. Installed legacy asset
coverage for this new entry point and full NWN network/drop acceptance remain open.

RNWI v16 and the direct host coordinator now support exclusive `resource_records`
intents: 1..4 unique field targets with revisions/action names, contiguous source
ranges and 1..4 ordered resource keys. Client-supplied record values cannot mix
with this kind. Existing kinds retain their encodings. Canonical receipt identity
includes the action, targets, revisions and source keys; receipt lookup precedes
epoch validation and source loading. New requests validate explicit record grants,
the action-to-field mapping and field revisions, adopt destination storage before
freezing source cuts, derive candidates, then use the existing structural policy,
durable operations, personal history and checkpoint path. Source cuts are checked
again before commit. Only the host-derived path bypasses forward widget policy;
ordinary assignments still require it. No journal format was added.

All 61 `WorkspaceIntents` cases and 52 selected authoring/placement-source cases
pass. The existing host case now verifies prepared commit while ordinary forward
record editing is locked, replay of the original receipt after a source edit and
with a stale grant epoch, undo/redo of the original values, rejection of arbitrary
client records/stale destination revisions, and exact checkpoint JSON. XML and
the -j2 build log are in `tmp/server-client-verification/encounter-resource-intent/`.
Initial compile errors used the wrong resource-type cast and receipt field name;
both are corrected. Format/diff checks pass. These are direct host/codec tests:
peer-scoped transport admission, operation-specific crash recovery, installed
legacy resource coverage, action metadata/client drag routing, two-client NWN
acceptance and graphical/Windows checks remain open. Do not enable the drop yet.

The existing `WorkspacePlacementPeer` fixture now verifies resource-record
intents over two real loopback connections. Only one peer has an installed live
Area scope: the other cannot capture or commit, nor use the first peer's stream.
After one successful commit, removing the fixture's scope leaves cached field
grants insufficient for new work; replay still returns the original receipt.
Temporary object counts return to baseline and the destination contains exactly
two rows. This uses a fixture-installed subscription, not graphical acquisition.
No transport admission exception was needed: existing record scope checks apply.
The focused case passes after allowing loopback sockets outside the sandbox.

Client submission and outcome handling now include resource-record intents in
personal history and discard undone entries only on successful commit. The
existing membership-history test now covers these requests, including wire
roundtrip and rejection preserving redo. All 69 browser authoring cases pass.
Evidence is in `tmp/server-client-verification/encounter-resource-peer/`.
The extended actual-host sound/Encounter crash case now also appends two native
blueprint-derived rows before SIGKILL and checks UUID recovery, exact area JSON,
unchanged source and decoy files. Build -j2 and all five selected crash/peer cases
pass; their XML/log is retained with the peer evidence. The first focused peer invocation used the
wrong working directory and failed before test setup; the corrected invocation
used `build/tests`, then required socket permission. No graphical run was made.

### Action discovery implementation contract

Publish at most 256 resource-preparation rows in the existing generation-scoped
PropsetManifest: stable action name plus destination schema/field IDs. RNPS v10
appends this table to the existing v9 layout; manifests without actions retain
their prior encoding. The table's presence advertises RNWI v16 resource-record
support, not permission. Names are sorted, nonempty UTF-8/no-NUL and <=256 bytes;
targets must be unique record-array fields in this manifest. Duplicate actions,
invalid targets and byte/row overflow reject atomically. Providers and Runtime
type/index identities never leave the server.

At declaration time, publish only actions whose destination is exported and has
an assignment binding. A partial read-only manifest need not export authoring
actions. Resolve once from Runtime's compiled declarations; no VM execution or
resource loading during discovery. Cost is bounded startup field lookup plus one
flat table under the existing 256 KiB wire/1 MiB owned manifest budgets. Client
schema binding retains this structural metadata without requiring a local
provider. Existing codec and profile-registration tests will verify compatibility,
invalid/truncated input and target mapping. This does not enable a drop by itself.

RNPS v10 action discovery is implemented. Declaration resolves Runtime actions
against exported assignable record fields and sorts their stable names. Schema
binding retains the table without invoking or requiring a client provider.
All 22 manifest codec cases and 156 profile/binding cases pass, including the
new malformed/truncated metadata case and remote-provider binding check. Build
-j2 and format/diff checks pass. Evidence is retained under
`tmp/server-client-verification/encounter-resource-metadata/`. The five-case
network/recovery rerun against this metadata revision also passes; its XML is
retained beside the codec results. Client drop binding and
gesture submission remain unimplemented.

### Client queue integration (2026-11-24)

Reuse BrowserRecordEdit's existing publication checks, capture phase, cancellation
and pending-intent retention. Its exclusive resource preparation payload owns
1..4 destination/action/source-range rows and 1..4 ordered resource keys; no
client RecordPages or source objects. Capture supplies authoritative revisions;
the queued versions are replaced before RNWI v16 submission. Invalid/denied
captures and malformed partitions fail without submission, navigation cancels an
unsent gesture, and disconnect retains an ambiguous submitted intent. This adds
one optional payload to the existing queue rather than another queue or lifecycle.
Installed list bindings already name their destination schema/field: select the
unique advertised action for that target, or leave resource drops disabled. No
additional action-name table or NWN protocol dispatch is needed. Cost is bounded
small-vector ownership during a gesture and existing record capture traffic.
Queue and selection changes are implemented. Build -j2, all 70 browser-authoring
cases and all three list-binding cases pass, including captured revision
replacement, no client record values in RNWI v16, cancellation before a capture
reply, denied captures, malformed source ranges, pending-intent retention across
disconnect and optional action selection from unrelated profile metadata.
XML/build evidence is in `tmp/server-client-verification/encounter-resource-queue/`.
Format/diff checks pass. Drag integration follows below.

### Drag integration contract

Reuse the existing project drag singleton and collection highlight. Preparing a
drop transforms 1..4 resource keys plus the installed list/manifest publication
into an owned BrowserRecordEdit; only the selected advertised target/action is
accepted. No source file is opened. The drag owns that draft and the existing tab,
owner and pointer threshold. Each update/release checks the exact list publication
and host generation; navigation, replacement or unavailable authoring cancels or
rejects. Release over the existing collection submits through the record queue;
native commit/materialization paths reject or bypass remote drafts explicitly.
This keeps one drag lifecycle and one edit lifecycle, with bounded draft storage
on the client UI thread. Verify actual headless collection targeting and both
owned-server blueprint/placed Encounter lifecycles, including history, exact
checkpoint/restart data, unchanged local object/mutation counts and stale drops.
Graphical input acceptance remains separate under the no-GPU constraint.

### Drag integration evidence (2026-11-24)

The production project drag now owns a resource-key draft, uses the existing
Encounter collection hit target/highlight, and submits through the record queue.
Hover does not load source files or allocate native objects; stale publications,
host generations and changed advertised actions reject before submission. Native
commit explicitly rejects remote drafts. No new wire type or profile-specific
source derivation was added to the client.

The eight headless drag/list-binding/model-cache cases pass (1.922 seconds).
The two existing owned-server Encounter cases were extended rather than adding
another server fixture: both pass (11.078 seconds), including native JSON and
installed HAK source insertion, undo/redo, exact checkpoint/restart contents,
unchanged source bytes, unchanged client object/mutation counts and retained
scene generation during edit refreshes. These timings describe this focused run,
not a CI budget or an interactive latency benchmark.

Two verification failures were corrected before acceptance: the headless target
needed the production collection CSS class, and the generated HAK fixture needed
to reopen its empty archive before adding data (Erf demand requires a loaded
archive). The fixture now verifies its payload bytes before starting the server.

The placed restart then reproduced a real CPU-side model-cache crash. Resref keys
outlived the old string service while the replacement resource manager reused its
generation value. PreviewRenderResources now checks service generation alongside
resource generation before cache lookup. Cost is one uint64_t per facade and one
comparison during existing batch preparation; replacement clears the existing
table without inspecting expired keys. No per-model branch or new cache lifecycle
was introduced. The same restart case passes after this fix.

Build of rollnw-client and rollnw_test at -j2, clang-format checks and git diff
checks pass. XML/build/format evidence is retained in
`tmp/server-client-verification/encounter-resource-drag/`. No GPU application was
launched. Full graphical event-loop acceptance, Windows runtime and two-client
NWN insertion remain open; generic two-peer admission/recovery evidence above
does not replace those checks.

### Two-client insertion acceptance (2026-11-24)

Extended `WorkspaceStartup.TwoClientsObserveEncounterRowsAndRejectStaleCollections`
instead of adding another child-server fixture. Two independent browser sessions
resolve the action by advertised schema/field, capture the same ordered collection
revision and submit resource keys. The first insertion commits, both clients
receive the new row, and the competing stale insertion rejects without another
row. The initiating stream's undo/redo updates both lists. Captured row values,
exact native area JSON after shutdown and unchanged source blueprint bytes pass.
The pre-existing disjoint-row/same-collection conflict checks remain in the case:
this is ordered-array revision admission, not independent per-row conflict handling.

The fixture must reacquire its capture after a history request, which clears the
client's previous capture even when the request rejects. The initial extension
violated that lifecycle; it now captures again and explicitly supplies the epoch
before constructing requests. No production admission change was needed.

The case passes in 0.784 seconds on this Linux run; that is a focused test timing,
not a CI-wide budget or interaction benchmark. Build -j2 and format/diff checks
pass. XML and build evidence are retained at
`tmp/server-client-verification/encounter-resource-two-client/`.
This closes the two-client NWN insertion gate. Graphical pointer/event-loop
acceptance and Windows runtime remain unverified under the existing constraints.
