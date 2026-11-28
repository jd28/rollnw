> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-gallery-visual-records--evidence-2026-11-09"></a>

## Gallery visual records — evidence, 2026-11-09

The server now projects full gallery child visuals through the existing selected
record path. `nwn1/gallery_records.smalls` batches available children, calls the
same resolved visual producers used by ordinary object views, and scatters flat
indexed setup/model/light rows back to parent order. The entry table retains full
ObjectHandles, source order and unavailable-source diagnostics. Profile exports
and installed `toolset.ui` bindings declare the four roles and their fields;
shared C++ transport contains no new profile names or GUI instructions.

`workbench_object_preview` reuses its setup/model/light decoding for direct and
gallery batches. It verifies four correlated roles, all entry identities, exactly
one setup per available child, primitive ranges and bounded model/light indices
before replacing output. The existing owned visual batch and paced asset helper
now admit 16 children/rigs; direct requests still admit five owners. No native
client objects, child grants, protocol versions, additional acquisition jobs or
editor mutations were introduced. The helper's 48 possible rig candidates remain
within the existing 128-resource location batch.

Linux CPU verification passes **325 distinct tests**: six new gallery cases,
13 direct/helper decoder checks, 37 capture/provider checks, 22 object/helper/body/
item asset checks (including the new 16-child case), 67 display/profile checks,
66 native ownership checks, 48 subscription checks, 49 protocol checks and 17
loopback transport checks. All six build targets pass at `-j2`; tests run
sequentially with at most 25 cases/process and 60-second external timeouts.
Successful incremental builds emitted no compiler warnings; no clean-build claim
is made. No GUI/GPU/offscreen execution or installation occurred.

Observed fixture evidence:

- Two real loaded creatures, an unavailable source, equipment/material rows and
  two added lights round-trip in **5,369 uncompressed record bytes**. After native
  objects are destroyed, the client produces identical owned visual/rig inputs
  without adding native objects.
- The 16-child prefix with 129 additional model rows spans multiple pages and
  occupies **54,190 uncompressed record bytes**. A seventeenth context row rejects
  without replacing the previous values. Grouped providers also reproduce the
  separate results for two parents whose unavailable entry positions differ.
- Alternate record/field names, reordered columns and roles produce the same
  output. Invalid indices, duplicate/invalid identity relationships, missing roles
  and stale correlation preserve the previous gallery.
- Sixteen external children sharing three model resources use **one resource
  request batch** and one coalesced graph. Seventeen owned children/rigs reject;
  installed HAK/base precedence, optional models and stale publication regressions
  still pass.
- Two GNS peers receive full visuals for the same two retained children at
  **622 compressed bytes each** in the existing transport fixture. Direct-child
  requests remain denied. Stale preview epochs preserve earlier owned values;
  after cleanup, all visual results are empty and entries report unprepared state.

These are fixture measurements, not production latency or gameplay-load claims.
Initial builds caught test aggregate/type mistakes. Initial execution caught a
rejected nested-index expression and uninitialized gather arrays in the new
profile script; using local parent/target variables and explicit arrays corrected
them. The alternate-schema fixture also needed to restore manifest sorting and
view IDs after renaming. All failure logs are retained alongside passing runs.

Simplification/self-check: one flat batch per provider, shared read-only empty
arguments, existing row-decoding kernels inside the bounded batch loops, one
asset graph, and dense indices for child association. Four extra uncompressed
bytes per visual row are the only added relationship payload; object references
remain in entry rows. No per-child requests, duplicate decoder path or speculative
cache. The plan retains all 129 audited commands and its historical suffix;
source-fixture hashes, build-script copies, formatting and profile-boundary checks
are recorded by `tmp/server-client-verification/gallery-visual-records-*`.

**Next required work:** compose the received child scenes into the existing
centered gallery grid, preserving warnings, lights, pose and external identity,
then finish normal tab/root routing. This checkpoint does not display the new
gallery in the normal application. Graphical parity, hardware GPU, Windows and
overall plan completion remain unverified; installed applications stay at
`2730ba0cf`.

<a id="legacy-received-gallery-composition--implementation-contract-2026-11-09"></a>

## Received gallery composition — implementation contract, 2026-11-09

Tier 2 continuation. The last question-only turn made no implementation progress;
this work completes the composition boundary following `51c3bf589`.

<a id="legacy-patterns--conventions-found-3"></a>

### Patterns & Conventions Found

- `preview_scene.cpp:3197` already builds the native Encounter grid: first 16
  sources, successful children compacted, maximum child width/depth plus 1.5
  units, centered square grid and each child grounded at its minimum Z.
- `preview_scene.cpp:5580` already moves prepared Creature model rows, remapping
  attachments, material overrides, particles and model-owned lights. Reuse it;
  the older `append_render_models` clears source lights and restarts particles.
- `nwn_object_scene.cpp:11` already validates published received rigs and builds
  external scenes atomically without native object lookup. The gallery decoder
  owns source entries and dense child indices. Existing context-aware errors,
  RAII staging and null-device fixtures are the style baseline.

<a id="legacy-architecture-decision-1"></a>

### Architecture Decision

Frame: compose received gallery children through existing renderers, preserving
normal presentation and server identity. Do not change the UI or introduce
network-backed loaders. Plan B is to retain the displayed scene and report the
failed source/context. Normal tab routing and graphical parity remain required.

Data: decoded gallery metadata plus 0..16 owned visual children and one completed
paced asset graph. The measured fixtures include missing entries, two actual
creatures, a 16-child prefix, and more than one model page. Real-world gallery
size distribution is not measured. ASSUMPTION: composition occurs on explicit
open/replacement, not per frame — affects the setup-only allocation choice.
Source metadata is stable for its context sequence/generations; a new selection
or generation must build a new staged result. No source project files change.

The common nonempty case validates context/identity, builds all children through
`build_nwn_object_scenes`, primes their received poses, computes native grid
placements and transfers renderer rows. Empty/unprepared/missing-only galleries
produce warnings without acquiring assets. Reject malformed metadata, >16
children, non-Creature visual children, stale or unpublished assets, invalid
bounds and inconsistent model columns before installing any output.

