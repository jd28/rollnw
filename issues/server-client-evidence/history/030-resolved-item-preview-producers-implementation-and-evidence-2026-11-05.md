> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-resolved-item-preview-producers--implementation-and-evidence-2026-11-05"></a>

### Resolved Item preview producers — implementation and evidence, 2026-11-05

The NWN profile now declares `item_preview_setup` and `item_preview_models` through
existing named records. Each takes selected Item handles, one gender argument and
the host-admitted parent context. The server supplies resolved model/attachment
rows, ordered rig candidates, scales and base/per-row palettes. It does not create
mannequins or change live objects to produce these values. Ordinary, composite
and armor decisions remain in profile scripts; the shared C++ protocol is unchanged.
The existing local mannequin consumes the same body/default policy, and native
body/robe/icon paths reuse the same model and palette calculations.

Simplification after execution: selections are flat value rows containing Item,
source Creature, mannequin flag and requested gender. Each producer partitions
armor selections and builds the body-value array once, then resolves its output.
Bodies are not nested inside selection values or copied back into that array.
The initial nested form exposed SmallS temporary/nested value field access errors
(and invalid copied appearance values); the flat form and explicit local reads
avoid those operations. This does not fix or establish the root cause of the
separately tracked [SmallS field-access issue](../../smalls-temporary-struct-field-access.md).
The failed runs remain in `item-preview-native`, `item-preview-repair*` and
`item-preview-flat` artifacts. A missing-propset test also initially assumed that
`ObjectManager::make` did not initialize propsets; the fixture now explicitly
frees them before testing rejection, as existing record tests do.

Linux native verification: **55 tests pass in 27.993 s**, including 24 armor
combinations (absent/humanoid/nonhumanoid/non-Creature parents, robe on/off and
source/male/female selection), ordinary/composite/default model fallback, mixed
owner order, mirrored body parts, material inheritance, skin, phenotype, wings
and tails. Every received model, attachment, rig and palette value is compared
with the native preview. Capture leaves source serialization, live visual rows,
object count and mutation epoch unchanged. Collected VM values remain owned by
the received result. Invalid gender/argument/owner/propset/body-color/body-part/
base-item cases reject with contextual diagnostics and retain prior output;
missing propsets are not materialized. Eight Item owners use one 16-selection
record batch. Existing body preview, equipment callback and Item editor tests pass.

Measured record payloads (existing Zstd framing included in compressed counts):

| Fixture batch | Encoded bytes | Compressed bytes |
| --- | ---: | ---: |
| One armor, range across 24 cases | 872–2,133 | 278–464 |
| Three mixed Items | 2,749 | 547 |
| Same mixed batch with default model fallback | 2,554 | 516 |
| Eight armor previews | 14,956 | 531 |

These are fixture measurements, not universal bounds or a latency improvement.
The existing record cap and paced compressed transport remain in force. Builds
of client, server, native tests and transport tests pass with two jobs. Native
XML/logs and build logs are under `tmp/server-client-verification/item-preview-*`.
Formatting, profile boundary checks, all 129 command-ledger IDs and unchanged
historical plan suffix pass.

Real GNS verification: **five tests pass in 1.024 s**. Two clients each receive
all four selected Item Appearance/preview records in 841 compressed bytes only
after their own source inventory page is installed. Closing a source page retires
its dependent record interest independently, with all pins released after both
clients close. The alternate-profile host-parent test, existing two-argument
record producers and reconnect/replacement checks also pass. No native object
count changes occur. This is 60 passing tests across the native and transport runs.

Client and server are installed into repo `bin/` through their existing CMake
install scripts. Installed/build identity comparisons pass (client
`0.3.0-dev+g902b23751d8d.dirty`, server `0.1.0-dev+g902b23751d8d.dirty`); each changed
installed profile/toolset script matches its source. No authored project files
were changed. Final self-check: actual input shapes, caps and costs are stated;
common selections traverse bounded arrays; flat value rows and existing batch
resolvers remove nested storage and live preview mutations; failures reject before
publication; no new protocol, renderer, cache, VM machinery or extension point was
added. Native and transport done criteria pass. Performance improvement is not
claimed, and visual/platform checks below remain explicitly open.

Remaining gate: consume these records in the normal Item preview controller,
acquire only missing assets through the existing paced asset path, install an
Item-owned prepared scene in the existing viewport, and verify cancellation,
selection changes and graphical parity. No fabricated Creature identity is
permitted for the Item-owned mannequin. No client 3D preview completion, hardware
GPU check, Windows check or authoring capability is claimed by this producer slice.

<a id="legacy-received-item-preview-consumption--tier-2-design-2026-11-05"></a>

### Received Item preview consumption — Tier 2 design, 2026-11-05

**Frame / actual data:** connect the two verified Item preview record sources to
the existing Item viewport. One selected Item is the common case; the shared
record protocol permits eight setup/models pairs. Measured single-armor records
are 872–2,133 bytes before compression. Setup has one row, three rig candidates,
three scales, ten palette channels and a mannequin flag. Models have four names,
six model metadata fields, a mask and ten palette channels; at most 130 rows,
including a possible second 128-row page. Ordinary Items have no rig and use the
existing standalone model assembly. Values change on selection/source generation
or preview variant, not per frame. The client's installed UI supplies source and
column bindings; received records are data, never UI code or local rules.

**Patterns & Conventions Found:** `workbench_body_preview.cpp` already validates
record bindings, manifest column offsets, fixed arrays and owned record decoding;
`nwn_body_assets.cpp` selects available rig candidates and batches optional model
presence before using `NwnModelAssets`. `nwn_body_scene.cpp` builds prepared bodies,
but currently drops per-row palettes. `preview_scene.cpp:2715,4855` supplies Item
and prepared body assembly. `viewer_viewport.cpp:377` owns the separate Item
session/camera. `browser_body_preview.cpp` demonstrates subscription/install
barriers but swaps an Area member, so cannot own this separate viewport.

**Architecture Decision:** extract the existing two-role record binding reader and
manifest offset resolver into a shared client helper, then decode Item previews
into owned `ObjectVisualState` plus optional rig display and a mannequin flag.
Preserve the complete server Item handle. Existing Creature-body entry points
keep their contracts and use the same extracted binding code. The generic C++
consumer accepts one integer preview-variant argument; NWN gender meanings/ranges
stay in the profile/UI. Renderer roles and typed layouts are installed consumer
contracts, not new wire tags. Do not introduce an Item-specific network protocol.

