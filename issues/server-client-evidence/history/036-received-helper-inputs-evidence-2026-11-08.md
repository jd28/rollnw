> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-received-helper-inputs--evidence-2026-11-08"></a>

## Received helper inputs — evidence, 2026-11-08

The client now has an owned Sound/Store/Waypoint helper decoder and asset-admission
boundary. Installed `toolset.ui` bindings choose every record/column name. The
shared binding reader accepts one setup role and diagnostic string columns;
string and resref fields share offsets correctly in either order. Two/three-role
Item, body and full-object consumers retain their existing contracts. No profile
identifiers were added to transport or native core, and no wire version changed.

One ordinary toolset selection per owner decodes complete correlated single-row
results into identities, placement, availability, appearance/model/diagnostic and
Sound display values. Input pages and VM records can be released afterward.
Wrong source/manifest/catalogue context, unsupported/duplicate owners, malformed
column shapes, unexpected rows, invalid text/ranges and nonfinite/nonpositive
placement reject without replacing the previous batch. Failure in the last row
preserves all sixteen prior helpers. Standalone and Area scopes both pass; these
consumer checks do not replace retained-interest membership authorization.

`begin_nwn_helper_assets` reuses optional-model admission and the existing paced
dependency graph. Received marker names determine requested roots; there is no
client rule lookup or authored-document transfer. Owned input values/diagnostics
survive acquisition and publication. Missing optional markers remain available
as fallback inputs; malformed present assets and changed registries fail without
publication. Admission itself queues nothing, including rejected/abandoned jobs.

**67 distinct CPU checks pass, zero skips:** eleven new helper binding/decoder,
native producer/codec and asset checks; nineteen existing preview decoder checks;
37 existing object/body/Item/model-acquisition checks. Every process ran
sequentially with <=25 cases and an external 60-second limit. The real
`blue_bell.uts`, `storethief002.utm`, `wp_behexit001.utw` response is **414 bytes
before compression**, with native Sound/Waypoint parity and nondefault placement
preserved. Native object/spatial counts do not change during capture/decoding.
An isolated module marker graph acquires **four models in two request batches**,
leaving unselected models and authored documents untouched. HAK/override/base
fixtures need **zero download requests**; module-over-base precedence also passes.
The maximum sixteen-helper batch, unavailable components, empty procedural
models, missing named models, atomic errors and explicit publication all pass.

The first negative metadata fixture accidentally assigned an unchanged type to
an extra column; correcting its column index made it exercise the intended
rejection. The added Area-scope test also needed an explicit `ObjectHandle{}`
reset. Failed logs are retained as `received-helper-inputs-failed-fixture.*` and
`received-helper-inputs-rebuild.log`, not counted as passes. Initial broader
recompilation reported the existing unrelated `root` shadow warning in
`server_browser_item_preview.cpp:274`; the final incremental build is clean.

Client and both test executables build at -j2. Evidence and source/binary/fixture/
script hashes are in `tmp/server-client-verification/received-helper-inputs-*`.
The 129-command ledger, profile-boundary guard, clang-format, whitespace, source
fixtures and byte-identical historical suffix pass. No GUI/GPU/offscreen run,
installation or source-project write occurred.

**Simplification / self-check / remaining gate:** shared binding parsing, response
validation, asset precedence and graph scheduling removed duplicate machinery.
This is a bounded owned batch, with dense row traversal and no new native-object
lookup. Identity preflight remains bounded to 120 comparisons per pass, avoiding
another index for sixteen rows. No unmeasured latency improvement is claimed.
Native helper scene assembly is next; Encounter spawn-preview ownership,
Item/Trigger composition, normal root/tab lifetimes and application routing still
gate standalone migration. Hardware GPU, Windows and the overall plan remain open.

<a id="legacy-received-helper-scenes--implementation-contract-2026-11-08"></a>

## Received helper scenes — implementation contract, 2026-11-08

Tier 2 continuation. Consume the already decoded/acquired helper batches in the
normal renderer, before standalone routing. Preserve native retained-object
preview behavior; do not substitute Area helper presentation or create native
client replicas. No GUI/GPU execution, installation or old crash investigation.

**Patterns & Conventions Found:** `viewer_viewport.cpp:665` selects
`ViewerSession::load_live_object` for retained documents. The complete native
`build_live_object_scene` path (`preview_scene.cpp:4731`, `:4791`) resets model
placement after Sound/Store assembly; Sound retains the existing 0.25 marker
scale. Waypoint uses the blueprint loader and an empty/warning fallback, without
the Area procedural marker. Sound/Store overlays use their captured position.
This corrects the earlier inference from the inner loader alone. The records
already carry raw values and need no wire change. Existing `build_object_overlays`
(`scene_debug.cpp:1764`), model loaders, placement and authored-light helpers are
the implementation baseline; `nwn_object_scene.cpp` already fences published
asset generations and installs non-owning external scene identities.

**Architecture Decision / Component Design:** add a bounded `PreparedHelperVisual`
row and `build_helper_visual_scenes` batch alongside existing prepared visual
builders. Inputs borrow owner/model/diagnostic, availability, appearance, overlay
position and Sound values. Standalone model orientation/scale are neutral by the
native rule and need not be copied into this render contract. Share value-based
Waypoint/marker assembly with the existing native loaders so fallback geometry
and model metadata do not acquire another implementation. Existing native
wrappers still provide native identities; received batches set external identity
before overlay generation and never acquire root ownership. Add
`build_nwn_helper_scenes` beside the full-object bridge to validate helpers,
capacity/world and completed published assets before touching render resources.
Use staged outputs so any invalid later row preserves every prior scene.

**Data and batch contract:** 0..16 prepared helper rows and matching output slots;
empty renderer batches succeed, while received client batches remain 1..16.
Full live-format identities are Sound/Store/Waypoint, distinct within the batch;
no native identity lookup is permitted on the received path. Names/diagnostics
are borrowed for the call; completed scenes own models, warnings and overlays.
Finite position/Sound values, ordered nonnegative distances, canonical absent
rows, bounded UTF-8 text and finite derived Sound bounds are required before
loading. Reject invalid input/capacity atomically. Missing model resources retain
native procedural Sound/Store or empty Waypoint fallbacks. Model loads may retain
cache acquisitions after a failed staged build; no partial scene is published.
The client bridge additionally enforces current asset publication and incarnation.