<a id="legacy-component-design-and-implementation-map"></a>

### Component Design and Implementation Map

- Modify `preview_scene.hpp/.cpp`: extract the existing grid placement calculation
  for native and received paths; consume a batch of external Creature scenes into
  one owned gallery. Transfer the existing model/attachment/material/particle/light
  rows, preserve warnings, and rebuild derived renderer summaries once.
- Modify `workbench_object_preview.hpp/.cpp`: validate owned gallery context,
  bounded prefix, unavailable sentinels and dense child associations, including
  empty galleries; reuse this at decode and composition boundaries.
- Modify `nwn_object_scene.hpp/.cpp`: combine gallery metadata with its published
  object acquisition using existing builders, then set external parent identity
  and warnings. One output is genuinely singular: one retained gallery scope owns
  its entire child batch. Single-child galleries use exactly the same path.
- Extend existing CPU scene/decoder tests and their CMake test registration.
  Add contract/evidence here; preserve the historical suffix byte-for-byte.

- Modify `session.cpp`: the new installation regression proves that a second
  default-animation selection overwrites per-child gallery poses. One explicit
  `playback_prepared` scene flag suppresses that second initialization only for
  already-composed received galleries; ordinary scene installation is unchanged.

<a id="legacy-data-flow-ownership-and-cost"></a>

### Data Flow, Ownership and Cost

Received records -> owned metadata/visuals -> existing paced acquisition and
explicit publication -> staged child scenes -> centered grid -> one external
scene. Resource resolution completes before scene loading. Borrowed source and
asset rows live for the call; output owns render data. The renderer composition
accepts owned child scenes by value: they are consumed even on failure, while
output remains untouched. The client adapter creates those children in staging.
Neither parent nor child handles grant native ownership or additional interest.

On the Linux CPU owner thread, composition visits contiguous metadata/model
indices and existing instance stores. Setup work/storage scales with child model,
attachment, light and particle rows, plus at most 16 bounds/placements; existing
material overrides are cloned and particle/model ownership is moved. The
renderer already owns scenes/models through smart pointers; these are lifetime
boundaries, not a new pointer-based frame traversal. No frame-time lookup or new
protocol bytes are added. No speed or GPU-performance claim is made.

<a id="legacy-simplification-build-sequence-and-done-criteria"></a>

### Simplification, Build Sequence and Done Criteria

Reuse the grid calculation and complete row-transfer helper rather than adding
another renderer, separate gallery acquisition job, or a copy of every visual
record. Compute placements once. Skip all asset work for empty galleries.

1. Implement shared placement and staged composition, then the client bridge.
2. Verify null-device composition, attachments/poses/lights/materials/particles,
   source warnings, child identities and no native allocation/destruction;
   include one and 16 children, missing sources and invalid/stale atomic failures.
3. Build relevant targets with `-j2`; run CPU suites sequentially in batches of
   at most 25 under external 60-second timeouts. Record exact evidence and audit
   source changes, immutable history and unchanged installed applications.

Done for this boundary requires the tests above, not merely decoded records.
It does not complete the plan: normal gallery tab routing, graphical parity,
remaining document routes, worst-case measurements, hardware GPU and Windows
checks remain open. No GPU/GUI/offscreen test or installed promotion is authorized
in this execution sequence.

<a id="legacy-received-gallery-composition--evidence-2026-11-09"></a>

## Received gallery composition — evidence, 2026-11-09

Received gallery metadata and published child assets now produce one external
scene through `build_nwn_gallery_scene`. It checks context/sequence, scope,
manifest/catalogue generations and ordered child identities, builds the full
child batch with the existing object renderer, and composes it with the same
centered-grid calculation as native Encounter previews. Unavailable entries
retain source/index/diagnostic warnings; available children are compacted in
source order. A truncated prepared prefix reports its source count.

Composition moves the existing model/attachment/material/particle/light rows,
remaps indices and retains child ObjectHandles in renderer ownership rows. Child
warnings now include their ordinal and full server handle. The gallery root is
an external presentation identity with no native-object ownership. One and 16
children use the same batch path. Empty, unprepared and missing-only galleries
create no acquisition job, catalog lookup index or model work; they still require
the correct ready server incarnation.

The installation test exposed a real integration failure: viewer bootstrap
reselected a default animation after each child's received hold pose had already
been selected. The composed scene now marks playback prepared, and installation
preserves those individual poses/particle states instead of resetting them.
This adds one scene flag at the ownership handoff; ordinary scene installation
retains its previous initialization. A two-child CPU regression reproduced the
failure before the change and passes afterward.

Linux CPU verification passes **71 distinct tests**: 30 scene checks (including
four new renderer composition cases and four new client gallery cases), 19
object/helper/gallery decoder checks, and 22 acquisition checks. The scene test,
browser test and client targets build at `-j2`. All tests ran sequentially with
at most 25 cases/process and external 60-second timeouts. No GUI/GPU/offscreen
execution or installation occurred.

Verified observations and limits:

- Three synthetic bounded children use the expected native grid spacing and
  grounding. Single-child centering, empty output and malformed/overflow bounds
  are covered. These null-device fixtures establish transforms, not pixel parity.
- Two received children with an unavailable middle source retain six models and
  two attachment bindings, their server identities and the source warning.
  A server child deliberately collides with a native Creature handle; scene
  installation, ticking and destruction leave that native object alive.
- Sixteen children assemble **48 models and 16 attachments**; a source total of
  19 reports the retained prefix. This is fixture size evidence, not a production
  rendering or latency measurement.
- The prepared-row transfer retains model assets, material overrides, attachment
  handles, particle definition/state, light owner indices and translated light
  positions. Per-child hold clips survive installation and CPU ticking.
- Invalid child associations/identities, excess entries, invalid preparation,
  stale context/generations, changed rigs, unpublished assets and replaced
  resource registries leave the displayed scene untouched. Renderer-owned input
  scenes are consumed on failure by contract; the client constructs them only in
  staging. Failed/disconnected or different-world empty requests also reject.
