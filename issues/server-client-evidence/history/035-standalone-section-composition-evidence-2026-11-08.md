> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-standalone-section-composition--evidence-2026-11-08"></a>

## Standalone section composition — evidence, 2026-11-08

The selected-owner accessor now distinguishes an Area pick from a standalone root
without changing the existing scope/ancestry checks. Appearance, Inventory, lists,
Feats, Spells, Details and Classes share it. External preview tabs expose the
existing Inspect and nested Back controls; local preview authoring restrictions
remain unchanged. Store markup needed the same preview-tab admission as inventory.
Spells' owned-row validator also now places standalone scope in the existing object
field instead of incorrectly treating every non-Module scope as an Area.

Creature Sheet now selects its name from the installed UI declaration and validates
it against the live information manifest. It stores the exact manifest request,
context and generation, publishes complete rows through the existing bridge, then
acknowledges installation. The NWN profile declares `creature_sheet` and reuses its
existing inspection calculations in mixed ordered batches. No wire version, field,
capability, core profile policy or second UI was added. Installed frames do not
reopen requests; changed roots/manifests and malformed replies clear their owned
consumer or explicitly require reset after failed cleanup.

**Verification:** standalone controller tests cover Creature/Door/Placeable
Appearance, selected inventory pages and images, Store/Encounter/Sound/Item lists,
Feats, Spells and Sheet without an Area scene or local native replica. The composed
Sheet can return to Details without replacing its root. DOM tests cover both Area
and preview tabs, equipped/sparse-grid/Store inspection, nested Back, stale/unpressed
clicks and the read-only boundary. Named Sheet rows match the existing profile
calculation for English/French mixed batches; wrong owners/audiences fail atomically.
Two independent loopback readers receive named Sheet data and retain independent
lifetimes. Existing standalone catalog transport still acquires no authored files.

| Headless cohort | Passing | GoogleTest runtime, summed |
| --- | ---: | ---: |
| Section controllers | 185 | 143.738 s |
| Details, Classes, Variables, navigation and composition | 150 | 125.649 s |
| Existing workbench and read-only DOM controls | 82 | 41.351 s |
| Area presentation and binding regressions | 43 | 0.326 s |
| Named profile output and declarations | 6 | 0.013 s |
| Spells row/choice/parity transforms | 10 | 0.530 s |
| Two-client transport | 2 | 0.254 s |

All 478 distinct selected tests pass, with no skips. Builds use -j2 and test
processes run sequentially under an external 60-second timeout, at most 25 cases
per batch. Passing unchanged batches were retained across incremental fixes; the
longest successful recorded batch took 30.72 s wall time. Failed attempts remain
in the evidence directory and are not counted as passes. No GUI, graphics device,
offscreen rendering, installation or promotion was performed.

