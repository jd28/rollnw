> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-selected-profile-display-producers--2026-10-29"></a>

### Selected-profile display producers — 2026-10-29

Tier 2 continuation of `b6627c612`, following
[nwn-profile-core-isolation.md](../../closed/nwn-profile-core-isolation.md), milestone 4.
This is the producer boundary required before expanding projected client views;
it does not attempt the whole core/profile build split.

**Frame / data / platform:** the single C++ kernel owner captures immutable area
membership and selected names for RNWV. Existing native visual components supply
models/lights; four remaining reads interpret NWN data: item ground pose,
waypoint model/diagnostic, sound radii/flags, and selected creature names. Inputs
are full live handles plus field selectors; outputs are copied display values,
never VM references or profile structs. Observed areas have 26 / 9 placed objects
(Krooks / loot); loot stock is outside this transform. The common request is an
area display followed by a small selected-name batch. Profile configuration is
stable per Runtime generation; object facts may change between captures.
ASSUMPTION: profiles are trusted owner-thread producers and do not mutate live
state during projection — affects hook semantics; this step is not a VM sandbox.

**Patterns & Conventions Found:** `smalls/runtime.cpp:430` validates selected
package hook signatures once; `profile_initialize_blueprints` already transposes
span inputs to rooted VM arrays. `profiles/nwn1/toolset_visual.*` provides the
current marker/sound behavior. `server/workspace_views.cpp` mixes preparation
with capture; `view_data.hpp` includes a profile-owned sound type. Existing
`ObjectVisualState`, `core.visual` rows, `core.types.TextRef`, package data specs
and `Strings` authored text storage provide reusable boundaries.

**Architecture Decision:** use four optional validated selected-profile batch
hooks for item poses, markers, sounds and requested names. Missing hooks reject
requested work; no NWN fallback in the runtime or server. Results use explicit
core-owned consumer layouts, checked types/counts/ranges and copied ownership.
Current wire values and RNWV version stay unchanged. The profile chooses the
existing pose mode/model/radii/name source; consumers only validate their format.
The sound fields are exactly those used by radius/elevation visualization, so
move their shared layout out of the profile while preserving old profile-facing
source compatibility. This is accompanied by producer routing, not just a rename.

**Component Design / contracts:** runtime producer methods accept homogeneous
handle batches <=4,096 (names <=128), return parallel owned outputs atomically,
and retain no object/VM borrow after return. Item pose modes are the existing
wire's 0..2; marker failure remains an explicit diagnostic/fallback; sound values
must be finite with 0 <= min <= max. Names preserve authored StrRef/language rows,
with existing 16-KiB text / 1-MiB batch limits. Duplicate/stale/wrong-type handles,
malformed hook signatures/results and missing required data reject explicitly.
Native capture validates ownership and prepares only requested projection kinds,
then copies prepared values; stock and unrequested sound/name fields are untouched.
VM array/function pointers are required by the existing execution ABI and are
borrowed within their Runtime generation; inputs/results are rooted during the
call. They never enter retained views. Native handle validation uses the existing
generation-checked object table, followed by linear access to prepared row arrays.

A narrow `core.object.find_propsets(objects, schema)` batch query reuses the
runtime's existing lookup without materializing propsets. Profiles supply their
own schema names before `get_propset!`; this avoids silently creating missing
data during reads without
adding a VM opcode or alternate propset mechanism. A read-only authored-text
borrow lets the producer check limits before copying; it expires on Strings
mutation/service replacement and never leaves the producer call.

**Implementation Map / Data Flow:** add core display layouts and `core.display`
script result types; add runtime batch hook validation/decoding; implement NWN
producer functions and waypoint data spec within the profile package; remove
NWN/schema lookups from server preparation/capture and shared view types. Add
explicit profile-header includes in tests that directly test old NWN helpers.
Guard the migrated consumer paths against reintroduced profile includes/calls;
semantic alternate-profile tests remain the decisive check.

**Cost / simplification:** partition members once; call only nonempty requested
batches. Use the existing VM/rooting machinery and native owned vectors, with
O(n log n) duplicate-handle validation, then O(n + returned text bytes) projection
and bounded temporary arrays for n requested objects. Script display/config rows
use value arrays; the waypoint table is cached once per Runtime generation.
There is no new retained component cache, invalidation state, callback registry,
plugin framework, per-object VM dispatch or wire migration. Borrowed native
area pointer arrays remain the existing input representation; outputs use indices.
No speedup is claimed; compare real CAF capture measurements after implementation.

**Build sequence / define done:** implement owned rows/hooks and NWN producers,
then remove consumer interpretation, then exercise an alternate package that
imports no NWN modules and publishes different poses/markers/sounds/names.
Check malformed/missing hooks, failed/stale inputs, output preservation, service
restart and no propset materialization; retain native/protocol/browser/transport
and real-area regression coverage. Preserve source hashes, command ledger and
retained history. A fallback into NWN code, changed wire bytes or unrelated stock
traversal fails the gate. Build at -j2, headless only. Full engine link isolation,
legacy compatibility extraction, graphical parity and Windows runtime remain
explicit later work. Plan B is a visible unavailable projection, not inferred
profile defaults.

**Implementation / verification — passed on Linux:**

- Runtime validates four optional producer signatures once per generation.
  Missing requested producers fail without publication; capability discovery
  advertises projected browsing only when all four are present. Native consumers
  receive owned values. NWN item/waypoint/sound/name interpretation is confined
  to the profile script and waypoint data spec. Shared sound rows and the debug
  renderer's parameter type now use the core-owned consumer layout; the old
  sound helper retains an alias for compatibility. Marker results copy model
  names into strings: `Resref` borrows the Strings interning pool and is not an
  owned cross-generation value. The legacy marker helper keeps its old layout.
- Presence lookup was made a batch query, resolving the profile-supplied schema
  once and returning bounded flags without creating propsets. Empty batches
  succeed; malformed/oversized arrays reject and stale/missing rows are false.
  Name limits are checked against borrowed authored data before copying.
  No new persistent cache or invalidation machinery was added.
- **59 native tests pass**, including seven new tests: alternate profile with
  no NWN resource containers/imports, different producer values, snapshot/name
  lifetime after service shutdown, restart, malformed/missing hooks/results,
  stale/duplicate/oversized requests, selected-name limits and no implicit
  propset creation. Existing NWN fixture item/sound values match the previous
  helpers; waypoint model, names and serialization checks pass. Two optional
  corpus tests skip in the default run.