- Existing object/helper rendering, prepared area exchange, alternate-schema
  decoding, shared model acquisition and ownership regressions pass. The normal
  application's gallery route remains unwired, so these tests do not establish
  end-to-end UI acceptance.

Initial failures are retained: a private warning-helper call was replaced by
ordinary event rows; two fixtures needed valid scene-animation/derived-bound
state, and the initial empty fixture exposed an unnecessary module-registry
index. Removing that index eliminated catalog work from the empty path. The
remaining isolated failure proved the installation pose reset described above.
GCC emitted Taskflow/std::function null-dereference warnings while compiling the
renderer; no warning-free or clean-build claim is made.

Simplification/self-check: reuse existing placement and row-transfer logic,
perform no asset/index work for empty galleries, retain the current paced job,
and use indices for child associations. No new wire records, profile names,
permissions, native client objects or authored changes. Setup costs are linear
in the renderer rows plus bounded child metadata; no unmeasured speed claim.
The 129-command audit, profile-boundary check, formatting, source fixtures, script
copies and immutable historical suffix are verified by
`tmp/server-client-verification/gallery-composition-*`.

**Next required work:** connect received standalone/gallery composition to the
normal tab/root lifecycle, including cancellation and stale-selection rejection.
Normal graphical parity, other remaining document routes, worst-case area
measurements, hardware GPU and Windows checks remain open. Installed applications
are not promoted. This completes the composition boundary, not the overall plan.

<a id="legacy-standalone-application-routing--implementation-contract-2026-11-09"></a>

## Standalone application routing — implementation contract, 2026-11-09

Tier 2 continuation after `fcf4049e6`; the previous goal turn made progress.

<a id="legacy-patterns--conventions-found-4"></a>

### Patterns & Conventions Found

- `browser_commands.cpp:208` routes Areas directly into a tab but still acquires
  authored bytes before opening a standalone blueprint. `client_application_frame.cpp:331`
  only intercepts Areas before the native document-loader fallback.
- `browser_area_loading.cpp` supplies the owner-thread demand/lease/cancellation
  pattern. `browser_item_preview.cpp` supplies selected-record correlation,
  existing paced assets, publication, prepared scene installation and applied
  ordering. Reuse those APIs; do not add a new transport or resource loader.
- `browser_area_presentation.cpp:234` already installs standalone root identities
  and binds existing read-only workbench sections without a native scene.
  Its standalone scene generation remains zero: the new preview demand owns the
  separate scene-generation fence.
- Native `build_live_object_scene` selects full Creature/static models, Item
  composition, Sound/Store/Waypoint helpers, Encounter galleries and an empty
  Trigger scene. The new client adapter uses these same existing renderer families;
  record/field names and resolved models still come from installed bindings and
  the server profile. No new NWN rule semantics enter the shared protocol.

<a id="legacy-architecture-decision-2"></a>

### Architecture Decision

Frame: replace normal standalone blueprint downloads/native opens with a retained
server root and selected display data, while preserving the existing tabs,
workbench and viewer. Dialogs and other resource documents retain their existing
routes. Failure keeps an explicit diagnostic and never falls back to native
blueprint loading. Plan B is a failed preview in the same navigable shell.

Input is one explicit catalog tab selection, metadata already installed by the
connection, a bounded identity response and 1..4 selected record roles. Common
fixtures have one root and 0..16 gallery children. Real user tab-switch frequency
is unmeasured. ASSUMPTION: one visible main viewport remains the active consumer
—as in the existing Area route—so inactive tabs retain UI state, not separate
live renderer/native graphs. Switching back explicitly reacquires the root.
The active scene/source are stable until tab, service, session or view generation
changes; incoming transfers and queued controls are volatile owner-thread data.

<a id="legacy-component-design-and-implementation-map-1"></a>

### Component Design and Implementation Map

- Create `tools/client/browser_object_loading.hpp/.cpp`: one active standalone
  demand, using existing batch records/asset builders and explicit ownership.
  Begin preflights the catalog/metadata; advance opens the root, binds it before
  applied, selects only its display family, paces assets, publishes, builds and
  installs before acknowledging visual records. Trigger's existing empty preview
  requires no display transfer. Cancellation closes only this session's matching
  root/record requests and clears only this demand's installed scene.
- Extend the current viewport/renderer forwarding APIs and application browser
  composition to prepare/draw standalone scenes, run the same workbench and
  release child consumers before root/cache/service teardown. Preserve camera
  storage and visible loading/error presentation. Hidden data-only sections still
  advance their root demand, using the existing retained viewport rectangle.
- Change server blueprint open routing to create the existing preview tab without
  acquiring authored bytes. Explicit retry uses the existing open counter, shared
  by Area and standalone opens. Keep other resource routes intact.
- Add CPU controller/encoded lifecycle tests and CMake registration; update this
  plan with verification, failures and graphical/platform limits.

<a id="legacy-data-flow-ownership-and-cost-1"></a>

### Data Flow, Ownership and Cost

Catalog gesture -> normal tab -> server root identity -> installed root binding
-> one selected visual batch -> existing paced assets -> prepared scene ->
viewer installation -> applied acknowledgment -> ordinary workbench drawing.
No synchronous loader waits on networking. No automatic resource opening.

The controller captures world/catalog/session-directory/service generations,
root sequence, metadata subscriptions/generations and scene generation. It checks
these before borrowing interned resource names or doing resource work. Reject
unsupported types/layouts, stale replies, invalid phase/ownership, exhausted
capacity and lease expiry with context. Failures after irreversible handoff or
failed cleanup require connection reset. Failed demands do not retry per frame.

On the Linux owner CPU, control validation scans at most 32 existing view rows;
record parsing/acquisition and scene assembly retain their existing bounded
costs. One active demand owns its selected bindings and staging; gallery metadata
and the existing object asset job temporarily retain their bounded visual inputs.
No inactive-tab network/renderer graph and no authored blueprint transfer is
added. Existing smart pointers express renderer ownership; metadata and model
associations use indices. No new frame-time native-object lookup, network wait
or claimed speed improvement. GPU work uses the existing renderer and remains
unverified in this CPU-only execution sequence.

