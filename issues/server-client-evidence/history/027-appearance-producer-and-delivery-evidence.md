> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-appearance-producer-and-delivery-evidence"></a>

### Appearance producer and delivery evidence

Implemented `nwn1.appearance_records` and three typed exports/declarations in the
installed NWN profile. Current appearance/source/model/name, accessory labels,
color rows and visible part labels/values come from the existing profile/native
policy. Wing/tail initialization retains indexed labels alongside its existing
published model data. No common C++ protocol, capture service or rule interpreter
changed. Both audiences share the declarations; each peer still needs its own
explicit audience/scope grant. The actual-host manifest now advertises eleven
views and its check resolves names rather than assuming schema indices.

Observed fixture data: a selected humanoid supplies three appearance/accessory
rows, four color rows and nineteen visible body parts. The complete encoded record
response is **816 bytes**; its two independent GNS transfers use **350 / 351
compressed bytes**. A mixed Creature/Placeable/generic-Door selection is **427
encoded bytes**. The complete actual-host information manifest is **1,945 bytes**.
These are fixture byte counts, not latency/throughput or whole-project distribution
claims. ASSUMPTION: one displayed owner is the usual workbench demand — affects
expected traffic, not the existing <=16-selection batch contract.

Linux verification: **88 distinct selected tests pass** (15 appearance/catalogue/
title parity cases, 70 profile/record/replication regressions, and three two-client/
actual-host transport cases). Checks include generic and tileset Door sources,
fixed-model empty colors/parts, unknown IDs preserving their numeric value with
unavailability, malformed language/owner/argument batches preserving prior output,
missing propsets remaining absent, custom-TLK and fallback labels, retained copies
after owner/data replacement, unchanged serialized objects and object count, and
independent grant rejection/installation/release. Body-part capture explicitly
requires the existing gender-bearing CreatureStats state before using the native
assembly resolver; reads do not materialize it.

Client, main tests, workspace-target tests and transport tests build at `-j2`.
Final build diagnostics are clean. Evidence:
`tmp/server-client-verification/appearance-records-{final,regression,transport}.{log,xml}`.
The simplification pass reused existing record capture, codecs, compression and
admission rather than adding feature messages, option catalogues or object replicas.
Formatting, profile-boundary and the 129-command ledger checks pass; the historical
suffix is unchanged. The final self-check confirms batch ownership, explicit failure
behavior, bounded capture and no new native protocol policy. Appearance widget binding, selected
request lifecycle, nested Item appearance/preview, normal prepared-route activation
and graphical/platform verification remain open. This producer checkpoint does
not satisfy those application acceptance gates or finish the full plan.

<a id="legacy-appearance-widget-binding--design-2026-11-04"></a>

## Appearance widget binding — design (2026-11-04)

**Tier 2 continuation / Frame:** bind delivered current Appearance records to the
existing Creature/Placeable/Door widgets. No new UI, feature protocol, option
catalogue download or native object replica. Explicit unavailable/loading state
is the fallback; never resolve a server handle against the local object manager.
Normal prepared-route composition and prepared body-only preview remain required
application gates beyond the adapter, not evidence supplied by adapter tests.

**Patterns & Conventions Found:** `workbench_titles.cpp:43,139,166` supplies installed
UI declarations, exact typed record validation and atomic owned output;
`workbench_spells.cpp:55` resolves column-buffer offsets. `appearance_view.cpp:245,
1145,1193,1277` and `creature_body_part_editor.cpp:56` own the existing widgets.
`ui_v1.hpp:133` already publishes read-only lists and suppresses native setters,
callbacks and reorder. `object_workbench_view.cpp:2295` owns external Details and
clears children on changed owner/tab/resource. Extend these boundaries with the
same spans, value ownership, ERRARE, contextual failures and clang-format style.

**Data / Architecture Decision:** installed UI declarations select three source
roles and their columns; field-key names belong to the installed package. Common
server code is unchanged. Complete exact request/reply batches become contiguous
owned current fields, colors and part rows. The measured humanoid has 3/4/19 rows;
fixed-model Creatures have empty colors/parts, Placeable/Door have one field.
ASSUMPTION: single selected owner is the common demand — affects expected cost,
not request batching. Declarations are stable per service generation; values and
selection identities are volatile. Read received records and installed mappings;
write only owned client presentation/list rows. No local rules/object lookup,
mutation, source file write or received markup is needed.

**Batch contract / ranges / lifetime:** 1..16 unique supported owners become up to
16 generic record selections (three per Creature, one per Placeable/Door); excessive
combined demand rejects. Complete replies must match scope, sequence, manifest,
rules generation, owner, audience and arguments through the existing validator.
Bindings map scalar columns and three distinct field keys; duplicate/unknown keys,
missing required fields/Creature sources, malformed strings, unsupported palettes,
colors outside 0..175, negative IDs and excessive UI rows reject atomically. The
existing widget supports at most three fields, four color channels and a bounded
128 visible body rows; part values remain 0..255 as in its native control. Unknown
appearance IDs retain their value and unavailability. Output owns text/arrays until
replacement. Publication is a true singleton for the displayed workbench, fenced
by its external owner/tab/resource; body-list release checks host generation and
publication so stale cleanup cannot clear another publisher.

**Component Design / Implementation Map:** add `workbench_appearance.hpp/.cpp` for
installed declarations, schema mapping, exact batch selection and owned decoding.
Extend `toolset/ui.smalls` with the local binding and CMake with the adapter. Extend
`appearance_view` with received state/rendering/publication and external guards;
reuse native markup and the existing body-part list. Extend workbench target facts
with external ownership, seed loading ownership with Details, clear received
children on replacement, and stop the native body-preview mutator for external
owners. Guard backend body-list refresh/activation against external publications.
Add declaration/encoded-record tests and actual-workbench headless regression
checks, including local-object handle collisions and stale native events. The
existing list publication also accepts optional visibility, installed atomically
with rows; omitted visibility preserves current behavior. Existing body-part list
configuration is reusable independently of native refresh, so the received path
can create the same two widgets without native object/rule reads.

**Cost / platform / simplification:** Linux owner-thread UI, synchronous RmlUi and
bounded existing record buffers. Linear selected-row/column copies once per
publication; rendering reads retained arrays, not VM/network lookups. One received
snapshot plus managed-list row copies per displayed owner. No timing improvement
is claimed. Handle keys are protocol identity at the boundary; retained rows use
contiguous arrays/indices. Reuse list publication and schema validation; omit full
catalogues and a new widget framework. No background threads or extra wire states.