**Platform, cost and simplification:** Linux owner thread with shared renderer
resources; CPU/null-device verification only. Common demand is one selected root;
fixtures exercise mixed and maximum batches. ASSUMPTION: real selection rate is
unmeasured — no latency improvement is claimed. Values are immutable during one
build and replaced after selection/source changes. Cost is O(selected models +
generated overlays), plus existing synchronous model import only after network
completion. Sound tessellation already has fixed sample counts; no new geometry
algorithm/worker/cache is needed. Rows traverse contiguous inputs; borrowed model
and diagnostic strings avoid copies until scene ownership requires them. Existing
shared render-model pointers are required resource-cache ownership, not a new
pointer-heavy traversal. Singleton native loaders remain compatibility adapters
to the same value-based assembly; the new public/client transform is batched.

**Implementation Map / Build Sequence:** extend `preview_scene.hpp/.cpp`,
`nwn_object_scene.hpp/.cpp`; clarify the raw-scale provider comment, and add
headless tests alongside existing object-scene tests. First verify native live
helper parity using geometryless model fixtures, then external identity collision,
fallbacks, Sound variants, invalid later rows, stale/unpublished graphs and
ViewerSession handoff/release. Run existing prepared-scene and helper acquisition
checks sequentially, <=25 per process under 60-second limits; build at -j2.
Preserve fixture/history hashes, command audit and profile boundary. Done is
native model/overlay/identity parity and atomic failure through the published
client bridge, not graphical acceptance. Encounter spawn-preview ownership,
Item/Trigger composition and root/tab routing remain required afterward.

**Loader-boundary finding before verification:** the reused string preview loader
also accepts existing local `.mdl` paths (`preview_scene.cpp:3990`). Resource names
from received rows must not enter that file branch. Extract its existing
resource-manager acquisition branch and use it at model-resref call sites;
retain explicit file loading only for user-selected model previews. This removes
filesystem probing from resource-name loads without adding a name whitelist or
another cache. Add a negative fixture with an existing local model outside the
catalogue; received Sound/Store/Waypoint names must retain missing-model fallback
instead of reading it. This is an input-boundary correction, not a wire change.

**Measured native correction:** after making the parity fixture's geometryless
models explicit local winners, both native and received Waypoints produced two
scene-light rows for one model light. The blueprint helper and standalone
finalizer each appended it. Revise this gate to append authored lights exactly
once: defer the helper's append when the standalone finalizer will perform it;
retain immediate lights for existing file/Area helper callers. Assert one light
in both standalone paths and rerun the shared scene checks. This removes duplicate
work/data without changing light values, wire data, model selection or UI layout.

<a id="legacy-received-helper-scenes--evidence-2026-11-09"></a>

## Received helper scenes — evidence, 2026-11-09

Implemented the preceding contract in the existing viewer and client bridge.
Seven new CPU tests cover published helper scenes, the complete profile-record /
codec / acquired-assets path, missing and unavailable models, atomic invalid and
stale inputs, local-file isolation, whole-batch preflight and the 16-owner bound.
All **86 unique CPU tests pass with zero skips**: 7 helper-scene, 68 existing
scene/session and 11 helper-record/acquisition cases. Runs were sequential, at
most 25 cases per process, each with an external 60-second timeout. The final
test-process handle is now missing; its five completed command records and XML
reports each confirm return code zero and the exact executed case list.

The native comparison captures three Sound variants, Store and Waypoint through
the actual profile producer and information-record codec. Every owner imports a
geometryless test model with one authored light; received and native model
transforms, lights, overlays and metadata agree. Standalone Sound retains neutral
0.25 model scale and source-position overlays; the positional fixture contains
944 Sound dots. ViewerSession installation, ticking and release preserve local
objects even when an external owner numerically collides with a local handle.
Warnings and scene data survive destruction of the acquisition job and input.

The strengthened fixture exposed **two Waypoint light rows for one authored
light** before the fix and **one afterward**. Its original form had accidentally
compared two empty Waypoint fallbacks because an installed real mesh outranked
the CPU model. The corrected fixture makes its test-owned MDL container the
explicit local winner and asserts model presence before comparing. Initial and
pre-fix XML/logs remain in the evidence directory. Existing file/Area Waypoint
callers retain immediate light assembly; standalone finalization now adds once.

Received model names now use resource-manager acquisition only. A negative test
supplies an existing absolute model-file path outside the catalog: Sound/Store
keep procedural fallbacks and Waypoint keeps its empty warning scene. The same
file still loads through explicit user-selected local model preview. No new
resource cache, protocol family or name whitelist was introduced.

Builds of `rollnw_browser_scene_test` and `rollnw-client` completed at `-j2`.
Initial missing test includes and a new float-promotion warning were corrected;
the final build retains the existing vendored Taskflow/std::function warnings.
No GUI, GPU, offscreen renderer or install was run. No source-project or NWN_HOME
files were written. Fixture hashes, the 129-command ledger, profile-boundary
check, formatting and whitespace checks are recorded by
`tmp/server-client-verification/received-helper-scenes-verify.py`; command/XML,
build logs and source/binary hashes are in the corresponding `received-helper-scenes-*`
artifacts. Retained history remains byte-identical to `04f0ccdee`.

Final self-check: the batch contract, ownership, bounds and failure behavior are
implemented; native composition and existing resource publication are reused;
no new network wait or duplicate scene algorithm was added. Costs remain the
existing selected-model imports and bounded overlay generation; no latency or
GPU performance improvement is claimed. Normal routing still requires Encounter
spawn-preview authority/lifetime, Item/Trigger composition and root/tab lifecycle
integration. Graphical parity, hardware GPU, Windows and the overall plan remain
unverified; this checkpoint does not enable authoring or change the installed app.

<a id="legacy-resource-root-blueprint-ownership--implementation-contract-2026-11-09"></a>

## Resource-root blueprint ownership — implementation contract, 2026-11-09

Tier 2 continuation of Encounter preview ownership. The existing renderer reads
the first 16 Encounter spawn references, loads each Creature and its equipment,
and composes the successful results into a grounded grid. The server must perform
that native loading. Catalog-only admission cannot load a referenced Creature
supplied solely by a HAK/base resource; silently substituting catalog documents
would also change resource precedence. This gate supplies the missing resource
entry point to the existing bounded owner, before adding host preview lifetimes
and selected display records. It does not enable a client-selected resource load.

**Patterns & Conventions Found:** `catalog_blueprints.cpp:251` reads exact catalog
roots, then follows resource-manager Item dependencies; `:358` materializes only
the frozen bytes, revalidates profile layouts/counts, and rolls back new objects
on failure. `ResourceManager.cpp:520` already provides atomic bounded resource
reads through its registry. `preview_scene.cpp:3141` and `:3197` preserve Encounter
row order, repeated references, missing-row warnings and the 16-row prefix.
The real `renderer/equipped_bow/pause_test_enc.ute.json` fixture has two identical
`pause_test_arch` references; duplicates need distinct preview instances, not
deduplicated gallery rows. Existing Creature `drorry.utc.json` admission includes
nested/repeated Item references. Reuse these sources and the existing CPU tests,
`require_with_context`, path conversion helpers and formatting conventions.