- **48 protocol**, **18 browser**, **33 loopback transport**, and **1 explicit
  real CAF corpus** test pass: **159 passing test executions**. The CTest
  `server_profile_display_boundary` guard also passes. All 129 command IDs are
  still covered and the retained history is byte-for-byte unchanged from
  `04f0ccdee`. The focused native target now depends on fixture/script refresh,
  fixing stale scripts exposed by the first test run.
- Krooks / loot still publish **26 / 9** placed objects, **25 / 0** models,
  **4,308 / 1,014** RNWV bytes and **998 / 277** compressed bytes. Loot's 628 stock
  items remain outside capture. Both source SHA-256 values match the previous
  checkpoint. Native load samples are **1.055287 / 89.514332 ms** versus
  **0.904825 / 83.937764 ms** previously. Capture samples are **0.022232 /
  0.009097 ms**, versus **0.011772 / 0.008847 ms** previously. These are single
  initialized-process samples, not a controlled latency study or speedup claim;
  the producer boundary adds validation/VM batch preparation work.
- Client/server and focused suites build in Linux Release at **-j2**. The rebuild
  emits the previously recorded GCC 16 Taskflow/std::function null-dereference
  warnings in unchanged `preview_scene.cpp`. Evidence lives in ignored
  `tmp/server-client-verification/profile-displays-{native,protocol,browser,
  transport,corpus}.{json,log}` and `profile-displays-final-build.log`.
  Loopback tests required permission for local sockets; no GUI/GPU run occurred.

**Final self-check / remaining:** input/output ownership, batch/range/error
contracts, cost and simplification are recorded above. The alternate profile
and failure tests verify the moved dependency direction; this does not establish
whole-engine isolation. No collaborative edits, authored changes, route switch,
or wire version change. The next server-client gate is asset acquisition and
installation of projected scenes in the existing UI, with graphical parity
before switching routes. The separate profile-isolation issue retains lifecycle,
actions/navigation, compatibility, legacy renderer and build-split work. Windows
runtime, graphical parity and worst-case producer latency remain unverified.

<a id="legacy-client-asset-acquisition-boundary--2026-10-29"></a>

### Client asset acquisition boundary — 2026-10-29

Tier 2 continuation of `818395b2a`. Complete the bounded acquisition/publication
boundary before adding the projected scene installer. The current application
route and startup resource classification remain until dependency closure and
scene parity are complete; this checkpoint does not claim reduced startup bytes.

**Frame / data / platform:** decoded views supply resource identities, while the
browser catalog supplies bounded IDs, sizes and logical paths. Base-game/HAK and
override resources remain local; the client requests only the winning module
entries. Krooks has 25 resolved model rows and loot has none; repeated model
identities are common. Inputs to this boundary are batches of exact resource
keys, not documents, filesystem paths or profile schema names. Catalogs remain
immutable for a connection; cache completion changes during transfers and the
resource/service generations can change on publication or reconnect. The Linux
owner thread uses existing synchronous loaders, disk cache and paced GNS chunks.

**Patterns & Conventions Found:** `ResourceRegistry::insert` is first-wins;
`browser_catalog.cpp:183` preserves module container visit order, including
same-key paths. `ResourceManager::module_can_override` and
`refresh_module_resources` preserve override/HAK/module ordering and atomically
publish a native module registry. `browser_session.cpp` already queues four
24-KiB chunks per request and renames only complete files. `browser_commands.cpp`
refreshes the module slot after selected-document acquisition. Reuse these paths.
`render/nwn/render_asset_cache.cpp:258` clears GPU caches on resource-generation
change: downloading must not implicitly refresh a registry under a live scene.

**Architecture Decision:** queue exact resource batches, wait for complete cached
files, then explicitly publish the module registry at a consumer-safe boundary.
Keep the authoritative catalog in memory. Resolve duplicate resource keys from
catalog order, matching the server's first-wins registry, never from whichever
partial file happens to have arrived. Requests satisfied by higher-priority local
containers cause no module download. Missing required resources fail visibly;
optional fallback and ordered format alternatives belong to the actual consumer.
Do not guess dependency closure from NWN names in this generic client boundary.

**Component Design / batch contract:** a new `browser_assets.hpp/.cpp` accepts
<=128 exact `Resource` keys and returns a plan containing only owned session
identity, service/catalog/resource generations and unique catalog IDs. Input
ResRefs borrow the active Strings service only for the call. Duplicate requests
coalesce. Total unique module bytes per batch <= the existing 256-MiB single
resource limit; a maximum-sized resource still fits alone. Larger sets must be
split by the caller, not truncated. No whole-view byte or metadata cap is added.
Malformed keys/catalog rows, unavailable local/module resources, changed scope,
failed sessions or generation changes reject without replacing the output plan.
The caller must keep its supplied ResourceManager alive for each call; no manager,
container, interned string or native object pointer is retained in the plan.

A session bitmap records which complete files have been published. Downloads
change only the existing completion bitmap; publication refreshes at most once
for the pending batch and stamps all complete files included in that registry.
A repeat acquisition of published assets does not refresh the registry. Failure
leaves its prior registry/generation/publication bitmap intact. Existing native
document opens use the same publication helper; legacy GFF browsing retains its
existing refresh path. This acquisition boundary requires a native cache mount,
as does the existing atomic refresh API. Publication requires the caller to release
or safely rebuild resource-generation-dependent consumers; the projected scene
adapter must solve that boundary before it is enabled.

**Implementation Map / Data Flow:** create client acquisition header/source and
focused tests; add session publication tracking/helper; route existing document
refresh through it; document catalog first-wins ordering; extend the dependency
guard. Catalog + local precedence -> validated unique IDs -> existing chunk queue
-> complete session files -> explicit registry publication -> synchronous loader.
No transport protocol or resource-library implementation change is needed.

**Cost / simplification:** build a temporary key-to-ID table once per requested
batch in O(catalog rows), then resolve O(request rows) expected hash lookups.
Polling reads only <=128 sorted IDs and indexed completion bytes, with an early
exit for a pending row; there is no pointer-heavy hot path. The retained plan
stores indices, not copied asset
bytes or resource pointers; the session adds one byte per catalog row. Temporary
hash-table keys borrow the Strings service only during admission; parsing catalog
keys interns any previously unseen names for that service's lifetime. Disk/network
cost is the sum of acquired winning module resources; transfer memory retains
existing chunk bounds. No new worker, persistent cache, recursive document
scanner or download protocol. No speedup claim. ASSUMPTION: <=128 roots and
256 MiB per acquisition batch suit incremental dependency discovery — affects
caller batching, not acceptance of a complete scene; validate broader asset
closure separately.

