> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-profile-owned-startup-model-residency--2026-10-29"></a>

### Profile-owned startup model residency — 2026-10-29

Tier 1 implementation within gate 2, using cpp-expert-architect. Finish the
user-requested startup residency policy before combining creature rig resolution
with the remaining complete-area asset preparation. This slice retains parsed
CPU models, not GPU allocations or complete scenes.

**Frame / data / platform:** five actual shared NWN UI consumers load
`gi_sound_area`, `gi_sound_pos`, `gi_sound_rndm`, `gi_store` and `spawnpoint`.
The selected profile will declare its own ordered names. The most common input
is that stable five-name list; duplicate names coalesce. Resource/service
publication is volatile, while names/models are stable within a generation.
Linux owner-thread parsing is synchronous; perform at most one root parse per
frame, not a claimed millisecond budget. Existing `browser_catalog.cpp:27`
classifies MDL/material/texture support as startup resources, and
`browser_commands.cpp:156` mounts them before ready. Thus this browsing path can
preload from complete installed/cache bytes without network-backed lookup.
ASSUMPTION: five observed helper models are a useful initial preload set —
affects resident memory/startup parse work, not correctness or a speedup claim.
Future selective startup acquisition must complete model dependencies before
using this same synchronous consumer.

**Patterns & Conventions Found:** `smalls/runtime.cpp:483` validates optional
selected-profile display hooks; `profile_displays.cpp` copies owned bounded
results without leaking VM borrows. Add an optional `startup_models() ->
array!(string)` hook there; absence is an empty declaration. NWN names live in
`nwn1/profile.smalls`, never core/client constants. `ModelCache::acquire_models`
already shares generation-aware parsing. Legacy `release_models` currently
erases a source on its final name pin, even after preloading; the real spawn
marker consumer uses that path. A cache-owned residency flag avoids an external
owner holding model leases across service teardown.

**Architecture Decision / batch contracts:** profile declaration output is an
owned ordered, canonical, deduplicated name batch. Reuse the display contract's
4096-row / 16-MiB string-storage bounds and Resref name-length limit; malformed
hook signatures reject profile bootstrap, malformed results preserve output and
report errors. Missing optional hook yields an empty batch. No object handles,
profile schema inspection or resource reads are needed to declare names.

`ModelCache::retain_models(names)` reuses the existing batch acquisition and
marks successful rows resident until cache clear/service teardown. Invalid,
missing or malformed rows fail independently and retain no new residency. Final
legacy release drops retired versions but keeps a resident current entry.
Generation checks still require a fresh source; retention never returns stale
bytes. Pointer-heavy cache internals remain the existing parsed-model API, not
new scene identity; the new caller retains only names and numeric cursors.

Client warmup owns names, a cursor and generation stamps. Read the stable
declaration once per service generation; resource publication restarts the same
batch. Otherwise process the next name through the batch cache path (count one),
then return to event handling. Missing
or malformed optional preloads report a warning once per attempt/generation and
continue on later frames; normal renderer fallback remains authoritative. A bad
declaration reports once and waits for a service-generation change. Run from the
normal backend poll only while disconnected/local resources are ready or the server
session is ready; never during dependency/catalog/cache startup. No popup, input
blocking, new network request, GPU upload or automatic document opening.

**Implementation Map / Data Flow:** extend ModelCache's existing payload/release
and batch API; extend Runtime/profile hooks and NWN declaration; add
`tools/client/startup_models.*` to client_core and call from the existing backend
poll. Profile -> owned names -> one root per poll -> existing generation-aware
model parse/cache -> resident reuse; resource change -> restart the same pass;
service/cache teardown -> residency release. Add cache, alternate-profile and
client-poll tests; update the boundary guard and profile package contract.

**Cost / simplification:** one flag per cache entry, one owned name vector/cursor
per client and one parse per declared root per resource generation (cache hits
reuse sources). Profile declaration runs only once per service generation.
Resident memory scales with parsed roots and their supermodels, not area/object
count. Declaration iteration and acquisition batches are linear;
name deduplication/cache access use existing hash tables. No persistent external
leases, second cache, manual name-pin owner, worker, configurable scheduler or
protocol additions. Optional preload failure does not add a connection-failure
state. No performance improvement is asserted; GPU residency remains separate.

**Build Sequence / done:** implement profile declaration and retention, then
paced client integration. Verify alternate-profile names, missing hook, invalid
signature/results and copied ownership; retention through legacy load/release,
generation replacement, missing/corrupt sources, duplicates and clear; actual
client warmup pacing, one-pass completion, failure continuation and restart after
publication/service replacement. Build at `-j2`; run focused cache/profile/client
and existing browser regressions, formatting, ledger, profile guard and retained
history checks. No GUI/GPU or Windows runtime claim. Evidence of stale model
reuse, unbounded retries, changed ordinary cache eviction or service-lifetime
borrows fails this slice. Creature rig recipes, complete area scene ingestion
and graphical acceptance remain explicit later work within gate 2.

**Implemented / verification result:** the selected profile now supplies an
optional startup model batch. NWN declares its five observed shared marker
models in its own package. Runtime validates/copies/canonicalizes/deduplicates
the declaration without importing profile policy. The normal backend poll warms
one root per call only after resources are ready. Names are read once per service
generation; resource publication restarts that same batch. Optional failures
warn once per attempt and allow later rows/navigation to proceed.

The existing model cache owns residency, so no client lease survives allocator
teardown. Retained sources survive legacy load/release use; ordinary nonresident
entries keep their existing eviction behavior. Replacement still checks resource
and service generations. Final legacy release clears retired versions even when
the current source is resident. Cache clear and service shutdown release residency.
No resource request, GPU upload or document opening was added.

Linux evidence (2026-10-29):

- Client/server, browser/native and workspace/profile test targets build at
  `-j2`. The broad rebuild has the previously recorded GCC 16 warnings in
  unchanged Taskflow/std::function preview code. The final incremental build
  has no warnings/errors.
- **148 native/headless tests pass**, including new resident-batch and retired-
  generation cases plus existing ordinary eviction, shared/legacy lifetime,
  malformed replacement, model/source/importer and hand-action regressions.
- **58 browser tests pass**, including four new client warmup tests: one root per
  call, repeated completion without work, legacy reuse, generation replacement,
  failure continuation without per-frame retries and service restart with no
  retained model/service/VM borrow. Existing installed precedence, selected tile
  acquisition, cache/transfer failure and large-transfer cases still pass.
- **65 workspace/profile tests pass**; two optional real-CAF corpus cases skip
  because their opt-in fixture environment was not supplied. Six new profile
  checks cover alternate names without NWN fallback, owned results, missing/empty
  hooks, invalid signatures, invalid names/counts and the shipped declaration.