<a id="legacy-simplification-build-sequence-and-done-criteria-1"></a>

### Simplification, Build Sequence and Done Criteria

Use one active root, one selected record family, one existing asset graph, and
one staged installation. Do not acquire every display family, duplicate bindings
into global metadata, add an inactive-root cache, or introduce an editor UI.
Single-root selection is a true viewport singleton; children/records/assets
continue through batch APIs (one child is a batch of one).

1. Implement the root/display lifecycle and connect the normal app/renderer/open
   route. Preserve external identity throughout and cancel before replacements.
2. Exercise encoded root/record receipt, apply ordering, paced assets, tabs/retry,
   cancellation, bad replies, disconnect/reconnect and replacement ownership in
   headless tests. Cover existing display families and missing/empty galleries.
3. Build with `-j2`, run relevant CPU suites sequentially under 60-second external
   timeouts and <=25 cases/process, then audit formatting, profile boundaries,
   the 129 commands, source fixtures and immutable historical suffix.

Done requires the normal application route to call these paths; a separate
controller alone is not completion of this boundary. Graphical parity and Windows
remain explicitly unverified without authorized runtime validation. No GUI/GPU/
offscreen execution, installation or source-project mutation in this sequence.

<a id="legacy-standalone-application-routing--evidence-2026-11-09"></a>

## Standalone application routing — evidence, 2026-11-09

The normal read-only blueprint route now opens the existing preview tab without
requesting its authored document. `client_application_browser.cpp` intercepts
standalone tabs before the legacy native-loader fallback, prepares/draws through
the existing viewport, and runs the existing workbench against the retained
server root. The controller binds identity before acknowledging the root, selects
only its installed display-record family, acquires/publishes required assets,
and installs the prepared scene before acknowledging its visual records.

The existing families are retained: Creature/Door/Placeable models,
Sound/Store/Waypoint helpers, Item/mannequin previews, Encounter galleries, and
Trigger's empty scene. No new wire message, profile rule, UI protocol or native
client object graph was introduced. The single active viewport owns its scene;
inactive tabs retain UI state and reacquire when selected. Explicit reopening
uses the existing open counter. Failures remain visible and do not retry every
frame or fall back to authored-file loading.

Cleanup closes only matching requests in the captured session and clears only
the installed scene it owns. Newer scenes, reused request numbers in a new cache
session, and new presentation bindings survive cancellation. Service, catalog,
metadata, root sequence and renderer-generation fences precede resource work.
Root identity permits inspection while visual assets are still loading. Camera
storage now accepts the retained camera after a server consumer clears its scene;
`ViewerSession::clear` preserves that camera. This handoff was checked in source;
interactive tab/camera behavior remains part of graphical acceptance.

Verification: Linux CPU/headless only, sequential processes, external 60-second
timeouts, at most 25 cases per process, builds limited to `-j2`:

| Cohort | Passing cases | Evidence |
| --- | ---: | --- |
| Standalone controller | 6 | Encoded receipt/apply/close lifecycle for all nine families; empty/missing gallery children; Item mannequin; cancellation/retry; invalid values and metadata; disconnect/lease expiry; reconnect and successor ownership |
| Prepared scene regressions | 30 | Existing object/helper/gallery composition, ownership and installation contracts |
| Record decoders/declarations | 19 | Existing typed object/helper/gallery data and installed binding contracts |
| Asset acquisition | 22 | Existing paced object/helper/body/item resource paths |
| Camera storage | 1 | Existing distinct per-scene camera storage/overwrite contract |
| Real-server command routes | 4 | Blueprint tabs acquire no authored file or native client object; dialogs preserve byte/native-loader parity and failed-publication retry; JSON/legacy Area tabs remain projection-only |

**82 cases pass.** The controller's all-family case records nine preview types
and zero acquired authored blueprints. The command-route case compares temporary
project files before/after, confirms read-only save rejection, and checks cache
removal on disconnect. Dialog retry still covers both native and legacy module
formats; it no longer assumes Item tabs require a document download.

The first test fixture used the wrong transfer tag, then over-supplied rigs for
static objects and omitted a mannequin rig; those fixtures were corrected against
the existing codecs/validators. Their failed runs are retained. The first
process-route attempt was sandbox-blocked (`socket()` error 1) and reached its
60-second timeout. After confirming no server remained, the authorized loopback
rerun passed all four cases in 10.74 seconds. This is test elapsed time, not a
production performance claim.

Build artifacts include the client, server and all three test executables.
The larger build reported an existing shadow warning in
`tests/server_browser_item_preview.cpp`; it is not claimed warning-free.
Verification artifacts are under `tmp/server-client-verification/standalone-routing-*`;
the final manifest records source, binary, fixture, script-copy and evidence
hashes. The 129-command audit, profile-boundary check, formatting, whitespace and
immutable historical-suffix comparison all pass.

Simplification/self-check: reused root identity, selected records, asset jobs,
scene builders and workbench presentation; removed the now-unreachable blueprint
file-download branch. One true viewport singleton composes existing batch APIs;
no inactive-root cache, alternate identity system, new profile protocol or
network-backed synchronous loader. Ordinary frames retain bounded view-table
validation; asset and scene work occurs during acquisition/installation. No
unmeasured latency/throughput improvement is claimed.

This checkpoint completes CPU verification of the normal standalone routing
boundary. It does **not** complete gate 2 or the overall plan: graphical parity,
interactive tab/camera checks, hardware GPU/Windows execution, remaining nested
Item sections and other document routes, and worst-case Area measurements remain
open. No GUI/GPU/offscreen execution, installation/promotion, or source-project /
NWN_HOME mutation was performed.

<a id="legacy-authored-localized-text-inspection--implementation-contract-2026-11-09"></a>

## Authored localized-text inspection — implementation contract, 2026-11-09

Tier 2 continuation after `94fb8153c`; the previous goal turn made progress.

<a id="legacy-patterns--conventions-found-5"></a>

### Patterns & Conventions Found