**Build Sequence / define done:** implement queue/readiness/publication contracts,
then integrate existing document publication, then verify synthetic module assets
through existing catalog encoding/chunks into the existing resource loader. Test
installed winners, module-over-base, duplicate names and requests, no native
object creation, no registry change while pending, stale sessions/generations,
bounds, cache failures and retry after publication failure. Run browser/protocol/
transport regressions and build client/server at -j2. Keep the retained history
and command ledger intact. A wrong winning source, partial-file visibility,
implicit registry refresh or a retained service borrow fails the gate.

**Open next gate:** renderer dependency discovery includes nested models,
materials/textures, rig assets and toolset marker assets. Use existing format
adapters and selected-profile outputs; do not move interpretation into this
boundary. Define how replacement scenes retain old GPU assets across registry
publication, or explicitly revise that installation design before implementation.
Graphical parity, source-format dependency closure, application route switching,
startup transfer reduction and Windows runtime remain unverified here. Extending
atomic publication to legacy module caches is a separate compatibility task;
the legacy browser route must remain available until it is covered.

**Implemented / verification:** the bounded acquisition/publication gate is
complete; scene installation remains gated. Exact keys resolve against catalog
order and installed precedence, duplicate requests coalesce, and admission
retains only owned IDs/generations. Completed transfers remain outside the
registry until explicit publication. Publication checks completed file presence
and size before refreshing; this is not content-hash validation. Repeated opens
of already published native documents avoid a redundant refresh. The original
GFF document refresh path remains unchanged.

- Linux `rollnw_browser_test`: 27 passed, including nine new acquisition cases.
  Evidence covers module-over-base and HAK/override winners, duplicate catalog
  names, model bytes parsed by the existing loader without native object
  allocation, bounded admission, 4,291,754-byte acquisition, stale scopes,
  incomplete/cache-write failures, changed completed files and publication retry.
  One maximum-sized 256-MiB resource is admitted using metadata; the test does
  not allocate or transfer 256 MiB. The initial fixture incorrectly used custom
  container ownership/precedence; correcting it to the existing base/override
  APIs resolved its failure and teardown crash.
- Protocol: 48 passed. GNS workspace/transport: 33 passed. Total: 108 tests,
  plus the profile-consumer dependency guard and all 129 command-ledger IDs.
- Headless production mount/publication probe: two concurrent clients opened
  `area001.caf.json` from the existing module-owned set/model/texture fixture.
  Each enumerated seven catalog rows, acquired the 1,310-byte area, and loaded
  the expected name through the existing object loader. Both cache directories
  were distinct and removed after consumers shut down; the attached server
  survived client exit. Source SHA-256 hashes and file inventory were unchanged.
  This verifies document-loading integration, not graphical parity or new
  on-demand startup behavior. The fixture's 114,984 startup bytes are unchanged
  by this slice.
- Client/server, browser probe and focused test targets built at `-j2`; final
  changed-target build had no compiler warnings. Formatting, diff whitespace,
  and byte-for-byte retained-history checks passed. Evidence is under
  `tmp/server-client-verification/browser-assets-*`, including the reproducible
  `verify_browser_asset_publication.py` probe driver.

**Final self-check / limits:** inputs, ownership, bounds, error behavior and
batch contracts are recorded above. Simplification keeps the existing chunk
queue, loaders and atomic native registry refresh; no new worker, parser,
protocol, core resource implementation, or profile policy was added. Generic
client files are covered by the profile dependency guard. There is no speedup
claim or measured frame-time change. No graphical/Windows run or repeat of the
40-HAK corpus was performed for this boundary; earlier evidence remains retained.
The application still uses its current document route and startup acquisition.
The next gate must solve asset dependency closure and GPU-resource lifetime
across projected scene replacement before changing those routes.

<a id="legacy-source-only-model-dependency-discovery--2026-10-29"></a>

### Source-only model dependency discovery — 2026-10-29

Tier 2 continuation of `740089fed`, using cpp-expert-architect.

**Frame / data / platform:** finish the source-discovery boundary needed before
asynchronous acquisition can walk model dependencies. Input is complete MDL
resource byte batches or MTR text batches; output is owned direct-source names,
ordered material candidates and texture roles. These are file-format facts, not
profile object/appearance rules. Existing fixtures include text and binary MDL,
supermodel chains, material overrides, palette textures and particle emitters.
ASSUMPTION: a model with mesh bitmap names and optional MTR overrides is the
common case — affects discovery ordering, not accepted source formats.
Observed fixture sizes are 129,531 bytes for text `c_satyr.mdl`, 71,628 bytes for
binary `c_bodak.mdl`, and 834 bytes for `test_mtr_material.mdl`; these are samples,
not a measured module-wide distribution.
Source bytes/catalogs are immutable during a browsing connection; decoded rows
survive resource/service changes. The Linux owner thread, synchronous parsers
and paced browser transfers constrain this step. No network lookup is allowed
while decoding. The existing application path is plan B until full closure and
graphical parity pass.

**Patterns & Conventions Found:** `model/Mdl.cpp:398` recursively demands
supermodels in the constructor; `MdlTextParser` and `MdlBinaryParser` already
decode source structure without resource lookup. `render/nwn/model_loader.cpp`
owns MTR parsing, ordered material-name/texture0/bitmap lookup, bitmap selection
and import. Reuse those functions rather than duplicate format policy in the
client. `ModelTextureCache` leases already preserve imported model textures
across cache clears; `viewer/scene_particles.cpp` obtains legacy cache values
through a frame-local provider. This corrects the previous blanket assumption
that every scene texture dies on registry refresh. Do not add another cache
ownership mechanism without evidence; full scene/frame lifetime verification
remains part of the installation gate.

**Architecture Decision / component contract:** add an explicit source-only
MDL load mode, leaving existing constructors' default recursive behavior intact.
Add batch source decoders to the existing NWN renderer adapter. MDL input owns
its bytes and transfers them to the decoder; input resource identities borrow
the current Strings service for the call. Output contains only owned strings,
source-node indices and flat arrays. Structural input validation precedes any
consumption. A parse/allocation failure may consume preceding input rows but
leaves all output rows unchanged. Empty batches succeed; output-count mismatch,
wrong resource type, empty payload or invalid MDL rejects with a diagnostic.
There is no new network/frame/metadata cap: the caller's existing transfer and
decoded-view limits remain responsible for admission. Parser allocation cost
is not claimed to be bounded solely by compressed bytes.