- The dedicated-server test installation supplies **1 of the 5 declared helper
  models, totaling 1,031 root-source bytes**; that available source parses and is
  retained successfully. This is source-file size, not resident memory or a
  desktop asset-availability claim. Synthetic complete-module fixtures exercise
  all five preload slots; the other four desktop helper assets were not verified
  in this environment.
- **20 headless ClientBrowserWorkspace tests pass** through the real backend
  polling path, using owned local servers and the existing application cache.
  These cover startup, tree/search/area rows, input/scroll handling, tabs and
  close without creating a graphical window. Total: **291 passed, 2 skipped**.
- Profile-boundary guard (including the generic cache and new client consumer),
  all 129 ledger IDs, clang-format, whitespace and unchanged retained-history
  checks pass. Evidence: ignored
  `tmp/server-client-verification/startup-models-{native,browser,profile,workspace}.{xml,log}`
  and `startup-models-{build,final-build}.log`.

**Final self-check / remaining gate:** input/output, bounds, owner/lifetime,
optional failure behavior and costs are explicit. The common case is the stable
five-name declaration with a linear cursor; the cache keeps the existing source
representation. Batch retention and the profile name batch serve count-one
work; the per-client warmup cursor is a true singleton. Simplification reused
one parser/cache, removed repeat profile calls within a service generation and
avoided an external lease owner, manual pins or another cache. No measured
speedup, GPU residency, graphical parity or Windows runtime claim is made.
Creature rig preparation still needs the existing profile's fallback order and
attachment/scaling inputs shared with scene assembly; acquiring a rig name alone
would leave those policy reads unresolved. That work, complete area composition,
GPU/resource lifetime checks and scene installation/applied acknowledgment remain
gate 2 requirements. The current read-only UI route is retained.

<a id="legacy-profile-resolved-creature-rigs--implementation-plan-2026-10-29"></a>

### Profile-resolved creature rigs — implementation plan, 2026-10-29

**Patterns & Conventions Found:** Tier 2 continuation. `profile_displays.cpp`
already validates selected-profile batch hooks and copies owned consumer rows;
`nwn1.creature.resolve_creature_model` already resolves appearance scaling and
hand visibility. `profiles/nwn1/animation.cpp` separately names three fallback
rigs; `preview_nwn_creature.cpp` separately reads the same script struct.
`nwn_model_assets.cpp` already acquires bounded model graphs with catalog/local
precedence and explicit publication. Reuse these paths and snake_case/span/owned
row conventions; remove duplicated policy bridges, not the existing renderer.

**Architecture Decision / data and cost:** Linux owner-thread C++/Smalls runtime,
synchronous native loaders and bounded transport constrain this step. Inputs are
copied appearance/body-variant integers already in visual snapshots, <=4096 per
batch. NWN currently produces three ordered candidates for parts-based creatures
and one for fixed models; shared generic code must not assume those counts or
interpret NWN appearance tables. Selection changes on appearance/variant changes;
profile and catalog generations are stable between resource replacements. Output
owns ordered names, humanoid assembly flag, selected helmet scale, attachment
scale and hand visibility/scale, plus explicit invalid-appearance diagnostics.
ASSUMPTION: these existing renderer inputs are sufficient for base-rig preparation
— affects this boundary; specialized wing mesh filtering remains in the existing
NWN renderer adapter and is not claimed migrated here.

**Component Design / batch contract:** Add consumer rows to ObjectDisplay and
core.display, a typed selected-profile Runtime hook, and NWN producer reusing the
existing appearance resolver. Input integers belong to the profile; it handles
unknown appearances explicitly and retains NWN's non-female variant fallback.
Runtime copies <=4096 rows/16 MiB with finite nonnegative scales and bounded
nonempty resource names; malformed hook results reject atomically. Failed rows
carry an error, not an invented root. No handles, propsets or native objects are
needed for this local projection. Client rig preparation copies these rows,
chooses the first available candidate using the existing catalog index, then
starts the model graph without queue admission or registry publication at begin.
Missing roots, stale scope and malformed data reject without replacing output.
Bindings own the selected name and policy; the renderer's prepared overload uses
those exact bindings. Local previews/load reports and headless action timing use
the same profile producer and fallback order. Consumers release before teardown;
no service or resource references survive preparation calls.

**Implementation Blueprint:** edit ObjectDisplay.hpp, core/display.smalls,
smalls/runtime.{hpp,cpp}, profile_displays.cpp, nwn1/display.smalls and profile.smalls;
add tools/client/nwn_creature_assets.{hpp,cpp} and its browser tests/CMake entries;
update preview_nwn_creature, preview_scene, preview_load_report and nwn1/animation;
extend alternate-profile tests and boundary guard. Read-only UI routing and wire
formats remain unchanged. Dominant cost is O(input rows + candidate names +
acquired model graph bytes); catalog index memory is O(catalog rows), as for tile
jobs. CPU allocations/copies are paid once per preparation, not per rendered frame.
No throughput/latency improvement is asserted without measurement.

**Simplification / done:** reuse one appearance resolver and one model graph;
remove C++ candidate formulas and tolerant ad-hoc field reads. Do not add an
identity layer, speculative rig cache, network lookup inside loaders or GPU
residency machinery. Batch paths serve single rows; existing runtime/service
borrows are necessary call-scoped APIs, while retained graph edges use indices.
Done requires alternate-profile ownership/signature/error tests, NWN fallback
and scale checks, catalog precedence and installed-only zero-transfer tests,
missing/stale/atomic failure tests, and existing load-report/action regressions.
Build client/server/tests, audit ledger and retained-history equality. Graphical
parity and Windows runtime execution remain explicitly unverified; no GUI launch
in this step following the earlier desktop freeze. Complete area composition and
safe graphical installation remain separate gates.

**Implementation / verification — 2026-10-29:** completed the bounded creature
base-rig preparation step. The selected-profile hook owns fallback order,
humanoid assembly mode, attachment/helmet scales and hand visibility/scale.
The NWN producer reuses its existing appearance resolver. Local previews,
load reports and headless action timing now use that producer; the duplicated
C++ naming formula and viewer's tolerant ad-hoc script-field bridge are removed.
The prepared scene overload consumes the acquired binding, including its exact
selected root, and rejects mismatched visual selections before graphics access.

`NwnCreatureAssets` owns bindings and reuses the model job's phases, paced
advancement and explicit publication. No extra lifecycle, native object lookup,
wire fields or client profile table interpretation was introduced. Its graph
covers root dependencies; visible body/attachment rows still need composition
with it at the complete-area gate. The recipe and binding contain owned strings,
not Strings-service references. NWN fallback skips names rejected by the existing
ResRef constructor, preserving the previous overlong-name fallback behavior.