The remaining Item section is the existing localized-text panel. Its source
selection and rendering (`object_workbench_view.cpp:1700,2712`) call
`read_object_locstring` on a local native object. Received Details currently
contains read-only label/value rows, without authored text or field associations.
The same gap affects other supported Name/Description fields. Existing Details,
Variables, Appearance, Properties and Inventory consumers are already implemented;
this work must not replace those controllers or create another editor UI.

`Strings::authored_text` already borrows immutable authored LocString data without
runtime overrides. `LocString::contains/get/strref` distinguish absence, empty
translations and reference values. `core.types` exposes TextRef resolution, while
`core.object` and `core.module` expose resolved names/descriptions, but none expose
the selected authored source to scripts. Reuse those storage APIs and the native
owned-record construction/GC-root pattern in `native/core_visual.cpp`; do not add
network logic to Strings or duplicate its storage.

<a id="legacy-real-data-platform-and-cost"></a>

### Real Data, Platform and Cost

Read-only inspection of `/home/josh/projects/the_awakening/shared/blueprints` found
2,945 JSON files and 8,499 localized values: 4,475 contain no inline entries,
4,001 contain one, seven contain two, one contains eleven, and fifteen contain
nineteen. Of those localized values, 6,745 have the unset reference 4294967295.
The largest authored entry is 11,503 UTF-8 bytes in
`items/chatcommands.uti.json`'s identified description; the next largest is 8,410.
These observations concern this blueprint corpus, not every module or TLK.

Linux owner-thread reads, existing ten-language identifiers, typed VM arrays and
bounded selected records constrain the implementation. Source text is stable
between edits/service replacement; requested field, language and gender change on
user navigation. Common case is empty or one inline translation. Read only the
selected language/gender plus its TLK resolution; do not copy all translations or
serialize a native object. No writes to text catalogs, native objects, source
projects or installed user data. ASSUMPTION: the existing selected-record limits
remain suitable here; larger text must fail explicitly until a measured need
justifies a different transfer design.

<a id="legacy-first-gate-shared-authored-value-reads"></a>

### First Gate: Shared Authored-Value Reads

Add one internal batch transform in `smalls/native/core_text_values.hpp/.cpp`,
registered through the existing core.types/object/module modules:

- TextRef batches, native name-owner batches, or Module-description-owner batches
  plus equally sized language and feminine arrays -> an equally sized owned
  `core.types.AuthoredText` array. Each row has reference (canonical decimal text,
  empty when unset), authored text, resolved TLK text, and a presence flag.
- Accept 0..16 selections using the existing record batch limit. Zero TextRef is
  an unset authored value; a nonzero stale reference, dead/wrong owner, invalid
  language, mismatched array or wrong type rejects the entire call with captured
  error context. Repeated sources retain request order and independent locales.
- Reuse the existing 16 KiB record-cell limit for each authored/resolved text and
  strict UTF-8/no-NUL validation. Oversized selected values reject; never truncate
  or prevent unrelated fields from being inspected. Sixteen pairs of maximum
  text cells cost up to 512 KiB of accepted text staging before VM copies, plus
  reference strings and record overhead, on the server CPU. The existing TLK
  resolver copies one selected value before validation, so this is not a hard
  peak-memory bound for an oversized rejected TLK entry. Language selects the
  inline translation; TLK resolution uses the currently loaded tables and gender,
  following existing Strings semantics. No performance claim.
- Borrow native LocStrings only during the synchronous owner-thread call, then
  return copied VM values. These cold borrows are necessary because current
  object/Strings storage is not one index-addressable array. No pointer escapes,
  no TextRef or VM type ID is returned as a network identity, and no new service,
  cache, worker or wire format is introduced.

Implementation map: extend core script declarations and existing native
registrations; add the shared internal implementation and CMake source; add CPU
native-call regressions using real Strings/LocString values and null graphics.
Verify inline/TLK coexistence, runtime override exclusion, empty versus absent,
masculine/feminine values, full uint32 references, duplicate/mixed batches, native
Area/Module names, Module descriptions, zero/stale references, invalid arguments,
byte/UTF-8 limits and retained results after source mutation/GC. Compare against
existing storage APIs, not only the implementation's output shape.

<a id="legacy-subsequent-integration-gates-and-open-decisions"></a>

### Subsequent Integration Gates and Open Decisions

1. Define profile-owned field identifiers and their association with current
   Details data, without deriving policy from labels or exposing local storage
   offsets/VM IDs. Reuse the existing selected-record protocol and installed
   bindings. The exact association contract must be completed before implementing
   this gate; no generic UI transmission or new UI is authorized.
2. Add profile producers and client owned-value consumption with the existing
   root/page admission, metadata/source-generation checks and apply barriers.
   Include nested inventory/Store owners and normal standalone roots.
3. Connect the existing Name/Description panel, source/gender navigation and Back;
   keep only actual mutations disabled. Verify native baseline parity, stale
   selection rejection, independent readers and read-only command/input routes.

The first gate alone does not finish localized-text inspection. Graphical parity,
platform checks and the full server-client plan remain open. Build at `-j2`, run
CPU tests sequentially in <=25-case processes under external 60-second timeouts;
no GUI/GPU/offscreen execution or application installation.

<a id="legacy-simplification--done"></a>

### Simplification / Done

Reuse authored storage and one batch writer for three existing source locations.
Resolve only the selected locale/gender; no all-language snapshots, new persistence,
optional cache or universal property-reflection subsystem. Single selections are
batches of one. First-gate completion requires exact copied data, explicit atomic
failure, GC-safe ownership and no source mutation; the full panel requires all
subsequent gates. Record actual evidence and remaining failures before checkpoint.

<a id="legacy-authored-localized-text-inspection--native-read-evidence-2026-11-10"></a>

## Authored localized-text inspection — native-read evidence, 2026-11-10

The first gate above is implemented. The three core native entry points share one
batch reader and return owned `AuthoredText` values. They reuse authored Strings
and native Area/Module storage; they do not create text entries, allocate native
objects or change runtime overrides. Existing generic record capture consumes the
returned values without a new wire format or NWN-specific transport fields.