The initial fixtures exposed incorrect catalog IDs, a nonzero source sequence in
a mock accepted reply and missing backend initialization; those were corrected.
The older Item-name DOM expectation was also corrected from TLK-first to the
user-selected inline-first policy already implemented in `f801cb969`; product
naming behavior did not change. The previously documented
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` remains excluded:
its synchronous local open/edit/save setup does not represent the server-owned
read-only application. An accidental broad invocation hit its user-cache setup
failure; that attempt is retained, and this authoring check is not claimed fixed.

**Simplification / self-check:** the existing batch protocols, profile producer,
row adapters and widgets serve both scopes. The only new selector is a cold,
allocation-free choice of Area selection or root; current-authority validation
remains separate. One active workbench is a singleton using batch requests of size
one. Existing contiguous rows and bounded scans remain; no performance gain is
claimed. Invalid input rejects before publication, and exact generations fence
cleanup. Formatting, whitespace, profile-boundary and the 129-command ledger pass.
All 16 tracked source fixtures and the retained historical suffix are unchanged.
Logs, XML, timings and hashes are in
`tmp/server-client-verification/standalone-sections-*`.

**Next / limitations:** finish prepared standalone Creature/object previews and
normal preview-tab routing, including retained-root switching and closing. The
Area body-preview controller is now invoked only for Area presentations; standalone
Appearance values work without erroneously starting that Area-only consumer.
Standalone body/object preview decoding and installation remain unfinished, so
normal standalone routing remains gated. Graphical/platform validation and the
full plan remain open. This checkpoint does not enable editing or change the
installed application.

<a id="legacy-standalone-preview-boundaries--implementation-contract-2026-11-08"></a>

## Standalone preview boundaries — implementation contract, 2026-11-08

Tier 1 continuation within the prepared-preview gate. Finish the reusable data
and scene boundary before changing normal tab routing. The input is the existing
ordered setup/model record pairs for 1..8 selected owners, at most 130 model rows
per owner; the output is owned visual data and one external viewport scene.
Standalone and inventory scopes already travel through the common record protocol.
The two preview decoders still require an Area, and ViewerSession accepts only
Items at its prepared standalone handoff. These are the concrete restrictions to
remove. The Creature body producer deliberately omits equipment; it must not be
substituted for the full normal Creature preview.

**Patterns & Conventions Found:** `workbench_body_preview.cpp:83` and
`workbench_item_preview.cpp:88` already validate bounded owned batches;
`view_protocol.cpp` supplies `standalone_view_scope` and exact request correlation.
`browser_item_preview.cpp` already checks retained Details, inventory ancestry,
metadata and viewport generations. `session.cpp:734` already performs the common
standalone handoff and playback bootstrap. Extend these paths, retaining contextual
errors, atomic invalid-input rejection, existing naming and clang-format.

**Architecture Decision / Component Design:** accept existing Area or standalone
scopes in both owned preview validators. This is shape validation, not authority:
the server grants and client exact parent/request/sequence checks remain required.
Generalize the prepared Item handoff to the nine object kinds the existing local
preview loader supports. A completed scene remains external, non-owning and has
no native root. Invalid handles, Area scenes, native ownership and empty sources
reject before either scene changes. There is one viewport scene, a true singleton;
its builders and record selection remain batch APIs. Item preview acquisition
continues to use the separate renderer session and exact cleanup fence.

**Data / Cost:** common demand is one selected owner, two record selections and one
viewport, with stable catalog/profile data and volatile selection/generations.
ASSUMPTION: this remains the common UI usage; no user-frequency distribution has
been measured. Linux desktop CPU and session-local disk are the validation
platform; no graphics device is used for this gate. Existing bounded linear
decoding/acquisition costs are unchanged; handoff validates one handle and moves
one owning scene pointer. That pointer represents the existing singleton scene
lifetime, not a pointer-heavy data loop. No new allocation tier, network message,
profile field, persistent cache or runtime option is needed. Resources come from
the existing local/HAK precedence or bounded module asset acquisition. Authored
documents and local native objects are not needed by these transforms.

**Implementation Map / Build Sequence:** modify both preview adapters and their
contract comments, rename/extend `ViewerSession::install_prepared_item` and its
existing callers to `install_prepared_object`, and extend existing adapter,
acquisition and scene/controller test files. Add headless Item lifecycle coverage
for standalone roots and retained inventory parents. Build at -j2, then run
explicit CPU/null-resource tests sequentially under 60-second process limits.

**Simplification / Define Done:** reuse the existing scope predicate, record
decoder, renderer and controller instead of adding parallel standalone machinery.
Validate whole batches before publication; reject malformed scope/context/model
data without partial output. Prove standalone and nested scope parity, no native
object allocation, exact scene ownership and cancellation after navigation or
replacement. Headless scenes can prove identity/lifetime/acknowledgement order,
not rendered geometry or GPU safety. Keep all GPU/offscreen checks excluded.
Full Creature/object visual production and normal tab routing remain the next
work; this prerequisite does not claim that gate complete. Plan B for a failed
check is to retain the current route and fix this boundary before enabling it.
No latency or throughput improvement is claimed.

<a id="legacy-standalone-preview-boundaries--evidence-2026-11-08"></a>

## Standalone preview boundaries — evidence, 2026-11-08

Both preview record adapters now accept the existing standalone scope predicate
alongside Area scopes. Exact request correlation and server/client ancestry
admission remain unchanged. The existing singleton prepared scene handoff is
renamed `install_prepared_object` and accepts the nine object kinds supported by
the local preview path. All callers use that handoff; no parallel Item path,
wire change, profile policy or local native replica was added.

The existing Item controller works for standalone Item roots and retained Items
inside Creature, Placeable and Item inventories. New headless tests run its real
record receive/acquire/publish/install/applied/cancel lifecycle using a missing
optional model, which produces the supported empty preview. Publication precedes
applied; live frames do not repeat requests; stale metadata or root/page lifetime
clears only the owned preview. Malformed replies and cancellation before open or
after receipt never apply. Cancellation preserves a newer Creature viewport and
the unrelated Area viewport. These tests prove lifecycle, not visible geometry.

Owned decoder tests cover standalone Creature and Item roots, Item scopes under
Creature/Placeable/Store/container roots, full-handle scope mismatches, and invalid
scope kinds while preserving prior output. Asset tests resolve standalone body
rigs and Item mannequins from installed HAK fixtures with zero resource requests
and no authored-document acquisition. Null-resource handoff tests exercise all
nine types, reject invalid ownership/identity/source data without changing either
scene, and preserve a colliding local Item identity/count through tick and clear.

| CPU/null-resource cohort | Passing | GoogleTest runtime, summed |
| --- | ---: | ---: |
| Preview records and installed declarations | 13 | 0.006 s |
| Area/standalone Item controller lifecycle | 30 | 0.107 s |
| Body and Item asset acquisition | 10 | 0.000 s (reported precision) |
| Prepared scenes, exchange and presentation regressions | 57 | 0.326 s |

All 110 selected tests pass, with zero skips. Seven sequential processes used
external 60-second limits and batches of at most 25 tests; the longest measured
batch was 0.62 s wall time. Client, server dependency and test targets build at
-j2. The first build exposed two test-only empty-handle assignments requiring
explicit `ObjectHandle{}`; the corrected build passes and both logs are retained.
No GUI, graphics context, offscreen rendering, installation or promotion ran.

**Simplification / self-check:** shared validators, protocol, asset graph, scene
handoff and Item controller remain the only paths. New runtime work is a bounded
scope/type check; no performance gain is claimed. The source/request checks own
authority, and scene generations own cleanup. Formatting, whitespace, profile
boundary and the 129-command ledger pass. All 16 tracked source fixtures and the
retained historical suffix remain unchanged. Logs, XML, timings and hashes are
under `tmp/server-client-verification/standalone-preview-boundaries-*`.

**Remaining:** standalone Creature body-controller composition, the full equipped
Creature/object preview data and renderer composition, and normal preview-tab
routing with retained-root switching/closing. The body-only Appearance producer
is not a complete equipped Creature preview. Graphical/platform verification and
the full plan remain open; this checkpoint changes no installed application.

<a id="legacy-resolved-object-visual-records--implementation-contract-2026-11-08"></a>

## Resolved object visual records — implementation contract, 2026-11-08

Tier 2 continuation of standalone preview composition. The required input is the
server's current `ObjectVisualState`: appearance/body variant, hold animation,
base palette, ordered resolved models with per-model palettes/attachments, and
lights. Output is profile-declared named records consumed through the existing
bounded record transport. This must expose the full equipped state already used
by gameplay; the body-only Appearance producer is insufficient. Normal tab
routing stays gated until complete scene composition and lifetime integration.

**Patterns & Conventions Found:** `ObjectComponentSystem` already stores these
resolved rows, `workspace_views.cpp` copies them for Area display, and
`native/core_visual.cpp` provides their generic script mutation API. It has no
read API. `native/core_object.cpp` demonstrates batch getters with scoped GC roots;
`Runtime::alloc_struct`, typed arrays and checked field writes already handle
script-owned values. `information_records.smalls` and `profile.smalls` declare and
produce selected records, and `nwn1.display` resolves rig candidates. Reuse those
facilities without adding a second wire format or replaying equipment rules.

**Architecture Decision / Component Design:** add plural read functions to the
existing `core.visual` module for setup, model and light rows. They copy current
components; they do not create objects, recalculate visuals, modify propsets or
resolve assets. Inputs are live full ObjectHandles in caller order. Missing visual
components produce one unavailable setup and empty model/light arrays; invalid or
stale handles fail the entire call with input index/handle breadcrumbs. Empty
batches are valid. Bound owners to 4096 and total model/light rows to 16384 per
call, matching existing display scale without a dependency on server constants.
All allocation and field-write failures become contextual VM errors, with no
partial result returned. Repeated owners are copied and charged per occurrence.

**Data Flow / Contracts:** owner batch -> validate all identities/counts -> borrow
component rows for this synchronous owner-thread call -> allocate scoped, owned
script arrays/records -> copy fields and palettes -> return complete ordered
arrays. No component pointers escape. On the NWN profile, register shared named
setup/models/lights records. Setup combines that received native state with the
existing batched rig resolver for Creature rows, preserving input order; models
and lights pass through unchanged. Provider arguments must be empty and arity
must match. Named-record schema, audience, request and compressed-transfer limits
remain the existing admission boundaries. Normal standalone pose/helper/Encounter
presentation policy remains separate from this shared resolved visual state.

**Data / Cost:** Linux desktop/server CPUs, synchronous VM execution and a moving
GC constrain the transform. Native components are stable during one call; object
lifetimes, selections and component generations can change between calls. The
common toolset request is one owner. ASSUMPTION: no production frequency/model-count
distribution is available for this new query; use existing fixture components and
record measured row counts in verification. Work and temporary owned memory scale
with selected owners plus copied rows; fixed palette copies add ten integer writes
per setup/model. Resolve script layouts once per call, never cache across runtime
generations. Dense rows and index-based traversal dominate; native component
borrows are necessary to read the existing owner-indexed tables and last only for
the cold capture call. No throughput or latency improvement is claimed.

**Implementation Map / Build Sequence:** extend `native/core_visual.cpp` and
`scripts/core/visual.smalls`; add the NWN profile's visual record producer and
register declarations/providers in existing profile files. Extend native/profile
and selected-record verification using actual Creature/Item/Door/Placeable
components, including equipped items and palettes. Build at -j2; run explicit
headless cohorts sequentially with 60-second process limits. No GUI/GPU runs,
offscreen rendering or installation.

**Observed bound correction:** the 14 existing record declarations plus these
three require 17 names. Runtime declaration and server registration currently
reuse the 16-selection request bound, although the combined information manifest
already allows 256 names. Use that existing `propset_views_limit` for declarations;
describe schemas in batches of at most 16, preserving the request/capture limit
and 1 MiB aggregate metadata limit. Check aggregate metadata while filling each
bounded schema batch. Inspection also found the 16-description limit in the RNPS
wire codec. Add manifest v6 for 17..256 record descriptions, retaining the v5
layout and existing 256-name, 256 KiB wire and 1 MiB owned limits. Smaller manifests
keep their exact v1-v5 encodings; v4/v5 decoders still reject a seventeenth record.
No request or resource-transfer layout changes. The cost is one manifest-version
branch at connection time; older clients explicitly reject the new version.
Tests must distinguish 256 declarations from 16 simultaneous selections, cover
legacy and v6 decoding, and verify over-limit failures preserve prior output.

**Simplification / Define Done:** reuse authoritative resolved components instead
of recomputing equipment/appearance or copying authored documents. Three concrete
batch readers cover the three existing row layouts; no generic snapshot framework,
runtime extension or per-field getter family. Verify exact native/profile parity,
owned results after component changes, mixed/empty batches, absent/stale owners,
bounded counts, GC lifetime and atomic rejection. Capture complete selected
records through existing schema validation without local client rule lookup. Keep
normal preview routing, helper/Encounter composition and graphical verification
explicitly open. Any need to change core native interop or UI requires revisiting
this design before proceeding.

<a id="legacy-resolved-object-visual-records--evidence-2026-11-08"></a>

## Resolved object visual records — evidence, 2026-11-08

Implemented the contract above. `core.visual` now provides three read-only batch
getters over current native visual components. The NWN profile declares setup,
model and light records, with rig resolution confined to that profile. Equipment
is neither recalculated nor stripped from the received model rows. The generic
transport receives typed values; it gains no NWN record names or rule logic.

The metadata declaration bound is now the existing 256-name bound; selected
requests remain at 16. RNPS v6 explicitly permits 17..256 record descriptions
under the existing byte/owned limits. Smaller manifests retain v1-v5 encodings,
and legacy versions reject the expanded count. Native reads reject stale handles,
more than 4096 owners, or more than 16384 model/light rows with context.

Builds completed at `-j2` for client, server and affected test targets. The final
native and test corrections introduce no compiler warnings; the broader rebuild
also reported existing Taskflow/null-dereference, protocol-test conversion and
Item-preview-test shadow warnings in unchanged code. All **142 selected tests
passed, zero skips**, sequentially under external 60-second process limits:

| Cohort | Tests | Result |
|---|---:|---|
| Native visual copies, absent/empty/mixed owners, stale handles, GC and bounds | 4 | Pass |
| Manifest and baseline wire contracts, legacy/v6 capacities and atomic rejection | 30 | Pass |
| Resolved visuals and existing Appearance/body/Item parity | 19 | Pass |
| Record declarations, provider grouping, admission and scoped lifetimes | 35 | Pass |
| Generic and alternate-profile bindings and native capture | 37 | Pass |
| Existing body/Item preview declaration and decoder regressions | 13 | Pass |
| Two-client selected-record and standalone-scope transport | 4 | Pass |

The mixed native parity fixture contains 11 Creature models (including equipment),
one Item model, one Door model and one Placeable model. Its 12 selected records
encode to **2337 bytes** for either audience; every model field, palette, light
and rig value matches the server data. Standalone-root captures use the same
records. Native object count, authored Creature serialization, visual signatures
and the client mutation epoch remain unchanged. The existing two-client
Appearance request, extended with all three resolved visual records, transfers
**742/744 compressed bytes** to the independent peers. These fixture sizes are
observations, not production distributions or end-to-end latency claims.

Two new native tests initially failed: an untyped loop fixture was corrected,
and a direct nested inline-record field access reproduced the separately tracked
[temporary struct access issue](../../smalls-temporary-struct-field-access.md). Retaining
the row in a local value, as the existing profile code does, passes. No VM/native
interop rewrite was needed. Failed attempts remain in the evidence directory.

The 129-command audit, profile-boundary guard, formatting/whitespace checks,
fixture hashes and byte-identical historical suffix were verified. The artifact
inventory is `tmp/server-client-verification/resolved-visual-records-verification.json`;
build logs and per-cohort log/XML/command files share the
`resolved-visual-records-` prefix. Loopback tests used socket permission outside
the sandbox. No GUI, GPU/offscreen rendering, installation, promotion, source
project or NWN_HOME writes occurred.

**Self-check / remaining gate:** declarations describe finite typed rows; native
borrows end within the owner-thread call and returned values own their storage.
The simplification is reading the resolved components once per requested kind
instead of reproducing equipment rules or transferring authored documents.
The new readers add no hot-loop policy or speculative framework. Full client
visual decoding/composition, standalone helper/Encounter presentation, root/tab
lifetimes and normal routing still require implementation. GPU and Windows
validation remain open. This checkpoint does not complete the overall plan.

<a id="legacy-received-object-visuals--implementation-contract-2026-11-08"></a>

## Received object visuals — implementation contract, 2026-11-08

**Tier 2 / Frame:** continue the full standalone preview path by decoding the
resolved visual records committed in `bc0921f0b`. This is required before asset
acquisition and scene composition can replace local document objects. Preserve
all nine supported standalone identities, equipment model rows, palettes, hold
animation and lights. No fake Area, native object replica, new editor UI or new
network format. Normal routing remains gated until complete preview lifetime
integration; the existing route is the fallback while that gate remains open.

**Patterns & Conventions Found:** `workbench_preview_records.hpp/.cpp` already
loads installed consumer field bindings and resolves negotiated column offsets;
body and Item decoders use complete correlated record batches. The current helper
has exactly two roles; the new server records supply three. Extend this concrete
helper to two or three shapes, using the same fixed maximum of twelve columns.
Use output spans with an exact capacity check and a three-entry staging array.
Retain two-role consumer behavior and reject a lights role before indexing a
two-shape table. `ObjectVisualState` and `CreatureModelDisplay` are the existing
owned inputs to model acquisition and assembly; reuse them without a new row
schema or renderer policy.

**Data / Cost:** the measured four-object fixture has 11/1/1/1 model rows and a
2337-byte twelve-record response. The common request is one selected root;
ASSUMPTION: the wider production distribution is unmeasured, affecting throughput
claims only. A three-role request fits at most five owners in the existing sixteen
selection bound. Model/light rows remain bounded by existing record capture and
renderer limits. Linux CPU execution, owned record buffers and owner-thread
publication constrain this transform. Decode once per completed response, using
linear page/row traversal and fixed column offsets. Work and owned memory scale
with selected owners and received models/lights; there is no per-frame lookup or
native object/resource lookup. No speedup claim.

**Component Design / Data Flow:** installed bindings + negotiated metadata +
complete correlated result -> require exact ordered setup/model/light selections
-> stage owned visual/rig rows -> validate identity, counts, palettes, flags,
finite light offsets/scales and resource strings -> publish the entire batch.
Missing components remain explicit absence with empty rows; no invented fallback
models. Invalid shapes, stale generations, reordered/missing results, duplicate
owners or invalid values preserve the prior output and report context. Borrowed
spans exist only during the call; all retained data is owned. ObjectHandles are
the protocol identity, not native pointers, and row traversal uses indices.

**Implementation Map / Build Sequence:** extend `workbench_preview_records`;
add `workbench_object_preview.hpp/.cpp`; declare installed bindings in
`toolset/ui.smalls`; register source/tests in existing CMake targets. Verify
real native parity by passing the existing equipped fixture through the decoder,
then cover alternate names/field order, multi-page arrays, absent visuals,
malformed responses, batch/row bounds and source release. Run existing two-role
binding/decoder regressions. Asset acquisition, all-type scene composition,
helper/Encounter policy and normal tab routing remain the following integration
work; do not claim decoded values alone complete that end state.

**Simplification / Done:** reuse existing record validation and binding logic;
three known roles add no arbitrary role registry, per-type protocol or rule
interpreter. One batch path handles a single owner. Done for this transform means
owned values match the native fixture, invalid batches publish nothing, and
existing body/Item consumers retain behavior. Compile at `-j2`, run headless
checks sequentially with external sixty-second limits; no GUI/GPU/offscreen or
installation. Preserve the audit ledger and retained historical suffix.

<a id="legacy-received-object-visuals--evidence-2026-11-08"></a>

## Received object visuals — evidence, 2026-11-08

Added `WorkbenchObjectPreviews` and the existing three-role installed binding for
setup, models and lights. Selection uses one batch path for 1..5 owners, preserving
full server ObjectHandles and exact request order. The decoder publishes only
complete, correlated, validated owned data. Native visual components, rig choices,
palettes, hold animation and light offsets survive release of the received pages.
Explicit absence stays empty; helper and fallback policy has not been invented.

The existing shared binding reader now accepts its two established roles or all
three concrete roles. A lights role presented to a two-role consumer rejects
before indexing the shape table; duplicate roles/sources, wrong output capacity
and malformed columns reject atomically. Names remain in `toolset/ui.smalls`;
the C++ decoder reads negotiated offsets and contains no NWN record/column names.
Model/light arrays are bounded to 16384 aggregate rows each, consistent with the
native getter and renderer boundary, in addition to existing wire/owned limits.

**68 selected headless tests pass, zero skips:**

| Cohort | Tests | Evidence |
|---|---:|---|
| New object bindings and decoder | 6 | Renamed/reordered columns, second-page palettes/lights, ownership, all nine types, explicit absence, five-owner batches, invalid replies and aggregate limits |
| Existing body/Item declarations and decoders | 13 | Two-role consumers retain their previous behavior |
| Existing Appearance/native parity | 19 | The equipped Creature/Item/Door/Placeable fixture now also passes through the client decoder, including standalone roots, with every visual component matching |
| Existing headless Item-preview controllers | 30 | Retained scope, admission, ready/applied/cancel and release regressions |

Client and test targets build at `-j2`; the final incremental build has no warnings.
The earlier broader build reports the existing Item-preview fixture's shadow
warning. Initial fixture errors were corrected: explicit ObjectHandle construction
was required in three new tests, and the real parity test now adds its own UI
script path instead of depending on another test's setup. Failed build/parity
attempts remain in the artifact directory.

The audit still covers all 129 command IDs. The profile-boundary guard, C++
formatting, whitespace checks, source fixture hashes and byte-identical historical
suffix pass. `tmp/server-client-verification/received-object-visuals-verification.json`
records sources, binaries, tests and artifact hashes; associated logs/XML/commands
share the `received-object-visuals-` prefix. Each test process used an external
60-second timeout, with at most 25 cases and no concurrent builds/tests. No GUI,
GPU/offscreen rendering, installation or promotion occurred. The installed
application and source projects remain unchanged.

**Self-check / next integration:** this removes another dependency on local
native document objects without changing UI behavior. Inputs and retained outputs
are bounded, owned and generation-scoped; temporary spans do not escape, and
invalid batches preserve prior output with contextual errors. The simplification
reuses the existing metadata binding/validation path instead of adding per-type
wire messages or a rule interpreter. No performance improvement is claimed.
Asset acquisition, full scene composition, helper/Encounter policy, tab/root
lifetimes and normal routing remain required. GPU/Windows and overall plan
completion remain unverified.

<a id="legacy-received-object-asset-acquisition--implementation-contract-2026-11-08"></a>

## Received object asset acquisition — implementation contract, 2026-11-08

**Tier 2 / Frame:** advance owned resolved object previews into the existing paced
NWN asset graph. Full standalone scenes still require model/material dependencies
before synchronous renderer calls. Reuse that graph and its publication boundary;
no native objects, filesystem document copies, rules lookup or alternative cache.
Normal routing remains gated until scene/helper/lifetime integration is complete.

**Patterns & Conventions Found:** `nwn_item_assets.cpp` retains owned previews,
compact rig indices and bindings; `nwn_preview_assets.cpp` resolves received rig
candidates and optional model roots against `BrowserAssetIndex`.
`nwn_model_assets.cpp` already discovers supermodels, mesh/MTR textures and emitter
assets with a 128-work/two-millisecond cooperative step and bounded request batches.
Publication and stale registry checks already exist. `plt_texture` is retained in
the visual rows; the current renderer's loader uses model/material texture policy,
not that metadata as an additional asset input. Preserve the actual loader path.

**Data / Cost:** inputs are 1..5 owned object previews, up to 16384 aggregate model
rows, and up to three received rig candidates per available Creature. The measured
fixture has 11/1/1/1 models; missing optional models and absent components already
have explicit representation. ASSUMPTION: the wider production frequency and
model-count distribution is unmeasured; no latency improvement is claimed.
The Linux owner thread performs index lookups and copies names at admission;
discovery and transfers retain their existing pacing. Memory scales with retained
visual rows plus the distinct acquired dependency graph. Existing installed HAK,
override and base assets stay in place; module bytes use the session cache.

**Architecture Decision / Component Design:** add `NwnObjectAssets` containing the
owned preview batch, dense Creature indices, corresponding received rig bindings
and one `NwnModelAssets` graph. Validate the entire batch and server incarnation,
partition Creature rig requests by index, collect resolved model names in input
order, then call the existing preview acquisition helper. Missing components
produce no rig/model requests. Required rig candidates must resolve; missing
optional rows retain existing renderer fallback. All input borrows end at return;
no ObjectManager, local profile, render cache or GPU call occurs.

The helper's observed 1040-model bound is 8 * the old 130 body/Item model bound.
Full resolved components have a 16384-row native/decoder/renderer contract. Raise
only this helper's model-name admission bound to that existing limit; retain its
eight-rig bound and all work, queue, byte and resource-generation checks. Existing
body/Item validators retain their own limits. The cost is bounded O(model rows)
admission and temporary name references; no extra state or new transport limit.

**Implementation Map / Build Sequence:** add `nwn_object_assets.hpp/.cpp`, register
it in the existing client NWN library and add CPU acquisition tests using the
existing BrowserAssetAcquisition fixture. Extend the shared helper bound/comment.
Verify mixed identities and retained data, local HAK/override/base lookup, module
precedence, dependency discovery/publication, duplicate coalescing, missing or
malformed resources, abandoned jobs, stale generations and the expanded bound.
Use existing Body/Item/model acquisition regressions and native object/cache counts.

**Simplification / Done:** one batch graph supplies every selected owner; reuse
candidate selection and discovery instead of adding per-type fetchers or a second
lifecycle. Model/light records remain owned through publication. A single-owner
request uses the same transform. Success means acquired bytes match local-loader
precedence, only needed asset IDs transfer, authored documents remain unacquired,
and failed admission preserves the previous job without queuing requests. No
GUI/GPU/offscreen or installation; build at `-j2`, test sequentially under external
60-second process limits. Record measured request/asset counts, preserve the audit
ledger and historical suffix. Full scene assembly and routing remain open.

<a id="legacy-received-object-asset-acquisition--evidence-2026-11-08"></a>

## Received object asset acquisition — evidence, 2026-11-08

`NwnObjectAssets` now retains decoded object visuals, compact Creature indices,
received rig bindings and one existing model acquisition graph. Admission checks
the whole batch and server incarnation before publishing the new job; it does not
queue transfers. Required rig candidates resolve through the existing asset index;
optional missing models and absent components remain explicit for later renderer
fallback. No native objects or local appearance rules are consulted.

The shared preview helper now accepts up to 16384 optional model rows, matching
the full visual getter/decoder/renderer contract, while retaining eight rigs and
all existing graph, work-step, transfer-byte, queue and publication checks. Body
and Item consumers keep their own narrower input limits. The helper and new
bridge retain owned values after caller source release; no consumer holds a
ResourceManager or container pointer through a registry replacement.

Client and browser test targets build at `-j2`, with no warnings in the successful
incremental build. **37 selected CPU-only tests pass, zero skips:** six new object
acquisition checks and 31 existing Body/Item/model acquisition regressions, run
sequentially in at-most-25-case processes with external 60-second timeouts.

The mixed five-owner fixture uses one equipped Creature, Door, Placeable, Item
and absent Store. It discovers exactly **nine assets in three request batches**:
five distinct models including inheritance, one material, two texture resources
and one TXI sidecar. It preserves hold animation, attachment, palette and light
values; shared model references coalesce. The unselected rig fallback, replaced
bitmap, unrelated model and authored Creature document remain unacquired. Explicit
publication is required before the synchronous loader boundary validates.

The override/HAK/base fixture needs **zero downloads**, including when invalid
module bytes are shadowed by installed assets. The synthetic 16384-row case
coalesces to two distinct models and also needs no downloads; it verifies the
bound, not a production workload distribution. More than 16384 model names or
eight rig descriptions rejects without replacing either output. Missing/invalid
rigs, malformed model data, abandoned unstarted jobs and registry replacement
retain the existing failure/publication behavior. Native object/model-cache counts
remain unchanged. Existing regressions cover CPU importer dependency parity,
interrupted transfers, cache failures and paced multi-batch discovery.

The first build caught an ambiguous Resource constructor in the new fixture;
using the existing string-view overload corrected it. Its failed log remains
under `tmp/server-client-verification/received-object-assets-build.log`.
`received-object-assets-verification.json` in the same directory records sources,
binaries, tests and artifact hashes; associated logs/XML/commands share that
prefix. The 129-command audit, profile-boundary guard, formatting, whitespace,
source fixture hashes and retained historical suffix pass. No GUI/GPU/offscreen,
installation, promotion or source-project writes occurred.

**Self-check / next gate:** this reuses the existing data transform and lifetime
instead of adding another fetcher or network-backed resource lookup. Dense indices
map rigs to owners; borrows end at admission and copied values live until the
consumer releases the job. Costs are bounded by selected model rows and the
acquired dependency graph; no performance improvement is claimed. Full standalone
scene composition, helper/Encounter policy, root/tab lifetimes and normal routing
remain required. GPU/Windows checks and overall plan completion remain open.

<a id="legacy-standalone-object-scene-composition--implementation-contract-2026-11-08"></a>

## Standalone object scene composition — implementation contract, 2026-11-08

Tier 2 continuation. Finish the received-visual -> acquired-assets -> ordinary
preview scene boundary before switching normal tabs. The full goal still requires
helper/Encounter previews and root/tab lifecycle integration; a partially rendered
replacement is not acceptance. No GUI/GPU/offscreen runs or installation.

**Patterns & Conventions Found:** `nwn_item_scene.cpp:13` checks publication,
partitions owned rows by dense indices and stages all scene replacements.
`preview_scene.cpp:4855` already assembles full equipped Creature rows using explicit
received rig bindings. `load_blueprint_model_scene` at line 2820 is the native
Door/Placeable/Waypoint loader; Placeable preview at line 3535 selects the neutral
pose. `scene_lights.cpp:426` consumes the existing NWN light palette and offsets,
without querying object/profile data. Reuse these loaders and error-context idioms.

**Frame / data / platform:** inputs are 1..5 retained decoded previews, <=16384
model/light rows, dense Creature indices, acquired rig bindings and a completed
published asset graph. Real parity fixtures have 11/1/1/1 model rows for Creature,
Item, Door and Placeable; broader frequency is unknown. ASSUMPTION: normal demand
is one selected root at a time, affecting allocation sizing only. Existing handles
are external identities, never local ObjectManager lookups. Values remain stable
for this subscription generation; changing selection, server incarnation or
resource generation invalidates installation. The Linux owner thread assembles
scenes synchronously only after transfer/publication. CPU checks use a null graphics
context; no graphical correctness or latency claim follows from them.

**Architecture Decision / Component Design:** add a batch static-object renderer
entry point for Door, Placeable and supplied Waypoint models. Share the native
blueprint-model loader by accepting a textual origin instead of a fabricated
filesystem path. Validate all rows before loading; preserve existing strict
Door/Placeable missing-model failure and Waypoint warning/empty fallback. Toolset
Placeables use the native neutral pose without modifying received/native state;
placeable and authored model lights reuse existing construction. The lower renderer
returns non-owning scenes without root/active identity. Add `nwn_object_scene` to
validate the complete client batch, publication and exact received rig mappings,
partition Creature/static rows and dispatch to existing/new batch assemblers.
Only after every scene succeeds assign external identity and publish outputs.

Item mannequin presentation continues through `nwn_item_scene`; Sound/Store markers,
Waypoint policy when its native visual is absent, and Encounter spawn grids require
additional received toolset inputs. Reject those incomplete routes explicitly,
including unavailable required visuals, before scene construction. Do not invent
empty previews or download authored documents to bypass missing server data.
Native Trigger's data-only preview is left to the eventual routing composition.

**Batch contract / error model:** renderer borrows <=4096 visual rows and equally
sized output slots for the duration of one call, with <=16384 aggregate models and
lights. Invalid identities/types, flags, masks or nonfinite/negative light data
reject with captured row/owner context. Empty lower-level batches succeed. Client
input retains the existing 1..5 contract. Failure preserves all output scenes;
ordinary renderer resource-cache acquisitions during staging may survive. Owner
handles are not dereferenced; compact integer indices map partition rows back to
input order. Scene unique_ptrs are required by the existing renderer lifetime/API,
not a new pointer-based hot loop. All borrows end on return. No authored writes.

**Implementation Map / Build Sequence:** modify `preview_scene.hpp/.cpp` for the
shared loader and static batch entry; add `tools/client/nwn_object_scene.hpp/.cpp`
and register it in the existing scene library. Add CPU scene tests and register
with existing presentation checks. Verify preflight/publication failures, batch
atomicity, exact bindings, no native owner lookup (including handle collisions),
neutral pose/lights, received rig identity and complete resource/scene release.
Use geometryless model fixtures for positive null-device assembly. Full geometry,
palette/attachment graphical parity remains unverified until permitted.

**Cost / simplification / done:** O(selected visual rows) validation and partition
copy on the client plus existing synchronous model construction; each selected
scene owns its normal renderer resources. No new protocol, native object replica,
worker, fake Area, cache or per-type fetcher. No measured latency target for this
boundary; do not claim an improvement. Success is atomic owned scene handoff with
correct external identities and normal model/pose/light inputs, proven by CPU
checks, existing presentation regressions, command audit and profile-boundary
guard. Preserve fixture bytes and retained history. Build -j2 and run sequential
<=25-case cohorts with external 60-second limits; leave remaining gates explicit.

**Observed null-device boundary correction:** the first new CPU assembly test
terminated in `RenderService::model_backend`: the shared preview upload descriptor
unconditionally accessed GPU texture defaults through an uninitialized service.
`upload_model_asset` already supports geometryless socket/light data with a null
context and explicitly rejects geometry uploads without one. Preserve that existing
contract: return an empty upload descriptor when the facade has no context, without
accessing the GPU service/cache. This is one cold-loader branch, no new service or
mock backend. Real-device behavior remains unchanged. Retain the failed test log
and verify successful geometryless assembly plus unchanged preflight regressions.

<a id="legacy-standalone-object-scene-composition--evidence-2026-11-08"></a>

## Standalone object scene composition — evidence, 2026-11-08

`build_nwn_object_scenes` now consumes published resolved Creature and supplied
Door/Placeable/Waypoint data, validates exact rig mappings and partitions rows into
existing Creature and shared native static-model assemblers. It stages every scene
before replacing outputs, restores original input order, and sets server handles
as external active identities with no native root ownership. Required missing
visuals and Item/helper/Encounter routes reject explicitly before construction.
Normal application routes are unchanged pending complete composition/lifetimes.

The static batch entry shares the native blueprint loader using a textual origin;
there is no synthetic source path or local object/profile lookup. Door/Placeable
missing models fail, Waypoints retain warning/empty fallback, toolset Placeables
use the native neutral `default` pose without editing received state, and model
lights plus received Placeable lights use the existing NWN renderer behavior.
The null-context upload descriptor now avoids accessing an uninitialized GPU
service; geometryless socket data can assemble, while geometry needing a graphics
device fails explicitly and preserves the previous scene.

**68 distinct CPU-only tests pass, zero skips:** seven new composition/boundary
checks and 61 existing presentation, Area, Body, Item and prepared-exchange checks.
They ran sequentially in at-most-25-case processes with external 60-second limits.
The mixed fixture assembles six models across four owners: static Door, equipped
humanoid Creature (rig, body and right-hand attachment), Placeable and Waypoint.
It verifies received names, attachment count, held pose, neutral Placeable pose,
light offset/color/radius/intensity/owner and release after the acquisition inputs
die. Viewer installation, ticking and clearing preserve a colliding local native
Placeable and do not allocate native objects. These geometryless models do not
verify rendered meshes, palettes, textures or animation appearance.

Invalid later rows, mismatched rig policies/indices, pending/unpublished resources,
wrong world/capacity, stale registries, unsupported types, absent components,
over-budget model/light rows and nonfinite light values preserve all outputs.
Visible-model selection and missing Waypoint fallback pass; a failed later
Placeable leaves every previously installed scene untouched. A real triangle-model
fixture verifies that missing graphics support fails without a null-service crash.

The first CPU run exposed the null-service access documented above. The next run
caught incomplete humanoid fixture input (no body rows) and missing caller context
on a propagated stale-registry error. The fixture now includes body/equipment rows;
the client captures context while propagating that failure. Failed logs are retained
under the `received-object-scenes-scenes-failed-*` prefix, not counted as passes.

Client and scene-test targets build at -j2. Recompiling the existing viewer unit
reports vendored Taskflow/std::function null-dereference warnings; the final
incremental build is warning-free. `received-object-scenes-verification.json` and
its associated build, command, XML and log artifacts under
`tmp/server-client-verification` record the evidence. The 129-command audit,
extended profile-boundary guard, formatting, whitespace, source-fixture hashes and
historical suffix pass. No GUI/GPU/offscreen execution, installation or source
project writes occurred; installed applications remain unchanged.

**Self-check / next gate:** reuse removed a duplicate model loader, native replica
objects, synchronous network lookups and a fake-Area route. Dense indices preserve
batch order; owned scenes outlive acquisition values and never own server handles.
Bounded validation/partition copies and existing renderer assembly are paid on the
client owner thread; no latency improvement is claimed. Received helper policy
for absent Waypoint visuals, Sound/Store markers and Encounter spawn grids, Item
mannequin composition, root/tab lifecycle and normal routing still require work.
Hardware GPU, full graphical parity, Windows and overall plan completion remain
open. The narrower scene boundary is verified; the overall goal is not complete.

<a id="legacy-standalone-helper-records--implementation-contract-2026-11-08"></a>

## Standalone helper records — implementation contract, 2026-11-08

Tier 2 continuation. Supply selected Sound/Store/Waypoint display inputs through
ordinary profile records; do not route the application until helpers and Encounter
composition preserve native previews. Encounter's bounded creature-spawn gallery
requires its own server-owned preview lifetimes and remains an explicit next gate.

**Patterns & Conventions Found:** `lib/nw/smalls/scripts/nwn1/display.smalls:38`,
`:67` and `:181` provide `marker_displays`, `sound_displays` and `toolset_models`,
already resolving profile-owned models/rules in batches.
`lib/nw/smalls/native/core_object.cpp:168` contains the existing spatial readers.
The record retains raw spatial components. Correction from the full native call
path traced in the helper-scene gate below: standalone live previews neutralize
model placement, keeping the existing Sound marker scale of 0.25. This scale is
renderer presentation policy and must not be multiplied into the source records.
`core.object` spatial getters currently call `get_or_create_spatial`, although
`find_spatial` and identical default values already exist. Reading blueprint
placement must not create authored/native components. Selected-record transport,
manifest v6, typed fixed arrays and admission limits already cover these values.

**Architecture Decision / Component Design:** add a profile-only selected provider
for these three owner kinds, one owned row per requested owner. Columns carry
availability, appearance, model, diagnostic, position/orientation/scale arrays,
Sound distance/elevation array and its positional/random flags. Resolve markers
and Sounds in type partitions, preserve request order and use existing profile
model recipes. Do not transmit GUI or put profile identifiers in native transport.
Use existing getters after replacing their lazy allocation with `find_spatial`:
position/orientation/velocities default to zero and scale to one, exactly as before,
but reads do not materialize a component. Setters retain allocation/mutation.
No new native API, replica, serializer or resource-transfer protocol is needed.

**Data / batch contract:** the Linux server owner thread reads selected live full
handles, empty arguments and 1..16 selected record requests; direct profile arrays
remain bounded by the existing 4096-object display getter admission. Common demand
is one selected standalone root. ASSUMPTION: production frequency is unmeasured;
this affects only cost estimates. Placement and Sound rows are stable within one
synchronous capture, volatile across authoritative edits. Defaults/explicit absence
represent missing optional components. Wrong types, stale handles or arguments
reject the batch; malformed numeric display/placement data rejects through provider
or existing finite-value capture validation. Results own all names/values after
capture; no component/VM pointers escape. Native borrowing is a cold keyed lookup
required by existing full-handle tables, not a new pointer-heavy render hot path.

**Cost / simplification:** O(selected owners) script/native reads and owned fixed
rows on the server, one existing compressed selected-record response. Type
partitions avoid resolving Waypoint tables for Sound/Store-only demand. Removing
lazy allocation eliminates mutation from reads; avoid a duplicate spatial getter
API and client rule evaluation. No performance improvement is claimed.

**Implementation Map / Build Sequence:** add `nwn1/standalone_preview.smalls` and
register its toolset-only record in `information_records.smalls` / `profile.smalls`;
change/document the five existing core spatial getters. Add server CPU fixture
checks to the existing workspace target for native projection parity, placement,
missing components, no mutation, bounded/invalid requests and owned wire results.
Verify existing spatial getters/setters, profile declarations and selected-record
admission. Build at -j2, tests sequential with external 60-second limits and <=25
cases/process. Preserve fixtures/history/audit. No GUI/GPU/install. Done for this
boundary means complete owned helper records with parity and explicit rejection;
client decoding, acquisition, helper scenes and normal routing remain required.

<a id="legacy-standalone-helper-records--evidence-2026-11-08"></a>

## Standalone helper records — evidence, 2026-11-08

The NWN profile now declares `object_toolset_preview`, an ordinary toolset-only
selected record for Sound, Store and Waypoint owners. It supplies availability,
model/appearance/diagnostic, placement vectors, Sound distances/elevation and
positional/random flags. Type partitions call the existing batch display resolvers;
output returns to request order. No GUI description, authored file or new wire
format is involved. Manifest v6 already accommodates this eighteenth declaration.
The record preserves standalone spatial scale rather than importing Area marker
scaling. Missing Sound/Waypoint components return explicit absent rows; invalid
owners/arguments/ranges/nonfinite values and nonpositive scale reject atomically.

The existing core position, orientation, scale and velocity readers now use
`find_spatial`; they return the same zero/unit defaults without allocating a
component. This removes an observed read-side mutation without adding another
native API. Setters still materialize components and their existing values remain
readable. The core change contains no profile identifiers or NWN rules.

**44 distinct CPU checks pass, zero skips:** seven new helper/spatial checks and
37 existing profile-display, metadata, catalogue, selected-record and subscription
checks. They run sequentially in <=25-case processes under external 60-second
limits. Native `blue_bell.uts`, `wp_behexit001.utw` and `storethief002.utm` projections
match model names, Sound values and supplied placement; the three-owner encoded
record payload is **414 bytes before compression**. Sixteen Store helpers produce
**1,860 bytes** and a seventeenth selection rejects. Interleaved Waypoints and all
three Sound marker variants retain their source values and ordering. Missing
propsets and spatial rows remain absent, captured strings/values survive owner
release, and authored Sound serialization/native counts remain unchanged.

Tests also cover game-audience denial, bad arguments, stale/wrong owners, negative
Sound ranges, infinite position, zero scale, previous-output preservation and
repeated zero-default reads. The setter check materializes exactly one spatial
component and verifies all five read/write families while leaving the unedited
owner absent. These are provider/codec and existing authority-regression checks;
new helper receipt-to-render integration and graphical parity are not yet proven.

The initial C++ fixture lacked complete protocol/GFF/script includes and retained
a guessed module accessor; it now stores the loaded module handle. The initial
Smalls provider passed flow-narrowed subtypes into generic object arrays; using the
original object-array elements corrected type inference. Fixture setup also now
uses the explicit standalone scope field and explicitly removes default propsets
when testing their absence. Failed build/test logs remain evidence under
`standalone-helper-records-build.log` and `standalone-helper-records-failed-*`.

Client and workspace-target executables build at -j2; successful incremental builds
have no warnings. `standalone-helper-records-verification.json` and associated
commands/logs/XML under `tmp/server-client-verification` retain the evidence.
Command ledger (129), profile-boundary guard, clang-format, whitespace, fixture
hashes and retained history pass. No GUI/GPU/offscreen execution, installation or
source-project writes occurred.

**Self-check / remaining work:** reuse removed a second spatial API, client rule
lookup and read-side component creation. Data is copied once into owned bounded
rows; partitions use indices/order, with only existing cold native component
lookups. Cost remains O(selected owners) on the server plus the existing compressed
record transfer; no timing improvement is claimed. Next decode these helper rows,
acquire only their referenced assets and compose native helper previews. Encounter
spawn-preview ownership, Item/Trigger composition, root/tab lifetimes and normal
routing remain required. Hardware GPU, Windows and the overall plan remain open.

<a id="legacy-received-helper-inputs--implementation-contract-2026-11-08"></a>

## Received helper inputs — implementation contract, 2026-11-08

Tier 2 continuation; this checkpoint covers selected-record decoding and paced
asset acquisition for standalone Sound/Store/Waypoint helpers. Normal routing
remains gated on native helper scene parity and Encounter composition. No crash
diagnosis, GUI/GPU execution, installation or project writes are part of this work.

**Patterns & Conventions Found:** `tools/client/workbench_preview_records.cpp:31`
already validates installed field bindings and resolves typed column offsets;
`workbench_object_preview.cpp:164` validates correlated selected-record responses
and commits owned outputs atomically. `nwn_preview_assets.cpp:10` admits optional
models into the existing bounded dependency graph without queuing transfers.
`nwn1/standalone_preview.smalls:9` supplies ten helper fields, one row per owner.
Unlike the existing two/three-role visual consumers, helpers require only setup
and include a diagnostic string. Extend the shared binding helper to one role and
the existing string storage pool; do not create another binding parser or wire tag.

**Architecture Decision / Component Design:** add `workbench_helper_preview` as
the typed consumer of installed helper bindings. Retain full handles, source
context/generations, availability, appearance/model/diagnostic, three placement
vectors and Sound values. Bind record/column names only in `toolset/ui.smalls`.
Add `NwnHelperAssets` and `begin_nwn_helper_assets` beside existing object asset
admission: owned helper rows plus one existing model graph, no rig bindings.
Missing optional markers retain their names/diagnostics for renderer fallbacks.
No local rule evaluation, native object creation, whole-document fetch or new
transport/version is needed. Plan B is to leave normal routing unchanged if native
helper fallback cannot be retained; this checkpoint does not route previews.

**Data / batch contract:** 1..16 distinct supported owners produce 1..16 ordinary
toolset record selections, each with exactly one row. Source context, manifest,
catalogue and ordered selections must match; membership remains retained-interest
authorization. Inputs are borrowed for the call; outputs own values/strings and
outlive wire pages and VM roots. Model names use existing Resref limits;
diagnostics use the existing 16 KiB text bound. Reject invalid UTF-8/NUL, invalid
handles, nonfinite placement/Sound values, nonpositive scale, negative/reversed
Sound ranges, duplicate owners, missing/extra rows or mismatched metadata before
publishing any output. Unavailable rows must have empty models and zero Sound
data; non-Sound rows must have no Sound data. Appearance is opaque except the
existing -1 absence sentinel. Empty model names remain valid for procedural
fallbacks. Asset admission validates the current world and registry and preserves
old output/queues on failure. Existing advance/publish functions own transfer and
registry lifetimes; callers still fence current selection before installing scenes.

**Platform, distribution, change and cost:** Linux client owner thread, bounded
memory and transport queues, local HAK/base/override precedence. Common demand is
one selected root; existing provider fixtures cover mixed three-owner batches,
all Sound variants and the maximum sixteen selections. ASSUMPTION: production
selection frequency/distribution is unmeasured — affects only cost estimates.
Record values are stable per snapshot, volatile after server edits/reconnect.
Decoding reads contiguous scalar pools once per row and writes a contiguous owned
batch: O(owners + copied diagnostic bytes); identity preflight is quadratic but
bounded to 120 comparisons per pass at sixteen owners. Binding lookup is bounded
by manifest columns. Asset work/disk scales with selected dependency closure through the
existing paced graph. No measured performance improvement is claimed. Full
handles are required wire identities; there is no native pointer-heavy hot path.

**Simplification:** reuse binding validation, response correlation, asset-index
precedence and graph pacing. One setup selection per helper removes empty model/
light-role requests; no extra queue, cache, network loader or renderer is added.

**Implementation Map / Build Sequence:** extend `workbench_preview_records.*`;
add `workbench_helper_preview.*` and installed helper bindings; extend
`nwn_object_assets.*`; register sources/tests and profile-boundary guard. First
test alternate/reordered bindings (including interleaved string/resref columns),
real producer roundtrip, ownership, limits, malformed/stale responses and atomic
failure; then test module/local precedence, dependency closure, missing markers
and published graph lifetime. Build -j2 and run CPU-only tests sequentially in
<=25-case processes with external 60-second limits. Preserve fixture/history
hashes and 129-command audit. Done means the owned helper batch and acquired
graph match these contracts; helper scenes, Encounter, Item/Trigger and normal
tab lifecycle remain explicit next gates. A changed authored fixture, unintended
native allocation/download, accepted stale reply or partial output falsifies done.