**Component Design / Implementation Map:** add `workbench_preview_records.hpp/.cpp`
for shared setup/models bindings, shape checks and primitive offsets; adapt
`workbench_body_preview.hpp/.cpp` to it. Add `workbench_item_preview.hpp/.cpp` for
1..8 Item selections and atomic received-value decoding. Add the installed UI
binding hook in `toolset/ui.smalls`; extend native parity and malformed/alternate
binding tests and the profile boundary guard. Subsequent integration extends the
existing model acquisition/scene helpers to preserve per-row palettes and support
an Item-owned rig or standalone model, then adds a dedicated demand controller
and prepared-session handoff in the existing viewport. The normal workbench must
cancel that demand before changing source pages, tabs, services or session cache.

**Batch contract / data flow:** installed owned binding pairs + current manifest
+ Item/variant rows -> ordered ordinary record selections -> complete correlated
record pages -> owned Item visual/rig batch -> paced asset acquisition/publication
-> prepared Item scene -> existing viewport install -> applied acknowledgment.
Reject incomplete roles, missing/wrong columns or argument counts, invalid owner,
correlation, ranges, flags, palettes, model names and rig candidates before
replacing prior output. Fixed-array offsets are row-major within each column;
strings/resrefs share one primitive buffer. Empty optional model rows retain
existing renderer behavior. Prior loaded data survives failed decoding; a stale
installed scene must clear before releasing its cache/interest lifetime.

**Cost / platform / lifetime:** Linux x86-64, existing render-owner thread; bounded
linear scans over <=2 bindings, <=8 owners and <=130 models per owner. Binding
strings and decoded outputs are owned. Shared shape spans point only to static
consumer layout tables and exist for a cold validation call; model/asset work
uses existing indexed contiguous arrays. No new threads, network waits in resource
lookups, persistent cache, whole document downloads or local world objects. Asset
closure uses the existing cooperative 2 ms discovery budget and publication gate.
No performance improvement is claimed. Hardware GPU and Windows need separate
verification after application integration.

**Simplification / build sequence / done:** first reuse binding/offset validation
and prove record/native parity, including renamed/reordered columns, second-page
palette arrays and atomic failure. Then extend existing asset/scene assembly and
verify exact Item identity, palettes and installed/HAK precedence with no native
object lookup. Finally integrate explicit preview demand, gender/variant refresh,
cancel/reconnect behavior, icon retention, drag/zoom and graphical checks in the
normal Item viewport. No new UI, fake Creature handles or Area scene replacement.
Success requires the selected Item's visible 3D preview and all lifecycle checks;
passing decoder tests alone is only the first integration prerequisite.

<a id="legacy-received-item-preview-consumption--decoder-evidence-2026-11-05"></a>

### Received Item preview consumption — decoder evidence, 2026-11-05

The first integration step is implemented: `WorkbenchItemPreviews` owns the
received visual rows and rig display, with the exact server Item handle even for
a mannequin. Selection produces setup/models pairs for 1..8 distinct Items and
forwards one opaque integer variant; the client imposes no NWN gender policy and
sends no parent identity. Installed UI bindings supply both source names and all
11 setup/12 model column names. Input validation completes before replacing prior
output, including source correlation, ordered roles, fixed-array offsets, masks,
flags, palette bytes, resource names, rig candidates and model-row limits.

The two-role binding reader and manifest offset resolver were extracted from the
existing Creature body consumer into `workbench_preview_records`; both consumers
now use it. No additional wire format, rules lookup or local object access was
introduced. The existing `BodyPreviewBinding` name aliases the shared binding shape; its column storage changes from a fixed ten-name array to an owned
vector for the two observed widths. This costs one small allocation per binding
when installed declarations reload (two for the existing body pair), not per
render frame. Body-only source selection and decoding contracts remain unchanged.
No performance improvement is claimed.

Verification: **28 native checks pass in 8.419 s**, including the complete current
Appearance record fixture suite. Client-decoded values match native previews for
all 24 armor combinations and mixed ordinary/composite/default-fallback Items.
The new alternate-layout fixture uses different source/column/argument names,
reorders fields, inserts unused string/integer columns, and accepts preview variant
37 without interpreting it as a gender. It verifies every palette channel on rows
0, 127, 128 and 129, exact external Item identity, no native object creation,
owned values after releasing inputs, empty/standalone models, eight-owner batches,
and 21 malformed reply/metadata cases that preserve prior output. Invalid binding
hooks, owner types, duplicate owners and oversized/empty selection batches reject.

**17 existing scene/lifecycle checks pass in 14.429 s**, with no skips, using
software Vulkan (`lvp_icd.json`, `LP_NUM_THREADS=2`) and a 60-second process bound.
These cover the shared Creature consumer's scene assembly, external handle
collision, publication, cancellation, source replacement, reconnect and lease
behavior; they do not establish an Item viewport handoff. The client/test builds,
formatting, profile boundary guard and 129-command ledger pass. Evidence is under
`tmp/server-client-verification/item-preview-consumer-*`; the retained historical
plan suffix remains unchanged. The rebuilt client and UI declarations are installed
in repo `bin/`; installed/build identities and the installed UI script match
(`0.3.0-dev+g7b193c12d6ae.dirty`).

Final self-check: the written design identifies actual record shapes, common
single-item demand, bounds, stable/volatile inputs and costs. Shared metadata code
removes duplicate binding parsing; plural selection/decoding and contiguous owned
visual arrays provide the only new path. Shape-table spans are call-scoped static
metadata, not retained service/VM borrows. Errors reject atomically with context.
No renderer, source project, authored state or network protocol was changed.
The next steps remain paced Item asset acquisition, prepared scene construction,
separate viewport installation and normal-shell lifecycle/graphical verification.
This checkpoint completes the decoder prerequisite, not the Item preview gate or
the server-client plan. Hardware GPU and Windows checks remain open.

<a id="legacy-item-preview-assets-and-prepared-scenes--tier-2-implementation-design-2026-11-05"></a>

### Item preview assets and prepared scenes — Tier 2 implementation design, 2026-11-05

**Frame / observed inputs:** complete the next part of received Item preview
consumption: owned visual/rig records must produce a renderable standalone scene
without local Item/Creature creation or rules lookup. The prior native fixtures
cover ordinary/composite Items and 24 armor cases; one selected Item is usual,
with <=8 owners, <=3 rig candidates and <=130 model rows per owner. Names, palettes
and rig policy are stable within a received generation. Acquisition completion,
resource generation and viewport lifetime change independently. No whole authored
Item document is needed. Missing required rigs fail; missing optional model parts
retain the renderer's existing warnings/empty-result behavior.