**Architecture Decision / Component Design:** add `BlueprintResourceRoot` values
(owner-local numeric ID and resource key) and `read_resource_blueprints` beside
the catalog reader. Both readers feed one private closure/cost transform; keep
exact catalog reads unchanged and use registry winners for resource roots. Output
uses the existing `CatalogBlueprintSources` layout, and the existing
`CatalogBlueprints` owner materializes/releases it. Its `documents` are explicit
owner-local IDs for this new entry point; no synthetic browser catalog or path
resolver is needed. Retain the resource key in each native root receipt and reject
reuse of an ID for another key, even if costs match. This is bounded identity
validation on the existing owner, not persistent identity or a wire addition.

**Batch contract / data flow:** server owner-thread input is world/catalog epoch
plus 0..4 rows, IDs in 1..100000 distinct within that owner, valid resource keys
for the existing nine standalone types. Repeated keys with distinct IDs preserve
row order and create distinct native graphs. Preflight the entire batch before
IO. Registry must remain frozen and in the same service/resource generation.
Read at most 16 MiB of root bytes, then acquire and parse the closure under the
existing 64 MiB byte-column, 1,048,576 structural-entry, 100000 source/edge/object
and depth-64 bounds. Dependencies are read once per key; repeated roots keep
their separately owned byte rows and expanded native charges. Invalid/missing,
empty, oversized, cyclic or generation-changing inputs fail with contextual
diagnostics and preserve prior outputs. No native allocation occurs until the
existing materializer rechecks the frozen batch. A host must retain the ID/key
mapping and release the separate preview owner before service shutdown.

**Platform, cost, simplification:** Linux server with synchronous local file/HAK
reads on the owner thread; CPU-only verification. Common demand is one selected
Encounter, with up to 16 roots processed in existing four-row batches. Sources
are stable for a frozen resource epoch; preview handles live until their owning
selection is released. ASSUMPTION: production spawn-count distribution and
request rate are not measured — no latency claim follows. Work scales with
source bytes/edges and expanded native objects; the added resident storage is one
resource key per occupied owner slot (at most 64). The closure traverses contiguous
source/edge arrays; ObjectHandles are required native identity at materialization,
not a new pointer-based lookup structure. Reuse removes a second parser, serializer,
resource-precedence implementation, native loader and cleanup path. No worker,
new cache, UUID policy, GUI change or network protocol is introduced.

**Implementation Map / Build Sequence / done:** modify `catalog_blueprints.hpp`
and `.cpp`, extend `server_catalog_blueprints.cpp`, and update this plan. First
factor the shared closure, then add root preflight/acquisition and receipt-key
validation. Verify mixed formats, duplicate roots, exact catalog-vs-registry
precedence, installed resource inputs, owned bytes after file removal, native
graph parity/reuse/release, key-alias rejection and all existing boundary failures.
Build `rollnw_workspace_targets_test`, server and client at `-j2`; run CPU cases
sequentially, <=25 per process with external 60-second timeouts. Preserve fixture
hashes, retained history, command ledger and profile boundary. Failure to retain
ordinary native graph parity or to reject atomically disproves this design.
The following gate still must supply profile-owned spawn selection, aggregate
preview admission, parent-scoped lifetime and received gallery composition before
normal routing; this prerequisite alone does not complete Encounter previews.

<a id="legacy-resource-root-blueprint-ownership--evidence-2026-11-09"></a>

## Resource-root blueprint ownership — evidence, 2026-11-09

The shared source-closure transform now accepts exact catalog roots or explicit
resource roots. Both use the same parser budgets, dependency graph, reflected
layout charges, native materializer, resident limits and release path. Resource
selection stays in the existing registry; no new precedence rules or filesystem
lookup were introduced. Native root receipts retain the resource key so an ID
cannot silently refer to another resource with identical costs.

All **56 unique CPU tests pass with zero skips**: 26 blueprint cases (7 new) and
30 catalog/Area regression cases. Four sequential processes ran at most 25 tests
each, under external 60-second timeouts. Evidence includes:

- Exact catalog bytes remain distinct from the registry winner for the same key.
  Repeated root rows retain order and separate bytes; nested Item dependencies
  are acquired once per key and charged per expanded use.
- The real Encounter fixture's two identical Creature references produce distinct
  native handles with ordinary-loading parity. After captured source files are
  removed, materialization performs no new source reads. Reopening returns the
  same retained handles; releasing one leaves the other valid.
- The installed `drorry` resource retains its complete **nine-object** native
  inventory/equipment graph, matches ordinary loading and releases all descendants.
- Invalid final rows reject before resource reads. Missing/empty/malformed sources,
  cycles, unfrozen/replaced epochs and the aggregate 16 MiB root-read budget preserve
  prior outputs. The existing native-allocation rollback, resident-budget, capacity,
  profile-layout and shared Area/blueprint accounting tests still pass.
- Equal-cost resource-key aliasing rejects before native allocation and retains
  both prior handles and owner receipts. The native root receipt measures **56
  bytes** on this Linux build, or 3584 bytes for the existing 64-slot table.

The first build found ambiguous `Resource` constructors in new test initializers;
explicit `Resref` values corrected those. The first test run then exposed a real
diagnostic omission: cycle detection retained numeric source indices but omitted
root resource names after the acquisition loop unwound. The shared closure now
captures root names at that failure boundary, only formatting them on failure.
The failing command/XML/log is retained as `resource-blueprint-roots-missing-context.*`.
Final builds of the target tests, server and client pass at `-j2` without warnings.

Command records, XML, build logs, fixture/source/binary hashes and the verifier
are under `tmp/server-client-verification/resource-blueprint-roots-*`. The
129-command ledger, profile-boundary, formatting and whitespace checks pass;
retained history is byte-identical to `04f0ccdee`. Fixture hashes cover the two
Encounter inputs as well as the prior 17 fixtures. All builds/tests are terminal;
no GUI/GPU/offscreen execution or installation occurred, and no project or NWN_HOME
data was written.

Final self-check: the documented bounded batch contract and atomic errors are
implemented, common source parsing is shared, identity remains ObjectHandle, and
all source/owner lifetimes are explicit. No new parser, native cleanup algorithm,
worker or protocol family was added. Runtime latency and GPU behavior were not
measured, and no improvement is claimed. Profile-owned Encounter selection,
aggregate preview admission, parent-scoped retention, selected display records
and received gallery composition remain required before switching normal tabs.
This is a tested ownership prerequisite, not completion of Encounter integration
or the overall plan.