The prior implementation turn made progress; the intervening gameplay-reuse
answer made no implementation progress. Current worktree and terminal test
results were revalidated before this checkpoint. Six CPU/headless cohorts pass:

| Cohort | Passing cases | Evidence |
|---|---:|---|
| AuthoredTextReads | 8 | Inline/TLK coexistence, language/gender, empty versus absent, full unsigned references, native owners, zero/stale handles, batch/text limits, strict UTF-8, retained output after mutation/GC |
| KernelStrings | 4 | Existing authored storage, overrides and resolution |
| RecordSnapshots | 14 | Existing typed record capture and ownership |
| BrowserObjectLoadingTest | 6 | Standalone root/controller lifecycle |
| Object/helper/gallery declarations and decoders | 19 | Existing selected-record consumers |
| ClientLocalServer | 4 | Normal blueprint routing, Dialog loader/retry and CAF/ARE projection-only opens |

Total: **55 distinct passing tests**, sequentially under external 60-second
timeouts, at most 25 cases per process. Client/server and selected test targets
built at `-j2`. No build/test remained live when source review resumed. The first
build caught an ambiguous test helper namespace; the initial native test run
caught a fixture's incorrectly typed Module argument and the already filed
[TLK writer boundary bug](../../tlk-save-boundaries.md). The fixtures now use a typed
Module value and edit a copied existing TLK. Production TLK serialization is
unchanged. Successful results and the earlier failures are retained under
`tmp/server-client-verification/authored-text-*`.

The corpus report records all 2,945 blueprint file paths/contents in aggregate
SHA-256 `439633bcb5951d855d77b63f5452bef444cffdaa739ad775952167d7ecb62b80`.
The verification manifest binds source, binaries, scripts, fixtures, test outputs
and audits. The 129-command ledger, profile boundary, formatting, whitespace and
immutable retained-history checks pass.

**Simplification/self-check:** one synchronous batch path handles three existing
source locations, with cold borrowed inputs and owned outputs; only selected
locale/gender values are read. Reused existing validation limits, GC barriers and
record capture. No cache, protocol, property-reflection system or client replica
was added. This verifies the first native-read gate only. Profile field
association, selected-record producers, client decoding and the existing
Name/Description panel remain required. GUI/GPU/offscreen, Windows and gameplay
load were not exercised; installed applications remain at `2730ba0cf`. The full
server-client plan remains open.

<a id="legacy-authored-localized-text-records--tier-2-design-2026-11-10"></a>

## Authored localized-text records — Tier 2 design, 2026-11-10

<a id="legacy-patterns-decision-and-data-flow"></a>

### Patterns, decision and data flow

Checkpoint `c30d19a8c` supplies the shared native reads. The next transform stays
in the selected profile: `nwn1/inspection.smalls` already produces local Details
rows with explicit storage/propset/field metadata; `information_records.smalls`
and `profile.smalls` already declare and export typed computed-record providers.
`core.replication.Records` supports integer parameters, audience selection and
owned record capture. No new transport or runtime reflection is needed.

Use one `authored_object_details` record view containing `group`, `label`, `value`
and integer `field`, with one `language` argument. Zero means no authored text
selection. Positive keys are profile-owned identifiers, scoped to the selected
owner and installed manifest. They are neither VM field offsets nor permissions.
This resolves the prior open association question: values and their keys arrive
in the same captured result. A separate sparse association request was considered
and rejected because it repeats Details work and requires another correlation.
The client must eventually consume this view through installed bindings while
retaining its existing Details rendering; the old named display remains in use
until that client migration is verified.

The initial three-argument draft failed the existing two-parameter declaration
bound. Use the existing LocString translation ID (language * 2 + feminine), not a
new encoding or larger protocol limit. A second `authored_text_values` view accepts
`field`, `translation` arguments and returns exactly one owned `core.types.AuthoredText` row for each
selection. Both views are toolset-only declarations. The native readers remain
shared APIs; game-facing resolved text continues through existing shared views.
No editor kinds, markup, local storage names or write capabilities cross the wire.

<a id="legacy-concrete-contract-platform-and-costs"></a>

### Concrete contract, platform and costs

- Input: owner-thread batches of 0..16 live server ObjectHandles and equally sized
  argument arrays. Host admission remains responsible for root/page membership,
  audience, source sequence and manifest generations. Duplicate owner/argument
  selections are governed by the existing host preflight.
- Details supports the eleven existing Area/Creature/Door/Encounter/Item/Module/
  Placeable/Sound/Store/Trigger/Waypoint views. Its ordinary fields and order come
  from the existing profile producer. Keys 1..5 in this NWN profile represent
  native name, first name, last name, description and map note, respectively.
  C++ never interprets these values. Unknown local localized-field metadata fails
  explicitly rather than silently removing inspection.
- The values provider admits only fields actually supported by that owner type:
  Creature first/last names and description, other supported owners' native names, descriptions
  for Module/Item/Door/Placeable/Waypoint, and Waypoint map notes. Missing required
  propsets reject before get_propset can create state. Invalid language/translation
  ID, stale owner, unknown field or argument mismatch rejects the batch. Valid
  NWN translation IDs are 0..11 and 256..263; native readers still receive separate
  language/gender arrays.
- Partition selected text into native names, Module descriptions and TextRefs;
  call each existing native reader once for its partition and restore request
  order by indices. No all-language payload, native replica or persistence write.
- Details reads at most 128 rows including group headings per owner and the
  existing bounded record capture validates cell text. The extra key costs one
  integer per source row. Text values retain the native 16 KiB per-cell bound;
  accepted staging for sixteen text pairs is at most 512 KiB plus VM/record
  copies and overhead. Existing TLK transient-copy caveat still applies.
- Common use is one owner with 1..3 localized fields, one selected locale/gender.
  Details is stable until source/metadata change; text selection changes on user
  navigation. CPU work is bounded profile iteration plus selected string copies.
  No latency, throughput or peak-RSS improvement is asserted. ASSUMPTION: the
  existing Details row order is the intended panel baseline; parity tests compare
  against that producer and would falsify the assumption if they differ.