Observed data / cost evidence:
- The installed NWN test fixture exposes 15,100 appearance slots. Projecting both
  variants covered **30,200 rows**: **1,630 fixed-model recipes**, **46 humanoid
  recipes**, and **28,524 explicit invalid/unassigned rows**. This is table
  coverage, not a measurement of creatures encountered in a live module. Among
  usable fixture appearances, fixed-model recipes are the common case.
- The synthetic module-rig fixture acquired one **127-byte root in one request**;
  unrelated model rows stayed unacquired and the registry stayed unchanged until
  explicit publication. Installed HAK/root-fallback fixtures made **zero resource
  requests**. These are correctness measurements, not network or FPS benchmarks.

Linux evidence:
- Client, server and three test executables build with two compile jobs. Final
  incremental build succeeds without warnings. Earlier broad rebuilds emitted
  existing GCC/Taskflow std::function warnings in unchanged code.
- **156 native/headless tests pass**, including source/cache/load-report tests,
  all ClientPickupActions cases and prepared-binding preflight rejection without
  creating a graphics context.
- **63 browser tests pass**, including five new rig-acquisition cases: candidate
  ordering, installed HAK precedence, copied input/policy, duplicate roots,
  missing/invalid inputs, stale registry after another job publishes, malformed
  root bytes and publication discipline. No native creatures are instantiated.
- **70 workspace/profile tests pass; 2 optional real-CAF corpus tests skip**.
  Alternate-profile tests need no NWN schema/resources and cover hook absence,
  signature, owned outputs after service teardown, batch/name/candidate bounds,
  malformed outputs and atomic rejection. NWN tests cover fallback naming,
  female/default variants, scales, hidden hand items and every fixture row.
- **20 headless ClientBrowserWorkspace tests pass**, including the real backend,
  owned child servers, tree/search/selection/input/tabs and shutdown. Total:
  **309 passed, 2 skipped**. No graphical window or GPU test was launched.
- Profile-boundary guard (now including the rig consumer), all 129 ledger IDs,
  formatting, whitespace and unchanged retained-history checks pass. Evidence:
  ignored `tmp/server-client-verification/creature-rigs-{native,browser,profile}.{xml,log}`,
  `creature-rigs-workspace.xml` and `creature-rigs-final-build.log`.

A returned-struct field access exposed an existing Smalls execution failure;
using a local appearance row avoids it. The unresolved compiler/VM investigation
is recorded separately in [temporary struct field access](../../smalls-temporary-struct-field-access.md).
No VM change was made in this slice.

**Final self-check / remaining gate:** bounds, failure policy, ownership and cost
are stated and tested; profile-specific identifiers remain in the profile. Batch
selection serves individual creatures, with contiguous index mappings for action
timing and call-scoped resource borrows only. Simplification removed duplicate
naming/field interpretation and reused the existing graph lifecycle. The graphical
native-versus-prepared parity test now uses frozen bindings after profile data
changes, but its GPU execution remains unverified. Windows execution is also
unverified. Complete area asset composition (tiles, visible body/attachment rows,
rigs and markers), specialized wing compatibility preparation, safe graphical
installation and applied acknowledgment remain gate 2 work. The application
continues using its committed read-only route; editing is not enabled.

<a id="legacy-complete-area-asset-composition--implementation-plan-2026-10-29"></a>

### Complete area asset composition — implementation plan, 2026-10-29

**Patterns & Conventions Found:** Tier 2 continuation. `nwn_tile_assets.cpp:105`
resolves selected SET rows, then starts a graph. `nwn_creature_assets.cpp:15`
resolves profile rigs, then starts another graph. `nwn_model_assets.cpp:198`
already owns paced dependency closure and explicit publication; use one graph.
`view_protocol.cpp:321` writes/validates every snapshot scalar and range; share
that validation without producing a throwaway wire payload. The viewer's
`preview_scene.cpp:2070,2240,2346,2590,2729` supplies the observed body, equipment,
cloak and item selection baseline. `scene_debug.cpp:684` consumes spawn-marker
geometry without uploading textures. Hidden tile meshes still depend on bitmap
presence in the shared importer; CPU roots preserve that condition. `ViewModel::plt_texture` is carried but not consumed
by current scene loading, so it does not justify extra resource requests.

**Architecture Decision:** decoded area snapshots -> shared structural/budget
validation -> selected-profile row uses and helper recipes -> installed/catalog
availability -> selected SET resolution -> one model dependency graph -> explicit
publication. Profile code owns equipment-slot policy and helper model names;
consumer code owns range/flag validation, ordered first-row grouping, indexes and
availability. Keep the existing native/GPU renderer and UI routes unchanged.
Plan B is a diagnostic preserving the previous view, not a project-directory
fallback. No file edits, document/inventory acquisition or scene acknowledgment.

**Data / platform / cost:** Linux owner-thread Smalls/C++, synchronous loaders,
64 KiB messages and existing bounded queues. Inputs are <=16 snapshots /16 MiB,
with <=65,536 cells, 4,096 objects and 16,384 model rows per area. Names already
belong to their server/catalog incarnation; selected profile services are loaded.
The earlier fixture has 815 usable fixed-model appearances and 23 humanoid ones;
actual per-area model-use frequencies are not yet measured. Common successful
path: visible resolved rows and installed assets, with no module transfer.
ASSUMPTION: decoded snapshots remain immutable and the receiving subscription
owner keeps them through installation — affects index-based output bindings.
Preparation copies selected names/IDs/policy, not another entire area snapshot.
Catalog/profile generations are stable for the job; selection varies per receipt.
Cost: one O(C log C) catalog sort, linear snapshot traversal and O(log C)
catalog searches per asset key, plus existing registry lookup/source decoding.
Retain selected IDs/recipes and decoded sources; network/disk costs follow
acquired module winners.
Resource borrows end at each call; retained edges are indices. No FPS/latency claim.

**Component Design / batch contracts:**
- Add validation-only mode to the existing wire writer and expose
  validate_area_views: same scalar/range/UTF-8 and aggregate bounds, no output
  payload. Bad values reject before job creation/queue admission.
- Add selected-profile model-use and toolset-model hooks via ObjectDisplay,
  core.display, Runtime/profile_displays, and nwn1.display/profile. Model metadata
  uses existing kind/slot/part vocabulary plus resolved humanoid/hand visibility;
  <=4096 rows per call. Output 0 skips, 1 includes, 2 selects the first visible nonempty row,
  and 3 the first visible row even if empty (one first-row selection per object). Helpers own
  model names, finite positive scale and render-versus-CPU-source use. Missing
  hooks reject nonempty calls; malformed results reject atomically. No object or
  propset lookup is required. Preserve NWN single-cloak/first-static-row rules.