<a id="legacy-profile-preview-source-selection--implementation-contract-2026-11-09"></a>

## Profile preview-source selection — implementation contract, 2026-11-09

Tier 2 continuation. Before retaining Encounter children, obtain their ordered
resource selection from the selected profile. `preview_scene.cpp:3141` currently
reads the NWN Encounter propset in the local renderer; duplicating those field
names or the Creature resource type in the server would violate the profile
boundary. `Resource` already has a registered native Smalls value type in
`core.types`; use it rather than adding a resource wire format or a second parser.

**Patterns & Conventions Found / Architecture Decision:** add the optional
`preview_resources(array!(object)) -> array!(core.preview.Resources)` profile hook.
`runtime.cpp` validates optional display signatures during bootstrap;
`profile_displays.cpp` already batches owners, roots VM results, copies bounded
output and captures error context before unwinding. Reuse these paths. A small
`ProfilePreviewResources` result contains total source rows, the ordered resource
prefix and a whole-selection diagnostic. The core contract identifies no profile,
propset, object class, resource family or GUI layout. NWN selects only Encounter
spawn resources through `standalone_preview.smalls`, preserving duplicates and
empty references; other owners return no preview children. Missing Encounter
state reports absence without materializing it. Missing hook is a supported empty
selection for profiles that need no child previews.

**Data / batch transform:** 0..16 distinct live full ObjectHandles -> exactly the
same number of owned results. Each result has a nonnegative total <=INT32_MAX and
exactly `min(total,16)` resource rows in source order. An unavailable selection has
zero rows/total plus a diagnostic. Empty resource names remain explicit failed
rows for the later host loader; this preserves the original gallery row indices.
Resource type values must identify concrete registered formats; supported native
blueprint types remain the materializer's separate admission. Names require valid
UTF-8, no NUL and <=4096 bytes; diagnostics have the same text rules and <=16 KiB.
Owned output is bounded to 1 MiB including retained capacities. Validate handles
and output capacity before executing the hook. Invalid signatures, counts, text,
resources, stale/repeated handles or VM failures reject without replacing output.
No native allocation, resource IO, read grants or network traffic occurs here.
Resource-name interning follows the existing kernel lifetime; other output owns
its values and survives VM source compaction.

**Platform, cost and simplification:** Linux native owner thread, CPU only.
The actual Encounter fixture has two repeated references; the native renderer
uses at most the first 16 regardless of the complete list size. Common demand is
one selected root; batch validation and copying scan contiguous arrays with
predictable bounds checks. ASSUMPTION: production selection frequency and spawn
distribution are unmeasured, so no latency improvement is claimed. Source data is
stable within a capture and may change at the next authoritative sequence. Cost
is bounded selected-owner/selected-prefix VM work and metadata copying. Retain
the existing VM gas limit; no object scan, preload of all spawn documents, new
cache or asynchronous worker. Full handles are required native input identity;
the result is value data with no native object pointers. Do not add another
record protocol or preview-specific client command.

**Component Design / Implementation Map / Build Sequence:** add the native result
header and `core.preview` data declaration; extend the optional-hook registration,
runtime method and NWN producer. Document the hook in `profile-packages.md` and
extend the profile-boundary guard. Tests cover native Encounter prefix/duplicates,
missing state and unchanged authored/native data, alternate and absent hooks,
malformed outputs, stale handles and retained values. Then feed the result into
the resource-root owner verified above. Host integration still must bind those
temporary graphs to the parent view's sequence/lifetime, apply aggregate resident
admission, and supply only admitted objects to selected display capture. Closing
or replacing the parent must release its preview graphs before resource/service
replacement. Those lifecycle and received-gallery gates are not proven by this
producer gate. Build at `-j2`; CPU tests remain sequential, <=25 per process under
60-second timeouts. Done here is native/alternate-profile selection parity with
atomic owned results and no profile identifiers in shared code.

<a id="legacy-profile-preview-source-selection--evidence-2026-11-09"></a>

## Profile preview-source selection — evidence, 2026-11-09

Implemented the optional batched `preview_resources` hook and its bounded owned
result. NWN selects Encounter spawn references in the profile; an alternate
profile selects Item resources for unrelated owners without NWN schemas. The
shared runtime validates identities, shape, concrete formats, text and retained
metadata before replacing any caller output. Selection itself reads no resource
bytes and creates no native objects. The existing resource-root materializer
remains responsible for subsequent native loading.

**Verification:** 129 unique CPU cases passed with no skips: 8 new selection
cases, 58 existing profile cases, 7 helper cases and 56 catalog/ownership cases.
Processes ran sequentially, at most 25 cases each, with external 60-second
timeouts. The NWN test preserves a 19-row list's first 16 entries, including
duplicates and an empty reference, without changing authored serialization,
native counts or spatial counts. Missing Encounter state reports absence without
creating a propset. Real selected resources feed the frozen blueprint reader and
materializer: two equal Creature references produce distinct handles and 18
native objects, then release back to the original count. Alternate output remains
unchanged after provider globals change and a full VM collection. Missing hooks,
invalid signatures, stale/repeated owners, malformed results, invalid text and
formats, and the 1 MiB aggregate limit have explicit checked outcomes.

The test, server and client targets built at `-j2`; final incremental build logs
contain no warnings or errors. Initial compilation exposed a test handle
initialization error, and the first test launch aborted before running cases
because Smalls does not accept a qualified struct literal. Both were corrected;
the failed logs are retained separately from passing results. This test-launch
failure is not evidence about the user's historical desktop freeze. All three
build trees contain source-matching preview/profile scripts. No graphical client,
GPU test, installation or source-project write was performed.

Evidence is in `tmp/server-client-verification/profile-preview-resources-*`,
including the sequential runner, per-process commands/logs/XML, build logs and
verification manifest. The verifier checks the 129-command audit ledger, profile
boundary, changed C++ formatting, whitespace, 19 unchanged fixtures, script copies
and the historical suffix against `04f0ccdee` byte-for-byte.

**Simplification / final self-check:** reused native Resource values, optional
profile-hook validation, VM roots, contextual errors and frozen blueprint loading;
added no wire message, resource parser, worker, download path or GUI schema. Bounds
and atomic failure behavior are covered by tests; full ObjectHandles remain the
input identity and no native pointers escape. No performance improvement is
claimed. Parent-view retention, aggregate native admission, selected-record
capture and received Encounter gallery integration are still required. Windows,
GPU/graphical parity and normal tab routing were not verified by this gate; the
overall plan remains incomplete.

<a id="legacy-parent-owned-preview-graphs--implementation-contract-2026-11-09"></a>

## Parent-owned preview graphs — implementation contract, 2026-11-09