**Patterns & Conventions Found / decision:** `nwn_body_assets.cpp` already resolves
ordered rig candidates and optional model presence through the browser's existing
HAK/override/module precedence. Extract that transform and its published-resource
check into `nwn_preview_assets.hpp/.cpp`; keep one `NwnModelAssets` job per batch.
`preview_scene.cpp:2506` accepts prepared rig bindings and applies base/per-row
palettes without consulting owner type. Its native palette-refresh shortcut does
use owner type, but external sessions already reject that shortcut: do not route
received Item mannequins through it. `add_item_visual_models` is the existing
standalone Item assembler; expose a bounded prepared batch wrapper around it.
`ViewerSession::install_prepared_area` provides the existing safe handoff pattern;
add a corresponding Item-scene handoff, not an Area exchange or fabricated Creature.

**Components / map:** add `nwn_preview_assets.hpp/.cpp` for <=8 required rig rows,
<=1040 optional model names, first-present candidate choice and publication checks;
adapt `nwn_body_assets.cpp`/`nwn_body_scene.cpp` to reuse it without changing their
contracts. Add `nwn_item_assets.hpp/.cpp` owning received previews, mannequin
indices, bindings and one paced graph; add `nwn_item_scene.hpp/.cpp` for preflight,
partitioned body/ordinary assembly and atomic output publication. Extend
`preview_scene.hpp/.cpp` with prepared standalone Item batches and `session.hpp/.cpp`
with prepared Item installation. Extend existing browser/scene fixtures, native
renderer parity tests, build registration and profile boundary checks.

**Contract / transform:** received Item visual batch -> validate context/rows ->
partition mannequin indices and standalone indices -> resolve required rig
candidates and optional model presence -> existing indexed model dependency graph
-> paced downloads only for absent module assets -> explicit registry publication
-> validate every acquired resource is currently published -> build complete scenes
-> assign external Item identity with no native root/ownership -> install into the
existing Item viewer session. Every output batch is staged before publication;
stale generations, wrong capacity/mapping/bindings and malformed data preserve
prior outputs. Acquired session files/cached models may outlive a failed staging
attempt under existing cache ownership rules. Scene consumers release before cache
teardown. No blocking network resource lookup is added.

**Cost / platform / lifetime:** Linux render-owner thread and existing software
Vulkan verification, two build/render threads. Candidate scans are bounded linear
reads (<=24 rig candidates and <=1040 optional names), followed by the existing
cooperative 2 ms acquisition steps; closure cost depends on selected model assets.
Shared batch strings/displays are borrowed only during setup, with owned bindings
and graph names afterward. A contiguous index vector maps mannequin outputs to
original Item order. Model pointers belong to existing render resources; no new
pointer-heavy simulation path. Installation is a true singleton because one
ViewerSession owns one scene; scene production remains plural. No speedup claim.

**Simplification / done:** reuse model precedence/discovery, palette/attachment
application and session playback; no second renderer, profile evaluator, protocol,
shared mutable cache or new background worker. Verify no-download HAK/base cases,
module precedence and batch coalescing, required/optional absence, malformed
models, stale/unpublished resources, and atomic rejection. Offscreen checks must
cover mixed ordinary/mannequin scenes, exact external Item identity, colliding
local handles, PLT palette overrides, drawing, replacement and teardown without
native object changes. Compare actual armor/weapon render geometry and palettes
with the existing native preview. Then connect demand/cancel/install acknowledgment
in the normal Item viewport; that later controller/UI step is still required for
the visible-feature gate. Hardware GPU and Windows remain separately unverified.

**Observed palette correction:** ordinary Item assembly and the native palette
refresh shortcut previously discarded base palette channels based on Item owner
type. Prepared records carry explicit base and row masks, so both paths now apply
the supplied base palette followed by row overrides. Existing native Item fixtures
have an empty base mask. The shared refresh regression covers Creature and Item
identities, and mixed prepared scenes check distinct inherited/overridden colors.
This removes identity-based presentation policy without adding a protocol field
or profile rule. Palette work remains one base extraction per visual and the
existing per-model material pass.

<a id="legacy-item-preview-assets-and-prepared-scenes--evidence-2026-11-05"></a>

### Item preview assets and prepared scenes — evidence, 2026-11-05

Implemented the shared preview candidate/publication helpers and mixed Item asset
job. Ordinary Items and armor mannequins share one paced model-dependency graph.
The scene adapter partitions received rows for the existing Item/body assemblers,
restores original order and publishes only a complete batch. Scenes retain the
exact external Item handle, have no native root, and never own a local object.
The standalone `ViewerSession` handoff validates identity/ownership, replaces the
scene and bootstraps normal playback. Existing body acquisition/assembly reuse
the extracted helpers. No network schema, profile rules or authored data changed.

Verification: **107 distinct tests pass**, with no skips in the final evidence
runs, plus the profile-boundary guard and 129-command ledger audit. The union is
8 Item/body acquisition checks (0.002 s), 9 prepared scene/palette checks (6.433 s),
11 shared body/Item binding-decoder checks (0.011 s), 21 dependency-graph checks
(0.476 s), 3 existing native Item render/edit checks (4.535 s), and 57 presentation
checks (0.390 s); two rejection checks overlap. Build, formatting and whitespace
checks pass. Build/test/render work ran sequentially with two compilation threads
and software Vulkan (`lvp`, `LP_NUM_THREADS=2`). These are test durations, not
interactive latency or hardware performance measurements.

Observed results:

- Three mixed previews coalesce three module models into one transfer batch;
  unused fallback and absent optional models are not fetched. Installed HAK/base
  precedence requires zero downloads, including shared models across owners.
- Required-rig absence, invalid input, malformed models, stale registries,
  unpublished files, wrong output capacity and mismatched mannequin bindings
  reject without replacing prior outputs. The existing graph checks also cover
  interrupted transfers/cache failures and preservation of published resources.
- Mixed scenes preserve order, exact Item identity, toolset visibility, base
  palettes and row overrides. Source records can be released after assembly.
  Replacement/teardown creates no native objects, and an external handle colliding
  with a local Item leaves its serialized state and lifetime unchanged.