**Data Flow / Build Sequence / done:** installed declarations -> resolve manifest
columns -> select owner batches -> validate complete response -> stage owned widget
rows -> publish to matching external workbench -> release on replacement. Errors
preserve previous valid publication. Build client/tests at -j2, then run adapter,
Appearance, external-workbench and producer regressions without concurrent builds.
Done for this checkpoint requires native/server markup parity, absent/colliding
owner safety, malformed/stale atomic rejection, read-only input and scoped cleanup.
Selected request orchestration, nested Items, normal application composition and
graphical/platform acceptance remain open in this same plan.

<a id="legacy-appearance-widget-implementation-and-evidence"></a>

### Appearance widget implementation and evidence

Implemented the installed `__toolset_appearance_bindings_v1` declaration, exact
record-to-widget adapter, owned selected Appearance state and publication into the
existing Creature/Placeable/Door markup and body-part lists. No common server,
wire message or resource-library policy changed. The profile owns data meaning;
the installed UI owns the mapping into its existing widget roles. Read-only input
checks reject external owners before any native lookup, including previously
captured native controls whose handles collide. The native body-only preview
mutator is excluded for external workbench targets; its prepared-scene equivalent
is still required before application activation.

The first focused run passed **57/60** cases and exposed that body-part lists were
created only by native refresh. Reused their configuration as an explicit helper
that reads no native object/rules, preserves existing publications and deduplicates
its refresh registration. Native refresh/activation cannot overwrite or edit
received rows. List visibility now publishes atomically with contents; options
stay hidden and zero-part fixed models hide the body panel. Owner replacement and
release check host generation/publication before clearing, preserving newer lists.

The corrected focused run passes **60/60 Linux tests**. Tests cover installed and
alternate names/columns/field keys (including offsets after fixed-array resref
columns), mixed-owner requests, fixed-model empty sources, malformed/stale and
incomplete requests, owned output, native-fixture value/markup parity, and actual
RmlUi widgets with absent/colliding objects. Received rows remain inspectable;
body-part activation preserves local selection, native cycling is blocked, and
stale native appearance/color clicks reject even when workspace read-only is
removed to isolate the source guard. Object counts/mutation epochs, undo history
and dirty flags remain unchanged. Failed publications preserve existing rows and
visibility; cleanup cannot erase a newer publisher. Evidence:
`tmp/server-client-verification/appearance-widgets-verified.{log,xml}`.
Another **38 shared-widget regressions pass**, covering title and Spells bindings,
owned spell rows/native parity, remote spell input, sheet data models, the existing
Creature/Placeable/Door templates and managed-list behavior. This checkpoint has
**98 distinct passing tests**, with additional evidence in
`appearance-widgets-regression.{log,xml}` and
`appearance-widgets-spell-regression.{log,xml}` in that directory.

Client and main-test targets build at `-j2`; final builds have no compiler warnings.
Evidence: `appearance-widgets-list-build.log` and `appearance-widgets-verified-build.log`
in the same verification directory. Earlier failed builds/runs remain as evidence;
span typing, explicit ObjectHandle construction and the missing UI include were
corrected before runtime verification. Formatting, the profile display boundary,
all 129 audited command IDs and the unchanged historical suffix pass checks.

**Simplification / final self-check:** reused schema validation, generic record
transport, existing markup and native list configuration; no option catalogues,
object replicas, feature-specific network messages or new widgets. Color rendering
reads either native or received rows directly without an intermediate conversion.
Batch decode/publication has explicit bounds, owned values and atomic rejection;
publication is the documented single displayed-workbench exception. Retained data
is contiguous, with short-lived element borrows during rendering. No performance
improvement is claimed. This is widget-level/headless evidence: selected Appearance
request lifecycle, prepared body-only preview, nested Item appearance/preview,
normal prepared-route composition and graphical/platform acceptance remain open.
The full plan remains active.

<a id="legacy-selected-appearance-lifecycle--design-2026-11-04"></a>

## Selected Appearance lifecycle — design (2026-11-04)

**Tier 2 continuation / Frame:** acquire Appearance only when the existing external
workbench selects that section. Publish complete current values before applied,
then retain the admitted interest for invalidation. Navigation/cancellation releases
only that demand. Failures show a diagnostic in the existing widget; never keep an
indefinite loading label or fall back to a local object. The normal application
route and prepared body-only preview still require their own composition/acceptance.

**Patterns & Conventions Found:** `browser_details.cpp:20,94,221` fences root
publication, owns request cleanup and validates matching copies before applied.
`browser_spells.cpp:38,43,111` supplies bounded waiting, progress leases and retained
record interests. `browser_views.cpp:889,955` already opens/validates complete
record batches. `browser_area_presentation.cpp:76,89` captures/checks server handles
against the installed scene/session/source. `appearance_view.cpp:528` publishes
owned current fields and protected body lists. Reuse these protocols and ERRARE/
contextual failures; no new scheduler, transport kind or native lookup is needed.

**Input/output / Architecture Decision:** one current external Area workbench,
installed Appearance bindings and live information/rules manifests -> one selected
record batch -> one owned widget publication. Creature selects three sources,
Door/Placeable one; the already measured humanoid response has 3/4/19 rows and is
816 encoded bytes. The controller does not download option catalogues/assets or
retain another record copy after publication. ASSUMPTION: the single displayed
workbench is the common demand — affects expected traffic, not existing batch
protocol bounds. Metadata/bindings are stable per service lifetime; owner, language,
source/scene and subscription generations may change while requests are in flight.

**Batch contract / ownership / ranges:** use the existing <=16-selection request,
<=1 MiB response and 128-row widget-part bound. Begin validates the entire new
selection/binding before cancelling the old one. Require read-only, matching ready
external Details, the Appearance section, active selected viewer handle and live
manifest parents. Store exact session/catalog/source/scene/service identity, both
metadata contexts/generations, root publication/tab/language and record selections.
Caller keeps installed bindings immutable and cancels before UI-package replacement.
Add a monotonic Appearance publication counter (exhaustion rejects) to fence same-
owner replacement, plus owned failure text. Clear received rows while preserving
external ownership so cancellation cannot enable native fallback. Body-list host
replacement invalidates the displayed result, without clearing another publisher.

**Data Flow:** explicit section entry -> preflight -> cancel previous interest ->
loading publication -> wait for existing bounded queue/record slots -> open one
batch -> validate complete receipt/parents -> publish -> applied -> installed.
Each advance rechecks current identities; installed frames do no decoding or rule
lookup. Existing 120-second progress leases bound capacity, receive and applied
waits, not idle installed time. No automatic retry. Navigation/root replacement
cancels; stale session/source/metadata or invalid replies clear owned data and fail.
Control-queue exhaustion or mismatched cleanup identity requires connection reset.
Late acceptance is drained by BrowserViews. New-session IDs and newer publications
are never closed/cleared by old cleanup.