MDL discovery exposes its supermodel, mesh material candidates in existing
lookup order, bitmap fallback, and emitter texture/chunk names. Hidden non-tile
meshes and empty geometry are excluded as the importer excludes them; hidden
tile meshes are marked as requiring texture presence before becoming visible.
These are candidates, not proof that every candidate must be downloaded. No
dependency recursion occurs here. MTR decoding reuses the renderer's tolerant
parser and records diffuse override presence, normal, specular, roughness and
emissive roles. Null texture directives are ignored, as in the current importer;
unknown/malformed optional directives retain the existing parser behavior.
Ordered availability, palette selection,
missing-resource fallback and cycle detection belong to the following closure
step; do not silently declare these direct rows scene-ready.

**Implementation Map / data flow:** modify `model/Mdl.hpp/.cpp` for source-only
decode; add `render/nwn/model_sources.hpp` and implement its batch functions
beside the existing parser in `model_loader.cpp`; reuse candidate extraction
and mesh-source eligibility in the ordinary importer. Add focused source tests to the existing renderer
test target. Complete bytes -> existing syntax parser -> owned source rows ->
future catalog availability/acquisition -> synchronous importer. No server
protocol, resource-manager or profile-script changes.

**Cost / simplification:** O(input bytes + parsed nodes + emitted names), with
one temporary parsed model at a time and staged outputs for atomic publication.
No second copy of each MDL byte buffer; syntax geometry is still parsed and then
discarded, so this is not a cheap header scan. Source arrays are sequential;
existing parser nodes are borrowed only during this cold conversion because the
parser owns them as pointers. No pointer survives in the output. Reuse the MTR
parser/candidate order once, skip recursive supermodel loads, and retain only
names needed by the next stage. No new worker, scanner grammar, VM policy or
renderer cache. No performance improvement is claimed.

**Build sequence / done:** implement the explicit parse mode, reusable source
rows and batch decoders, then compare with text/binary fixtures and existing
import output. Verify no inherited model/resource load, material candidate
precedence, null/absent overrides, empty/malformed batches, owned outputs and
unchanged parser/importer behavior. Build at `-j2`, run focused parser/renderer
and browser regressions, dependency guard, ledger and retained-history checks.
Wrong material precedence or implicit dependency demand fails this gate.

**Open next gate:** consume these direct rows with bounded catalog availability
and acquisition, choosing alternatives before fetching; handle supermodel and
particle-model cycles; preserve existing palette/texture/optional-fallback
semantics in the NWN adapter. Resolve tiles and profile-supplied visual roots,
then stage/install projected scenes with lifetime and graphical parity checks.
`kernel/ModelCache.cpp:23` caches by name without resource-generation checks;
installation must not reuse a previously winning base model after acquiring its
module replacement. Discovery parses supplied bytes directly and leaves that
cache untouched, but the eventual scene builder still needs a verified source
binding. No route switch, startup transfer reduction or install acknowledgment
is part of this source-discovery checkpoint.

**Implemented / verification:** direct MDL/MTR source discovery is complete on
Linux. `MdlLoadMode::source_only` uses the existing text/binary parsers and skips
supermodel demand; default loading still resolves inherited models. Batch
decoders stage owned output and never populate model/material/resource caches.
The ordinary importer and discovery now share material-candidate ordering and
mesh-source eligibility, removing duplicate skin/static visibility logic.

- **120 native/parser/renderer tests pass**: 14 MDL, 2 model, 38 particle-import,
  5 walkmesh, 4 asset-cache, 48 model-importer and 9 new source-discovery cases.
  Tests cover text and binary fixtures, default supermodel compatibility,
  source-only parsing with the resource service shut down, self-references
  without recursion, hidden-tile eligibility, emitter parity, MTR precedence,
  tolerant null/malformed directives, atomic failure and output lifetime after
  input/service release. The first run's only failure was a test expecting mixed
  case where the existing MDL parser normalizes texture names; that expectation
  was corrected and the full focused suite rerun.
- **27 browser tests pass**, retaining the previous acquisition/publication,
  large-transfer, precedence and failure checks: **147 passing executions**.
  No network protocol changed, so the previous loopback evidence is retained
  rather than represented as a new transport run.
- Client, server, browser and main test targets build at `-j2`. The initial broad
  rebuild emits the previously recorded GCC 16 Taskflow/std::function warnings
  in unchanged preview code. Final changed-target builds have no warnings.
  The GPU-dependent importer test was explicitly excluded; no graphics context
  or GUI was opened. No Windows run or graphical parity claim.
- The profile-consumer guard, 129 command-ledger IDs, formatting/whitespace and
  byte-for-byte retained-history checks pass. Logs and JSON are under ignored
  `tmp/server-client-verification/model-sources-*`.

**Final self-check:** input/output ownership, batch contracts, explicit failure
behavior and cost are stated above. The simplification pass reused syntax/MTR
parsers and shared eligibility/lookup order; it added no new grammar, worker,
metadata cap, cache lifetime mechanism or profile rule. No performance claim.
Only the source-format adapter and its parser mode changed; generic client and
server contracts are unchanged. The next gate must resolve and acquire the
dependency graph, including inherited-animation versus rendered-model edges,
and verify scene/resource lifetimes before enabling projected UI routes.

<a id="legacy-model-dependency-acquisition--2026-10-29"></a>

### Model dependency acquisition — 2026-10-29

Tier 2 continuation of `2f8cc3cd0`, using cpp-expert-architect.

**Frame / data / platform:** turn explicit resolved model roots into complete
session assets before synchronous scene loading. Roots are owned model names
from selected-profile display output, not blueprint/object graphs. The source
decoder supplies MDL edges and MTR candidates; the catalog and installed
containers determine availability and precedence. Krooks has 25 model rows;
repeated roots/materials and animation parents are shared. ASSUMPTION: these
small, shared graphs are typical — affects scheduling, not graph acceptance.
Linux owner-thread work, synchronous local loaders, 24-KiB browser chunks and
existing transfer bounds constrain this step. Catalog/source bytes are immutable
for the connection; completion flags change while downloads arrive. Registry,
service or connection changes invalidate the graph. Existing UI/startup remains
plan B until projected installation passes.