- Expose rig binding without starting a graph, and tile SET resolution without
  starting a graph. Existing standalone jobs use those same paths. One catalog
  index moves through preparation, SET work and graph acquisition.
- Add a root-use row to model graph admission: rendered roots acquire the
  existing full closure; CPU roots acquire model/inheritance and any bitmap whose
  presence controls imported topology, without material/emitter dependencies.
  Duplicate roots merge uses. Count-one calls use the same batch machinery.
- Add NwnAreaAssets containing area/context identities, selected/missing visual
  row indices, creature bindings, helper bindings and the existing tile job's
  one graph/lifecycle. Input snapshot world must match the browser connection;
  duplicate subscriptions/area or object identities reject. Visible unavailable
  optional rows/helpers retain diagnostics/procedural fallback; required tiles
  and rigs, malformed present sources, stale scope and IO errors fail. Nothing
  publishes before the whole graph is ready. Cancellation drops owned job state.

**Implementation Map / Data Flow:** modify view_protocol.{hpp,cpp}; ObjectDisplay,
core/display.smalls, runtime.{hpp,cpp}, profile_displays.cpp and NWN display/profile
scripts; extend nwn_{model,tile,creature}_assets; add nwn_area_assets.{hpp,cpp} and
browser tests/CMake entries; extend alternate-profile/protocol tests and boundary
guard. No renderer selection by model name and no new worker, cache or protocol.
Advance decodes at most one SET or delegates one model graph step, preserving
existing queue pacing. Model source roots merge once; unused/hidden rows, editing
stock, unused tiles and unread PLT fields never enter that graph. Geometry/socket
filtering within an acquired model and specialized wing mesh compatibility stay
with graphical assembly; this source-format granularity can conservatively fetch
material dependencies for geometry later rejected by sockets or compatibility.

**Build Sequence / Critical Details:** implement shared preparation boundaries,
profile producers and area composition, then integration tests. Validate mixed
areas, repeated roots, mode/slot/first-row filtering, helper policy, CPU-only roots,
HAK precedence, missing/invalid/stale inputs, deferred publication and source
lifetimes. Compare fixture-captured views through the actual codec and record
counts/bytes; keep native objects untouched. Build at -j2, run relevant headless
suites, profile guard, audit and retained-history equality. No GUI/GPU launch
following the earlier desktop freeze; graphical parity/Windows remain unverified.

**Simplification / done:** one graph, one catalog index, reused validator/SET
parser/rig resolver, no redundant snapshot copy or unused PLT downloads. Local
indices map back to immutable snapshots; no new persistent identity. The job is
one readiness/publication unit while all input transforms are batches. Done is
an end-to-end decoded-area acquisition test with only selected winning resources
and unchanged registry until explicit publication, plus all regression checks.
Complete graphical area assembly, remaining compatibility preparation and applied
acknowledgment stay separate gates; normal editing remains disabled.

<a id="legacy-complete-area-asset-composition--implementation-evidence-2026-10-29"></a>

### Complete area asset composition — implementation evidence, 2026-10-29

The decoded-area preparation boundary is implemented in `nwn_area_assets`.
It validates the same schema and aggregate limits as the codec without encoding
another wire payload, retains server context/ObjectHandles and original row
indices, and combines profile-selected rigs, visible rows, helper sources and
selected tile models into one existing dependency graph. The full snapshot is
not copied. HAK/base winners remain installed; only winning module sources are
queued. Required failures and stale generations reject before publication.

NWN slot/part and helper-name policy lives in `nwn1.display`, with alternate-profile
coverage of the generic hooks. Startup residency uses those same helper constants.
CPU helpers skip material/emitter dependencies; an importer check found that
hidden TILE geometry depends on bitmap presence, so that presence is acquired
when needed even for CPU-only use. The standalone tile job keeps its previous
externally observed phase progression; only its explicit resolver exposes the
intermediate resolved state to the area composer.

Observed Linux fixtures and results:

| Check | Observed result |
|---|---|
| Mixed decoded area | 7 unique MDL sources, 3 request batches including the SET; tile/placeable/item roots coalesced; installed HAK wins over malformed module copy; hidden, unused, second-cloak and unread PLT references excluded. |
| Two-area batch | 16,384 visual rows per area resolve to one shared MDL and one SET; 2 requests total. |
| DockerDemo native capture -> wire codec -> preparation | 6 placed objects, 6 model rows, 16 tile cells, 1,390 wire bytes, 4 admitted model roots; no extra native objects created. The dedicated-server fixture omits some model payloads, so this is capture/selection/admission evidence, not full scene parity. |
| Browser/acquisition suites | 73 passed, including 8 area-composition tests and 2 CPU-source tests. |
| Workspace/profile suites | 73 passed; 2 optional real-CAF corpus tests skipped because their corpus input was not provided. |
| Workspace/view protocol suites | 48 passed, including shared validation and aggregate limits. |
| Native/model/headless renderer regressions | 156 passed. |
| Existing browser workspace | 20 passed, including scrolling, selection, sorting, minimap scheduling and read-only behavior. |

Total: **370 passed, 2 skipped**. `rollnw-client`, `rollnw-server` and the four test
binaries build at `-j2`. Profile boundary guard, all 129 audit-ledger IDs,
clang-format and diff checks pass; retained issue history is byte-identical after
its marker. Evidence is in ignored `tmp/server-client-verification/area-assets-*.xml`
and corresponding build/test logs. Existing compiler warnings in unchanged
Taskflow/std::function code are not new failures.

Simplification/final self-check: shared validation, SET resolution and rig
binding replace duplicate transforms; one catalog index and one graph own the
job. Input/owned-output contracts, bounded profile batches and explicit errors
are documented; persistent edges use indices, with service borrows confined to
each call. No speculative download policy, worker, identity or storage change.
No speed/FPS claim is made from these correctness checks. The done criteria for
this acquisition boundary pass; normal UI routes remain read-only.

Next gate: assemble the complete graphical area from these prepared bindings,
then connect safe installation and the subscription applied acknowledgment.
Specialized wing compatibility, GPU parity, Windows runtime and live large-area
behavior remain unverified. No graphical launch was performed during this slice
following the earlier desktop freeze. Do not enable authoring yet.

<a id="legacy-prepared-area-scene-assembly--implementation-plan-2026-10-29"></a>

### Prepared area scene assembly — implementation plan, 2026-10-29