**Component Design / Implementation Map / Build Sequence:** add
`browser_appearance.hpp/.cpp` with begin/advance/cancel for the existing workbench;
wire build/test targets. Extend `AppearanceViewState` and its publication/render
helpers with publication identity, scoped release, current-list validation and
visible failure text. Add encoded-receiver lifecycle tests using a prepared scene
and external Details, plus existing-template failure/read-only checks. Build at
-j2 before testing; tests never run concurrently with fixture-copying builds.

**Cost / simplification:** Linux owner-thread controller over the fixed BrowserViews
row array. Each active frame checks identities and reuses the existing Area
selection validation, which includes a linear scan of placed members; that cost
scales with the Area member count. Decoding/copying happens once per accepted
response. One demand stores identities, installed mappings and <=3 selections;
one transient complete record batch feeds the existing widget copy. BrowserViews
retains its existing snapshot while subscribed; the controller retains no extra
response. No native object replica, worker or option catalogue. Boundary handles
are cold engine identities; row lookup traverses bounded arrays with no retained
native/VM/DOM pointer. Installed checks take the same predictable branch; loading
and error handling stay outside it. No latency or throughput improvement is
claimed; the existing large-area frame-budget gate still applies. Reuse one
request for all selected sources and existing transport pacing; avoid separate
field/color/body requests or auto-open.

**Done / verification:** encoded receipt and applied ordering, retained-interest
invalidation, no repeated installed work, absent/colliding object safety, language/
owner/tab/section replacement, late acceptance/cancellation, changed source/session/
metadata/service/list publication, malformed complete reply, capacity/receive/ack
timeout, control-queue failure, preflight preservation and monotonic publication
exhaustion. Verify existing Appearance, list, Details and Spells regressions and
record exact evidence here. Normal route composition and graphical/platform work
remain explicit gaps; controller tests alone do not prove the application gate.

**Implemented / evidence (2026-11-04):** `BrowserAppearances` now owns the explicit
selected-section demand using the existing record request/receiver/install path.
Creature fields/colors/body rows share one request; Door/Placeable fields use the
same path with one source. Complete rows publish before applied; live interest
invalidation clears only the owning widget. The monotonic publication counter,
root identity and session directory protect newer publishers and reused request
IDs. Release retains external ownership, so no absent or colliding server handle
falls through to native lookup. Failure text is escaped in the existing widgets;
failed cleanup also leaves a visible diagnostic while requiring connection reset.

`rollnw_test` and `rollnw-client` build at -j2 with no compiler warnings. The first
38 lifecycle checks passed. Final sequential Linux verification passes 42 focused
checks and 184 regressions, with one overlapping widget check: **225 distinct
tests**, including all 98 checks from the preceding Appearance widget checkpoint.
Coverage includes complete/applied order, idle installed frames without acquisition,
absent/colliding handles, cancellation before acceptance, language/section/tab/owner
changes, source/session/discovery/metadata/service/list invalidation, malformed
complete responses, bounded capacity/receive/applied waits, queue exhaustion,
mismatched cleanup identity, counter exhaustion and newer-publication preservation.
Headless RmlUI checks exercise loading -> escaped failure -> replacement for all
three existing Appearance widgets. Details/list/Spells and shared widget regressions
pass. No new wire kind, profile-name dispatch or option-catalogue acquisition was
introduced. The profile-boundary guard now includes these new consumers; it,
clang-format, `git diff --check`, the 129-command ledger and byte-identical retained
historical requirements all pass.

Artifacts: `tmp/server-client-verification/appearance-lifecycle-build.log`,
`appearance-lifecycle-verified-build.log`, `appearance-lifecycle-initial.{log,xml}`,
`appearance-lifecycle-verified.{log,xml}` and `appearance-lifecycle-regression.{log,xml}`.
These are encoded-receiver/headless checks, not a normal-app or graphical claim.
Prepared body-only previews, nested Item appearance/preview, normal application
composition, large-area frame-budget evidence and GPU/Windows checks remain open.
No gameplay/authoring operation or shared transport behavior changed in this slice.

<a id="legacy-unequipped-creature-preview-records--design-2026-11-04"></a>

## Unequipped Creature preview records — design (2026-11-04)

**Tier 2 continuation / Frame:** the prepared renderer already accepts visual rows
and resolved rig bindings (`preview_scene.cpp:4798,4864`). The current native
Appearance preview (`appearance_view_runtime.cpp:27`) temporarily rewrites the live
visual component. Supply equivalent selected-profile records without changing that
component, equipping/unequipping anything, creating an object or invoking movement
updates. This supplies the missing producer before prepared-preview/application
composition; a failed projection reports an error, never mutates to obtain a copy.

**Patterns & Conventions Found / reuse:** the existing bounded information-record
path captures profile exports and transports typed scalar/fixed-array columns.
`nwn1.display.creature_models` already resolves ordered rig candidates and scales;
`nwn1.creature` already normalizes mirrored parts, phenotype fallback, attachment
names and equipment overrides. Extract its row-producing part/attachment helpers
so native visual updates and pure preview capture share those decisions. No new
wire kind, C++ profile dispatch, visual-component redirection or alternate renderer.

**Actual data / Architecture Decision:** Creature Appearance and Stats propsets plus
installed NWN rules -> two named shared/game/toolset sources: one setup row and a
bounded model-row array. The shipped rig policy emits at most three ordered roots
(humanoid candidates) or one fixed-model root. Setup owns appearance/body variant,
three fixed resrefs, palette mask/ten colors and the existing assembly scales and
flags. Model rows own the same four resrefs/six integers consumed by the existing
renderer; body-only rows need no equipment palette overrides. Current fixtures
have 19 visible body parts, with optional wing/tail rows. ASSUMPTION: one selected
Creature is the common request; the protocol still admits batches of up to 16
selections. Propsets can change between selections; rules remain stable for their
generation. Read only profile state/rules; write owned projected arrays.

**Batch contract / Component Design:** add a profile-local value row type and pure
batch helper in `nwn1/creature.smalls`; retain native application through the shared
row helpers. Add setup/model producers to `nwn1/appearance_records.smalls`, declare
their names/columns in `information_records.smalls`, and export through
`profile.smalls`. Missing propsets, non-Creatures, arguments, invalid appearance,
unavailable assembly or oversized output fail the whole capture. Setup rejects
negative body variants and palette indices outside the native [0,255] byte range;
unresolved requested attachment models fail. At most 128 body rows plus two
attachments and three rig candidates; preserve existing omitted part/attachment
behavior. Existing record framing/byte limits remain unchanged.
All returned data is owned; no native/VM pointer crosses the boundary.

**Cost / simplification:** Linux server owner thread, linear model-row production
per selected Creature and the existing record encoder; native application also
uses the shared flat row results. Fixed root/palette columns exploit the actual
profile bounds. No new network state, synchronous client resource lookup, per-frame
projection or speculative general renderer schema. Byte volume will be measured
from actual captures; no timing improvement is claimed. Keep candidate resolution
and body normalization in the existing profile rather than reproducing them in C++.