**Patterns & Conventions Found:** `browser_assets.cpp` already resolves catalog
first-wins and local override/HAK priority, but requires exact available keys and
rebuilds its lookup per admission. `model_sources.hpp` supplies owned direct
sources. `model_loader.cpp` chooses MTRs in order, applies exact/canonical palette
lookup, and uses DDS/TGA/PLT alternatives; empty payloads fall through ordinary
ordered demands. Texture analysis separately reads DDS/TGA, even when upload
uses a palette. `mdl_particle_import.cpp` resolves mesh versus sprite/beam mode;
reuse its result instead of duplicating emitter rules. Mesh-particle rendering
loads geometry, not nested particle effects. `ResourceManager` has no size-only
installed-resource query, so determining empty installed candidates requires a
read. No resource-manager or transport protocol change is needed.

**Architecture Decision / contracts:** extend the generic browser acquisition
boundary with a connection-scoped owned catalog index, batch availability and
complete-byte reads. Index once; never retain ResRefs or container pointers.
Queries return local/module/missing locations without downloading. Reads accept
<=128 exact keys and retain the existing 256-MiB batch bound; pending returns
false with an empty diagnostic, errors preserve every output. Module bytes are
read directly from complete session files without publishing the registry.
Local bytes come through the existing resource manager. Existing exact-key
admission delegates to the indexed implementation.

Add an explicit NWN client adapter library, separate from generic client core.
Its state owns indexed assets, decoded source names, requested/processed model
roles and work queues. Begin accepts a batch of required model roots, coalesces
duplicates and validates every root before scheduling downloads. Advance performs
at most one resource read/decode and one model/mesh work item per call; it never
waits for the network or publishes resources. Existing chunk requests remain
paced. Missing optional parents, materials and textures preserve importer
fallbacks; malformed MDL or changed/failed context fails visibly. A failed graph
never acknowledges installation or changes a previously displayed scene.

Roles distinguish animation inheritance, geometry and active emitters. Parents
receive inheritance only; particle chunks receive inheritance and geometry;
roots receive all three. Reaching a node with additional roles processes only
those roles. Inheritance cycles reject before readiness. Particle references
cannot recursively expand emitters in chunk models, so self/shared references
remain finite. Material and texture alternatives are chosen before acquisition;
zero-byte alternatives fall through as the importer does. Hidden tile meshes
use metadata availability. Palette selection reuses the existing NWN helper.
MTR specular imagery is retained for the importer's presence/fallback diagnostic,
although its current shader import does not support that texture role.

**Implementation map / data flow:** extend `browser_assets.*`; add
`tools/client/nwn_model_assets.*` and an explicitly linked optional adapter
target; expose resolved emitter mesh mode through the existing source decoder
using particle import; add generic lookup/read and end-to-end graph tests.
Roots -> catalog/local availability -> paced complete bytes -> source-only
decode -> role/material/texture choices -> more acquisition -> explicit ready.
Publication remains a separate consumer-safe call; ready never means installed.
Tileset/profile-root selection, model-cache source binding, scene construction,
applied acknowledgment and route switching remain subsequent work.

**Cost / simplification:** index memory/time scales with catalog rows; retained
graph state scales with unique acquired assets and decoded source names. Network
and disk cache scale with selected winning module resources. Local resources
are read once per graph to detect empty payloads; complete downloaded files are
read once for discovery, then later by the renderer. Transient byte memory is
one admitted resource plus parser work; there is no new aggregate graph cap.
Model source names survive role upgrades, avoiding repeated parsing. Indexed
worklists and owned lookup keys avoid retained service pointers. Publication is
deferred once until graph completion; no new worker, filesystem mirror or core
network hook. One advance bounds work count, not milliseconds; parser latency
and full scene latency remain measurement gates, with no speedup claim.

**Done / verification:** exercise real catalog encoding/chunks with installed
precedence, duplicate roots, module models superseding stale local bytes,
material/texture/palette alternatives, empty candidates, inherited-only parents,
role upgrades, particle modes/cycles, malformed sources and stale generations.
Prove no implicit registry publication, model-cache use, native object creation,
or unrelated downloads. Compare acquired textures against the existing importer.
Build at `-j2`; run focused source/browser and renderer regressions, dependency
guard, ledger and retained-history checks. No GPU or Windows claim at this gate.

**Implementation / verification result:** implemented the scoped catalog index,
lookup and complete-byte reader in `tools/client/browser_assets.cpp:71`, `:107`
and `:137`. Existing exact-key admission delegates to the indexed batch path.
`tools/client/nwn_model_assets.cpp:189` admits root batches; `:210` advances one
connection's acquisition graph; `:292` explicitly publishes a ready graph. That
single graph is the coherent readiness/publication unit, while resource inputs
and admissions use the common batch APIs (including count one). The optional
`rollnw_client_nwn` target is explicitly linked by application composition;
generic browser/core acquisition contains no NWN policy or profile schemas.

Source descriptors now preserve normalized bitmap upload/presence keys separately
from original analysis/TXI keys. Emitter modes reuse particle import in
`lib/nw/render/nwn/model_loader.cpp:2845`; the two root-emitter arrays share node
order, so a linear pass replaces repeated node searches. This imports additional
cold CPU particle metadata for models containing emitters; it performs no GPU or
resource lookup. Hidden tile geometry acquires an original image for presence
even when an MTR overrides its albedo. This is required for the normal importer
to retain the geometry after partial-cache publication.

The owned catalog sorts once in O(C log C), queries by binary search, and retains
O(C) names. Asset/source tables and work queues scale with discovered resources
and source edges; cross-row links use indices. The only pointer/reference borrows
are call-local input/service/source views; none survive an advance or service
replacement. Missing local bytes preserve existing demand/fallback semantics;
module file absence/size mismatch fails explicitly. No speculative worker,
protocol, persistent cache or generic profile dispatch was added.

Linux headless evidence (2026-10-29):

- Built `rollnw_browser_test`, `rollnw_test` and `rollnw-client` at `-j2`;
  final build reports no compiler warnings/errors.
- **44 browser tests pass**, including 15 model acquisition integrations and
  11 generic asset-acquisition checks. Real catalog encoding and paced chunks
  cover duplicate roots, 129-root admission split, inherited-only parents,
  delayed geometry role upgrades without reparse, ordered/empty MTR and image
  alternatives, exact/canonical palettes, HAK/override priority, hidden tile
  presence, mesh versus beam particles, finite chunk cycles, cyclic inheritance,
  malformed MDLs, missing roots, stale scopes and cache-write failure. Existing
  browser coverage retains the 4,291,754-byte transfer case.