**Patterns & Conventions Found / frame:** Tier 2 continuation. The existing
`preview_scene.cpp:4157` area builder consumes native objects; its placement,
model append, material, light and attachment helpers already provide the required
renderer output. `scene_debug.cpp:965` overlays read native components;
`area_render_scene.cpp:1031` picking validates against the local object pool.
Reuse these transforms through explicit prepared inputs, rather than creating
local game objects. Limit this slice to scene construction and picking; application
installation/acknowledgment remains the following gate. Plan B is atomic failure
retaining the previous scene. No authoring routes become active.

**Data/platform/cost:** inputs are completed/published acquisition bindings and
immutable decoded snapshots: <=16 areas, <=65,536 cells /4,096 objects /16,384
model rows per area, and the codec's 16-MiB aggregate limit. The observed demo is
16 cells/6 objects/6 model rows. Most models resolve from installed assets;
resource publication precedes synchronous renderer loads. Linux owner-thread C++
and Smalls, existing GPU/model caches and bounded transport remain fixed.
ASSUMPTION: full graphical fixture assets may be absent in this dedicated-server
installation — affects which parity checks can execute. Use self-contained model
fixtures for required assembly coverage. Geometry/upload cost scales with unique
models and instances; staging is linear in selected rows plus the existing model
loader/area-cache work. No latency/FPS improvement is asserted.

**Architecture Decision / batch contracts:** client adapter validates snapshot
contexts, binding dimensions, publication and service/resource generations, then
translates rows into renderer-owned vocabulary. The renderer accepts borrowed
batch inputs (tile names/indices, object visual/spatial rows, rig/helper bindings,
overlay geometry) and atomically returns owned PreviewScenes. Keep protocols and
client transport types out of the renderer. Reject malformed bounds, identities,
indices, nonfinite snapshot values and mismatched bindings before GPU work.
Renderer generation failures reject the staged batch atomically. Required tile
or creature assembly failure aborts; unavailable optional rows use existing
fallbacks. No native pool lookup or object creation on this path.

**Component Design / Implementation Map:** extend preview_scene.hpp/cpp with the
prepared area batch contract, sharing existing instance/material/attachment,
item-ground placement and light code. Extract value-input overlay transforms in
scene_debug.hpp/cpp; native wrappers call the same implementations. Spawn-marker
source names come from prepared profile recipes. Extend PreviewScene with an
explicit external-identity flag; area rendering/picking uses those identities
without resolving the local pool. Scene roots remain invalid and non-owning.
Add tools/client/nwn_area_scene.hpp/cpp for validated protocol-to-renderer
translation and client/test CMake linkage. Add focused tests, renderer docs and
consumer boundary guard coverage. No new editor, cache, worker or wire version.

**Data Flow / Build Sequence:** validate snapshots/bindings -> convert owned visual
rows with indexed recipe bindings -> build tile/object placements -> append shared
models/lights/overlays -> rebuild the existing AreaRenderScene -> publish the
successful output batch. The adapter never sends applied acknowledgments. Scene
GPU/model resources retain existing RAII lifetimes; input borrows end at the call.
Renderer shared_ptr models are existing cache leases, required to preserve model
and GPU lifetime; frame rows and cross-object mappings remain indexed.

**Simplification / done / verification:** reuse model and overlay transforms,
resolve helper policy only during acquisition, avoid native replicas and repeat
network work. Batch size one follows the same path. Check invalid/stale rejection,
external-handle collisions and picking, native-versus-prepared overlays, tile and
mixed model assembly, palette/ground placement and object-count stability. Build
at -j2; run headless regressions and, if available, bounded offscreen tests forced
to lavapipe (no desktop GPU/window). Record skips and keep hardware GPU/Windows
parity explicit. All ledger/history/format checks must pass. Safe application
installation and the mutation-route audit remain required before using the new
scene in the normal connected UI.

<a id="legacy-prepared-area-scene-assembly--evidence-and-remaining-gate-2026-10-29"></a>

### Prepared area scene assembly — evidence and remaining gate, 2026-10-29

Implemented the planned client adapter and renderer batch. Completed acquisition
and publication now feed prepared area scenes without creating native objects or
resolving server handles against the local pool. The normal application remains
on its existing read-only route; this checkpoint does not install subscriptions
or send applied acknowledgments.

**Implementation / simplification:** the adapter reuses the area wire validator,
asset-index scope validation and batched resource lookup. It translates selected
visual rows and borrows frozen rig/helper recipes. Renderer assembly reuses tile
placement, model caches, materials/palettes, creature assembly, item-ground pose,
lights and the existing AreaRenderScene. Native and prepared consumers now share
overlay generation, item loading/ground placement and rig-binding validation.
No second renderer, network lookup, native object replica, worker or persistent
cache was added. Output replacement is atomic; normal model-cache acquisitions
may survive a failed batch. External scene destruction cannot claim ownership of
a colliding native root handle.

**Verification:** all six build targets pass at `-j2`: rollnw_test,
rollnw_browser_test, rollnw_workspace_targets_test, rollnw_workspace_protocol_test,
rollnw-client and rollnw-server. Final disjoint test groups total **403 passed,
5 skipped, zero failures**:

| Test group | Passed | Skipped | Recorded test time |
| --- | ---: | ---: | ---: |
| Prepared area scenes/overlays, area selection and focused renderer regressions | 33 | 3 | 6.911 s |
| Native model, source, cache, load-report and pickup regressions | 156 | 0 | 9.469 s |
| Browser, dependency acquisition and client asset composition | 73 | 0 | 3.206 s |
| Workspace targets, views and profile producers | 73 | 2 | 7.844 s |
| Workspace/view protocols | 48 | 0 | 0.285 s |
| Headless ClientBrowserWorkspace | 20 | 0 | 6.816 s |

Seven new tests cover publication/readiness, stale context/catalog rejection,
invalid later batch rows preserving every prior output, nonfinite/bounded inputs,
profile-supplied CPU spawn-marker names/scales, procedural fallback, geometry
parity with native overlays after destroying their owners, native-handle
collisions, and offscreen mixed-model assembly/picking. The mixed fixture builds
four render models (tile, door, ground item and creature), retains server handles,
uses a missing-waypoint fallback, and creates **zero native objects**. Ground pose
and tile transforms are checked directly. The initial offscreen run caught the
shader-registration resource-generation change; device initialization now
precedes acquisition in the fixture, preserving the generation guard.

The renderer run used a 256x256 offscreen context, forced lavapipe through
`VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`, with
`LIBGL_ALWAYS_SOFTWARE=1`, `LP_NUM_THREADS=2` and a 60-second timeout. No desktop
window or hardware GPU run was performed. Three graphics checks skipped because
installed Aurora sound/store markers or complete cloak assets were absent; two
optional real-CAF corpus checks skipped because `ROLLNW_WORKSPACE_CORPUS` was not
set. No pixel-parity, hardware-GPU, Windows, large-area latency or FPS result is
claimed. Existing Taskflow/std::function compiler warnings remain.