Tier 2 continuation. Input is a batch of at most four explicitly opened, live
standalone catalog roots. Output is an aligned server-owned selection at each
existing authority slot: parent full ObjectHandle, authoritative sequence, total
source count and at most 16 ordered rows containing Resource, child ObjectHandle
or a contextual failure diagnostic. It is retained once per parent/sequence;
reopening the same parent reuses children and failed-row results. Preview children
are not authored descendants and receive no authority registration or client grant.

**Patterns & Conventions Found / Architecture Decision:** `CatalogViews` already
maps allocation receipts to stable authority indices, and `release_catalog_views`
runs after transport request/close processing. Extend that owner with preview
selections and a separate `CatalogBlueprints` pool. Resource-owner IDs are derived
from parent slot and source ordinal in that pool, never confused with catalog IDs.
Use the selected profile's `preview_resources`, `read_resource_blueprints` and
`load_catalog_blueprints`; no new loader, network message or NWN policy. Explicit
object opens prepare previews before subscription admission. Views that fail
admission are reclaimed by the existing unpinned sweep.

**Real data / lifetime:** the NWN fixture selects repeated Creature references;
the native gallery keeps up to 16 and skips unavailable rows independently. The
common request is one parent, with up to four parent requests per batch. Resource
registries and native services remain fixed on the owner thread during the call.
ASSUMPTION: production request rate, gallery-size distribution and cold-load
latency are unmeasured; this step makes no performance claim. A resource failure
is an unavailable row, not loss of other valid gallery rows. Invalid parent,
profile output, epoch or aggregate metadata rejects atomically. Reuse is legal
only for the same full parent handle, sequence and service/resource generation.
The sweep releases children before their parent on last unpin, and discards stale
preview sequences/resource generations even if the parent is still pinned.

**Admission / cost:** Area, standalone and preview roots share 64 native root
slots, 100,000 objects and 64 MiB accounted source bytes. Blueprint pools also
share their existing payload/fixed-byte and structural-entry limits; these are
admission charges, not RSS estimates. Retained preview metadata across all slots
is bounded to 1 MiB; individual contextual diagnostics must fit 16 KiB. Inputs and
results are traversed by contiguous indices; native handles are required only for
kernel identity. Temporary frozen source batches use existing limits and are
released after materialization. Source acquisition/materialization attempts up
to four rows together; only a failed group is retried as size-one batches so one
missing/malformed resource does not suppress unrelated rows. Existing children
are never recopied or reloaded on an ordinary repeated open.

**Component Design / Implementation Map / Build Sequence:** extend
`catalog_views.hpp/.cpp` with the retained rows, shared accounting, batched preview
population and cleanup. Invoke population from the existing transport object-open
route. Extend catalog ownership and transport tests using temporary fixtures and
read-only existing assets. No source-project writes, installs or GPU execution.
Build at `-j2`; tests stay sequential, <=25 cases/process and timeout 60 seconds.

**Simplification / done:** reuse the parent's reader count instead of another
subscription/refcount system. Derive child receipt IDs instead of allocating
persistent IDs. Cache successful and unavailable rows once per parent sequence;
retain no source bytes after load. Done requires repeated-open reuse, distinct
duplicate-reference graphs, last-reader cleanup, stale-sequence/resource cleanup,
shared-budget rejection in both load orders, malformed/missing-row isolation and
atomic invalid-batch behavior. Source files and authored parent values must stay
unchanged, and children must remain outside grants/bindings. Selected-record
context and received gallery composition remain the next integration gate; this
ownership step cannot prove the normal gallery or full plan complete.

<a id="legacy-parent-owned-preview-graphs--evidence-2026-11-09"></a>

## Parent-owned preview graphs — evidence, 2026-11-09

Explicit server catalog object opens now retain the selected profile's preview
children at their parent's authority slot. Repeated opens reuse their complete
native graphs. Resource rows retain source order and unavailable-row diagnostics;
missing and malformed sources do not suppress other valid rows. Children receive
neither authority registration nor client grants. The existing post-request sweep
releases them before their parent after the last reader, and clears stale preview
sequences/resource generations. Whole-call failures preserve existing selections
and release newly allocated children.

Area, standalone and preview roots now share the existing root/source/node
admission totals. Both blueprint pools also share payload/fixed-byte and entry
charges. Retained preview metadata is checked across all parent slots, including
container/string capacities. Resource requests use the existing four-row frozen
loader; only failed groups retry individual rows through that same API. No
resource-source bytes are retained after materialization. No new protocol, UUID,
profile field in shared code, client download path or separate reader counter was
introduced.

**Verification:** all 90 CPU cases passed with no skips: 10 new ownership cases,
8 profile-selection cases, 56 catalog/blueprint regressions and 16 transport cases
(including one new two-client preview test). The transport case opens one parent
from two independent peers, receives only the existing one-frame identity
snapshots, retains two distinct nine-object Creature graphs, denies direct child
queries and returns to the original native-object count after both close. Two
separate parents with duplicate references retain four distinct graphs (36 native
objects); a 19-source parent retains only the first 16 (144 child objects).
Serialization around selection/loading stays unchanged. Missing, empty and
malformed sources preserve usable rows and contextual diagnostics. Metadata
failure rolls back new graphs; stale/repeated/foreign parents reject; sequence and
resource changes clean pinned previews. Source/node budgets are exercised in both
load orders; root/payload/fixed-byte/entry admission also rejects new ordinary
roots when resident previews consume the remaining budget.

Builds used `-j2` and completed without warnings/errors. Tests ran sequentially,
at most 25 per process with external 60-second timeouts. The first transport run
could not bind its loopback listener in the sandbox; the authorized rerun used
local sockets outside it. That run exposed module state left behind by the new
fixture, and an older fixed-index assertion for a named manifest entry. The
fixture now stops its services after cleanup, and the assertion finds the entry
by name. The final 90-case run passed after these corrections. Failed logs are
retained separately from the final passing XML/command records.

Evidence is under `tmp/server-client-verification/parent-preview-graphs-*`:
sequential runner, exact commands and per-process XML/logs, builds and verification
manifest. The verifier checks formatting, profile-boundary guard, all 129 command
ledger entries, 19 unchanged fixtures, build script copies, source/binary/evidence
hashes and the historical suffix against `04f0ccdee` byte-for-byte. No install,
GUI/GPU execution or source-project mutation occurred.

**Simplification / final self-check:** one existing parent reader count controls
child ownership; fixed parent-slot/source indices derive temporary receipt IDs.
Batch source loading, rollback and contextual failure reporting reuse existing
APIs. Common repeated opens perform no source IO; unsuccessful rows are retained
until the parent/sequence is replaced instead of retried on every open. Array
indices organize retained state; full handles are used only for native identity.
Bounds and atomic rejection have direct tests. This is bounded admission evidence,
not an RSS or latency improvement claim. Selected-record context, received
Encounter gallery composition, Item/Trigger completion, normal tab routing and
GPU/Windows acceptance remain open. The full plan is not complete.