- The partial-cache importer matches full local import for texture identities,
  encoded TGA/PLT fixture bytes and hidden geometry visibility. No implicit
  registry publication, native object creation or model-cache population occurs
  during acquisition. Unrelated catalog files remain unacquired.
- **120 selected source/model/renderer regressions pass**, excluding the GPU
  upload test. The profile-boundary guard, 129-command ledger, formatting and
  whitespace checks pass; retained historical requirements still match
  `04f0ccdee` byte-for-byte.
- Evidence: `tmp/server-client-verification/model-acquisition-build.log`,
  `model-acquisition-browser.{log,json}`, `model-acquisition-native.{log,json}`.

**Remaining gate / final self-check:** this completes dependency acquisition for
explicit resolved model roots, not projected scene installation. The normal UI
route and startup resource policy remain unchanged. Tileset/profile-root
selection, stale ModelCache source binding, scene construction, applied
acknowledgment and route switching remain subsequent work. No GPU, desktop,
Windows or latency claim is made. Batch/error/ownership contracts, cost and
simplification are recorded above; no new unresolved product decision was
introduced. Cancellation discards the graph while shared queued transfers may
complete; it does not discard previously acquired session files.

<a id="legacy-model-source-generations-before-scene-installation--2026-10-29"></a>

### Model source generations before scene installation — 2026-10-29

Tier 1 cache-contract change within the Tier 2 installation gate, using
cpp-expert-architect. This is the first concrete prerequisite found while
tracing the scene installer; tileset/rig preparation and scene installation
remain subsequent work, not implicitly completed by this cache fix.

**Frame / data / platform:** the Linux owner thread publishes a new resource
registry while existing render/native consumers can still hold parsed MDL
pointers. `ModelCache::load` currently indexes only by name and returns the old
model after publication. Clearing the entire cache would invalidate those raw
borrows. Input is a batch of resource names plus the current service/resource
generations; output is a parallel batch of parsed-model borrows with one name
pin per successful row. Most requests during an unchanged registry hit the same
cache generation; publication/reconnect are the exceptional path. ASSUMPTION:
unchanged-generation hits dominate — affects the straight-line branch ordering,
not correctness or admission. No latency target or performance claim is added.

**Patterns & Conventions Found:** `kernel/ModelCache.cpp:23` uses owned string
keys, unique parsed-model ownership and explicit load/release counts.
`model/Mdl.cpp:398` loads supermodel bytes directly through the resource manager,
so a fresh root parse binds the complete parent chain to the new published
resources. `viewer/preview_scene.cpp:4019`, particle mesh loading and animation
queries use this cache. `ResourceManager::generation()` and service generations
already provide invalidation identities. Existing `tests/kernel_models.cpp`
checks pointer reuse and release-to-zero behavior. Keep these APIs and semantics;
no renderer-only duplicate cache, cache callback, protocol or profile lookup.

**Architecture Decision / Component Design:** extend each existing cache payload
with its resource/service generation and an owned vector of retired versions.
The current entry is reused only at the matching generation. Parse replacement
bytes before changing an entry; missing/invalid current bytes return null and
never fall back to a previously cached model. Once parsing succeeds, retire the
old model if the name has outstanding pins and publish the replacement. Preserve
all retired versions until the aggregate name pin count reaches zero. This is
necessary because the established `release(name)` API cannot identify which
version a caller borrowed; keeping every pinned generation avoids guessing.
`clear()` retains its existing explicit invalidation contract.

Expose plural `load_models` / `release_models` paths on the existing service;
singular APIs delegate with count one. Count mismatch rejects without changing
outputs or pins. Valid batches process independent keys in order: missing,
malformed, empty or overlong names yield null for that row; other rows still
acquire. Return false when any row fails, and release every successful row by
name even then. Allocation/parse exceptions become failed rows with a logged
diagnostic; invalidation preserves prior borrows. Duplicate keys acquire one
pin per row. Reject pin-count exhaustion instead of wrapping. Name release is a
no-op for absent entries; the final release erases current and retired versions.
Inputs are borrowed for a call, outputs are valid through their matching release
or explicit cache/service teardown. Generation checks occur before cache hits;
no resource-manager pointer is retained.

**Implementation Map / Data Flow:** modify `kernel/ModelCache.hpp/.cpp` and
`tests/kernel_models.cpp`; add an acquisition/publication integration to
`tests/server_nwn_model_assets.cpp`. Name batches -> current-generation cache hit
or synchronous demand/parse -> pinned pointer rows -> release batches. Browser
acquisition still finishes before publication and synchronous model loading;
no network enters this cache.

**Cost / simplification:** expected O(1) name lookup per load/release; replacement
parsing costs the existing MDL and inherited-source parse. Retained memory is
current parsed models plus older versions for names with outstanding pins.
Repeated publications under long-lived pins retain multiple versions until the
last release; this is the explicit cost of preserving the name-based API.
Do not claim it is bounded by scene count. Existing consumers that fail to
release pins still retain memory until cache/service teardown; auditing that
legacy ownership is separate from changing source identity. Unique ownership
and a contiguous retired-version vector suffice; no shared-pointer framework,
new handles or changes to game-object identity. Pointer results are required by
existing parsed-model consumers and are cold loading borrows, not a new hot-path
pointer traversal. Common lookup is random hash access; retire/release work is
linear in retained versions only on replacement/final release.

**Build Sequence / done / verification:** implement batch wrappers and scoped
replacement, then test stable-generation reuse, duplicate/mixed batches, changed
module bytes and parent bytes, missing/corrupt replacement, old pointer validity,
interleaved name releases, resource/service generation invalidation and pin
bounds. Exercise actual browser catalog/chunks/publication with a previously
cached base model. Build client/server/test targets at `-j2`; run focused cache,
model/source/renderer and browser regressions, profile guard, ledger and retained
history checks. A stale returned model, destroyed outstanding borrow, changed
output on structural rejection or leaked pin on a failed row fails this slice.
No GUI/GPU or Windows claim. Plan B remains the existing UI route while this
source-binding prerequisite and the remaining scene-installation gates are
verified.