Evidence is in ignored `tmp/server-client-verification/area-scene-build-final.log`
and the `area-scene-{renderer,native,browser,targets,protocol,workspace}.xml` files.
The earlier `area-scene-offscreen.xml` records the resolved generation-order
failure; use `area-scene-renderer.xml` for the final run. The profile consumer
boundary guard passes, all 129 static command IDs remain in the audited ledger,
and the retained historical section matches the consolidated source byte-for-byte.

**Cost / final self-check:** conversion scans bounded contiguous tile/object/model
rows; duplicate-identity validation sorts object IDs in O(N log N). Scene staging
retains selected rows plus existing model/GPU allocations until success or
rejection. The frame data layout stays unchanged, with a predictable per-scene
identity-source branch during selection. Existing shared model leases preserve
GPU lifetime; recipe relationships use indices and input spans expire at return.
This slice adds no resource transfers. These are structural costs, not measured
latency improvements. Input limits and failure behavior are explicit, singleton
scene/resource services retain their existing ownership, and singular operations
use the same batch path.

**Next gate / unresolved decisions:** measure synchronous construction on the
largest representative areas before activating it in the UI; use those timings
to decide whether construction needs pacing. Design safe scene installation and
release across resource/service generations, audit native UI/script mutation and
selection routes before exposing external identities there, and send applied
acknowledgment only after successful installation. Complete actual graphical
parity (including palettes and specialized wing compatibility), hardware-GPU and
Windows checks with the necessary assets. These remain inside gate 2; normal
property editing is still blocked on that gate.

<a id="legacy-client-view-lifecycle--implementation-plan-2026-10-29"></a>

### Client view lifecycle — implementation plan, 2026-10-29

**Patterns & Conventions Found / frame:** Tier 2 continuation. User reports the
current client looks good on the GPU. Record this as user-observed GPU evidence;
it does not establish parity for the new prepared-scene route, which is not yet
active. `browser_connection.cpp` currently decodes only dependency/catalog replies;
`transport_gns.cpp:172` already supports explicit catalog capability discovery and
CAF opens. `view_transfer.hpp` supplies paced compressed receipt, while
`view_subscriptions.hpp` separates receipt from installation. Reuse those codecs
and state machines. No wire or server policy extension is needed.

The installation audit found that `client_application_frame.cpp:380` publishes
viewport handles into native Smalls/property consumers, and
`viewer_viewport.cpp:480` loads through an owning ObjectDocument. Activating server
handles there now could read an unrelated local object with matching bits and
would remove the existing inspectable workbench. Complete the receive/install
lifecycle boundary first; leave the normal UI route unchanged until inspection
and scene installation have their own safe integration. Plan B is explicit
rejection/disconnection, preserving consumer-owned scenes until their owner
releases them. No automatic area opening or authoring activation.

**Data/platform/cost:** one owner-thread BrowserConnection, immutable session
world/catalog generation, existing <=64-KiB messages and 256-KiB network queues.
The normal area UI has one pinned area; replacement requires at most two interests
(old installed area plus one pending replacement), not an unbounded document map.
A decoded view is bounded to 16 MiB by the shared codec. The common path pulls one
compressed part, receives it, and returns to the event loop. Capability/open and
installation control changes are cold; they do not occur per render object.
ASSUMPTION: one pending area replacement is sufficient for the existing pinned
Area tab — affects the two-slot bound, with further requests rejected as busy.
Stable data: accepted request/context and catalog rows. Volatile data: transfer
progress, staging, installation and cancellation state. Reads are wire values and
catalog metadata; writes are private staging and bounded outgoing control values.
No project/cache files, native objects, renderer resources or profile data touched.
Cost is at most two bounded snapshots plus one active transfer staging buffer and
four outgoing small controls; ordered message processing is linear. No performance
improvement is claimed.

**Architecture Decision / Component Design:** add client-owned BrowserViews with
two indexed slots, explicit phases and a small bounded control FIFO. Opt-in
capability discovery occurs only after browser readiness. A catalog CAF selection
opens one pending interest; accepted identity establishes the shared receiver.
Only a complete, matching area snapshot is exposed, and only after its complete
receipt has been emitted. An explicit caller installation transition queues
applied; receipt alone never does. Successful replacement queues closure of the
previous installed interest after the caller has replaced its scene. Cancellation
before acceptance retains correlation until acceptance can be closed. Close,
resync, timeout and disconnect release staging; resync invalidation remains visible
to the consumer. Duplicate/stale responses never renew leases or replace data.
Reject unsupported capability/direction, scope, offset, identity or capacity.

**Batch transform contracts:** receive an ordered span of owned/borrowed wire
messages (<=64, each <=64 KiB), decode through existing codecs and mutate only the
connection-owned state. A malformed current message fails the connection, so
partial batch progress is discarded on disconnect. Emit <=4 messages per poll,
with at most one transfer request per slot; output is owned until sent and every
nonempty row must be sent once in order or the connection closed. Installed/close
inputs are request-ID batches of at most two; validate the whole batch before
changing slots. Capability discovery and area selection are true singleton UI
transitions for the one connection/pinned viewport. Consumers borrow staged data
only until the next state mutation; installed scenes remain caller-owned. No
native/kernel pointers cross this boundary.

**Implementation Map / Data Flow / Build Sequence:** add browser_views.hpp/cpp
and focused state-machine tests to rollnw_client_core/rollnw_browser_test. Extend
BrowserConnection to demultiplex these opt-in messages and drain bounded output
beside ordinary catalog/resource traffic; reset on close/reconnect. Extend the
existing GNS test fixture to exercise the actual BrowserConnection with two
independent clients. Explicit enable -> capability reply -> select CAF -> accepted
-> paced receipt -> staged snapshot -> caller installation -> applied reply -> live;
replacement/cancel/resync/close follow the same correlated protocol.

**Simplification / done / critical details:** reuse codec validation/compression,
leases and request sequence; no new transfer protocol, timers, threads, native
replicas or general subscription framework. Keep slots contiguous and use indices;
GNS opaque handles stay at the existing transport boundary. Verify no auto-open,
no applied on receipt, replacement/cancel before/after acceptance, stale and
malformed replies, interrupted/large transfers, timeout/disconnect/reconnect,
resource traffic interleaving and two-client pin cleanup. Build at -j2 and run
focused headless/transport regressions, audit/format/history guards. Measure no
GPU workload in this slice. Large-area scene timing, inspection data and actual
viewport installation remain explicit gate-2 requirements before activation.