<a id="legacy-preview-context-for-selected-records--implementation-contract-2026-11-09"></a>

## Preview context for selected records — implementation contract, 2026-11-09

Tier 2 continuation. Retained preview children currently live in CatalogViews,
whereas selected-record admission/capture consumes ViewAuthority. Move the retained
selection table into ViewAuthority, preserving its stable root-slot indices and
native ownership in CatalogViews. This removes the need for a copied table or a
self-referential pointer when an owner moves. Generic child rows belong in the
existing profile preview contract; server-only parent/sequence/resource-generation
stamps remain in the authority. No client grant or native ownership moves.

**Data / batch contract:** a selected record may receive a host-admitted preview
context: prepared flag, total source count, <=16 ordered Resource/child-handle/
diagnostic rows and a whole-selection diagnostic. Missing preparation is explicit
and contains no rows. A prepared empty selection remains distinct from absence.
The authority supplies context only when the selected owner is its retained
standalone root, and verifies full parent identity, sequence and resource epoch.
Placed/inventory objects cannot obtain a catalog root's children by naming them.
The native-to-VM transform borrows immutable row spans only for the capture call;
no native pointer or borrow escapes. Handles are full ObjectHandles, never IDs
without generation/type, and unavailable rows retain invalid handles.

**Patterns & Conventions / Architecture Decision:** reuse the optional record
provider context convention in profile_displays.cpp. Existing 2/3/4-argument
providers stay valid; an optional fifth `array!(core.preview.Context)` receives
aligned contexts after the owner/arguments/parent/container-root arrays. Runtime
preflight validates every context before any provider runs: shape, concrete
Resource formats, valid UTF-8/NUL-free text, distinct live non-self child handles,
<=16 KiB diagnostics and <=1 MiB aggregate copied context data. Absent context
must be empty. Build VM columns through existing rooted arrays/struct fields and
native Resource conversion; no new native ABI, reflection engine or wire shape.
Providers that do not request the fifth argument allocate no preview VM columns.

**Profile output / next boundary:** NWN adds a toolset-only named gallery-entry
record using this context, with source ordinal, total count, ResRef, availability
and contextual diagnostic. It must also represent an empty/unprepared gallery
without inventing a child object. This gate proves selected metadata delivery
through the existing codec/transport, including two independent parent readers;
it does not claim full received Creature scenes. Full visual capture will need
ordinary typed ObjectHandle references in generic records before client gallery
composition. That shared-reference contract remains a required design step here;
do not introduce profile-specific handle strings, partial IDs or synthetic local
Creature identities to work around it.

**Platform / cost / simplification:** native Linux owner thread, CPU only. The
verified input has duplicate Creature references, unavailable rows and a 19-row
source list capped to 16. Common demand is one parent; at most 16 record selections
are evaluated together. ASSUMPTION: real selected-gallery request rate and cold
visual cost remain unmeasured; no latency improvement is claimed. Retained data is
moved, not duplicated. C++ capture borrows contiguous rows; only requested provider
contexts copy strings/values into bounded VM arrays. Repeated record roles are
charged for repeated context copying. Resource keys remain kernel-interned for the
service lifetime; native service/resources stay fixed throughout capture.

**Implementation map / verification:** update profile_previews/profile_records,
profile_displays and core.preview/replication declarations; move the retained
server table and thread admitted context through workspace record capture. Extend
NWN standalone_preview/profile/information_records and profile-package docs.
Test alternate-profile contexts, missing/empty/invalid/stale/oversized cases before
provider execution, GC-owned outputs, actual NWN entry parity, two-client record
delivery with direct-child denial and stale-epoch rejection. Preserve the existing
parent/context/record, ownership and wire tests. Build at `-j2`; CPU tests remain
sequential, <=25 cases/process with 60-second external timeouts. No GUI/GPU run,
install or source-project writes. The existing scalar wire schema is unchanged;
full gallery visuals and normal routing remain open after this gate.

<a id="legacy-selected-record-preview-context--evidence-2026-11-09"></a>

## Selected-record preview context — evidence, 2026-11-09

Implemented the preceding contract. ViewAuthority now retains the selection table
beside its stable root slots; CatalogViews still owns the native child graphs.
Root unregistration refuses retained previews, and the existing owner releases
children before parents. Full parent identity, authoritative sequence, frozen
resources and resource generation gate capture. Selected inventory or placed
objects do not inherit standalone preview context.

The optional fifth provider parameter carries aligned `core.preview.Context`
values. Existing two-, three- and four-parameter providers retain their contracts
and allocate no preview VM arrays. All supplied contexts are validated before any
source runs. Native rows/text are borrowed for capture only; VM arrays and output
record pages own their copies. Error contexts identify selected owners, context
indices, resource rows, fields and array capacities. The shared API contains no
Encounter fields; NWN alone defines its gallery-entry selection and presentation.

**Verified:** targets/protocol/transport tests and server/client executables build
at `-j2`. **229 distinct CPU checks pass**, sequentially in batches of at most 25
with external 60-second timeouts: six new context/gallery producer tests, 73
profile regressions, 66 catalog ownership checks, 64 record/subscription checks,
three scalar record codec checks and 17 catalog transport checks (one new).
The new checks cover an alternate profile with no NWN schemas; maximum 16-by-16
context batches; unavailable children; prepared-empty versus unprepared selections;
invalid shapes, handles, resource formats, UTF-8/NULs and diagnostics; repeated
input budget accounting; atomic rejection before provider execution; and owned
output across full VM collection and mutation of the VM copy.

NWN gallery entries carry source ordinal, original total, ResRef, prepared and
available flags, plus diagnostics. Empty/absent selections use one explicit
header row (`index = -1`), not an invented object. The existing scalar record
codec round-trips these rows unchanged. Two GNS peers receive identical entries
for two independent `drorry` child graphs while sharing **19 server-native
objects including the parent**. The recorded compressed gallery payload is
**99 bytes**, excluding transport headers; this is fixture evidence, not a
production latency or size guarantee. Child-owner queries and direct child
subscriptions are denied. Before cleanup, stale context is rejected without
replacing the prior snapshot; after transport cleanup, a new request reports
unprepared state and no old child rows. Last-parent close restores native counts.