**Ownership review adjustment before acceptance:** the cache tests exposed a
retention risk in the existing consumers: `preview_scene.cpp:4019`,
`render_asset_cache.cpp:638` and three `preview_load_report.cpp` loads do not
release their name pins. Keeping a retired generation under those permanent
pins would grow memory across publications. Correct this at the observed
call sites rather than declaring the growth acceptable. Add batch
`acquire_models` returning `shared_ptr<const Mdl>` leases and a count-one
`acquire` wrapper. Reuse the same cache and generation/load implementation;
shared ownership is the standard mechanism already used for immutable renderer
assets, not a new ownership framework. Current sources stay cached; old sources
remain through live leases. Retire old sources in the name-pin vector only when
legacy pins exist. Legacy `load_models`/`release_models` retain their contract.
Migrate the renderer source/report/particle loads to automatic leases; follow
an already parsed supermodel chain in reports instead of demanding it again.

This replaces the earlier unique-ownership-only choice because real call sites
make it insufficient. Cost: one shared control block per parsed root and
reference-count operations on cold acquisition; no per-frame changes. Retained
versions now scale with live leases plus genuine legacy pins, without making
unchanged-generation loads reparse after each import. Leases survive cache clear
but must be released before kernel/service allocator teardown. Verify shared
source reuse, old/new overlap, release/clear lifetime, mixed legacy/lease users
and zero legacy pins from the migrated loading paths. GPU texture lifetime and
full scene swapping remain separate acceptance gates.

**Implemented / verification result:** the existing model cache now checks
resource and service generations, stages a fresh parse before replacement and
never returns a stale cached model when the current resource is absent or
malformed. One implementation serves independent batch rows for legacy pins and
shared leases; singular APIs delegate to the batches. Shared renderer sources
remain cached within a generation without permanent legacy pins. Old versions
are released after their last lease, or after the aggregate legacy name pin
count reaches zero. The renderer model loader, particle-mesh cache and load
reports use leases. Report parent traversal reuses the parsed source chain.

Installed HAK/base-game/override resources remain local. This slice adds no
resource downloads or transfer behavior; existing catalog acquisition requests
only winning module-owned resources. The browser test exercises the exceptional
case where a newly published module model supersedes an already cached base
model. Ordinary installed winners continue to require no download.

Linux evidence (2026-10-29):

- Client, server, browser and native test targets build at `-j2`. Broad rebuilds
  emit the previously recorded GCC 16 Taskflow/std::function warnings in unchanged
  preview code; the final incremental build has no warnings/errors.
- **146 native/headless tests pass**: 120 existing model/source/renderer tests,
  the original cache check, nine generation/lifetime cases, 13 renderer load-report
  checks and three gameplay hand-action timing checks. These cover source reuse,
  parent-only replacement, missing/corrupt replacements, mixed/duplicate batches,
  service/resource stamps, pin exhaustion, legacy/shared overlap, old-source
  expiry, clear with a live lease and reports without accumulating name pins.
- The first gameplay timing run rejected a test-only rig directly inserted into
  the cache without generation stamps. The fixture now records its actual current
  resource/service generation; all three timing checks pass on rerun. No gameplay
  production behavior was changed to accommodate that fixture.
- **45 browser tests pass**, including actual catalog/chunk acquisition and
  publication over a cached base model. The old source remains valid while the
  new load resolves the module model; final releases remove both legacy versions.
  Existing installed-precedence/no-download, cache-failure and >4-MiB cases pass.
- Profile-boundary guard, all 129 ledger IDs, formatting, whitespace and unchanged
  retained-history checks pass. Evidence is under ignored
  `tmp/server-client-verification/model-generations-{native,browser}.{json,log}`
  and `model-generations-{build,final-build}.log`.

**Final self-check / remaining gate:** this completes parsed-model source binding
and lifetime, not scene installation or GPU lifetime acceptance. Input/output
and batch/error contracts are explicit; common cache hits reuse current sources,
replacement work is cold, and pointer results/leases preserve the established
parsed-model API. Simplification reuses one cache/load algorithm and the parsed
parent chain; no profile rules, protocol, custom ownership framework or cache
identity service was introduced. No measured speedup, GUI, GPU or Windows claim.
Tile/rig preparation from installed resources and selected-profile rules, display
row ingestion, GPU/resource lifetime checks, scene swap/applied acknowledgment
and graphical parity remain gated. The current UI route is unchanged.

**User clarification — startup model residency (2026-10-29):** some shared
models should be loaded during startup and retained for the session. Distinguish
startup preloading/residency from ordinary on-demand cache reuse: the renderer's
current shared-acquisition path already caches current sources between uses.
The future startup list belongs to the selected profile's declared requirements,
not hardcoded names in the generic cache/client. Determine the concrete list
from actual common consumers before adding entries. Installed HAK/game assets
load locally. Session retention ends at shutdown or a resource/dependency change;
it must not preserve a superseded source under the same name. Cost is startup
parse work and resident parsed-model memory for the session. This records the
requested policy; a preload list and startup integration are not implemented by
the source-generation checkpoint.

<a id="legacy-projected-tile-asset-preparation--2026-10-29"></a>

### Projected tile asset preparation — 2026-10-29

Tier 2 continuation, using cpp-expert-architect. Finish the tile half of area
asset preparation before combining it with profile-resolved creature rigs and
object visuals. The existing UI route remains the fallback until full scene
installation and graphical parity pass.

**Frame / data / platform:** input is up to the existing 16-view batch limit of
borrowed tileset names and authored tile arrays (up to 65,536 cells per view).
Only tile IDs determine model acquisition; placement, lighting and painting
fields remain in the caller's decoded view. Output is an owned unique model-name
table plus parallel per-view tile-to-model indices and tileset height. Void and
empty-model cells have an explicit absent index. Common areas repeat a small
set of tile models; ASSUMPTION: repeated tile IDs dominate — affects deduplication
cost, not acceptance. Input selections/catalogs are immutable during the job;
service, registry or connection changes fail it. Installed HAK/game/override
resources are read locally, with module winners using the existing cache/chunks.
The Linux owner thread, synchronous parsers and existing transport bounds apply.

**Patterns & Conventions Found:** `TilesetRegistry.cpp:212` embeds SET parsing
inside a name-only resource cache. Reusing its cached pointer could select an
old base SET before a module SET is published. `formats/Tileset.cpp` is empty;
move the existing parser there as a batch decoder of supplied complete bytes,
then have the registry use that same decoder. Preserve topology/group/door
fallbacks and existing 65,536-entry and 64-door bounds. `nwn_model_assets.*`
already discovers and acquires model dependencies with explicit publication;
`browser_assets.*` supplies scoped lookup/read APIs. Reuse both, with no network
in formats/kernel code and no second SET parser.