<a id="legacy-client-view-lifecycle--evidence-and-next-boundary-2026-10-29"></a>

### Client view lifecycle — evidence and next boundary, 2026-10-29

Implemented `tools/client/browser_views.hpp/cpp` and integrated opt-in message
routing into BrowserConnection. The normal application does not enable the new
lifecycle yet. Explicit capability discovery loads nothing; selecting a catalog
CAF opens a shared server handle and receives only its projection. Receipt makes
validated staging available, and only the caller's explicit installation assertion
queues applied. A replacement retains the old live interest until installation;
cancel-before-acceptance closes the eventual identity without pulling its data.
Resync remains visible as invalid state until consumer release/reopen. Disconnect
clears the complete lifecycle; reconnect neither discovers nor opens implicitly.

**Evidence:** `rollnw_browser_test`, `rollnw_workspace_transport_test`,
`rollnw_workspace_protocol_test` and `rollnw-client` build at `-j2` (including the
server dependency). Final disjoint suites: **168 passed, zero failures/skips**:

| Suite | Passed | Recorded test time |
| --- | ---: | ---: |
| Browser/assets, including 13 new lifecycle tests | 86 | 3.481 s |
| GNS/workspace/actual-host startup and recovery | 34 | 19.975 s |
| Workspace/view protocol contracts | 48 | 0.315 s |

The new two-peer GNS test uses actual BrowserConnection clients with independent
session caches. It confirms capability discovery creates no native area, both
clients share one server-owned area, neither downloads `selected.caf.json`,
ordinary resource acquisition proceeds alongside the snapshot, and receipt leaves
the server in its installing phase. One explicit installation does not apply the
other client's interest. Closing one client leaves the other's root pinned;
closing the last unloads it. Cancellation before acceptance releases the eventual
pin. Reconnect does not reopen, and server transport loss discards even complete
client staging and releases server pins.

Unit coverage includes >4-MiB compressed transfer, receipt-before-install ordering,
replacement preservation, unsupported capabilities/CAF types, request exhaustion,
wrong area identity despite valid wire/context, invalid directions, duplicate and
stale replies, atomic rejection of invalid close batches, cancellation and
explicit discovery/open/receipt/install/close leases. The initial cancellation test
found that assignment to an empty receiver retained its allocated string buffer.
Cancellation/invalidation now swap out receiver storage, and disconnect swaps out
the entire lifecycle before releasing the connection. The regression verifies that
the reserved 1-MiB staging buffer is actually released.

Evidence: ignored `tmp/server-client-verification/browser-views-build-final.log`
and `browser-views-{browser,transport,protocol}.xml` (matching logs). The earlier
`browser-views-focused.log` records the resolved buffer-retention failure; the
final browser suite contains the passing regression. Formatting/diff checks,
profile consumer guard and the 129-command audit pass; retained historical
requirements remain byte-identical. No hardware GPU or desktop application was
launched. User-reported GPU behavior applies to the current application path;
this transport-only change makes no new rendering/parity claim.

**Simplification / final self-check:** the existing binary codecs, compressed
receiver, timeout constant, request sequence and GNS queue policy are reused.
Only two indexed slots and four queued controls are introduced; all received and
emitted data uses bounded batch entry points. Connection discovery and pinned-area
selection retain documented singleton semantics. No generic subscription manager,
worker, native replica, profile rule, authored file or new wire version was added.
Closed/invalid data is released explicitly and malformed current input closes the
connection. Memory scales with two bounded decoded snapshots and active receipt
staging; the hot transport pass visits at most two slots, not every area object.
No throughput/FPS claim follows from the correctness timings above.

**Remaining gate:** the lifecycle's installation API is a consumer assertion,
not proof that a viewport was installed. Complete server-backed inspection for
the existing property/list/script presentation, then connect prepared scene
installation and this acknowledgment at one consumer-safe boundary. Audit native
handle reads before exposure, preserve current workbench navigation/inspection,
measure large-area construction latency, and verify actual GPU/Windows behavior
of that route. No new authoring path is enabled. These requirements remain in
this authoritative plan and gate 2 is not complete.

<a id="legacy-selected-inspection-producer--implementation-plan-2026-10-29"></a>

### Selected inspection producer — implementation plan, 2026-10-29

**Patterns & Conventions Found / frame:** Tier 2 continuation using the C++
architecture skill. `tools/ui/scripts/toolset/ui.smalls:683` already produces
ordered Details group/label/value rows for eleven native object categories;
`:302` produces the Creature sheet, including authoritative derived-cache refresh.
`smalls_object_properties.cpp:205` mixes row copying with client propset/edit-target
validation and localized-string resolution. The existing common profile-hook
machinery in `smalls/profile_displays.cpp` supplies the ownership/validation model.
Reuse the existing presentation functions on the selected-profile side and adapt
owned read-only rows into the existing Details snapshot. This is the producer and
presentation boundary; inspection wire/admission and normal viewport activation
remain subsequent integration work. Plan B is an explicit diagnostic preserving
old complete output, never a local lookup of a server handle.

**Data/platform/cost:** Linux owner-thread native objects/Smalls runtime, installed
resource strings and a selected profile. Existing UI accepts <=128 presentation
rows including section headings; typical input is one selected object/surface,
not every area member. Inspect only requested Details or Creature sheet; do not
traverse unselected inventories. Text and labels are stable until authored data or
resource/language changes; sheet values may change with gameplay state. Preserve
group order and exact display strings. Limits: <=16 selections, <=128 presented
rows each, <=16 KiB per string and <=1 MiB conservative owned output per batch.
ASSUMPTION: these existing presentation/text bounds cover ordinary selections —
affects admission; record actual fixture counts and reject oversized comments
rather than truncate. VM production uses the existing bounded execution gas; the
owned-output budget is not a claim about already-loaded objects or VM scratch.
Cost is script projection plus linear copying of selected rows/text; no FPS claim.
ASSUMPTION: the native owner has completed the selected profile's ordinary object
initialization before inspection — affects propset readiness. This boundary does
not initialize native replicas or recursively load inventories. Existing sheet
code may refresh derived caches; this is not a promise of zero native writes.

**Architecture Decision / Component Design:** move the existing NWN Details/sheet
policy into `nwn1.inspection`, leaving toolset.ui wrappers and its Rml model/events
in place. Add an optional selected-profile inspection hook with core-owned row
vocabulary (group/label/value only). No propset paths, TypeIDs, field offsets,
TextRef indices or editable targets escape its native boundary. Common C++ code
validates shape, UTF-8, sizes and owned lifetimes; it contains no NWN selectors.
Localized Details must match the existing TLK-first, requested-language, then
first-nonempty-authored fallback. Reuse that resolver through an explicit authored
text API in Strings and small native readers for generic object/module storage;
keep existing gameplay string lookup unchanged. Profile code selects its own
TextRef fields. The sheet retains its authoritative derived-state semantics.