<a id="legacy-implementation-map-and-verification"></a>

### Implementation map and verification

Add `nwn1/authored_text.smalls`, two existing-profile exports/declarations, and a
CPU test source in the existing server test target. Reuse `find_propsets` for
non-creating preflight, native authored readers, record capture/validation and
existing serialization for source-before/after comparisons. Borrowed propsets
exist only during the owner-thread call; results own their data.

Verify every supported owner/field against current native/local Details data,
source absence, mixed native/TextRef batches, empty/max batches, malformed
arguments, unsupported selections, stale owners, exact locale/gender and full
unsigned references, strict text limits, capture/encode/decode and audience
rejection. Existing alternate-profile record tests establish that the generic
boundary still requires no NWN schemas. Build at -j2; sequential CPU-only tests
under 60-second timeouts, <=25 tests/process. No GUI/GPU/offscreen or installs.

Simplification: one combined Details record replaces the proposed independent
association stream; one values provider partitions the three existing storage
locations. No universal property accessor or new client UI. This gate is done
when profile capture and read-only parity pass. Client bindings/owned decoding,
BrowserDetails migration, source/gender/Back controls, two-client transport and
graphical/platform acceptance remain required before declaring the panel done.

<a id="legacy-authored-localized-text-records--profile-evidence-2026-11-10"></a>

## Authored localized-text records — profile evidence, 2026-11-10

The two profile record views are implemented with unchanged generic wire layouts
and limits. Details captures the existing group/label/value data together with
profile-owned field keys. Selected values use those keys plus existing LocString
translation IDs. Native names, Module descriptions and TextRefs are partitioned
into the shared batch readers; empty partitions do no native read. No GUI layout,
editor metadata, VM offsets or local pointers are transferred.

Six new `AuthoredTextRecords` CPU tests pass. All eleven supported owner types
match the previous Details values/order, including Creature descriptions, and
all offered localized fields are readable. Mixed names/TextRefs and separate
Module-scoped reads preserve selected translations, gender, explicit emptiness,
references and TLK resolution while excluding runtime overrides. Captured records
survive later source changes/GC. Item serialization and native object counts stay
unchanged; absent Item propsets reject without recreation, while its independent
native name remains readable. Zero/maximum batches, malformed selections,
unsupported fields, stale handles, oversized text and game audience reject as
specified. Ordinary record encode/decode preserves the captured data.

The existing two-client transport test now includes authored Details and selected
first-name text. Game admission rejects both authored views; the toolset client
receives their compressed snapshots and acknowledges installation. Closing one
client leaves the other's interests usable, and final disconnect releases pins.
This is shared-transport evidence, not two toolset panels or graphical acceptance.

**Validation:** 50 distinct CPU/headless checks pass: 6 new profile-record tests,
8 shared native-text tests, 29 profile/named-information regressions (including
alternate profiles and independent subscriptions), 6 title-parity tests, and
1 extended two-client transport test. Builds used -j2; tests ran sequentially
under external 60-second timeouts with at most 25 cases/process. Artifacts are
`tmp/server-client-verification/authored-records-*`. No GUI/GPU/offscreen runs,
installs or source-project writes occurred.

Initial failures are retained: test include/template setup, SmallS narrowing and
nested-index syntax, the actual two-parameter declaration limit, test scope kinds,
a mutable fixture binding and the Module array's required runtime cast. The first
transport attempt reused rejected request IDs; unique IDs now exercise the intended
audience checks. These fixes do not alter the VM, protocol capacity or admission
rules. The final verification manifest binds sources, binaries, scripts, fixtures,
test logs and audit results; the retained history remains unchanged.

**Simplification/final self-check:** combined Details rows eliminate an independent
association stream; positive keys only select profile-owned read data. Existing
translation IDs eliminate an unnecessary third parameter. Missing-component
preflight precedes the existing Details producer. Native storage borrows are cold,
synchronous and bounded; outputs own data. No performance improvement is claimed.
The next required gate is installed client bindings and owned decoding, followed
by BrowserDetails/panel integration and source/gender/Back behavior. Normal editing,
personal history, interactive parity, Windows and overall plan completion remain
open. Installed applications remain at `2730ba0cf`.

<a id="legacy-authored-localized-text-client-consumption--tier-2-contract-2026-11-10"></a>

## Authored localized-text client consumption — Tier 2 contract, 2026-11-10

Previous goal turn: progress, checkpoints `c30d19a8c` and `a560583d9`; clean current
worktree and no live build/test process confirmed. The native and profile records
are prerequisites, not a completed panel. Continue the existing architecture skill.

<a id="legacy-patterns-component-decision-and-implementation-map"></a>

### Patterns, component decision and implementation map

`workbench_titles.cpp:26,132` resolves installed names against current metadata and
validates exact requested replies before publishing owned strings.
`workbench_spells.cpp:26,146` supplies the established role/column/parameter binding
reader. `object_inspection_details.cpp:26` converts validated rows to the existing
flat text buffer and section rows. Reuse these mechanisms and the existing
Language runtime-ID conversion. The preview binding helper has preview-specific
roles and no parameter-name mapping; do not assign text semantics to those roles
or refactor unrelated consumers to generalize it.

Add `tools/client/workbench_text.hpp/.cpp` with two installed roles, Details and
values. Add `__toolset_text_bindings_v1` to the existing installed toolset UI script,
listing source, column and parameter names. Only the installed declaration knows
`authored_object_details`/`authored_text_values`; generic C++ knows scalar role
shapes, not NWN field IDs. Empty declarations disable this consumer; malformed or
partial roles reject atomically. No received code, GUI layout or new wire format.
Add one positive authored-field key to existing `ObjectDetailsRow` (zero for
headings/non-text/local rows), append it to preserve existing aggregate order,
and retain native storage metadata only on the existing local path. Add CMake
sources and focused client tests.

<a id="legacy-batch-transforms-data-and-ownership"></a>

### Batch transforms, data and ownership

- Installed script array (zero/two records, bounded unique role/source/column/
  parameter identifiers) -> owned bindings. Details columns are three strings and
  one integer; values are three strings and one boolean. Parameters are language,
  or field plus translation, respectively. Resolve by names/types, including
  reordered parameters and intervening unrelated scalar/fixed-array columns.