- Actual `cloth028` armor (18 models) and `nw_wswss001` weapon (3 models) match the
  native preview's model names, primitive/node counts, bounds, attachments and
  palette overrides. Both require zero resource downloads and leave source Items
  unchanged. Their offscreen images, plus the PLT triangle fixture, were inspected.
  The first parity run used stripped dedicated-server assets and failed to load
  the native `pmh0` rig; the final run used the installed desktop game assets and
  passed. The test now explicitly skips when those optional full assets are absent.

Evidence is in `tmp/server-client-verification/item-preview-assets.{log,xml}`,
`item-preview-scenes.{log,xml}`, `item-preview-record-regressions.{log,xml}`,
`item-preview-model-regressions.{log,xml}`,
`item-preview-native-render-regressions.{log,xml}` and `item-preview-ctest.log`.
Inspected captures are `build/tests/tmp/received-item-{armor,weapon,palette}.png`.
The client is installed in repo `bin/`; installed/build ELF identities match,
GNS/SDL resolve from `bin/`, and the installed UI declaration matches source.
The retained historical suffix is unchanged.

Final self-check: concrete input limits, ownership/lifetime and failure behavior
are recorded above. Setup/scene work is cold and batch-oriented; mixed rows are
partitioned with contiguous indices. Existing render-resource pointers retain
their established lifetime; no new pointer-heavy update loop was added. Shared
helpers remove duplicate discovery/publication work, and existing assemblers and
playback avoid another renderer or native mannequin lifecycle. No new profile
policy, protocol, background worker or speculative cache was introduced. There
is no unmeasured performance claim.

**Remaining gate:** wire the selected Item's received-record demand, cancellation,
stale-response fencing, asset advancement, scene installation and applied
acknowledgment into its normal viewport. Verify tab/selection/reconnect cleanup,
icon retention, camera interaction and the normal-shell graphical path. This
checkpoint completes asset/scene/handoff prerequisites only; the Item preview
feature and overall plan remain open. Hardware GPU and Windows remain unverified.

<a id="legacy-normal-item-preview-lifecycle--tier-2-implementation-design-2026-11-05"></a>

### Normal Item preview lifecycle — Tier 2 implementation design, 2026-11-05

**Frame / data:** connect the verified Item decoder/assets/scenes to the normal
selected Item viewport, including Items in retained inventory pages. The current
Details controller owns the selected root and validates Area/tab/page/metadata
lifetimes. One visible Item is the common case; its two record roles use the
existing <=8-owner batch protocol. Selected Item/variant and source publications
change on navigation; received rig/model rows remain stable while retained.
No native Item or mannequin is created for received data. Invalid/stale sources
cancel; malformed replies fail visibly and do not retry without new selection.

**Patterns & Conventions / decision:** reuse `browser_details.cpp:68` current-root
validation through a read-only public check, `browser_body_preview.cpp` paced
acquisition/applied ordering, and the existing `ViewerSession` Item handoff.
Keep the Item in the separate `viewer_viewport.cpp:377` session: never exchange
Area visuals. `browser_workbench.cpp` composes source selection and child-first
cleanup; its installed UI bindings now include the existing Item record roles.
Expose the existing Item session at the renderer boundary for installation and
cancellation; rendering remains a separate frame step with exact scene identity.

**Transform / contracts:** installed current Item Details + installed local UI
bindings + opaque variant -> owned selected-preview demand -> one ordinary record
batch (Area or inventory-page parent) -> owned decoded values -> one paced asset
step per frame -> publication -> complete scene -> separate viewport installation
-> applied acknowledgment. Retain that exact interest while visible. Capture
root/publication, world/catalog/session, metadata and scene generations; release
only the matching Item scene and request, never a successor or reused connection
request. Cancel before inventory-page/root/cache teardown. Handoff/applied cleanup
failure requires reconnect. Asset files already queued remain session-owned.

**Components / map:** add `browser_item_preview.hpp/.cpp` for this lifecycle;
extend Details with its current-root check; compose it in BrowserWorkbench and
its binding loader. Extend ItemPreviewState's received-scene presentation without
changing its native-object accessor. Add renderer/viewport preparation and draw
entry points and connect application cleanup, frame drawing and camera input.
Preserve the existing inventory icon cache and existing native preview path.
Appearance and Item preview can retain two record interests concurrently within
the existing two-slot limit; Appearance installation must preserve the other live
consumer, with explicit child cleanup releasing it on navigation.

**Cost / platform:** Linux owner/render thread, existing two-thread software
Vulkan harness and sequential -j2 builds. Stable frames read fixed controller
identities and bounded view rows; cold selected input owns names/rows up to the
existing 130-model limit. No network waits inside model lookup. GPU/model memory
is paid only for selected acquired assets through existing shared render caches.
One viewport/session coordinator is a true singleton; selection, transfer,
acquisition and scene transforms continue through batch APIs. Renderer session
borrows end at each call and never survive device/service replacement.

**Simplification / done:** reuse root validation rather than duplicating page
membership logic; reuse the existing Item viewer/camera instead of another UI.
No new protocol, worker, persistent cache, local mannequin or profile evaluator.
Verify applied-after-install, installed assets/no downloads, owner collision,
selection/variant/tab/Back/parent invalidation, late replies, timeout, metadata and
resource replacement, reconnect/request reuse and successor-scene preservation.
Verify icon retention and camera drag/zoom in the normal shell with actual armor
and ordinary Item examples. Record Linux evidence and leave hardware GPU/Windows
unverified until observed. The broader plan remains open after this feature.

<a id="legacy-normal-item-preview-lifecycle--implementation-and-evidence-2026-11-05"></a>

### Normal Item preview lifecycle — implementation and evidence, 2026-11-05

The normal workbench now demands the selected Item's resolved setup/model records,
advances their existing asset graph, installs the complete scene into the separate
Item viewer, and only then acknowledges application. Nested Items retain their
inventory page and owned icon pixels. The installed UI supplies record bindings;
there is no native Item/mannequin lookup, profile rule evaluation or new wire
family on this path. Camera input and the existing armor variant controls now
operate on the received scene. Appearance and preview interests retain each other
within the existing two record slots.