**Build Sequence / done:** implement the shared profile projection, then compare
encoded results with the existing native unequipped visual on humanoid/fixed-model
fixtures, both sexes, phenotype/mirroring and attachments. Capture must preserve
native visual rows, object counts, equipment and mutation epochs, including
failed batches and missing-propset cases. Run profile/Appearance/gameplay visual
regressions after -j2 builds, never concurrently. Record actual wire sizes and
limits. Add the prepared-scene adapter, asset acquisition/installation and its
selection lifecycle afterward; these remain required, not implied by producer
tests. The normal app/graphical/platform gates remain open.

**Implemented / evidence (2026-11-04):** the NWN profile now advertises
`creature_body_setup` and `creature_body_models` for both audiences through the
existing information-record contract. The first is one fixed-layout setup row;
the second contains only unequipped body/root and wing/tail model rows. Profile
helpers produce part/attachment rows shared with normal native application, so
phenotype fallback, mirroring and attachment rules have one implementation. No
common C++ protocol/source switch or live-object replica was added. Capture reads
required propsets without materializing missing ones; the server's equipped visual
and serialized Creature remain unchanged. Invalid palette bytes/body variants,
unresolved requested attachments and invalid appearance fail atomically.

The initial nine producer checks passed. Final Linux verification passes **174
tests** covering all ten Appearance record cases, profile/engine integration,
native body/armor/mirroring/equip/unequip behavior, Appearance widgets/declarations
and selected lifecycle, plus prepared-binding rejection before graphics. Parity
captures cover humanoid/fixed models, both sexes, two phenotypes, explicit mirrored
thigh values and wing/tail attachments; mixed owners use one source-grouped batch.
Two-source encoded responses measure **1,269 bytes** for the humanoid fixture and
**398 bytes** for the fixed model across those variants. These are payload sizes,
not latency/performance claims.

Another **three transport tests pass**, including actual host startup/manifest and
two independent game/toolset subscribers. The combined five-source Appearance and
body-preview response compresses to **578/579 bytes** for the two clients; the host
advertises 13 named views in a 2,932-byte manifest. The first sandboxed transport
attempt failed before admission because loopback socket creation was denied; the
network-enabled rerun passes all three without changing implementation. Final
evidence is **177 distinct passing tests**, not application acceptance.

Artifacts under `tmp/server-client-verification/`:
`body-preview-records-{build,verified-build,final-build}.log`,
`body-preview-records-{initial,verified,final,transport,transport-final}.{log,xml}`.
Client/server, main-test and transport-test targets build at -j2, with no compiler
warnings. Formatting, profile-boundary guard, the 129-command ledger, diff checks
and byte-identical retained history pass. The simplification pass reused profile
row policy, record capture/serialization/compression and admission, with fixed
palette/root columns and no extra wire state or graphics work during capture.
Setup-only profile handles are input identities, and output buffers own values;
there is no retained native pointer or per-frame producer invocation. The final
self-check leaves prepared-preview decoding/asset acquisition/scene installation,
its lifecycle, nested Item previews, normal route composition and graphical/GPU/
Windows/frame-budget gates open. This checkpoint does not finish the full plan.

<a id="legacy-received-body-preview-preparation--design-2026-11-04"></a>

## Received body-preview preparation — design (2026-11-04)

**Tier 2 continuation / Frame:** turn the verified unequipped-body records into
prepared scenes using the existing resource graph and renderer. The normal UI
still needs selection/lifetime composition afterward; this gate supplies its
owned data/acquisition/assembly path, not another editor or a native replica.
Failure retains prior output and reports context. Plan B is the existing visible
loading/error state; never evaluate client rules to invent missing server data.

**Patterns & Conventions Found:** `workbench_appearance.cpp:101,238` provides
installed binding loading and exact request/reply validation; its three roles and
scalar-only widget data cannot represent these fixed-array/render rows.
`nwn_model_assets.hpp:64` provides paced, generation-bound asset acquisition;
`nwn_creature_assets.cpp:15` selects ordered roots but invokes local profile rules,
which would defeat receiving server policy. `nwn_area_scene.cpp:15` checks published
assets before synchronous rendering. `preview_scene.cpp:4856` already accepts
resolved creature bindings. Reuse those transforms and existing `ERRARE` helpers;
new adapters bridge their concrete layouts, without a new wire kind or scheduler.

**Architecture Decision / actual data:** two installed roles (setup/models), each
with ten named columns, select two ordinary record sources per Creature. Setup is
exactly one row, containing up to three ordered rig candidates, ten palette bytes,
three finite nonnegative scales and two flags. Models have four resource strings
and six integers, up to 130 rows, spanning the existing 128-row pages. Fixtures
have 19 visible humanoid parts or one fixed root, plus optional attachments.
ASSUMPTION: one selected Creature is the common case; support 1..8 owners via the
same <=16-selection request path. Metadata/rules stay stable for a generation;
selection and received object data can change at any frame boundary.

**Component Design / batch contracts:**
- `workbench_body_preview.hpp/.cpp` (client core): installed UI hook -> owned
  source/column bindings; bindings + advertised manifest + 1..8 unique Creature
  handles -> ordinary selections; complete correlated response -> owned preview
  batch, including scope, source sequence and metadata generations. Resolve named
  columns into primitive offsets once per batch, including fixed arrays and
  additional/reordered columns. Reject missing/duplicate roles, bad types/extents,
  unexpected arguments, incomplete owner pairs, invalid palettes/scales/flags,
  resource names or oversized rows. Output owns all strings, never VM/ResRef data.
- `nwn_body_assets.hpp/.cpp` (client NWN): copy the admitted preview batch into the
  acquisition job; resolve first available received rig candidate using the
  existing installed/HAK/catalog precedence, then acquire present body model roots
  through `NwnModelAssets`. Missing required rigs fail; missing optional body models
  retain the existing renderer diagnostics/fallback. The shared graph owns indices
  and paced queues; no new worker, local rule evaluation or request protocol.
- `nwn_body_scene.hpp/.cpp` (client scene): validate batch, acquisition readiness,
  current registry/session and published graph keys before synchronous loading;
  convert owned values into call-scoped native visual structs and invoke the
  prepared binding overload. Return a batch of non-owning external-identity scenes
  atomically. Do not install into a viewer or acknowledge a subscription yet.
  The later lifecycle must still fence selection/metadata changes before install.

**Implementation Map / Data Flow:** add the six adapter files and their existing
library target entries; add the two-role hook to installed `toolset/ui.smalls`;
extend the profile-boundary guard and focused core/acquisition/scene tests.
Installed declaration + manifest -> selections -> validated received rows ->
owned acquisition job -> existing paced graph -> explicit cache publication ->
prepared scenes. Never retain a resource-manager reference across calls.