The initial build found two test aggregate-initializer errors; a later test build
needed a qualified server namespace. Both were corrected. The first context run
also exposed `STACK_FIELDGET requires stack value` for direct field access through
an element of a global inline-struct array in the fixture. Reading that element
into a local context, as production providers already do, makes the mutation
isolation test pass. The general global-array expression remains an unresolved
Smalls issue; no compiler fix or broader support is claimed here. The first
transport run incorrectly assumed stale data could not be swept before socket
arrival. Its replacement verifies admission before cleanup and wire behavior
after cleanup separately. Failed and final logs are preserved. The initial build
also emitted six null-dereference warnings in Taskflow/std::function expansion
while rebuilding the unchanged renderer; final incremental builds pass.

Artifacts use `tmp/server-client-verification/preview-record-context-`, including
the runner, commands, XML, build/failure logs and hash manifest. The 129-command
ledger, profile-boundary guard, formatting, whitespace, source fixture hashes and
historical suffix are checked with that manifest. No GUI/GPU/offscreen execution,
installation, promotion or source-project writes occurred.

**Self-check / next required work:** retained data moved rather than being copied;
provider grouping, scalar wire codecs, error-context helpers and native lifetimes
are reused. Context copies are bounded and requested by provider arity; no new
native ABI, GUI protocol or network version was introduced. This completes
metadata delivery, not full gallery scenes. Design and implement generic typed
ObjectHandle references in records, then full child visual capture, received
gallery composition and normal tab/root routing. Keep this shared record machinery
usable by gameplay; the gallery policy remains toolset/profile-specific. Graphical
parity, hardware GPU, Windows and overall plan completion remain open.

<a id="legacy-object-references-in-selected-records--implementation-contract-2026-11-09"></a>

## Object references in selected records — implementation contract, 2026-11-09

Tier 2 continuation. Gallery entries must identify server-owned children before
full visual rows can be associated with them. The same typed-reference facility
is useful for gameplay records; no Creature/Encounter-specific wire shape is
needed. References convey identity, not authority, native ownership or a promise
that the object remains live after the captured sequence.

**Patterns / decision:** extend the existing DataValueType/RecordPage column path,
record schema admission, InformationRecordPage and RNWV codec. Use the existing
ObjectHandle representation (32-bit ID, 8-bit core type, 24-bit generation), never
strings or truncated integers. Add an object column tag and contiguous object
buffer to runtime record pages and selected-information pages. Keep static data
specs and frozen rule catalogues scalar: explicitly reject object columns there.
Reuse existing source rooting, staged output, byte budgets and error contexts.

**Input / output / contract:** owner-thread batches retain current limits (16
selections, 64 fields, 128 rows/page, 65536 source rows, 1 MiB copied output).
Ordinary heap/inline records may select object scalars or fixed arrays with extent
1..128; generic object types and aliases preserve their reflected type names.
Each cell is either the exact invalid ObjectHandle sentinel or a structurally
valid full handle (non-sentinel ID/generation and a known non-invalid core type).
Malformed partial sentinels/types reject the entire batch. Capture and client
decode do not look handles up in a local ObjectManager. Server request admission
still determines what may be observed; returned references grant no child queries.
The enclosing world incarnation/sequence scopes all references. Captured output
owns the contiguous values after the VM, native objects or connection are gone.

**Wire boundary:** reserve DataValueType tag 5 for objects. RNPS manifest v7 is
required when a selected record schema contains this tag; v1-v6 cannot admit it.
RNWV information-record payload v4 adds a count plus little-endian u64 handles
after each page's existing primitive buffers and supports all existing scopes.
Use v4 when object cells are present; scalar-only/empty responses retain v1/v3.
Decode validates the version, buffer counts, handle shape, aggregate storage and
installed schema before publication. Old versions cannot smuggle object columns
or appended object payloads. Requests, grants and the other view kinds do not
change. Static catalogue wire remains scalar and keeps its existing version.

**Platform / cost:** Linux CPU owner thread, contiguous column traversal and
predictable tag dispatch, no new threads or GPU work. Each object cell costs eight
owned bytes and eight uncompressed wire bytes; v4 adds four bytes per page for the
object count. Actual gallery source evidence is two retained children, with a
16-child cap. ASSUMPTION: gameplay reference distribution is unmeasured; preserve
the general record bounds and make no latency/throughput claim. ObjectHandles are
required external identities; dense offsets still address all local columns.

**Implementation / simplification:** extend record capture and selected-page
capture/validation/codec, update explicit static-data rejection and installed
preview column binding. Add an object field to the existing NWN gallery entry so
the actual producer and two-client path exercise this contract. No duplicate
reference protocol, per-row lookups, local surrogate objects or new grants. Reuse
batch transforms and preserve scalar bytes. Tests cover heap/inline/fixed-array
capture and GC, high generation/ID bits, exact absence, malformed handles, empty
pages, version downgrade/truncation, budgets, schema mismatches, static rejection,
alternate profiles and real retained gallery children over two GNS peers.

**Done / next:** prove capture -> manifest -> compressed transfer -> owned received
references with denied direct-child requests. Preserve existing scalar, catalogue,
subscription and preview tests, command ledger and history. CPU only, sequential
<=25 tests/process and 60-second external timeouts; builds at `-j2`, no install.
Full gallery visual providers/decoding/composition and normal routing remain
required after this reference boundary; this does not complete the full plan.

**Observed prerequisite during reference verification:** the existing generic heap
field writer treated a fixed-array value as a four-byte HeapPtr. The new explicit
`object[2]` heap-record fixture therefore lost its 16-byte payload; the same inline
record passed. Correct this localized writer to copy the reflected fixed-array
payload using the existing value-data accessor, and use the existing heap-reference
scanner/write barrier for copied arrays in the three native field-write entry
points. The follow-up GC test also exposed missing string-reference offsets:
`compute_heap_ref_info` tested a primitive string's `contains_heap_refs` flag
before recognizing that the slot itself is a heap reference. Recognize heap slots
first, matching `scan_value_heap_refs`, so fixed string-array fields contribute
their offsets to the existing owner scan. Test heap object/int/string arrays,
including all three native write entry points and mutation of an old owner
followed by young/full collection. These are bounded field-copy/metadata corrections, not a
VM representation rewrite. Also emit `core.object.invalid` explicitly for absent
profile references; zero-filled omitted object fields are malformed under the
reference contract and are not silently normalized.

<a id="legacy-object-references-in-selected-records--evidence-2026-11-09"></a>

## Object references in selected records — evidence, 2026-11-09

Implemented the contract above across native capture, manifest declaration,
bounded wire encoding/decoding, host page capture and installed client column
bindings. Each returned object reference preserves ID, type and generation and
remains scoped by the enclosing server incarnation/sequence. The shared protocol
contains no NWN gallery or character-field names. NWN supplies its gallery's
`child` field in its existing profile provider; receiving that field grants no
additional queries. Static specs/catalogues still reject runtime references.