**Automated evidence:** 140 distinct tests pass: 21 Item/shared-body lifecycle
checks (16.556 s), 60 workbench/Details/inventory-icon checks (48.921 s), 47
Appearance checks (40.569 s), and 19 final Item lifecycle, decoder, native parity
and renderer checks (14.408 s); eight lifecycle checks overlap the first/final
runs. The subsequent 15-check framing run (14.864 s) adds one distinct viewport
projection check and repeats 14 Item lifecycle/native scene checks. The final
lifecycle run additionally verifies same-Item variant replacement
preserves the camera and reuses acquired assets. These are test durations, not
interactive performance measurements. A combined 107-test run exceeded the
60-second process bound without assertion failures; the two smaller final runs
completed successfully. Build and render/test work used sequential runs, two
compilation threads and software Vulkan (`lvp`, `LP_NUM_THREADS=2`).

The checks cover applied-after-install, independent Area scene/camera ownership,
empty optional models, malformed replies, missing required rigs, stale source
resources, retained inventory-page invalidation, cancellation before/after receipt,
late acceptance, acquisition/applied timeout, reconnect/request-number reuse,
newer viewport preservation and no automatic failure retry. A separate icon test
verifies unrelated model registry publication retains owned icon pixels and the
selected external preview. Native armor/weapon geometry and palettes still match.
The profile boundary check, all 129 command-ledger entries, formatting and
whitespace checks pass. The retained historical suffix is unchanged.

Evidence files: `tmp/server-client-verification/item-preview-lifecycle.{log,xml}`,
`item-preview-workbench.{log,xml}`, `item-preview-appearance.{log,xml}` and
`item-preview-final-render.{log,xml}`. The normal-shell software capture
`gui-item-preview-lifecycle/armor-details.png` shows Brownie Outfit's received
textured mannequin beside its retained inventory icon and Details. That first
interactive harness reached its 300-second safety timeout while waiting between
desktop tool approvals; it does not prove normal shutdown. The subsequent bounded
automatic sequences both completed with exit 0. `gui-item-preview-final/` verifies
camera drag/zoom, male/female armor, concurrent Appearance rows, retained icons,
inventory Back, ordinary weapon selection and command-palette disconnect. Its
weapon capture exposed clipping in the narrow pane; the framing correction below
fixes it. `gui-item-preview-framing/` repeats the sequence and shows the complete
Brownie Sword plus drag rotation. Both driver records confirm software Vulkan and
no Radeon driver. Both normal closes removed their session cache directories.
The before/after SHA-256 checks of `rollnw.json`, `shared/module.ifo.json` and
`shared/areas/rad_guild_002.caf.json` are unchanged; this is a three-file sample,
not a whole-project write audit. Captures and cleanup/test summaries are retained
under `tmp/server-client-verification/`. The rebuilt client is installed in repo
`bin/`; installed/build ELF identities match and GNS/SDL resolve from `bin/`.

**Final self-check / limits:** one selected viewport is a genuine singleton over
the shared batch decoder/asset/scene transforms. Stable frames check existing
source/publication identities without reacquiring data. Controller ownership is
explicit; renderer pointers are call-scoped borrows. Malformed/stale input fails
visibly, exact scene/request identity protects successor consumers, and failed
cleanup requires reconnect. Reusing current Details validation and the existing
Item session removes duplicate membership checks and another renderer. No new
protocol, background worker, persistent cache or profile policy was introduced.
Hardware GPU and Windows validation remain open, as do the broader plan gates.

<a id="legacy-item-viewport-framing-correction--tier-1-2026-11-05"></a>

### Item viewport framing correction — Tier 1, 2026-11-05

The normal-shell sequence completed with exit 0 and verified armor variants,
Appearance coexistence, Back and disconnect, but its Brownie Sword capture clips
the weapon at the left edge. Input is a valid selected Item scene plus its actual
267 by 700 pixel viewport; output must frame the complete model initially.
Both native/prepared Item paths overwrite the initial fit with radius times 2.5,
which ignores horizontal field of view. Existing Camera fit/focus helpers use a
fixed distance too, so reusing them alone does not fix this case.

Use one cold Item-camera helper at the existing draw boundary. Preserve mannequin
framing; for ordinary Items keep the oblique angle and fit the bounding sphere
against the smaller vertical/horizontal half-angle, with a small margin. Reuse
this helper in native and received Item paths. Viewports are already validated
positive; scene bounds come from existing model assembly. No network, data-format
or core-camera changes. A true singleton camera consumes one scene's already
aggregated bounds; constant trigonometry occurs only on a new preview, not each
frame. A sphere fit avoids a new per-mesh/corner fitting pipeline. Verify all eight
synthetic bounds corners in portrait and landscape projections, preserve stale-
scene rejection, then repeat the real weapon screenshot and normal-close check.
This is a correctness change; no performance improvement is claimed.

**Framing evidence:** the regression projects every corner of the synthetic
horizontal weapon bounds inside the portrait 267x700 and 267x420 panes and the
landscape 600x200 pane. The prepared viewport rejects a stale scene generation
without losing its owner, and creates no native objects. All 15 selected tests
pass; the normal-shell `gui-item-preview-framing/sword-preview.png` and
`sword-camera.png` captures show the whole weapon before and after rotation.
Mannequin framing and variant camera retention remain unchanged. Final formatting,
profile boundary, command audit and historical-suffix checks pass. No new
per-frame fitting work or core-camera policy was added.

<a id="legacy-consistent-authored-names-and-item-type-labels--tier-1-design-2026-11-05"></a>

### Consistent authored names and Item type labels — Tier 1 design, 2026-11-05

**Frame / user decision:** the user selected inline text before TLK text. This
supersedes the older TLK-first inspection requirement above. In the real guild
CAF, the three inline Creature names are Priestess, Flag and Key, and Banker;
the same records' custom TLK entries resolve to Female Blackrose Elf, Brownie,
and Noble Male Tiefling. Titles and Details currently use different precedence.
The Item Details capture also shows numeric base-item IDs where the existing local
Item General provider resolves labels. Correct the existing presentation, without
changing the UI or the gameplay/runtime-override contract.

**Data / bounds:** ordinary selected title requests contain 1..16 full server
handles and supported language IDs; each result owns one bounded string. Native
name batches already permit 0..4096 aligned owners/languages. Names are stable
within their source publication; selection/language/runtime overrides can change.
Authored resolution reads the requested nonempty inline entry first, then the
existing TLK resolver, then the first nonempty authored fallback. It ignores
runtime overrides. Existing invalid-input/Bad Strref behavior remains explicit;
invalid native owners/languages/shapes reject complete name batches. Item type
IDs index the profile's installed base-item data; missing IDs retain its existing
`Base Item <id>` fallback.