**Cost / platform:** Linux owner thread, no new concurrency. Decode is linear in
selected rows/columns; <=8 owners and <=1,040 model rows. One owned copy persists
through acquisition. Model graph work/disk/network scale with unique referenced
assets, installed winners need no transfer. Candidate resolution is bounded by
24 keys per batch; model roots use the existing 128-key lookup batches. Rendering
still pays existing synchronous model/GPU construction after transfers finish;
frame time remains unmeasured and is not claimed improved. Linear column decoding
has predictable role passes; resource lookups use the existing index. ObjectHandles
are opaque remote identities required by the protocol, never local object pointers;
scene unique_ptrs express renderer ownership, not a new pointer-heavy hot loop.

**Simplification pass:** use one pair of sources for a batch of owners, existing
record framing and asset queues, and the prepared renderer. Do not create a second
profile evaluator, generic GUI schema, per-frame decoder, local Creature or a
second installation state machine. Store acquisition's source data once so scene
construction cannot accidentally combine a newer preview with older assets.

**Build Sequence / done:** implement owned binding/decoding, then acquisition and
scene assembly. Test alternate names/reordered and extra columns, 130-row pages,
stale/malformed/incomplete replies, atomic failure and owner collisions; compare
real profile captures. Test installed/HAK precedence, selected-candidate-only
acquisition, shared roots, missing/malformed data, stale scopes and publication.
Use bounded offscreen software rendering to verify prepared scene geometry and
remote identity without creating/mutating native objects; retain GPU/Wayland/
Windows and normal UI acceptance as open. Build -j2, never alongside tests; run
focused regressions, formatting, boundary/ledger checks and history preservation.
Evidence that this approach is wrong: local profile calls in this path, native
object creation, unpublished synchronous reads, or partial output after failure.

**Implemented / evidence (2026-11-04):** installed UI bindings now select the two
existing record sources; C++ receives their names/column mapping instead of adding
profile-specific protocol dispatch. Complete source pairs decode into owned setup
and model rows, retaining the correlated source context. Alternate names, reordered
columns, additional primitive/fixed-array columns and 130-row/two-page responses
pass. Real profile responses decode for humanoid/fixed models, both sexes and two
phenotypes, and mixed-owner batches remain valid after native owners are destroyed.

Acquisition selects received rig candidates against installed/HAK/catalog assets,
retains its own source batch and uses the existing paced graph for model dependencies.
The fixture with one rig and one body model transfers both in **one resource request
batch**; an unselected fallback stays untouched. The shared HAK fallback fixture
uses **zero requests**, with one decoded root for two owners. Those are fixture
counts, not latency/throughput measurements. No local appearance-rule evaluation
is needed: the fixture's appearance ID 100000 is rendered using received policy.

All **216 distinct Linux tests pass without skips**: 180 record/profile/native
visual/Appearance widget/lifecycle checks, 28 body/model/creature acquisition checks,
and eight prepared body/area scene checks. Bounded offscreen software rendering
(`LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=2`, 60-second timeout) constructs the expected
geometry, preserves external active identity with no root ownership, creates no
native object, and preserves an existing local Creature when the handle collides.
The scene batch survives release of acquisition/source data. Pending/unpublished,
wrong-capacity and stale-registry inputs reject before graphics, preserving prior
output. Normal application/GPU/Windows and frame-budget acceptance remain open.

Verification caught and corrected an overly strict nonnegative `part` check:
native unequipped rows use `-1`, and the native component treats this tag as an
opaque signed value. Diagnostics now include row index/name, kind, slot, part,
source/variation, flags and mask. Full unsigned server incarnation IDs and source
sequence zero are accepted consistently with the existing protocol. An initial
headless scene test crashed because it attempted to rebuild a frozen registry;
that operation made no generation change, so the test unexpectedly reached a
null graphics fixture. The corrected fixture explicitly unfreezes/rebuilds and
the stale-input check passes. The initial resource-count expectation was also
corrected to reflect the existing batching contract.

Artifacts under `tmp/server-client-verification/`:
`body-preview-client-{build,verified-build,final-build}.log`,
`body-preview-client-{core,assets,scene}.log`,
`body-preview-client-{core,assets,scene}-final.{log,xml}`. Initial failed verification
is retained separately from final passing evidence. Client/server and all three
test targets build at -j2; final build has no warnings. Formatting, profile boundary,
129-command ledger, diff checks and byte-identical retained history pass. The
headless `server_browser_presentation_contracts` CTest entry now includes body
preflight rejection and passes; its log and configuration build are retained as
`body-preview-client-ctest{,-build}.log`. The first sandboxed build failed in the compiler cache before compilation; the authorized
retry used the writable temporary cache.

**Final self-check / remaining work:** the batch contracts, owned data, explicit
bounds/errors, source-generation retention and index-based acquisition graph are
implemented. The simplification pass reused record validation/serialization, the
paced dependency graph and prepared scene construction; no new wire tags, queues,
local object replicas or rule evaluator were introduced. This gate is preparation,
not application acceptance. Next implement selection-scoped viewer installation,
retained-interest invalidation and restoration when leaving Appearance, then nested
Item previews and normal application composition. The complete plan and its later
authoring/platform gates remain active.

<a id="legacy-reversible-prepared-creature-visuals--design-2026-11-04"></a>

## Reversible prepared Creature visuals — design (2026-11-04)

**Tier 2 continuation / Frame:** inspection of `appearance_view_runtime.cpp:27`
and `session.cpp:857` confirms that Appearance changes the selected Creature in
its existing viewport. Preserve the area, camera, selected handle and original
visuals while presenting the received unequipped body. Prepared scene replacement
alone would invalidate the area subscription/selection and change agreed behavior.
Implement the missing reversible renderer handoff before composing the request
lifecycle. A failed preflight retains both sides; an exceptional partial handoff
requires the viewport to clear and its client lifecycle to reset.

**Patterns & Conventions Found:** `preview_scene.cpp:2977,3014,3056` already moves
model runtime state/material overrides and remaps attachment indices. Its model
compaction at `5174` repairs tile, particle, light and attachment indices; current
native visual refresh uses it but depends on local objects. `ViewerSession`
already owns GPU-idle synchronization and scene replacement generations. Reuse
these operations for explicit prepared data; do not invoke native-object loading,
profile rules, overlay geometry generation or another renderer. Tile suppression
is deliberately static-tile-specific and cannot represent this dynamic-object
handoff without broadening unrelated frame behavior.

**Architecture Decision / data:** a batch of 1..16 external, detached Creature
scenes, each identified by its active server ObjectHandle, exchanges with the same
members of one external area scene. Return the displaced models as owned detached
scenes for restoration. Preserve model assets, instance animation/material state,
attachments, particles and model-owned lights; area tiles, debug overlays and
unselected objects remain in the area. An empty visual is valid for a member with
no model. Real prepared fixtures use root-only bodies and humanoid attachments;
normal body requests are 1..8 owners, with one selection expected in the UI.
ASSUMPTION: one outstanding body preview per viewport is the common case; the
renderer still accepts a batch so authoritative visual updates can share it.