- Batches of 1..16 owners plus language -> Details record selections. Batches of
  1..16 owner/positive-field/language/gender rows -> values selections. Existing
  manifest/record validation rejects duplicates, invalid handles/languages,
  missing audience/shape and invalid keys without changing output. This is
  selection syntax, never an authority grant; root/page admission stays on server.
- Exact validated request/reply batches -> owned `ObjectDetailsSnapshot` values or
  selected text rows. Preserve world/scope/sequence/schema/rules/manifest and full
  handle correspondence using existing validators. Details is at most 128 visible
  rows per owner, including existing section insertion. Zero text key is read-only;
  unique positive keys identify inspectable authored fields. Negative/repeated
  positive keys fail. No client-native object or propset lookup.
- Text replies contain exactly one row per selection. Parse the existing decimal
  reference representation canonically, preserving zero and all non-sentinel
  uint32 values; empty means unset. Reject overflow, signs, leading zeros or the
  numeric unset sentinel. An absent inline translation must have empty text;
  explicit empty and absent remain distinct. Copy both inline and server-resolved
  values; no local TLK resolution, runtime override or fabricated translation.
- Consumer/controller lifetime remains fenced to root/page, Details publication,
  installed UI and metadata generations. These pure decoders do not acknowledge
  installation or start network demand. Failure preserves prior outputs.

Actual inputs are the profile's bounded records and observed authored corpus
(8,499 values, mostly zero/one inline variant). Common UI demand is one owner and
one selected field/translation. Selected text changes with source/locale; bindings
are stable until installed UI/service replacement. On Linux CPU, work is linear
in selected rows/text; at most 16 x 128 logical keys add 8 KiB of key values before
alignment/containers. Existing 1 MiB inspection-batch and 16 KiB text-cell limits
bound accepted data. Temporary staging and output copies add memory; this is no
peak-RSS or speed claim. Borrowed metadata/VM values are call-scoped and existing
ScopedRoots protects script results; all returned data is owned. ASSUMPTION: the
current panel's supported languages remain the existing Language table; alternate
profile schemas may rename/reorder records but use this same text-widget contract.

<a id="legacy-simplification-done-and-following-integration"></a>

### Simplification, done and following integration

One role decoder uses existing inspection row assembly; avoid a second local
LocString catalog, a client object replica, extra association subscription or a
universal property accessor. Batch size one uses the same selection/decoder path.
Verify shipped/alternate/empty/malformed bindings, renamed/reordered columns and
parameters, real profile parity, unsigned references, present/empty semantics,
source-independent ownership, stale/malformed replies and failed-batch atomicity.
Verify external snapshots cannot reach native write routes. Build -j2; CPU-only
sequential tests <=25/process under 60-second timeouts, no installs or graphics.

This consumption gate is done when those checks pass. Then integrate the existing
BrowserDetails/BrowserWorkbench lifetimes and Name/Description panel: replace the
named Details demand with the declared records, acquire only selected text, retain
source/gender/Back navigation, show loading/error state and disable actual writes.
Verify ordinary/root/nested Item/Store ownership, cancellation, metadata changes,
independent clients and read-only inputs. Those integration checks and graphical/
platform acceptance remain required; a decoder test does not finish the panel.

<a id="legacy-authored-localized-text-client-consumption--evidence-2026-11-10"></a>

## Authored localized-text client consumption — evidence, 2026-11-10

The installed text roles, batch selectors and owned decoders are implemented in
`tools/client/workbench_text.hpp/.cpp`. Field keys stay profile-owned and separate
from native property offsets. Existing section/text assembly, reference parsing,
record validation and contextual errors are reused. The normal workbench still
uses its preceding Details route until controller/panel integration is complete.

Linux CPU verification passes **69 distinct tests**: 36 new binding/selection/
decoder checks, 14 shared native/profile text checks, 18 BrowserDetails lifetime
regressions and the existing read-only commit/history check. Each process ran
sequentially with at most 25 cases and a 60-second external timeout. Both client
and test targets build successfully with `-j2`; the final incremental confirmation
returned exit 0. No GUI, GPU, offscreen test, install or application promotion ran.

The new checks cover renamed/reordered columns and parameters with intervening
fixed arrays and ResRefs; shipped/empty/malformed installed hooks; 1/16-owner
batches; inline absence versus explicit empty text; unsigned references including
zero and 4294967294; owned copies after reply release; and real Item capture with
French feminine text and server TLK resolution. Invalid/stale replies preserve the
entire prior output. Empty Details and 127 source rows plus one section reach the
existing 128-visible-row boundary; excess rows and invalid field keys reject.
External rows retain no native storage metadata, and rebuilding native Details
clears their authored keys. Serialized fixture objects remain unchanged.

`sizeof(ObjectDetailsRow)` is 52 bytes on this Linux build. No runtime speed or
peak-memory improvement is claimed. Earlier compile/test attempts are retained:
an ambiguous test aggregate needed an explicit ObjectHandle, and a boundary test
used an invalid empty section name. The corrected test exercises the actual
visible-row contract; production limits and validation were not relaxed.

Evidence is under `tmp/server-client-verification/text-consumer-*`, including the
bounded runner, XML, original failures, build logs and verification manifest.
The manifest binds source, binary, fixture, script-copy and evidence hashes; the
129-command audit, profile-boundary check, formatting, whitespace and immutable
historical suffix are checked before checkpointing.

**Simplification/final self-check:** no new wire format, local object replica,
native mutation route or separate text catalog. Common single-field demand uses
the bounded batch path. Outputs own their values; cold VM/metadata borrows are
call-scoped and rooted where needed. The selected-data contracts and error bounds
are explicit. BrowserDetails/BrowserWorkbench request lifetimes, normal
Name/Description controls, source/gender/Back behavior and two-client panel
interaction remain the next integration gate. Graphical/platform checks and
editing are still open. Installed applications remain at `2730ba0cf`; the overall
plan is incomplete.