**Reuse / decision:** extend `core.object.get_names`' existing validated batch
implementation with an authored sibling, reusing Strings::get_authored and
compile-time selection so there is no per-owner policy dispatch in native code.
Keep the existing shared `object_titles` runtime view. Add one toolset-only
`authored_object_titles` declaration over the same profile title composition and
fallback implementation, and point the installed UI binding at it. This avoids
sending both names to every client or adding an audience opcode to the protocol.
The profile still owns Creature fields, fallback type labels and view names.
Extract the existing base-item display lookup into a plural script helper used by
both local General rows and selected Details; singleton call sites use size-one
batches. No client-side rules or catalogs are required to display these strings.

**Files / transform:** update Strings and its tests; share native name validation
in `core_object.cpp` and declare `get_authored_names` in `core/object.smalls`.
Update `nwn1/information_records.smalls`, its profile wrapper and installed
`toolset.ui` title binding. Reuse the base-item lookup in `nwn1/item.smalls` from
`nwn1/inspection.smalls`. Extend title/native/inspection/transport tests. Flow is
selected profile/source -> owned name/label rows -> existing bounded record or
inspection transfer -> existing workbench. No authored data is changed.

**Cost / simplification / done:** Linux owner-thread, linear selected-name copying
and one extra small manifest declaration; only the requested title variant is
computed/transferred. Cold Item label lookup uses the existing cached profile
array. No new hot pointer path, cache, worker, wire layout or general evaluator.
Verify inline/TLK/fallback and override separation, alternate languages, every
native owner category, invalid inputs, preserved authored state and read-only
admission. Compare named Details with local rows, prove toolset-only title grant
rejection for a game audience, and repeat the real guild/Item GUI check using
bounded software Vulkan. No performance improvement is claimed. Deeper inventory
containers/Store navigation and the other recorded gates remain separate work.

<a id="legacy-consistent-authored-names-and-item-type-labels--evidence-2026-11-05"></a>

### Consistent authored names and Item type labels — evidence, 2026-11-05

Implemented the design above. Requested nonempty inline text wins over TLK text
in authored inspection. Toolset titles select the profile's authored title view;
the existing shared runtime title view retains runtime overrides. Both reuse the
same validated native name batch and profile title composition. Item General and
selected Details share the profile's base-item label lookup, including explicit
`Base Item <id>` fallback for unknown IDs. No wire layout or client-side NWN rule
lookup was added.

**Verification:** client/server and both server test targets build at `-j2`.
There are **69 distinct passing tests**: 31 Strings/title/declaration/malformed
reply checks, 3 local Item General/Details checks, 33 selected-profile/record/
Module checks, and 2 loopback GNS/actual-host checks. These cover mixed inline/TLK
names, language fallback, runtime override separation, every native owner type,
0/1/4096 name batches and rejection above the bound, stale owners, preserved
outputs, unchanged authored Item/Creature serialization, alternate profiles,
toolset-only audience rejection, independent clients and actual-host metadata.
The real-host check verifies required named contracts instead of an obsolete
total-view count. The fixture confirms base-item 0 is Short Sword, not Longsword.
The profile-boundary CTest and all 129 command-ledger IDs pass too.

**Graphical evidence:** the normal shell loaded The Awakening using software
Vulkan with two worker threads; driver mapping confirms lavapipe and no Radeon
driver. Priestess and Flag and Key appear identically in their headings and First
Name rows despite conflicting custom TLK references. Brownie Outfit shows Armor;
Brownie Sword shows Short Sword, with the existing model/icon previews. Inventory
Back, command-palette disconnect and normal close pass (exit 0). The first
automated route missed Back between Creature selections; the corrected route
repeated the complete check. Both session cache directories contain no files
after shutdown. Before/after SHA-256 values match for the sampled project config,
module IFO and guild CAF; this is a sampled check, not a whole-project write audit.

Artifacts are under `tmp/server-client-verification/`: `authored-names-*.log`,
the four successful test XML files, `authored-names-verification.json`, source
hashes and action JSONL, plus `gui-authored-names-final/` screenshots and logs.
`git diff --check` passes; retained requirements/history remain byte-identical to
`04f0ccdee`. Simplification reused the existing name validator, title composition,
base-item table and transport; no additional cache or worker was needed. Final
self-check passes for this Tier 1 change. Hardware GPU and Windows execution are
unverified here. Deeper inventory containers/Store navigation, other document
routes and the remaining plan gates stay open.

<a id="legacy-nested-inventories-and-store-item-navigation--server-prerequisite-design-2026-11-05"></a>

### Nested inventories and Store Item navigation — server prerequisite design, 2026-11-05

**Tier 2 / frame:** finish the existing normal inventory navigation for contained
Items and Store stock. Current server admission permits Item information from an
installed grid page but rejects that Item's own inventory. Store lists validate
native members but cannot admit any selected Item data. Fix that prerequisite
before extending client navigation; a successful subscription test alone does not
complete the UI gate. Preserve the existing UI, explicit selection, bounded
display transfers, read-only behavior and server-owned ObjectHandle identities.

**Patterns & Conventions Found / real data:** `view_subscriptions.cpp` already
retains sorted Item/direct-parent pairs for grid pages, requires one installed
same-peer page covering every unbound target in a batch, and cascades parent
invalidation. Store list capture already checks each returned member against
native stock. The guild CAF has Stores with 27, 156 and 0 stock entries, so stock
can cross the existing 128-row page boundary. Its 13 grid inventories contain 61
Items at the placed-owner depth. ASSUMPTION: deeper real-module distribution is
not established by that sample — use explicit multi-level native fixtures for
authority tests and measure real depth before fixing UI capacity. Client
BrowserLists currently retires intermediate pages; BrowserViews has two grid
slots and BrowserWorkbench retains one parent, so both need subsequent work.

**Architecture Decision / batch transform contract:** extend the existing
membership boundary to installed Store-list pages and to selected nested grid
owners. Input is the existing <=16 selection batch, exact world/source and host
read grants. Output remains existing owned bounded snapshots plus one server-only
parent-subscription ID. Captured Store rows add Item/direct-Store pairs to the same
contiguous member table; positional value lists confer no membership. Sort and
deduplicate once after capture; conflicting owners reject the complete result.
An installed child grid can admit its selected children by the same path. The
server chooses one live same-peer source covering all unbound targets; empty or
foreign pages do not grant access. Ordinary field/native inspection grants remain
direct-only. Each data kind still requires its own host capability/audience.