**Component Design / contracts:**
- `preview_scene.hpp/.cpp`: batch placement takes matching spatial-transform and
  prepared-scene spans, validates all finite/positive transforms before applying
  existing root placement. Batch exchange takes an external area plus owned scene
  slots, validates unique Creature membership, detached external ownership, dense
  model/instance columns, attachment closure and particle/light owner mappings.
  Transfer model rows through existing runtime/material/attachment helpers,
  compact removed rows, append incoming rows, rebuild dynamic render records,
  then publish displaced scenes into the same slots. No resource lookup/upload,
  object-manager access, allocation of local game objects or received GUI data.
- `session.hpp/.cpp`: one viewport handoff wrapper, with a monotonically increasing
  prepared-visual publication number separate from whole-scene generation. Require
  the expected scene/publication pair for exchange, wait for prior GPU use, retain
  camera/selection/time, invalidate cached frame/draw arrays and advance publication
  only on success. Stale lease/invalid input preserves state. A mutation-time
  exception/failure clears the scene; consumers must reset rather than restore
  into another area. Restoration uses the same batch exchange and exact pair.
- Tests: add focused prepared exchange/session tests to the existing renderer
  targets, using real render-model/attachment/material/particle structures and
  offscreen client body fixtures where useful. Extend the boundary guard where
  applicable. Later `BrowserBodyPreviews` will own the displaced scenes, exact
  source subscription and publication pair; it remains explicit required work.

**Cost / platform and lifetime:** Linux render-owner thread and existing GPU-idle
boundary. Handoff scans/compacts scene model columns and refreshes dynamic records;
it is selection/update work, not per-frame work. Storage retains only displaced
model instances and shared immutable assets, plus linear index maps for remapping;
no duplicate model upload or area-data download. This matches the existing native
refresh's compaction strategy. Each selected owner scans source model, attachment,
particle and light columns; B is bounded to 16 and the common UI selection is one.
The reused compactor also performs linear searches of removed-instance handles
for attachment/particle membership; this is not a claim of wholly linear cost.
Large-area frame time remains unmeasured; measure
before claiming latency improvement or designing a new allocator/scheduler.
ModelInstance handles are required by the existing renderer stores; remapping uses
indices and does not introduce a pointer-heavy frame loop. Scene unique_ptrs own
handoff results, with no native game-object ownership. Release them before cache/
resource-service teardown. Source snapshot generations remain the client's fence.

**Simplification / implementation map:** modify the four existing renderer files
and renderer/client tests; initialize new body animation once in
`tools/client/nwn_body_scene.cpp` using existing animation bootstrap. Restore
displaced animation without reinitialization. Reuse placement, runtime movement, attachment remapping,
compaction and dynamic-record rebuilding. No parallel overlay scene, extra render
pass, synthetic object identities or generalized editor framework. One exchange
operation implements installation and restoration. UI widgets and area layout do
not change. No network protocol or core resource-library restructuring.

**Build Sequence / done:** implement preflight/placement and reversible row
exchange, then ViewerSession fencing and GPU lifetime handling. Prove two-owner
exchange/restoration, subset isolation, geometryless members, transforms, shared
assets/materials/attachments/animation/particles/lights and unchanged native object
counts. Reject malformed ownership/columns/closure, duplicates, unknown members,
stale scene/publication, invalid transforms and exhausted generation before
mutation. Test stale cancellation cannot restore over a newer handoff. Use bounded
software graphics for actual body install/restore, keep -j2 builds separate from
tests, and record guard/ledger/history evidence. Evidence against the design:
loss of unrelated rows or retained runtime state, native handle lookup, changed
camera/area identity, or a later consumer accepting a stale publication.

<a id="legacy-reversible-prepared-creature-visuals--implementation-and-evidence-2026-11-04"></a>

### Reversible prepared Creature visuals — implementation and evidence (2026-11-04)

Implemented the prepared placement/exchange batches and ViewerSession wrapper.
The same exchange installs new visuals and returns originals, then restores those
originals through the same path. Existing scene/model/attachment/material helpers
remain authoritative. Live particle instances move with their model owners;
recreating them through Scene::add would restart playback and is avoided. New
body scenes prime animation once, before placement. No new wire family, native
game-object lookup, client rule evaluation or normal application dispatch changed.

Verification: **64 distinct tests passed; one existing asset-dependent regression
skipped**. The focused software-rendered area/body/exchange suite passed all 15
tests (3.765 s). The headless `server_browser_presentation_contracts` CTest passed
55 tests (0.285 s test bodies; 0.76 s CTest duration); overlaps are counted once.
Six existing native renderer regressions yielded five passes in 5.394 s and one
skip: `CreatureVisualBatchesPreserveModelsWithoutNativeObjects` requires complete
installed cloak assets unavailable here. No GPU-performance claim follows from
these software-renderer timings.

The tests cover two-owner exchange/restoration, unselected tile/model retention,
geometryless members, placement, shared assets, material overrides, animation,
attachments, particles, lights and unchanged native object counts. Twelve malformed
ownership/column/attachment variants preserve both sides; empty/excess/duplicate
batches and invalid transforms reject. Exact scene/publication checks reject old
restoration over a newer preview and restoration after clearing the area. The
offscreen animated body fixture retains area membership, camera and selected
server handle through installation/restoration. The UINT64_MAX publication guard
was reviewed, not driven to exhaustion in a runtime test. Allocation-failure
reset behavior was inspected, not fault-injected.

Builds passed with two jobs, separate from tests. The renderer rebuild emitted six
existing vendored Taskflow/std::function null-dereference warnings; the initial
new attachment-closure warning was resolved with explicit pointer/index checks.
Clang-format, profile-display boundary guard, all 129 audit-ledger command IDs and
git whitespace checks pass. Retained historical content remains byte-identical
to `04f0ccdee`. Logs/XML are under
`tmp/server-client-verification/prepared-visual-exchange-`, including focused,
regression, headless and build evidence.

Final self-check: the batch contracts, bounds, ownership, failure/reset policy,
cost and single-selection assumption are stated above; one exchange removes the
need for separate install/restore machinery. No new pointer-heavy frame loop or
profile-specific protocol was added. Large-area latency, actual GPU/Windows
runtime and normal-shell graphical acceptance remain unverified. The next required
step is the selected-body lifecycle retaining its source subscription, displaced
visuals and exact scene/publication pair, with cancel/invalidation cleanup before
session-cache teardown. Gate 2 and the complete plan remain open.

<a id="legacy-selected-body-preview-lifecycle--design-2026-11-04"></a>

## Selected body-preview lifecycle — design (2026-11-04)