Linux CPU verification passes **316 distinct tests**, including 12 new tests:
37 record/profile-provider checks, 67 display/profile checks, 66 object-owner
checks, 48 subscription/inventory checks, 25 static-data/catalogue checks,
49 protocol checks, seven client binding/decoder checks and 17 loopback transport
checks. Runs are sequential, at most 25 tests per process, with external 60-second
timeouts. Six targets build at `-j2`: workspace targets/protocol/transport tests,
browser tests, server and client. No GPU, offscreen rendering, application
installation or source-project writes are part of this verification.

The tests preserve high handle bits and exact absence across heap/inline records,
fixed arrays, page boundaries and area/module/standalone scopes. Malformed
handles, counts, versions, truncated/trailing bytes and excess storage reject
without replacing prior values. Scalar-only and empty record payloads retain
their previous versions. The two GNS clients receive the same retained child
identities through independent subscriptions; direct-child requests remain
denied and stale preview state produces an explicit invalid reference.
In the two-child fixture, each peer's compressed gallery record transfer measured
106 bytes; the previous metadata-only checkpoint recorded 99 bytes. This is a
fixture measurement, not a gameplay bandwidth bound.

The first capture run exposed omitted invalid sentinels and the fixed-array
copy bug. Follow-up collection checks exposed the missing string-array reference
offsets. The final tests exercise script assignment plus all three native field
writers, including old owners receiving young strings followed by minor/full GC.
Failed runs remain evidence; their outputs are not counted as passing runs.
An initial test initializer compile failure and a new narrowing warning were
corrected. Unchanged code emitted six Taskflow/std::function warnings and one
older test narrowing warning in the initial build; the final incremental build
does not establish a warning-free clean build.

Simplification/self-check: reuse the existing record buffers, schema reflection,
validation budgets, reference scanner, compression and transfer queues. No new
object registry, native client replicas, grants or profile-specific wire messages.
The eight-byte reference/cell and four-byte v4 page-count costs are explicit;
no latency or gameplay-load claim is made. The command audit retains all 129
ledger entries, the profile-boundary and formatting checks pass, 19 fixture hashes
and 17 build-script copies match, and the historical suffix remains byte-identical
to `04f0ccdee`.

Evidence: `tmp/server-client-verification/record-object-references-*`, including
bounded test commands, XML/results, failure/build logs and a hash manifest.
Full gallery visual providers/decoding/composition and normal standalone routing
remain required. Installed applications stay at `2730ba0cf`; graphical parity,
hardware GPU, Windows, gameplay load and overall plan completion are unverified.

<a id="legacy-gallery-visual-records--implementation-contract-2026-11-09"></a>

## Gallery visual records — implementation contract, 2026-11-09

Tier 2 continuation of `d501ed1e2`. Existing gallery entries identify retained
server children, but contain no data with which to draw those children. Complete
this path using the existing resolved visual providers and received-object scene
pipeline; normal tab routing and graphical parity remain subsequent acceptance
work, not waived requirements.

**Patterns / decision:** `nwn1.visual_records` already supplies full resolved
setup, model/material/attachment and light rows. `core.visual` reads these values
without rerunning equipment rules. `WorkbenchObjectPreviews` already owns the
renderer inputs, and `NwnObjectAssets` already acquires installed/module assets
with existing precedence. Extend their actual data boundary; do not instantiate
client Creatures or request child grants. The current native gallery lays out up
to 16 children in a centered grid; that presentation is the composition baseline.

**Input / transform contract:** Linux owner-thread, CPU-only. The host provides
at most 16 parent contexts, each retaining up to 16 selected children, ordered by
source index. Common observed fixtures contain two independently loaded children;
missing sources retain unavailable entries. ASSUMPTION: production gallery row
counts beyond the existing 16-child prefix are unmeasured; preserve that bound.
Three profile providers gather available children in one flat batch, reuse the
existing visual producers, then scatter owning flat records back to parent order.
Setup/model/light records add one integer entry index; entries retain the only
ObjectHandle column. No protocol kind, wire version, client authority or native
ownership change is needed. Unprepared/empty parents have only the existing entry
header and empty visual records. Invalid contexts, child types or arguments fail
atomically. Missing sources have entries but no visual rows.

**Client boundary:** four installed consumer roles (setup/models/lights/entries),
with at most 13 columns in the two indexed visual shapes. Record/field names remain
profile declarations. One parent gallery request selects all four roles; the
parent is the single retained request scope, while all entry/visual transforms
are batches. Correlated complete pages become an owned entry table and contiguous
visual objects, using entry indices to map to dense objects. Require one setup
per available child, no visuals for absent children, no duplicate child identity,
indices within the entry prefix and valid primitive values. Reuse ordinary object
value decoding and final validation. The owned visual batch admits up to 16
children; ordinary direct object requests keep their existing five-owner limit.
Empty galleries retain their diagnostics and require no asset acquisition.
Malformed/mismatched/stale data preserves the entire prior output.

**Cost / simplification:** one gallery request instead of per-child subscriptions;
linear traversal of bounded rows, four extra uncompressed bytes per visual row
for its entry index, and temporary profile arrays bounded by 256 gathered children
and existing 16384 native model/light limits. Dense indices address client rows;
ObjectHandles remain external identities only. Existing 1 MiB snapshot budgets,
compression and queues remain enforced. No latency or gameplay-load claim. Do not
add a second visual schema in C++, speculative caches or a GUI protocol.

**Observed asset boundary:** the common preview helper currently admits only eight
rigs, which cannot consume the existing 16-child gallery prefix. Raise that bound
to 16, keeping the 16384 model-row limit and all graph/transfer budgets. At three
candidates per rig this makes at most 48 location lookups, below the existing
128-resource batch bound. Verify 16 unique external children share one coalesced
asset graph, optional/local assets preserve current behavior, and 17 rigs reject
without replacing the previous job. Do not split a gallery into independent
acquisition jobs merely to retain the older eight-rig bound.

**Implementation / done:** add profile gallery visual projections and declarations;
extend installed bindings; factor existing row decoding for both direct objects
and galleries; verify native equality, unavailable/empty states, the 16-child
limit, alternate field names/order, multi-page model rows, bad indices/identity,
atomic rejection, no client-native objects and two-peer transfer without grants.
Then connect owned gallery rows to paced assets and the existing centered-grid
scene composition, preserving warnings, lights, pose and external identities.
Normal application routing, graphics, hardware/Windows checks and all later plan
gates remain required. Build at `-j2`, run sequential CPU-only tests in batches of
at most 25 under 60-second external timeouts, retain fixtures/history and the
129-command audit. No install or source-project writes.