**Lifetime / error behavior:** subscriptions refer only to earlier IDs in the
same peer, giving an acyclic dependency chain bounded by the existing 32-interest
limit. Parent close, missing read grant, area revocation, source/service change,
replaced native handles and transfer/install expiry invalidate descendants.
New interests cannot attach to receiving/installing/invalid parents. Invalid or
mixed nonmember batches preserve earlier snapshots and pin counts. Optional
record producer context remains the direct containing owner; no claimed native
ancestor-preview parity until the later ancestor-context design is implemented.

**Cost / simplification:** Linux owner thread, current GNS paced compressed
snapshots and existing native page capture; no new protocol, database or ownership
index. Store membership adds <=16*128*16 = 32,768 bytes per list interest before
allocator overhead. Capture sorts bounded contiguous rows once, lookup uses the
existing binary search, and ancestor validation follows at most 32 subscriptions.
The common placed-owner/one-level path remains the existing path. No pointer-heavy
hot path or performance improvement is introduced; full handles remain required
server identities. Reuse membership and lifecycle machinery instead of collecting
the complete containment graph or transferring whole containers.

**Implementation Map / Build Sequence:** first update `view_subscriptions.cpp`
and its public contract comments, native subscription tests and the two-client
transport fixture. Prove multi-level admission, page boundaries, whole-batch
membership, receipt/install barriers, capability revocation, independent peers,
ancestor-close cleanup and unchanged source data. Then design and implement
bounded client ancestry, explicit Store selected-page reacquisition, shared
root/page validation and trusted ancestor context before enabling full nested
click/Back and previews. Finish with normal-shell graphical checks and evidence;
do not report that navigation complete from server tests alone.

**Verification-driven correction before client wiring:** a freshly created Item
without an inventory component gained `components.inventory: []` after grid
capture. The const native accessor creates that component. Capture must instead
use the existing nonmutating component lookup: absent components fail with owner
and page context, existing empty grids remain valid, and no profile dimensions
are synthesized in server code. Add mixed-batch failure tests proving unchanged
output and source state. Empty GFF inventories can legitimately omit the component;
their normal client presentation remains an explicit unresolved design item before
enabling deeper navigation, not evidence that the navigation gate is complete.
Also reuse the admission read-capability mapping during reconciliation so revoking
a nested Variables grant cannot leave its already-installed data subscribed.
This adds no wire layout or runtime state; it removes lazy writes from capture.

<a id="legacy-nested-inventories-and-store-item-navigation--server-prerequisite-evidence-2026-11-05"></a>

### Nested inventories and Store Item navigation — server prerequisite evidence, 2026-11-05

**Implemented:** installed Store stock pages now populate the existing sorted
Item/direct-parent membership table. Nested grid requests use the same one-parent,
same-peer admission as Item information. Separate installed pages cannot be unioned
to authorize a mixed batch; a single installed multi-page batch can cover it.
Parent IDs must precede child IDs, bounding the chain to the existing 32-interest
limit. Source/grant/native changes and parent close invalidate descendants and
release their area pins. Read-capability selection is shared by open and stale
checks, including Variables and Store lists; no added protocol, ownership index,
database, profile constants or new client-side native objects.

**Read-only correction and limitation:** `capture_workspace_inventory_pages`
uses the nonmutating component lookup. Missing grid components and malformed
owner pointers reject the entire batch with owner/page breadcrumbs, preserving
the previous snapshot and native state. Existing empty grids retain their actual
dimensions. This is intentionally not accepted as empty-inventory UI parity:
legitimate empty GFF inventories can omit the component, so the normal client
needs a designed absence/default-layout contract before this checkpoint is
installed. No NWN dimensions were copied into the server to conceal that gap.

**Verification:** 91 native tests passed in 5.645 s and 24 GNS tests passed in
2.677 s, including two clients using an alternate profile without NWN propsets.
Native cases cover a 33-object chain hitting the 32-interest budget, both grid
and Store roots, receiving/installing barriers, independent peers, exact source
sequence, a 129-row Store crossing the 128-row page boundary, whole-batch
admission, ancestor/root close, capability/area revocation, replaced handles,
pin cleanup and unchanged source serialization. Three native grid-owner types
also reject missing components without allocating them; malformed ownership is
not silently repaired. The transport tests verify selected child pages and
server-supplied direct-parent record context, without client parent IDs, and
independent cleanup for each client. Existing Module, propset, catalogue,
inventory/icon/Variables and native view tests pass in those runs. The initial
sandboxed transport run could not create sockets; the passing run used permitted
loopback access. These are correctness timings, not performance claims.

Client and server build at `-j2`; profile-boundary CTest, the 129-command audit,
clang-format and `git diff --check` pass. Retained requirements/history remain
byte-identical to `04f0ccdee`. Artifacts are
`tmp/server-client-verification/nested-inventory-{native,transport}.{log,xml}`,
`nested-inventory-build.log`, `nested-inventory-app-build.log` and
`nested-inventory-verification.json`. No graphical, hardware GPU or Windows check
was run for this server prerequisite, and installed applications were not replaced.

**Simplification/final self-check:** reused one member table, one capability
mapping and existing capture/transfer/receipt paths. No full containment graph,
parallel child-transfer path, persistent cache or UI abstraction was added.
Plural requests, owned output, 16-page/128-row/32-interest bounds and explicit
whole-batch failure are preserved. Full handles identify authoritative native
objects; contiguous sorted rows serve membership lookup. No new pointer-heavy
hot loop or unmeasured speedup is claimed. This completes the bounded server
admission prerequisite, not nested inventory browsing or the broader plan.

**Next required design and implementation:** first resolve missing-grid/empty
inventory presentation without mutating source data or embedding profile layout
policy in transport. Then implement bounded client ancestry, selected Store-page
reacquisition, shared root/page validation and trusted ancestor-aware preview
context. Finish ordinary click/Back, section/preview and normal-shell graphical
acceptance before enabling deeper navigation or promoting the application build.

<a id="legacy-empty-inventory-capture-and-presentation--design-2026-11-05"></a>

### Empty inventory capture and presentation — design, 2026-11-05