**Tier 2 / Frame:** connect the verified body record decoder, paced acquisition,
scene builder and reversible area exchange. One explicit selected-Creature demand
must retain its interest while displayed and restore original visuals on cancel
or child invalidation. Stop before changing normal shell dispatch: its composition
must cancel this consumer when Appearance closes and before area/cache teardown.
Plan B is a visible failure without replacement; partial handoff or failed cleanup
requires connection reset. A stale restoration must never overwrite newer visuals.

**Patterns & Conventions Found:** `browser_appearance.cpp` already fences selected
records against area, information and rule generations, queues through two shared
record slots and publishes before applied. `browser_area_loading.cpp` advances one
model acquisition step per frame and retains diagnostics. `browser_area_presentation.cpp`
captures exact area/path/member identity; `nwn_body_assets.cpp`, `nwn_body_scene.cpp`
and ViewerSession exchange own the transform needed here. Reuse their batch APIs.
The record-capacity wait logic has two real consumers now; move the existing
Appearance predicate into BrowserViews instead of duplicating it.

**Architecture Decision / data:** add one scene-layer controller, independent of
native objects and UI widget types. Explicit begin receives the active resource,
selected Creature, installed body bindings and live metadata request IDs. Copy the
selection, source spatial row, metadata identities and binding/selection arrays.
The common case is one owner and two record selections; the protocol/decoder/
asset/scene/exchange transforms remain batch operations with count one. The
controller is a true singleton because one viewport has one active body demand.
ASSUMPTION: Appearance owns when to begin/cancel this demand; this controller
cannot infer an active workbench section without creating a UI-layer dependency.

**Component Design / batch contract:** `browser_body_preview.hpp/.cpp` owns phase,
request IDs, exact source identities, copied placement, acquisition staging and a
one-element displaced-scene array. No VM/native/resource-manager borrows survive a
call. Begin validates current selected area membership and both metadata parents
before cancelling the previous demand. Advance revalidates the same parents and
selection; waits for existing capacity; requests one setup/models batch; validates
complete reply; advances at most one existing model step; publishes assets before
synchronous building; places and exchanges visuals; then queues applied. Installed
frames retain only the original visual and subscription, not decoded asset graphs.
Reject unknown/stale/replaced metadata, owner/source/request mismatch, malformed
records, lease expiry, asset failures and publication changes. Failed acquisition
preserves originals; no automatic retry. Cancellation closes only the exact original
request/session. BrowserViews drains late acceptance/close; already queued resource
transfers may finish in the session cache.

Restoration uses the exact scene/publication pair, even after selection changes,
so it does not change the newly selected handle. If the whole scene or publication
has changed, discard the backup without restoring over its successor. Resource-
service replacement or disconnect with our old scene still installed clears that
scene instead of presenting stale resources. Restore originals before releasing
staging, and release all consumers before cache deletion. An exchange/acknowledgment
failure after mutation clears our scene and requires reset. Cleanup failure must
not clear a newer scene. Counter exhaustion follows the existing viewer guard.

**Cost / real platform:** Linux owner-thread C++ client and bounded GNS controls;
-j2 builds remain separate from tests. Loading costs the existing selected records,
asset dependency closure and one scene handoff; no whole-area transfer. Installed
frames inspect bounded view rows/metadata and current membership; no model lookup,
script execution or asset acquisition. The source identity helper still searches
area membership linearly, so large-area frame cost remains unmeasured. Memory is
owned bindings/IDs plus acquisition graph until installation and displaced render
instances while displayed. ModelInstance handles are required by the renderer;
no new pointer-heavy hot path or native game object is introduced.

**Simplification / Implementation Map:** add controller and focused lifecycle tests;
modify client/test CMake, the profile boundary guard, BrowserViews and Appearance's
capacity call. Reuse the shared record protocol and existing renderer; no new wire
kind, queue, worker, UI, whole-project copy or core-resource restructuring. Separate
requesting/acquiring phases are unnecessary: existing request/asset states determine
the next loading step. One release path handles explicit cancel and failures.

**Observed contract correction:** inspection of `install_browser_views` shows
that the two record slots are current/replacement, not independent consumers:
installation automatically closes the previous live record batch. Appearance and
its body preview are the first observed simultaneous consumers, invalidating the
2026-11-03 single-consumer assumption. Preserve the bounded two slots and default
replacement behavior for existing clients. Extend installation with an explicit
optional retained-record request span (at most one), validated as a distinct live
record interest with current parents and complete values. The body controller
retains that exact other live request on installation. This is client lifetime
policy only; no new wire message, subscription kind or profile-name switch. Add
retention and invalid-retention tests; an arbitrary/closing/wrong-kind request
cannot be retained. Existing replacement tests must still pass.

**Build Sequence / done:** implement capture/advance/restore/close, then encoded
receiver tests with actual session cache acquisition and bounded offscreen rendering.
Verify publish-before-applied, cancellation before/after receipt/installation, late
acceptance, stale generations, invalid replies, acquisition errors/timeouts, a
newer visual publication, root replacement, reconnect, queue-full cleanup and
unchanged native object count. Exercise two-slot contention with another live record
consumer. Run existing area/body/Appearance regressions, guard, ledger, formatting,
whitespace and retained-history checks. Evidence against the design is stale
restoration, premature applied, accidental closure of another consumer, resource
access before publication, repeat acquisition after install or native mutations.

<a id="legacy-selected-body-preview-lifecycle--implementation-and-evidence-2026-11-04"></a>

### Selected body-preview lifecycle — implementation and evidence (2026-11-04)

Implemented `BrowserBodyPreviews` in the existing scene library. An explicit
selected-Creature demand uses two ordinary setup/model selections in one request,
then the existing owned decoder, paced asset graph, publication and scene builder.
Placement comes from the accepted area snapshot. Installation exchanges visuals
before applied; installed frames retain the interest and displaced originals while
releasing acquisition staging. Cancel restores only the exact scene/publication,
keeps a changed selection, releases staging and closes only its original request.
Metadata/source failures and lease expiry retain diagnostics without retry;
post-handoff applied failure clears the affected scene and requires reset.

The observed simultaneous-consumer requirement is handled by explicitly retaining
one validated live record request at installation. The 215 browser contract
tests include ordinary replacement behavior, so preserving Appearance does not
silently change other consumers' replacement policy. Request capacity remains two
record slots and existing bounded controls; no server or wire layout changed.
Appearance and body now reuse the same capacity predicate.

Verification: **334 distinct tests passed, no skips**. The full browser executable
passed 215 tests (3.431 s), area/body/exchange plus new lifecycle checks passed 26
(12.725 s), the Appearance/body decoder regression run passed 58 (43.675 s), and
two additional acquisition/applied failure-boundary tests passed (1.579 s).
The headless presentation CTest passed 55 tests; repeated cases are counted once.
Software graphics used `LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=2`; timings are test
durations, not application frame-budget measurements.