**Architecture Decision / Component Design:** `decode_tilesets` consumes a batch
of complete SET `ResourceData`, stages owned `Tileset` results and publishes only
on total success. Capacity/type/empty-byte validation precedes consumption.
Parsing failure may consume inputs but preserves outputs. Kernel registry loading
becomes a count-one wrapper around the parser and retains its current cache and
metrics. The decoder does not consult resources, register tilesets or instantiate
objects. Tile asset preparation explicitly rejects non-finite/non-positive height
or referenced IDs outside the decoded tileset; optional topology remains optional.

Create `tools/client/nwn_tile_assets.*` in the existing explicit NWN format adapter
target. Begin validates/copies selections and indexes the catalog without queue
admission. Advance reads/decodes at most one SET, resolves only selected cells,
then runs existing model acquisition. Unique SETs and model names coalesce.
The model stage receives the already built index by ownership transfer rather
than rebuilding it. Missing required SETs/models, malformed bytes, invalid IDs
or stale scope fail with a diagnostic. Void cells never request a model.
Pending/failure does not publish the registry or acknowledge installation.
Ready permits the existing explicit consumer-safe publication call; acquired
module files remain intact if the caller cancels the job.

**Implementation Map / Data Flow:** move parser helpers from
`kernel/TilesetRegistry.cpp` to `formats/Tileset.cpp`, expose its batch contract,
add the tile acquisition adapter and tests, and allow model acquisition to consume
an existing scoped index. Tile selections -> installed/catalog SET -> complete
bytes -> existing SET parser -> unique selected MDL roots + parallel bindings ->
existing dependency acquisition -> explicit ready/publication. No object graphs,
profile names/rules, browser hierarchy scans, GPU work or application route switch.

**Cost / simplification:** one catalog index, one decode per unique SET, and one
model graph per view batch. Read/parse one SET at a time; retain only selected
cell IDs/bindings and unique model names, releasing copied IDs after resolution.
Indexing is O(catalog log catalog); cell passes are linear, with indexed reads
into a temporary SET-sized table (at most 256 KiB). A selected tile ID resolves
its model name once; repeated IDs take the already-resolved branch. Unique model
names use the existing hash-table pattern. Error diagnostics are constructed only
on invalid rows. Dependency costs remain those of the existing model graph. Installed
bytes incur local IO only. Bounded cold work per advance is not a millisecond
latency guarantee. The job is a singleton publication unit containing batched
views/resources; cross-row references are indices and services are call-local
borrows. No worker, new cache lifetime or new whole-scene metadata cap.

**Build Sequence / done:** first share and test the SET decoder, then implement
batch tile acquisition and real catalog/chunk tests. Compare parser results with
existing fixtures and registry behavior. Verify installed precedence/no-download,
module-over-base with stale registry data, repeated sets/models, void cells,
unused tile assets excluded, count/type/shape/ID/height failure, stale scope,
pending publication rejection, and normal MDL loading after explicit publication.
Run focused parser/model/browser regressions, build at `-j2`, and retain ledger,
profile guard and historical requirements. No GUI/GPU or Windows claim.

**Startup residency inventory / next inputs:** actual repeated UI consumers are
`preview_scene.cpp:75–79` (three sound marker models and one store marker) and
`scene_debug.cpp:687` (spawn marker). These five are candidates for the selected
profile's startup declaration, not generic loader constants or a measured optimal
preload set. Concrete startup wiring and creature rig preparation remain next;
rig candidates must come from the existing profile resolver, not be recreated
in this format adapter. Neither this inventory nor tile readiness proves complete
area-scene readiness.

**Implemented / verification result:** the existing SET parser now has one
owned batch API in `formats/Tileset.*`; `TilesetRegistry::load` delegates to it.
Its topology/group/door fallbacks and existing bounds are preserved. The explicit
client NWN adapter accepts copied tile selections, decodes winning SET bytes
without consulting the name-only tileset cache, emits parallel model bindings
and acquires only the selected model dependency graphs. Empty/void cells emit
an absent index. Repeated SETs, tile IDs and model names coalesce. The model stage
consumes the already indexed catalog; publication remains a separate call.

Linux evidence (2026-10-29):

- Client, server, native and browser test targets build at `-j2`. The broad
  rebuild reports the previously recorded GCC 16 Taskflow/std::function warnings
  in unchanged preview code; the final incremental build has no warnings/errors.
- **117 native/headless tests pass**: existing tileset fixture expectations,
  three new decoder batch/ownership/failure cases, area loading, tile editing,
  model parsing/walkmesh/particles and source-only model discovery. The real
  `ttr01` and malformed-door fixtures retain their rendering and authoring data.
- **54 browser tests pass**, including eight new tile acquisition cases and
  supplied-index rejection. Actual catalog/chunk encode/serve/decode paths prove
  module SET-over-base resolution despite an old cached tileset, HAK/override/base
  reuse without module-copy downloads, cross-set sharing, input ownership,
  explicit publication and ordinary MDL loading afterward. Unselected tile
  models/documents remain incomplete and no native objects are instantiated.
- Empty/void selections, the full existing 16-view x 65,536-cell boundary, invalid
  names/counts/IDs/heights/SETs, missing models, stale world/catalog/service/resource
  generations, pending publication, disconnect and a truncated completed cache
  file all exercise the stated acceptance/error behavior. Existing cache-write,
  transfer failure and >4-MiB browser regressions continue to pass.
- All 129 ledger IDs, the profile-boundary guard, formatting, whitespace and
  unchanged retained-history checks pass. Evidence is under ignored
  `tmp/server-client-verification/tile-assets-{native,browser}.{xml,log}` and
  `tile-assets-build.log`.

**Final self-check / remaining gate:** framing, actual fixtures, bounds, ownership,
error behavior and costs are recorded above; all transforms use batch entry
points. Cell passes are contiguous with indexed cross-row access, and services
are call-local borrows. Simplification removed a second SET parser, duplicate
catalog indexing, repeated tile-name resolution and per-cell diagnostic work;
copied IDs are released after resolution. No new transfer protocol, profile
rules, worker, metadata cap, object identity or rendering UI was introduced.
There is no measured speedup claim. These are headless preparation checks,
not graphical installation acceptance. Profile-owned creature rigs and startup
residency declarations, complete area composition, renderer ingestion/lifetimes,
scene swap/applied acknowledgment and graphical parity remain gate 2 work.
Windows and GPU runtime behavior were not exercised; the current UI route stays
unchanged.