**Tier 1 / frame:** complete read-only inventory display for owners whose native
grid component is absent. The previous prerequisite rejects them instead of
allocating state; that interim failure is not the desired final behavior.
Keep the normal equipment and inventory workbench, with its existing empty-state
styling. The only presentation revision is an empty message where no grid exists;
do not invent empty slot geometry. Actual grids, including empty materialized
grids, retain their dimensions and page controls. No editing or profile default
layout generation is part of this read-only change.

**Patterns & Conventions Found / data:** native component lookup already preserves
absence (`workspace_views.cpp:479`); wire validation currently requires positive
dimensions (`view_protocol.cpp:883`); the owned adapter copies the validated
dimensions and equipment independently (`smalls_creature_inventory.cpp:231`).
The real guild CAF has 3 creatures (one without a grid but with 3 equipped Items)
and 127 placeables (116 without a grid, one materialized empty grid). There are no
placed Items in this sample. ASSUMPTION: these counts do not establish the whole
module's distribution — tests also cover absent Item grids and mixed batches.
Membership/dimensions are stable within the exact source sequence; disconnect,
source changes and grant revocation retain the existing subscription lifetime.

**Architecture Decision / Component Design:** use one canonical absent-grid row:
selected page 0, page_count/rows/columns all zero, no cells. Creature equipment
remains independently validated and visible. A materialized grid still requires
positive bounded dimensions; partial-zero combinations, nonzero absent-page
selection, cells without a grid and malformed native owners reject the whole
batch without changing output. The <=16 request batch and existing capture,
compression, pacing, installation and permission paths remain unchanged.

**Data Flow / ownership:** selected native owners -> nonmutating capture of grid
or absence plus equipment -> owned RNWV kind 10 v2 snapshot -> existing client
assembly -> read-only workbench. Version 2 explicitly introduces absence without
changing the field layout. The new reader accepts valid v1 positive grids but
continues rejecting zero dimensions in v1; older clients reject v2. No implicit
compatibility fallback or network lookup enters a native resource loader.

**Cost / simplification:** the Linux owner thread reads at most 16 native owners
and their requested cells/equipment. Absence adds no stored fields or allocations
for source components and no extra requests, catalogue records, profile hook,
worker or cache. The normal empty path skips cell capture and grid markup. No
performance improvement is claimed. Full ObjectHandles remain authoritative
identities; the existing contiguous page arrays and native lookup serve capture.
The singleton widget remains one explicit selected page from that batch.

**Implementation Map / Build Sequence:** update capture and comments in
`workspace_views.*`/`view_data.hpp`, inventory wire validation/versioning in
`view_protocol.*`, and the existing inventory workbench's empty-state branch.
Update the prerequisite tests from interim rejection to accepted absence; add
wire corruption/version/atomicity, equipped-without-grid, two-client receipt,
owned adapter/controller and workbench tests. Build native, protocol, transport,
client tests and applications at `-j2`; run bounded tests sequentially. Finish
with a software-rendered normal-shell check of the real empty-grid creature and
a populated inventory, source hashes and cleanup. Only then replace installed
applications. A failure to show equipped Items or any source mutation disproves
completion. Hardware GPU/Windows and deeper client navigation remain separate.

<a id="legacy-empty-inventory-capture-and-presentation--evidence-2026-11-05"></a>

### Empty inventory capture and presentation — evidence, 2026-11-05

**Implemented:** absent native grids publish the canonical all-zero dimensions,
page-zero selection and no cells, independently of Creature equipment. Native
components and source serialization are unchanged. Actual empty grids retain
their dimensions. The existing read-only workbench shows its empty message without
fabricated slots; equipment, selected Item inspection and Back use their existing
paths. No profile default dimensions, new profile hook, extra request, worker,
cache or source component is introduced. RNWV kind 10 now writes v2; v1 positive
grids remain readable, and v1 zero dimensions or unknown versions still reject.
Malformed native owners/grids, partial-zero dimensions, absent-page indices and
cells without a grid reject atomically with context including the actual dimensions.

**Verification:** 180 distinct focused tests pass: 33 wire/transfer checks
(0.257 s), 92 native/subscription/profile checks (6.411 s), 19 client/controller/
workbench checks (17.297 s), 11 adapter/icon/native-parity checks (4.543 s), and
25 two-client GNS checks (2.841 s). These include all three grid-owner types,
equipment without a grid, selected-child membership from that equipment,
independent receipt/install/cleanup, source preservation, prior snapshot retention,
older valid payloads, invalid mixed batches, no Item-data requests for fully empty
owners, and existing populated-page navigation. One initial workbench assertion
queried the mutation handler for an inspection action; the corrected test checks
that mutations remain blocked, while the actual inspection route is verified below.
These durations describe tests, not interactive performance.

**Graphical evidence:** the normal client opens The Awakening on software Vulkan
with two worker threads; process maps confirm lavapipe and no Radeon driver.
Priestess displays all three equipped creature weapons and `No inventory items.`
without an invented grid. Selecting the equipped `Slam1d2` shows its Details and
icon; the existing no-3D-model message is appropriate for that creature weapon.
Back restores the same equipment and empty state. Flag and Key retains its
populated grid, equipment and page controls. Command-palette disconnect and normal
close pass (exit 0); both graphical runs leave zero session-cache files. The first
script clicked an unassigned armor slot, so only the corrected final run proves
equipped-item navigation. SHA-256 values for `rollnw.json`, the module IFO and
guild CAF match before/after; this is a three-file sample, not a whole-project
write audit. The bright green selection outlines visible in these and earlier
captures remain a separate area-presentation review item; this check accepts the
inventory behavior, not every background overlay.

Client/server and all four test targets build at `-j2`. The profile-boundary
CTest, 129-command ledger, clang-format and whitespace checks pass. Retained
requirements/history remain byte-identical to `04f0ccdee`. Evidence is under
`tmp/server-client-verification/`: `empty-inventory-*.{log,xml,json,jsonl}` and
`gui-empty-inventory-final/` captures. The reviewed application build can now be
installed together with the server prerequisite.

**Simplification / final self-check:** one canonical absence value removes default
layout synthesis and lazy source writes; no presence flag or additional protocol
state is needed. The batch capture and owned output contracts, maximum page/cell
counts, source identity, permission and lifetime rules remain unchanged. Native
lookups are existing full-handle borrows; no new pointer-heavy hot path is added.
Done criteria pass for empty-inventory browsing. Hardware GPU and Windows remain
unverified here. Next is bounded client ancestry/Store-page reacquisition and
ancestor-aware previews, followed by deeper navigation's own graphical gate.
The full server-client plan remains open.