Evidence covers actual encoded receiver traffic and module asset acquisition,
publication before synchronous loading, exchange before applied, no subsequent
acquisition in 100 installed advances, exact owner placement and unchanged native
object count. Cancellation before opening, during late acceptance, after receipt
and after installation preserves/restores the appropriate scene. Selection changes,
interest invalidation, metadata changes, malformed palette values, absent required
rigs, changed resource registry, reused reconnect request IDs, a successor visual
publication and whole-area replacement reject or clean up without overwriting a
successor or closing its requests. Two-slot contention preserves a second complete
live consumer. Full cleanup queues and foreign request ownership require reset.
Acquisition/applied leases restore originals; a corrupted staging generation at
the final applied barrier clears the scene and releases backups.

The first fixture runs caught invalid scalar extents and a request counter behind
the seeded metadata IDs; the fixture now uses the actual manifest contract and a
monotonic shared counter. The initial build overlapped an interface revision and
failed linking mixed signatures; the consistent rebuild passed. Its new null-
dereference warning was removed by explicitly checking the snapshot pointer.
Final builds passed without warnings. Builds used two jobs and never overlapped
tests. Formatting, whitespace, profile-display guard and the 129-command ledger
pass; retained history remains byte-identical to `04f0ccdee`. Evidence artifacts
are `tmp/server-client-verification/body-preview-lifecycle-*` logs/XML.

Final self-check: contracts, real input shapes, ownership, bounds, error/reset
policy and cost are stated above. The only revised assumption was the observed
need for two simultaneous record consumers; no speculative third slot or new
protocol family was added. Lifecycle composition is a viewport singleton over
existing batch transforms, not a separate singular decoder/renderer. Installed
membership checks still search the area's rows; large-area frame latency is
unmeasured. Allocation failure and actual GPU/Windows behavior were not tested.
Normal shell composition must now begin/cancel this demand with Appearance, cancel
it before unrelated visual handoffs or resource/cache teardown, and surface its
diagnostic through the existing UI. The publication fence deliberately refuses
stale restoration; it is not per-owner concurrent visual revision tracking.
Nested Item preview and full application dispatch/parity remain gate 2 work.
The complete plan remains open.

<a id="legacy-application-viewport-preparation-boundary--design-2026-11-04"></a>

## Application viewport preparation boundary — design (2026-11-04)

**Tier 2 continuation / Frame:** normal frame audit finds that Area rendering still
uses ObjectDocument/native activation. The prepared area entry point combines
loading/install and GPU draw recording, leaving no safe application boundary for
Appearance/body or other received workbench controllers. Split preparation and
drawing before composing those controllers into the normal frame. This is a
required integration step, not completion of the application route. The audit
also confirms that Classes/Variables orchestration and nested Item preview still
need composition; do not claim every workbench is ready merely because its
individual decoder exists. Preserve the current UI and existing native path.

**Patterns & Conventions Found:** `viewer_viewport.cpp:272` already mounts the
session resources, initializes one ViewerDevice/ViewerSession, advances the existing
area controller once and restores camera on installation. Its `draw` ticks and
records commands. `renderer_nwgfx.cpp:197` ends the Rml pass before invoking it;
`renderer.cpp` forwards through the existing selected backend. `rollnw_client_scene`
already links the viewport's core, prepared-area and viewer dependencies. Reuse
these implementations and library, rather than create another rendering layer.

**Architecture Decision / data:** one viewport per frame is a genuine singleton.
Inputs remain the owner-thread BrowserSession/Views, loading/presentation states,
monotonic timestamp and finite valid viewport rectangle. Preparation performs the
existing loading step and returns a frame-scoped ViewerSession borrow only when
an external area is installed. It records no draw commands and does not tick.
The application may then advance selected workbench consumers and exchange body
visuals. Drawing validates that the presentation still identifies this external
scene, reconciles source invalidation, then performs the existing tick/render.
It cannot acquire resources, open interests or install an area. The original
combined entry point invokes preparation and draw once, preserving existing use.

**Contracts / ownership:** returned pointers borrow the existing viewport-owned
ViewerSession; never retain them across viewport preparation, clear/shutdown,
project/resource replacement or a frame. Indices cannot replace this required
access to the existing renderer singleton; no pointer-heavy model loop is added.
Caller cancels workbench consumers before mount/cache teardown and performs all
visual changes before draw recording. Null context/commands, invalid rectangle,
missing presentation or replaced scene returns no borrow/false without native
fallback. A stale draw must not clear a successor/native scene. Invalidation of
our exact bound scene follows the existing reconciliation/cleanup path. Mount or
runtime failure keeps the existing reset-required behavior and diagnostic.

**Cost / platform:** Linux render-owner thread, bounded transport and existing GPU
idle boundaries. The transform adds no resource copy, model traversal, network
queue or draw pass. Existing load/scene/camera work happens once in preparation;
existing render work happens once in draw. Returning one borrowed pointer costs no
allocation. Draw adds a second reconciliation against the existing 20-slot view
array (linear request lookup, predictable live-scene checks), so invalidation
between consumer updates and drawing is observed. This is an ordering/correctness
change; no frame-time improvement is claimed. Keep -j2 builds separate from tests.
ASSUMPTION: the application invokes
preparation once per active viewport/frame; the API does not add a scheduler or
cache of arbitrary caller timestamps.

**Implementation Map / simplification:** extend ClientViewerViewport, ClientRenderer
and ClientRendererNwgfx with prepare/draw entry points and forwarders; keep combined
callers as wrappers over the same path. Move compilation of viewer_viewport.cpp
into the existing scene library so its actual implementation can be tested, without
moving code into the core resource library. Extend the existing area presentation
test fixture for the actual client viewport in the browser-scene executable,
staging shaders as the installed program does. Register its five offscreen checks
as a serial, timed CTest with two software-renderer threads. No callback
abstraction, second scene, new UI or protocol. Existing area
acquisition/placement/body exchange contracts remain unchanged.

**Build Sequence / done:** split the methods, expose the owner-thread borrow, then
verify with the actual ClientViewerViewport under bounded offscreen graphics.
Prepare a received area without draw commands, exchange a prepared visual through
its returned session, then record and submit the frame. Verify no native object
creation, current selection/camera, no second acquisition/acknowledgement during
draw, stale/root-replaced draw rejection and clear/shutdown. Check the combined
path uses the same steps. Run relevant area/body/native viewport regressions,
boundary guard, ledger, formatting and retained-history comparison. Evidence
against the design is recording before consumer installation, duplicate loading
work, native handle publication, clearing a successor scene, or resource use after
release. Actual normal-shell dispatch and GPU/Windows/large-area acceptance remain
subsequent required gates; this step must not be reported as those gates passing.