**Batch contract / ownership:** input is a borrowed <=16-row selection span of
full live ObjectHandles, surface and supported language. The native owner pins
objects/resources for the call and is responsible for authorization/freshness.
Output owns selected identity and row strings, survives object/service destruction,
and replaces all caller outputs only after complete validation. Duplicate exact
selections, stale handles, invalid surfaces/languages, missing hooks, bad results
and bounds errors reject explicitly. The client adapter consumes only owned rows
and emits existing read-only ObjectDetailsSnapshot sections/values; it never
resolves identity against the local pool. All editor/native-field metadata stays
at its noneditable default. Native and VM pointers are borrowed only inside the
existing owner-thread calls; contiguous row indices serve the consumer.

**Implementation Map / Data Flow / Build Sequence:** add ObjectInspection.hpp and
core.inspection Smalls rows; extend Runtime's selected-profile hook validation and
projection implementation. Extract nwn1.inspection policy and delegate local UI
wrappers. Share the existing authored localized-text resolution with profile
native readers. Add the read-only Details adapter and focused tests. Selection ->
selected-profile projection -> bounded owned rows -> existing Details sections;
no transport, persistence, cache or authoring operation is introduced here.

**Simplification / done / critical details:** reuse one presentation-policy source,
existing profile loading and existing Details UI storage. No second editor, native
client replicas or arbitrary-field inspection protocol. Verify local/server row
parity for every supported object category and the Creature sheet, localized names
and custom TLK precedence, fake/colliding server-handle adaptation, atomic malformed
and oversize rejection, owned lifetime, and an alternate profile with no NWN data.
Run native UI/profile/server regressions and build client/server at -j2; no desktop
or GPU launch is needed for this boundary. Preserve the audit ledger/history and
record remaining inspection transport/list-family and application gates.

<a id="legacy-selected-inspection-producer--implementation-and-evidence-2026-10-29"></a>

### Selected inspection producer — implementation and evidence, 2026-10-29

**Implemented:** `ObjectInspection` is an owned batch of selected handles,
surfaces, languages and group/label/value rows. The optional selected-profile
hook supplies policy. `nwn1.inspection` holds the former toolset Details/sheet
producers, and `toolset.ui` delegates to them while retaining its Rml model/events.
The original one-argument `nwn1.creature.get_property_editor_rows` entry point is
preserved for native callers; a language-aware producer serves inspection.
Existing local edit metadata remains profile-local and is stripped from the
common output. `build_inspection_details` adapts owned values into the existing
snapshot with every editor/native target left at its read-only default. It does
not consult the native object pool, including for colliding handle values.

`Strings::get_authored` shares the existing Details display order: loaded TLK,
requested authored language, first nonempty authored entry. Runtime overrides
continue to affect gameplay `get()` and Creature sheet names; inspection Details
ignore them. No authored persistence, cache, transport or normal area-opening
route changes were made. The selected owner must have initialized objects and
loaded the required string resources. The 1-MiB budget applies to validated
inspection records; the existing UI snapshot owns a separate packed copy and
retains its previous complete snapshot until successful replacement. VM scratch,
loaded world data and UI allocation capacity are not included in that budget.

**Verification (Linux, headless):**

- Client, server, `rollnw_test` and `rollnw_workspace_targets_test` built at `-j2`.
  The final changed-source builds are clean of compiler warnings. A Smalls generic
  call initially rejected qualified struct literals; the implementation now uses
  the established direct type-import pattern. No compiler/VM redesign was needed.
- Seven new tests pass: native/local parity, malformed client batches, authored
  language/TLK parity, alternate-profile production/lifetime/atomic failures,
  absent hooks, hook signature rejection and authored-text resolution. Existing
  tests additionally compare server-produced sheets with the local sheet for
  `pl_agent_001.utc` and `drorry.utc`.
- The targeted UI/text/edit/workbench run passed 40 tests. All new inspection
  checks and the existing module Details/name-undo checks pass. One older test,
  `ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves`, fails before
  inspection assertions: initially the sandbox blocked the application cache;
  with cache access it fails canonicalizing the fixture's unconfigured
  `build/tests/rollnw-client` executable. Its synchronous project-open/save setup
  must be migrated to the server-owned lifecycle with the later authoring gate.
  That test was neither disabled nor counted as passing. Its old setup and the
  backend open route were not changed by this slice.
- The complete workspace/profile binary passed 76 tests; two optional real-CAF
  corpus tests skipped because `ROLLNW_WORKSPACE_CORPUS` was unset. This includes
  the alternate profile importing only core inspection vocabulary and proving no
  NWN propset type is loaded. Inspection values survive native object destruction,
  GC and service shutdown. No new native objects are allocated by projection.
- Native and client tests reject stale/invalid handles, duplicate selections,
  unsupported surfaces/languages, missing/malformed hooks, null/default VM fields,
  row/text/batch/storage overflow, NUL and invalid UTF-8. A later malformed entry
  preserves the complete prior batch. Inserted headings count toward the row cap.
- Observed presentation rows for the default native test fixture (including
  headings): Creature 79, Area 11, Module 50, Door 46, Encounter 24, Item 13,
  Placeable 47, Sound 24, Store 19, Trigger 25, Waypoint 16, Creature sheet 19.
  These are fixture counts, not a claim about every installed rules/skill table.
- The profile-consumer boundary guard, 129-command audit ledger and `git diff
  --check` pass. The retained issue-history suffix remains byte-identical to
  `04f0ccdee`. Logs/XML are under `tmp/server-client-verification/inspection-*`.

**Simplification/self-check:** one profile presentation source serves both paths;
no parallel property schema, native client replicas or arbitrary field-address
protocol was added. Batch work is selected-only; native/VM references are borrowed
inside owner-thread production, then copied into owned arrays/strings. Limits and
error behavior are explicit; old outputs publish atomically. No performance gain
is claimed. The existing sheet's derived-cache refresh is retained, not treated
as authored editing. The UI fixture failure above remains visible in this plan.

**Next boundary / still gated:** design and implement inspection request/reply
admission, incarnation/subscription/version correlation, paced compressed delivery
and client receipt using these owned rows. Inventory and other paged editing
surfaces need their own field/budget contracts. Normal area UI installation,
large-area timing and prepared-route GPU/Windows/graphical checks remain open.
This slice does not enable normal property editing or change the current
read-only application's area-open route. The user's positive GPU report remains
feedback on the existing route, not new-route acceptance evidence.
