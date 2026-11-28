> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-three-probe-result-and-draw-boundary-follow-up-2026-11-07"></a>

### Three-probe result and draw-boundary follow-up, 2026-11-07

**Correction, 2026-11-07:** the blank-pane interpretation below was incorrect;
see the [hash-verified artifact audit](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-selected-store-item-icons--artifact-correction-and-acceptance-2026-11-07).
The diagnostic history is retained; it does not establish a rendering failure.

The same instrumented executable exited 0 in all three sequential runs. Control
(`none`) and state-log-only rendered Stock 155; position-only rendered a blank
pane. State-only reported installed icon/source state. The control did not
reproduce, so reject a causal claim for the position query or logging. In
particular, a position query is neither demonstrated necessary nor sufficient.
Artifacts: `blank-preview-probe-{source.patch,binary.sha256,build.log}`,
`blank-preview-probes.log`, and `gui-blank-preview-{none,position,state}/`.

Next diagnostic transform reuses the existing Rml render-interface boundary:
cache geometry vertex bounds at compilation, then sample actual submitted draw
bounds, translation, texture and clip state every 120 frames. Inputs are the
already received vertex spans and backend state, not DOM position queries.
Temporary bounds cost one linear pass per compiled geometry and four floats per
geometry; sampled logging is linear in that frame's draw count. Linux software
Vulkan only, bounded sequential GUI processes as above. Remove both probes before
acceptance. The purpose is to distinguish missing/misplaced UI geometry from GPU
clip/draw failures; no architecture change or performance claim is justified yet.

<a id="legacy-desktop-freeze-during-diagnostic-session--2026-11-07"></a>

### Desktop freeze during diagnostic session — 2026-11-07

The user reported a whole-desktop freeze and manually restarted the machine.
Further GUI runs on the live desktop are suspended for this investigation; the
next available diagnostic path is the existing headless Rml render-interface test
harness. This does not pause or narrow the overall plan. Xvfb is not installed.

The draw-probe harness recorded normal client exit (0), with its last write at
07:18:49 PST. The prior boot's journal ends at 07:19:04 and the next boot begins
at 07:19:43. The client driver record confirms lavapipe loaded and no Radeon Vulkan
driver loaded **in the client**; that says nothing about the desktop compositor.
No coredump was recorded since 07:10. The available previous-boot kernel interval
contains suspend/resume and repeated `CHTTPClientThre` bus-lock trap reports, but
no recorded GPU reset, OOM kill or panic establishing the freeze's cause. Do not
attribute the freeze to or exclude the client based on this evidence. Persistent
firmware crash storage remains unreadable to the current user.

The final 24 screenshots are zero-byte files after restart, including all 20
settled captures. Reject this run as visual acceptance, despite the harness's
normal exit. Surviving draw samples at frames 3480 and 3600 submit icon, label,
status and panel geometry at the expected pane positions with full-window clips
and no transform/stencil. Without their pixels this does not prove successful
rendering or isolate the intermittent blank pane. All seven fixture hashes still
match the committed verification manifest; the session cache has no remaining
files. Both temporary probes are removed from source. No install/promotion or
renderer fix is being claimed.

Evidence: `tmp/server-client-verification/crash-20261107-evidence.json`, the three
`crash-20261107-prior-*.log` files, `blank-preview-draw-{source.patch,binary.sha256}`,
`blank-preview-draw.log`, and `gui-blank-preview-draw/client.log`. Preserve the
incomplete screenshots as evidence of the interrupted session. The restored normal
client builds successfully at `-j2` (`blank-preview-normal-restore-build.log`);
`git diff --check` and historical-suffix comparison pass. The blank-pane
and trusted-ancestor preview gates, installed-build restriction and full plan
remain open. No authored files or installed application were changed.

<a id="legacy-selected-store-item-icons--artifact-correction-and-acceptance-2026-11-07"></a>

## Selected Store Item icons — artifact correction and acceptance, 2026-11-07

**Corrected conclusion:** the earlier report of a blank Stock 155 preview was an
incorrect visual assessment. It is not an observed renderer regression. Reopening
`gui-store-icons-final/last-item-settled.png` shows the bow icon, `Inventory icon`
label and `This Item has no 3D model.` status. Its SHA-256 is
`19efe1eac2ab01cca477e4a0ae52d9f5f162ff4e13fc4e673bbe40bd57198834`, exactly matching
the original manifest. The original normal run, final normal run, and all three
none/position/state probe captures have this same complete-file hash. Thus the
reported differences between those runs were also incorrect. No position-query,
logging, lazy-layout or frame-order hypothesis is supported by those images.

**Reverification scope:** all **89** original artifact hashes match; all production
source hashes match the original verification manifest (only this plan changed).
The **20** stable-preview crop hashes match their original values and contain 509
colors, including the complete icon/text; the earlier description of them as
blank was wrong. Visually rechecked Stock 000, nested Inner container, Stock 155,
and Back restoring the final selected Store row. The normal-build captures and
original controller/DOM test results now establish this selected-icon gate.
Reparsed the actual three XML files: 33 + 33 + 19 = **85 distinct passing tests**,
with no failed/skipped cases. Their original timings and scope remain as recorded.
This is an audit of unchanged verified code/artifacts, not a new graphical run.

**Simplification and cleanup:** no production renderer change is needed. Removed
the unfinished headless draw-recording test draft when artifact inspection
contradicted its premise. Its first compile failed because Rml's Span has no
`front()`; no test ran and no passing result is claimed. The discarded patch and
build log remain as diagnostic artifacts. Both application probes were already
removed. No new test renderer, permanent probe or workaround remains in source.
The hardware freeze report remains real and unresolved; this correction does not
explain it. The interrupted November 7 GUI run's zero-byte screenshots remain
invalid evidence. Do not run further checks on the live desktop during this
investigation.

**Next gate:** trusted ancestor context and native preview parity for deeper grid
Items, followed by the remaining document/authoring/platform plan. The Store
fixture's deliberately missing models do not prove ancestor/mannequin parity.
Installed applications remain at `2730ba0cf`; no promotion or full-plan completion.
Audit record: `tmp/server-client-verification/store-icons-artifact-correction.json`.
Keep the older manifest unchanged so the corrected interpretation is auditable.
The restored test target builds successfully at `-j2`; the temporary draft left
no test-source changes. Historical-suffix and whitespace checks pass.

<a id="legacy-trusted-inventory-root-context--tier-2-implementation-design-2026-11-07"></a>

## Trusted inventory-root context — Tier 2 implementation design, 2026-11-07

**Frame / real data:** local Item preview searches the retained inventory parents
for a Creature and uses the existing profile mannequin policy. The current server
record context supplies only the direct parent: an armor Item inside a bag therefore
receives the bag, losing its owning Creature's appearance/colors. Existing admission
permits only Items as unbound intermediate owners; the outer owner is directly
bound in the Area. Thus one outer container handle is enough for the current
preview behavior; a general ancestor graph or nested VM array is unnecessary.
The real Store fixture has 156 selected stock Items and nested Item containers;
its root is a Store and must keep the profile's ordinary fallback mannequin.
The existing armor parity fixture covers humanoid/fixed Creature bodies, skin 13,
torso cloth override 37, robes and preview genders -1/0/1. No native source writes
or whole-inventory replication may be introduced.

**Patterns & conventions:** retain `ViewSubscription.inventory_members`' sorted
Item/parent rows and `inventory_parent` links (`view_subscriptions.hpp:49..61`).
The installed same-peer source already validates grants, source sequence, live
handles and decreasing subscription IDs before admission. Record capture is an
immediate owner-thread batch (`workspace_views.cpp:546`); profile sources group
<=16 selections and root VM arrays (`profile_displays.cpp:460`). Native policy
stays in `nwn1/item_preview.smalls` / `nwn1/creature.smalls`. All errors continue
through `ERRARE`/`require_with_context` and existing
atomic rejection paths. No new file or utility subsystem is required.

**Architecture decision / batch contract:** preserve the third producer argument
as the direct parent. Permit an optional fourth aligned `array!(object)` containing
the outermost host-admitted inventory owner (`container_root`). Two-argument
producers receive no context arrays; three-argument producers retain exactly their
current parent semantics; four-argument producers receive both. Arity is validated
as 2, 3 or 4 with exact parameter types and stored as a bounded context-parameter
count, not independent boolean flags. It remains server-local metadata: no wire
message, version, client parent ID, schema column or UI-layout payload changes.

For each selected record, the host follows the already admitted same-peer page
chain from its direct parent to a directly bound owner, using sorted membership
lookups. Interior nodes must be found in the next older installed source page;
missing membership, missing parents, non-decreasing/cyclic chains or an unbound
terminal owner reject before any provider runs. At most 32 peer interests bound
the walk. Directly bound selections retain invalid parent/root handles. Parent
and root spans are empty or exactly aligned with <=16 record selections; supplied
roots require aligned parents. Nonempty roots must be exact live handles distinct
from the selected object and require a parent; root may equal the direct parent.
Runtime validates handles, not ownership. The host owns that trust decision.

**Ownership / lifetime / cost:** Linux server owner-thread capture; full handles
are required server identities, not native lookup pointers. Only the existing
subscription's membership vectors are searched; traversal uses array indices and
borrows expire before capture returns. No added persistent membership table or
per-frame traversal. Worst-case cold request work is
O(R * D * (S + log M + log B)): R<=16 selections, D<=32 ancestors,
S<=32 subscriptions, M bounded by existing page membership and B the bound Area
object count. The visited-node scan is bounded by D<=S. A selection gains one 8-byte handle;
a four-argument provider adds one <=16-element VM object array. Existing grouped
batch arrays and scoped roots own all temporary values until copied into records.
Wire layout and client storage contracts remain unchanged; resolved values/model
counts may change with the corrected owner. No measured latency claim.

**Component design / implementation map:** extend `ProfileRecordSelection`,
producer signature validation/grouped invocation and runtime documentation;
extend workspace capture with the optional aligned root span. In subscription
admission, derive direct-parent/root batches from the selected installed source;
reuse existing invalidation and transitive close. Update core replication comments
and profile-package documentation. Extend the NWN preview producers/wrappers to
consume root context, falling back to the old direct parent when no root is
supplied by a trusted local caller. The profile alone chooses Creature/default
body and gender; no NWN type/appearance policy enters admission or the protocol.

**Build sequence / verification:** first prove generic root context with the
alternate-profile record fixture: mixed 2/3/4-argument grouping and GC, invalid
signatures/handles/shapes, root==parent, missing context, rejected batches
preserving old outputs and no provider calls. Then exercise installed multi-level
grid/Store sources, independent peers, wrong-source/cycle/missing-edge rejection,
ancestor close/grant/sequence changes, and two-peer GNS delivery without client
context IDs. Finally compare nested armor output and owned decoded visuals with
the existing local mannequin for Creature, Placeable, Store and placed-Item roots;
prove source serialization/object counts unchanged. Use `-j2`, bounded sequential
headless tests and the profile-boundary audit. No live-desktop or GPU runs during
the freeze investigation. Those graphical/platform gates remain explicitly open.

**Simplification / done / fallback:** the two known context handles remove a
full ancestry API, world ownership scan, new native component, receiver lookup,
persistent cache and nested arrays. Existing two/three-argument producers are the
common path and keep their allocation shape. Any accepted forged context,
NWN policy in C++, different native mannequin output, authored mutation, increased
wire data, or lost ancestor invalidation disproves the implementation. Keep the
current direct-parent behavior until the new contract passes; do not install or
promote incomplete parity. This design defines the next implementation; the full
plan and previously recorded platform/document/authoring work remain incomplete.

**Baseline evidence:** five existing parent-context native tests pass in 1.993 s
(`ancestor-context-native-baseline.{xml,log}`). The first attempted filter used
the main test binary and ran zero cases; it is not verification. The corrected
run uses `rollnw_workspace_targets_test` and covers grouped providers/GC, invalid
handles, aligned parent counts, peer installation and source invalidation, and
conflicting ownership. No desktop/GPU execution was used.

<a id="legacy-trusted-inventory-root-context--implementation-and-evidence-2026-11-07"></a>

## Trusted inventory-root context — implementation and evidence, 2026-11-07

**Implemented:** record providers may consume an optional fourth aligned object
array containing the outermost admitted container. The existing third argument
remains the direct parent; two/three-argument providers keep their previous
semantics. The server derives roots from the same peer's installed grid/Store
pages using full ObjectHandles and the existing subscription limit. Broken
membership, cyclic/non-decreasing links, wrong roots, invalid/stale handles and
misaligned batches reject before providers publish. Ancestor close, grants and
sequence changes retain their existing transitive invalidation. No context IDs,
new fields or new message versions cross the wire.

The NWN profile alone selects the owning Creature's mannequin or its existing
default. The mixed native comparison covers five outer-owner cases (humanoid
Creature, fixed-model Creature, Store, Placeable and placed Item), preview genders
-1/0/1, alternating robes and a material override. Record values and decoded
visuals match local mannequins, including skin/body/model choices. Serialization
of all five selected Items and five outer owners, object counts, mutation epochs
and existing mannequin visuals remain unchanged across capture. Missing Creature
body propsets reject without materializing them or replacing prior output.

**Final Linux headless verification:** 84 distinct passing GTest cases plus the
profile-boundary audit. XML files were parsed for completed cases, failures and
skips; focused/baseline repeats are not added to this count.

| Final cohort | Cases | Recorded test time | Evidence stem under `tmp/server-client-verification/` |
| --- | ---: | ---: | --- |
| Record/runtime and nested admission/invalidation | 51 | 12.289 s | `ancestor-context-contracts` |
| Native appearance parity and owned decoders | 28 | 6.972 s | `ancestor-context-appearance` |
| Generic two-client context and shared records | 4 | 1.167 s | `ancestor-context-transport-final` |
| NWN nested Item preview transport | 1 | 0.099 s | `ancestor-context-transport-preview` |
| Profile-boundary source audit | 1 | See CTest output | `ancestor-context-boundary` |

Each stem has `.xml`/`.log` evidence. `ancestor-context-verification.json` records
the final source/binary/evidence hashes. The five-owner mixed fixture transferred
7,859 / 7,859 / 7,667 encoded bytes for genders -1 / 0 / 1, respectively; framed
compressed sizes were 722 / 676 / 667 bytes. These are fixture observations, not
an area-opening benchmark or a general compression ratio.

All builds used `-j2`; builds/tests ran sequentially with bounded test timeouts.
Loopback transport required leaving the socket-restricted sandbox. Intermediate
build/test logs remain: the initial ObjectHandle brace-assignment compile error,
sandbox socket denial and Store test-fixture import/construction/text failures
are superseded by the final passing cohorts above. The broader build emitted
Taskflow/std::function null-dereference warnings in unchanged `preview_scene.cpp`;
this is not evidence explaining the desktop freeze.

**Simplification / final self-check:** the two context handles avoid a general
ancestor graph, native inventory scan, persistent cache and extra client data.
The batch contract, lifetime, bounds and cold-request cost are documented above;
the implementation uses subscription indices and existing scoped VM roots.
Two/three-argument compatibility, alternate-profile independence, atomic failure,
mixed-root alignment/GC, Store/grid ancestry, independent clients and source
immutability are verified. No performance improvement is claimed. The retained
requirements/evidence suffix remains byte-identical to `04f0ccdee`.

This closes the headless ownership-context/native-parity slice only. No live GUI,
GPU or Windows runtime check was performed, and nothing was installed/promoted.
The desktop-freeze cause and graphical ancestor parity remain open. Installed
applications remain at `2730ba0cf`; the full plan remains active and incomplete.

<a id="legacy-exact-legacy-area-source-batches--tier-1-design-2026-11-07"></a>

## Exact legacy area source batches — Tier 1 design, 2026-11-07

**Frame:** the next legacy-area projection prerequisite is exact source acquisition.
CAF roots already load exact catalog rows on the server; legacy ARE tabs still
use the client document route. That route collects GIT/GIC companions by ResRef
across the whole catalog (`tools/client/browser_commands.cpp:230`), which loses
folder identity. This step prepares bounded source batches and uses that same
path for current CAF loading. It does not advertise or enable legacy projection;
GFF ownership preflight remains the next gate before changing the client route.

**Patterns & Conventions Found:** `browser_catalog.cpp:257` already supplies
atomic exact-source reads, bounded to four files and 16 MiB, with source size/mtime
validation (`source_bytes`, line 153). `catalog_areas.cpp:65` stages missing roots
and publishes handles only after validation. `ObjectManager.cpp:312` requires
ARE and GIT, permits absent GIC, and resolves all through the resource manager;
that ResRef lookup cannot preserve duplicate catalog paths. Use existing batch
reads, `ERRARE`/`error_with_context`, owned strings, dense row IDs, existing test
fixtures and clang-format. No new dependency, module, wire type or profile rule.

**Real data / platform:** Linux owner-thread cold requests; the immutable catalog
has <=100,000 rows, and a request has <=4 area IDs. The repository's `test_area`
fixture contains ARE 46,702 bytes (257 structs), GIT 66,429 (195), and GIC 1,496
(11), total 114,627 bytes. CAF is the current common served format; production
legacy companion distributions have not been measured. Catalog identity/metadata
stay stable for an incarnation; filesystem sources may change and then reject.
ASSUMPTION: legacy companion files share the selected ARE's exact logical parent
and stem — affects companion matching; this matches the flat archive and sibling
filesystem loader convention. Matching does not truncate names to ResRef or fold
case: paths remain exact catalog identities. An ARE/GIT/GIC extension may vary in
case, but its ResourceType must agree; duplicate candidates reject.

**Architecture Decision / transform contract:** add `read_catalog_area_sources`
to the existing browser catalog module. Input is <=4 distinct area IDs and an
aligned output span. Each output owns three aligned source IDs and three byte strings: [CAF or ARE, GIT, optional GIC]. CAF uses only slot 0;
absent GIC has ID 0 and empty bytes. Accept CAF/json or ARE/gff only. For ARE,
scan the immutable catalog for same-parent, same-stem GIT/GIC rows. Require one
GIT, at most one GIC, and gff format for each present companion. Validate all
IDs, types, path/type consistency, companion ambiguity and aggregate declared
bytes before any I/O. Then reuse `read_catalog_resources` in batches of <=4,
with one 16 MiB aggregate bound across up to twelve files. Publish the complete
aligned outputs only after every file passes existing source validation. Missing,
changed, ambiguous, malformed, synthetic or oversized sources fail with area/path
breadcrumbs; existing output remains untouched. No native objects or source files
are created or modified by this transform. It borrows the catalog/container only
for the call and owns returned bytes independently of them.

**Component Design / Implementation Map:** extend `browser_catalog.hpp/.cpp` with
the bounded source row and batch reader; name the existing 16 MiB read bound once
and reuse it. Update `catalog_areas.cpp` to consume slot 0 for CAF (the existing
CAF-only admission remains). Extend `tests/server_catalog_areas.cpp` with real GFF
source batches, folder isolation, optional/missing/wrong-format/duplicate/stale
companions, mixed CAF/ARE, four areas (>4 files), empty and invalid batches,
aggregate limits and output preservation. Keep all profile-specific GFF ownership
labels/equipment/store validation outside the wire and defer their integration
until the next design gate is complete.

**Cost / access:** cold server work O(A*N + B), A<=4 selected areas, N<=100,000
catalog rows, B<=16 MiB source bytes. CAF has no companion scan. Rows are scanned
linearly with predictable type filtering; at most twelve IDs/strings are staged.
Owning strings move into outputs; no permanent index, cache, native-pointer table,
thread, async state or per-frame work is added. Existing archive-key pointers are
required by the Container API and do not escape its existing lifetime contract.
No latency improvement is claimed; source bytes and regression timings will be
recorded. The client receives nothing new in this prerequisite.

**Simplification:** reuse the existing exact reader and shared byte limit; batch
four single-source CAFs and up to twelve legacy files through the same four-file
read path. Do not copy a project, introduce another loader, change resource
precedence, build a global companion index or enable unsupported parsing. A
bounded scan on selection is sufficient absent contrary measurements.

**Build Sequence / Define Done:** implement binding/read staging, integrate CAF,
then run headless source and existing CAF-loading/browser regressions at -j2 with
bounded test invocations. Success requires exact real fixture bytes, no mixing
of folders or partial publication, aggregate rejection before reads, unchanged
CAF ownership behavior, and no native allocation in source-only tests. Preserve
the historical plan suffix and command ledger. GUI/GPU, legacy runtime graph
parity, legacy transport/client routing, and Windows remain explicitly unverified.
If native GFF can silently omit or recursively allocate unchecked descendants,
that prevents enabling projection even when source acquisition passes.

<a id="legacy-exact-legacy-area-source-batches--implementation-and-evidence-2026-11-07"></a>

## Exact legacy area source batches — implementation and evidence, 2026-11-07

**Implemented:** the catalog now resolves <=4 selected CAF/ARE roots into owned
source groups. ARE requires its exact sibling GIT and accepts an optional sibling
GIC; resource-name collisions in other folders/cases do not select companions.
All companion metadata and the aggregate 16 MiB bound are checked before any
read. Up to twelve files use the existing four-file exact reader, including its
size/mtime checks; only a complete batch replaces output. Source diagnostics
include the logical path and relevant size/limit. Current CAF loading uses the
same acquisition path and retains its existing object preflight/rollback.

**Headless evidence:** 99 tests pass, zero skipped/disabled: 14 `CatalogAreaLoading`
checks (six existing, eight new; 0.363 s GoogleTest aggregate), plus 85 existing
`ServerBrowser`, `ServerBrowserProtocol` and `BrowserViewsTest` checks (0.150 s).
The four-area fixture reads twelve exact files totaling 458,508 bytes without
allocating native objects. A real `test_module.mod` archive returns the same
ARE/GIT/GIC bytes as the loose fixtures, and output remains valid after releasing
the archive. Two 8 MiB source files succeed at the exact aggregate bound; one
additional declared byte rejects. Missing/ambiguous/wrong-format/wrong-type
companions, wrong catalog IDs, changed mtime/size, invalid batch shapes and paths
reject without replacing prior output. Failure in the second read group does not
publish the first group. Metadata bounds reject before touching an unavailable
first file. Existing CAF lifecycle, dropped-child rollback and native object
accounting checks pass. These are correctness/timing observations, not a latency
improvement claim or GFF semantic-validation evidence.

Both test targets and `rollnw-server`/`rollnw-client` build at `-j2`. The initial
build exposed one signedness warning in the new extension/type comparison; it
was corrected before testing. The final test and application build logs contain
no warnings or errors. Formatting and whitespace checks pass. The retained
historical suffix remains byte-identical to `04f0ccdee` (SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`), including the
129-command ledger. Source/binary/artifact hashes are recorded in
`tmp/server-client-verification/legacy-area-sources-verification.json`; logs/XML
use that directory's `legacy-area-sources*` prefix.

**Simplification / self-check:** one existing catalog module, one shared byte
bound, fixed arrays and move-only publication; no new dependency, persistent
index, wire format, async producer, native object allocation or profile-specific
ownership policy. The internal per-row stem decoder serves the one public batch
path. Source-only output is deliberately distinct from native-load admission.
Framing, observed data, unknown distributions, bounds, ownership, cost and done
criteria are recorded above; all stated source-acquisition checks passed.

**Next gate / remaining failures:** source acquisition does not make legacy
projection safe. `Area.cpp` can skip failed placed objects; profile inventory
imports can skip children, equipment imports can overwrite duplicate slots, and
store imports can accept duplicate bucket IDs. GFF's current parser validates
physical table extents but does not preflight recursive ownership. Before enabling
legacy projection, define and implement bounded pre-allocation ownership/depth
validation plus post-load source/native ownership fidelity, with format-specific
labels and policies at the existing profile serialization boundary. Account for
all companions in resident-area budgets. Then negotiate support explicitly and
route ARE tabs through the existing projected scene/workbench controllers,
removing the legacy authored-document fallback. Require native parity, rollback,
malformed/cyclic/deep sources and independent client transport tests before that
gate closes. No claim of runtime legacy projection or reduced client transfer is
made by this prerequisite.

No GUI/GPU run, installation, promotion or source-project modification occurred.
The November 7 desktop-freeze cause remains unknown; live-desktop validation stays
paused. Ancestor graphical parity, legacy rendering, Windows and the remainder
of the full server-client plan remain open. Installed applications stay at
`2730ba0cf`; this is a source checkpoint only.

<a id="legacy-legacy-gff-ownership-admission--tier-2-design-2026-11-07"></a>

## Legacy GFF ownership admission — Tier 2 design, 2026-11-07

**Frame / Patterns & Conventions Found:** exact source acquisition is now verified,
but calling the legacy loader directly cannot prove complete ownership. The ARE
loader (`objects/Area.cpp:301`) logs and drops failed children; NWN inventory and
equipment imports can drop or overwrite entries, and store import does not reject
repeated bucket IDs. The existing native JSON graph checker cannot inspect GFF
without first loading it, which is too late to bound recursion and allocation.
Reuse GFF, AreaTile deserialization, profile slot conversion, object component
access, exact catalog sources, RAII cleanup and contextual errors. No serializer
rewrite, protocol policy or new UI. This is the next admission gate; transport
capability/client routing follow only after it passes.

**Real data:** test_area's ARE has 257 structs/2,602 fields and a 16x16 tile grid;
GIT has 195 structs/3,229 fields; GIC has 11 structs/19 fields. GFF lists reference
struct-table indices, which may be cyclic or reused in malformed input. Object
ownership is nine ordered placed collections, nested inline Item inventories,
Creature equipment slots, and five Store buckets. A source graph is immutable
within the read/load call; native ObjectHandles exist only after allocation.
ASSUMPTION: this fixture is representative of legal legacy ownership shape, not
production volume — affects test coverage; no legacy production latency claim.

**Architecture Decision / Component Design:** add a cold NWN legacy-format adapter
`profiles/nwn1/area_gff_ownership.hpp/.cpp`. Its batch input borrows parsed ARE/GIT
and optional GIC for the call. Output owns breadth-first rows of type, ResRef,
parent index, collection/index, inventory coordinates and infinite flag, plus
validated tile dimensions. Profile collection tags remain private to this format
contract; they are never serialized onto the wire. Caller supplies the existing
object/depth/placed/tile/complexity bounds. Preflight validates GFF type/version,
physical struct/field/list references, and bounds table/edge work before following
ownership. Reject invalid references, shared/cyclic owned structs, reference-only
items, duplicate/unknown equipment slots and Store buckets, invalid coordinates,
missing identities, excessive depth/counts, invalid tile counts/tiles. GIC is
optional, but present invalid GIC rejects. Missing ordinary empty placed/inventory
lists are permitted as the loader permits them; present wrong-type lists reject.

A second batch transform compares these owned expected layouts with live loaded
Areas: exact type/ResRef, collections, indices, coordinates, store flags, counts
and live unique handles. It uses existing object/component access and rejects
missing/extra/reordered children or shared ownership. No expected row contains
native pointers or handles. Native pointer borrows are unavoidable at the existing
Area/component API boundary, confined to this cold validation call; parent links
and all source identity/ownership bookkeeping use dense indices. Layout borrows
and native graphs remain unchanged for the call. Outputs publish atomically.

**Implementation Map / Data Flow:** add the profile adapter and its library build
entry; expose the GffStruct's existing table index via a small read-only accessor
in Gff.hpp/.cpp (not a new parser or network dependency). Extend catalog_areas to
parse all CAF or legacy groups, preflight all sources before any object allocation,
account all companions in resident budgets, then deserialize/instantiate/check
and publish handles with the existing rollback. Keep unsupported client routing
and capability advertisement unchanged until their own integration tests pass.
Add headless source-layout/native parity, malformed tables/ownership, deep/large
inputs, mixed CAF/legacy rollback and optional GIC tests in the existing catalog
area target. Profile-specific GFF labels/slot/store rules stay in the adapter;
core server code handles only batches, source formats, limits and lifetimes.

**Cost / platform / simplification:** Linux owner thread, bounded cold area-open
work. Linear table scans and breadth-first source/native passes; field lookup uses
the existing bounded GFF accessor. Temporary vectors scale with admitted source
structs and owned objects, not world history. Avoid a persistent identity registry,
recursive traversal, full-document client replication or round-trip serialization
for validation. Reuse existing loader and cleanup after preflight; do not build a
second deserializer. Profile layouts are released after comparison. No per-frame
cost or measured latency improvement is claimed. Exact runtime/memory evidence
will be recorded, with production latency remaining unverified.

**Build Sequence / Critical Details / Define Done:** implement the format adapter
and prove rejection before native allocation; integrate mixed-format host loading
with all-or-nothing rollback and accounting; compare the real legacy fixture with
ordinary local load, including comments/tiles and descendant ownership. Run bounded
headless regressions at -j2, no overlapping builds/tests. Any dropped/extra child,
unchecked recursive ownership, leaked object on failure, false acceptance of
malformed tables, or profile-specific wire field disproves admission correctness.
GUI/GPU and Windows checks remain open after the reported desktop freeze; no live
desktop testing, source-project writes, installation or promotion in this gate.

<a id="legacy-legacy-metadata-reuse--admission-refinement-before-exposure"></a>

### Legacy metadata reuse — admission refinement before exposure

Code review found an additional bound needed before exposing this route: GFF
structs can reuse field indices, list fields can share non-object structs, and
variable-length fields can reuse encoded payload offsets. Counting unique tables
alone does not bound the repeated work performed by the existing native property
importers. Inspection of all three real test_area files found zero reused field
indices or struct references. ASSUMPTION: ordinary NWN area writers emit these
metadata trees without shared fields/structs — affects legacy admission; sharing
will reject explicitly rather than permit unbounded expansion.

Extend the same preflight to reject shared field/struct ownership, including
non-object metadata, and validate/charge each referenced variable-length payload.
Expose only a read-only GFF field-data span alongside the table-index accessor;
no parser rewrite or server dependency enters GFF. Bound aggregate encoded payload
visits to 16 MiB, independently of the 1,048,576 table/edge/locstring-entry work
limit, and validate locstring inner spans against their declared payload. This
allows normal files up to the existing 16 MiB source batch; aliased payloads pay
for each use. Character-set conversion can expand text beyond this encoded-byte
bound; this is not a claim of a 16 MiB native heap limit. Scalars stay with the
existing readers; this gate proves bounded file structure/ownership, not full
property semantic fidelity. Tests must cover metadata aliases, malformed payload
spans and repeated payload charging without loading native objects. All real
fixtures must continue passing. This review refines the admission design before
any client route or capability change, not a new milestone.

<a id="legacy-legacy-gff-ownership-admission--implementation-and-evidence-2026-11-07"></a>

## Legacy GFF ownership admission — implementation and evidence, 2026-11-07

**Implemented:** exact ARE/GIT/optional GIC groups now load on the server through
`load_catalog_areas`. All missing roots are parsed and preflighted before native
allocation; resident source accounting includes every companion. Mixed CAF/legacy
requests preserve input order and publish handles only after the whole batch
succeeds. Native failures destroy all newly allocated descendants/earlier batch
roots while retaining existing roots. Missing optional GIC no longer logs invalid
GFF-struct errors; present malformed GIC rejects with its parser reason.

The NWN legacy adapter owns format labels, equipment-slot and Store-bucket policy.
It rejects malformed table/field/list references, repeated fields or shared/cyclic
struct ownership (including non-object metadata), invalid payload and localized
string spans, excessive table/edge work, repeated-payload expansion, invalid tile
counts/tiles, missing object identities, reference-only children, duplicate slots
or buckets, invalid inventory coordinates and excessive object depth/counts.
Host limits remain <=4 selected Areas, <=16 MiB newly read, <=64 resident roots,
<=64 MiB resident source bytes and <=100,000 owned objects. GFF preflight separately
caps 1,048,576 table/edge/localized-entry visits and 16 MiB encoded payload visits
across the batch, including repeated payload offsets. Errors carry the selected
logical path, source index/type and relevant counts/remaining budgets.

After loading, the adapter compares complete ownership against its expected rows:
full live ObjectHandles, type/ResRef, parent/collection/index, coordinates, store
flags and counts. Native handles remain runtime identity. File-table indices are
preflight coordinates only. Expected layouts own their values and expire after
comparison; no metadata layout or NWN-specific ownership tag enters the wire.
GFF gained only read-only struct-index and validated field-data-span accessors;
its parser/deserializer architecture was not replaced. This is structural and
ownership admission, not a proof of every legacy property's semantic fidelity or
a native-heap memory ceiling.

**Final headless evidence:** 132 checks pass, zero failures/disabled/skipped in the
selected final cohorts: 41 catalog/graph/projection checks (1.393 s GoogleTest
aggregate), 85 browser/protocol/lifecycle checks (0.149 s), five GNS loopback checks
(0.415 s), and the existing profile/display-boundary audit. The optional large CAF
corpus test was excluded from the final filter and remains unverified by this run;
it was skipped in the initial exploratory run. This is not full-suite or GUI proof.

The real test_area layout contains 102 owned objects, with 32 bytes of expected
layout payload per row (3,264 bytes before vector capacity/temporary tables).
Its ARE/GIT/GIC encoded payload visits total 7,891 bytes. Preflight also accepts
`transforms.mod` and `DockerDemo.mod`, each with seven owned objects. All three
fixtures satisfy the explicit metadata-tree constraint. Compatibility with legacy
writers that deliberately share field/struct records remains unverified; those
inputs reject explicitly rather than expanding without a bound.

The new two-peer GNS test opens the same legacy root independently. Each peer
receives the existing AreaViewSnapshot with 256 tiles and ten placed objects;
102 native owned objects remain on the server. Both receive the same full Area
handle, install independently, and the root/descendants persist until the last
peer closes, then return native allocation count to baseline. This directly
exercises host admission; normal client ARE routing/capability negotiation is not
yet enabled. Existing CAF open/discovery/stale-source/disconnect and independent
client installation regressions also pass.

**Failures retained and corrected:** initial tests incorrectly assumed the real
Creature had equipped Items; the handle-forgery check now uses actual Store stock.
A cycle fixture initially failed coordinates first, then a coordinate test targeted
an unused placed-item coordinate; both fixtures were corrected to exercise the
intended ownership edge. The initial loopback cohort failed only obsolete numeric
expectations for retired capability bit 128. Those two assertions now express the
existing advertised capabilities by name; production capability behavior did not
change. Initial/final logs and XML remain available rather than overwriting failed
evidence. An initial bounds-analysis warning and test narrowing warning were fixed.

Both applications and all three affected test targets build at `-j2`. A broad
header rebuild emitted six warnings from unchanged vendored Taskflow code included
by the preview renderer; the changed code's final review build is warning-free.
No graphics ran. Formatting/whitespace checks pass; the historical suffix and
129-command ledger remain byte-identical to `04f0ccdee`, SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
Final source/binary/evidence hashes are in
`tmp/server-client-verification/legacy-area-ownership-verification.json`.
Final cohorts use `legacy-area-ownership-validated`, `-browser`, `-transport-final`
and `-boundary` log/XML stems in that directory.

**Simplification / final self-check:** one format-specific bounded preflight and
one native comparison extend the existing loader; no alternate editor, transport,
serializer, persistent registry, project copy or resource-manager protocol was
introduced. Public transforms use aligned batches; private per-row decoders serve
those batch paths. The design records data, ranges, ownership, lifetime, cold
linear access, pointer-borrow justification, work removed and unresolved assumptions.
All current admission done-criteria pass; production legacy latency and peak native
memory were not measured and no performance improvement is claimed.

**Next gate:** explicitly negotiate legacy projection support, route ARE tabs
through the existing projected scene/workbench controllers, and remove their
whole-authored-document fallback. Verify client cancellation/replacement/assets,
property/name parity and no authored-area download before exposing that path.
Malformed scalar/property behavior beyond structural/ownership validation is not
certified by this gate. Native graphical parity, ancestor previews, the desktop
freeze investigation, Windows and the remainder of the full server-client plan
remain open. Live-desktop GUI/GPU runs stay paused. No installation/promotion or
source-project write occurred; installed applications remain at `2730ba0cf`.

<a id="legacy-legacy-area-client-projection--tier-2-design-2026-11-07"></a>

## Legacy Area client projection — Tier 2 design, 2026-11-07

**Frame / Patterns & Conventions Found:** server admission now passes, but
`browser_commands.cpp:214` projects CAF only and separately requests ARE/GIT/GIC;
loading, presentation, normal render routing and workbench release repeat the CAF
restriction. Extend those existing transitions, not a second client implementation.
Reuse browser v1's exact-version decoder (`browser_protocol.cpp:30`), existing
read grants, bounded area snapshot transfer, asset acquisition, prepared viewer,
full server-handle selection, Details and close/cancel barriers. The normal local
loader remains for filesystem/non-server workflows, never a remote-area fallback.

**Real data / platform:** Linux owner-thread controllers, GNS paced transfers,
existing renderer resource lifetimes. Real legacy test_area has 256 tiles, ten
placed objects and 102 native owned objects; its 114,627-byte authored source bundle
is server-only. Client catalog rows are immutable dense IDs, type/format/logical
path/name; requests change on selection, not every frame. The common successful
case is one selected area and its display assets. At most two Area interests allow
one replacement. Input limits and malformed-source rejection remain the verified
server admission limits. ASSUMPTION: coordinated upgrades are acceptable for this
unreleased browser contract — affects compatibility; no old-version fallback.

**Architecture Decision / contracts:** advance the exact browser envelope to v2.
In v2, `read_area_views` admits CAF/json and ARE/gff through the same catalog-ID
request and unchanged AreaViewSnapshot. No new format permission bit, wire object
type or profile schema. Both peers must use v2; v1/unknown versions reject before
catalog/view mutation. The client diagnostic states its required browser version.
Existing capability discovery still grants or refuses display and toolset views;
format support does not itself grant object access. Full ObjectHandles remain the
only live identities. NWN parsing/ownership policy stays on the server profile
adapter; received scene/inspection code does not decode legacy document bytes.

**Component Design / Implementation Map:** change browser_protocol.hpp version
and stale capability comments; use named existing display flags at host discovery.
Update browser_views.cpp and browser_area_loading/presentation.cpp to validate
both supported type/format pairs. Route every read-only Area tab and its workbench
selection through the existing browser consumer in client_application_browser.cpp
and client_application_release.cpp. The same review found CAF-only placed-list
markup/click checks in workspace_view.cpp and object_workbench_view.cpp; both must
use received rows for every read-only Area, including local-handle collisions.
Change browser_commands.cpp so area selection
opens the normal tab immediately and requests no authored files; remove the legacy
companion-collection/document branch. Correct browser_session's tree comment.
Adjust connection failure text and browser_views.hpp contract. Add meaningful
protocol/version, legacy receive/cancel/replacement, prepared headless
presentation/selection, real host tab and two-client tests in existing targets.

**Data Flow / lifetime / errors:** ready immutable catalog -> explicit area tab ->
discovery and bounded area request -> complete validated snapshot -> existing
asset batches -> prepared scene handoff -> applied acknowledgment -> selected
information. The existing old consumer remains until handoff; cancellation and
session/generation changes release resources before cache cleanup. Unsupported
formats, absent capabilities and incompatible versions fail visibly without
native client allocation or authored document acquisition. The root controls are
true singletons (one connection and selected viewport); underlying decoders,
transfers/assets and snapshot transforms retain their batch paths. Existing cold
native/renderer pointer borrows stay confined to their unchanged interfaces.

**Cost / simplification:** two constant type/format comparisons at cold open and
installation boundaries; no new per-object/frame work or persistent state. The
browser version changes once per coordinated release. Remove companion scans,
authored-area acquisition, local deserialization and format-specific render
routing. Assets remain demand-driven through the existing precedence-aware cache.
Do not add format negotiation tables, another transport or more capability bits.
Network byte savings and real legacy load latency are not yet measured; no speed
claim. Existing asset/model/render costs remain and graphical parity is unverified.

**Build Sequence / Define Done / verification:** implement versioned routing and
remove the fallback; verify v1/unknown rejection, unsupported row/capability errors,
no authored-area bytes/native replicas, full-handle selection, property/name
presentation, replacement/cancellation/disconnect and independent two-client pins.
Use bounded sequential headless runs and -j2 builds, no concurrent build/test or
live graphics. Real host tests must assert ARE/GIT/GIC remain absent from cache.
Reuse the existing headless scene harness (no graphics device); DOM/native checks
cannot prove rendered parity. A legacy document request, local handle resolution,
missing cleanup, old-version silent acceptance or format policy in the snapshot
invalidates the design. Preserve graphical/Windows and full-plan gates as open;
no installation/promotion, source-project writes or editing enablement.

<a id="legacy-legacy-area-client-projection--implementation-and-evidence-2026-11-07"></a>

## Legacy Area client projection — implementation and evidence, 2026-11-07

**Implemented:** CAF/json and ARE/gff now use the same explicit catalog-ID open,
bounded area transfer, asset loader, prepared scene and read-only workbench.
Normal area tabs open immediately without requesting authored ARE/GIT/GIC or CAF
files. Removed legacy companion scanning and the local document-loading fallback.
The normal renderer, pointer release, placed-list markup and click capture now
route every read-only Area through received state. Stale rows cannot fall back to
a colliding local Area. Native local editing paths remain separate and unchanged.

Browser envelope v2 gives `read_area_views` this complete two-format meaning;
there is no additional capability bit or source-format field in snapshots.
Handshake/dependency, interest and compressed snapshot contracts are unchanged.
Strict decoder tests reject v1 and unknown versions for readiness, capabilities
and area opens. The client failure text states the required browser version.
Deployment requires matching v2 client/server builds; no silent old-host fallback.
Existing profile display availability and object grants still control admission.
No NWN equipment/property schema was added to the transport or consumer.

**Verification:** 188 distinct checks pass in the final selected Linux cohorts,
zero failures/disabled/skipped: 88 browser/protocol/lifecycle tests (0.156 s),
57 prepared-scene/selection/loading tests without a graphics device (0.292 s),
19 Rml DOM/workbench tests with NullRenderInterface (7.863 s), 11 GNS catalog-view
tests (1.145 s), 12 actual child-server/endpoint lifecycle tests (26.640 s), and the
existing profile/display-boundary audit. Builds of both applications and the four
affected test binaries pass at -j2; their three build logs contain no warnings or
errors. Runs were sequential and bounded at 60 seconds, with headless loopback
outside the sandbox and actual-host client cache under /tmp. No graphics ran.

The real legacy test_area's 256 tiles and ten placed objects transfer in **897
compressed snapshot payload bytes per client**. Its 114,627-byte ARE/GIT/GIC bundle
and all 102 owned native objects stay on the server. This measurement excludes
catalog/control traffic, display assets and subsequent inspections; it is not a
whole-session transfer figure or an opening-latency benchmark. The actual
BrowserConnection test independently receives/installs the same full Area handle
in two session caches, receives read-only Details with `test_area`, leaves every
legacy document unrequested/unwritten, and retains the root until the last close.

The normal backend test opens/reopens a real archived DockerDemo Area immediately,
keeps the tab's native document handle empty, and leaves ARE/GIT/GIC cache files,
received-byte counters and local object counts unchanged. The host cohort
also covers child-server readiness, minimap-independent selection,
cancellation/reconnect and owned shutdown versus attached-server survival.
These host checks do not render the Area. The separate headless prepared-scene
fixture deliberately uses unreadable authored document contents: legacy loading,
server-handle selection, Details, replacement, cancellation and disconnect work
without reading them or allocating local native replicas. The placed-row DOM
regression runs for both `.caf.json` and `.are`, retaining focus/scroll through
name updates, rejecting unpressed releases and preventing stale/local-handle
fallback. Existing external workbench mutation rejection remains verified.

**Failure evidence retained:** the initial broader transport cohort passed ten
checks and failed only the module-discovery assertion's obsolete numeric mask
3327 (it included retired bit 128; actual 3199). Confirmed the assertion existed at
the base checkpoint. Replaced it with named expected area capabilities plus
`read_module_views`; no production grants changed. The complete final 11-test
cohort passes. The initial/final XML and logs remain separate.

**Simplification / self-check:** removed the format-specific acquisition and UI
branches; reused existing singleton connection/viewport transitions over bounded
batch protocols. No extra persistent state, compatibility transport, schema,
resource library protocol or editor was introduced. The design records inputs,
limits, lifetime, cold access, cost, assumptions and pointer-borrow scope. Formatting
and whitespace checks pass. The retained requirements/history and 129-command
ledger remain byte-identical to `04f0ccdee` with SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
All source/binary/artifact hashes and cohort counts are recorded in
`tmp/server-client-verification/legacy-area-client-verification.json`; logs/XML
use the `legacy-area-client-` prefix, with `transport-final` as final transport
evidence. No source project or installed application was changed.

**Remaining:** legacy real-module asset/presentation parity and production-size
measurements, ancestor previews, remaining nested Item sections and other document
routes, hardware GPU/Windows and the full editing/design stages remain open.
Headless fixtures prove controller/ownership behavior, not graphical composition
of real legacy models/textures. Live-desktop GUI/GPU testing remains suspended;
the desktop freeze's cause is unknown. Installed applications remain `2730ba0cf`.
This checkpoint completes versioned legacy client routing with headless evidence,
not full gate 2 acceptance or the entire plan; authoring is still disabled.

<a id="legacy-real-legacy-area-asset-acquisition--tier-2-verification-design-2026-11-07"></a>

## Real legacy Area asset acquisition — Tier 2 verification design, 2026-11-07

Patterns & Conventions Found / frame
- `tests/server_browser_probe.cpp` and `server_browser_processes.py` already run
  independent real clients against the actual host, hash source resources and
  check restart/cache cleanup. The probe still acquires authored documents.
  Extend this existing tool with explicit `--area <catalog-path>` demands;
  retain its ordinary resource checks. No new server/client subsystem.
- Reuse BrowserConnection/Views, NwnAreaAssets, bounded asset location/reads and
  publication. `nwn_area_assets.hpp` explicitly guarantees no GPU during advance;
  the model source graph already owns decoded names and index-based edges.
  Existing headless scene tests prove controller behavior, not real asset closure.

Data / platform / scope
- Inputs: endpoint, installed assets, stdlib, private cache root and selected
  catalog paths only. Source project/archive paths belong solely to the host.
  DockerDemo/transforms are small repository legacy archives; the installed
  Awakening CEP23 archive is 48,973,071 bytes and supplies the dependency-heavy
  case. Actual selected asset volumes are unknown until measured.
- Output: an owned JSON evidence report with source/installed asset counts,
  downloaded bytes, model/texture closure, timing and optional-fallback counts,
  plus source hashes and process cleanup results. Catalog and acquired
  source remain immutable within each test; connection/restart identities vary.
- Linux owner-thread CPU preparation, finite memory and existing GNS queues.
  No graphics device or live-desktop test. Run clients sequentially against the
  same server to bound simultaneous full resource registries; separate transport
  tests already prove simultaneous peer pins/installations. This changes the
  process harness's evidence to independent rather than simultaneous clients.
  ASSUMPTION: ordinary installed game resources complete these modules' display
  closure — affects expected outcome, not permission to invent missing assets.

Architecture Decision / components / flow
- Add optional area-probe compilation when the existing rollnw_client_nwn target
  is present; keep core-only builds functional with an explicit unavailable
  diagnostic. No new render target/dependency in the resource library.
- One probe connection: startup/dependencies/catalog/mount -> explicit discovery
  -> selected area receipt -> paced CPU asset acquisition -> validate installed
  versus module winners and publish -> release interest/resources -> next demand.
  Do not send an applied scene acknowledgment: this probe never installs a scene.
- Pass only existing batches (one selected Area is a batch of one). The probe
  connection/clock/report are actual singletons. Snapshots/asset rows own values;
  temporary resource keys borrow the active Strings service only during calls.
  Close interests and release asset state before services/session cache teardown.
- Missing selected paths/capabilities, bad versions, transfer/asset failures,
  authored area acquisition, changed local object counts and 60-second phase
  deadlines fail with contextual diagnostics. Optional visual fallbacks are
  reported, not silently promoted to complete graphical fidelity.

Implementation Map / cost / simplification
- Modify server_browser_probe.cpp, its conditional CMake link, and the existing
  Python driver to pass area demands, collect/compare asset reports, keep source
  hashes, and bound sequential child lifetimes. Use path_to_string/path_from_string.
- Resource location/read batches <=128; hash/report only acquired asset keys.
  Extra validation rereads selected completed resources once and pays CPU/disk
  O(acquired bytes); no project copy, cache scan for browser state, scene builder,
  GPU invocation or persistent instrumentation. Ordinary acquisition retains its
  cooperative work/byte limits. Measure wall time; do not promise latency gains.

Done / verification
- Small real legacy modules and selected Awakening Areas must finish the CPU
  closure using installed winners without downloading those winners or authored
  ARE/GIT/GIC. Compare acquired-byte fingerprints across independent clients and
  verify published registry bytes match the acquired source batch. Source hashes
  remain unchanged, attached host survives, restart changes incarnation, and each
  private session cache disappears after consumers release it.
- Run the normal acquisition regressions and bounded process probes, preserve
  failed reports, and record exact limitations. A failed real source, stale
  publication, missing required model, unexpected authored document or local
  replica disproves this gate. This establishes acquisition/publication only;
  real graphical parity, GPU/Windows and the rest of the plan remain open.

<a id="legacy-real-probe-failure-legacy-cache-publication--tier-1-repair-design"></a>

### Real-probe failure: legacy cache publication — Tier 1 repair design

The first DockerDemo process run failed before asset acquisition with `Asset
acquisition requires the active session module registry`; its report/logs remain
in `legacy-assets-docker`. The session mounted successfully and identified the
legacy module, but browser_assets.cpp:29, browser_session.cpp:477 and
ResourceManager.cpp:230 all incorrectly use native JSON metadata as the condition
for refreshing a directory. Actual cache storage is a StaticDirectory for both
module.ifo and module.ifo.json; raw host archives are separate StaticErf inputs.

- Input/output: a frozen registry over one session directory, existing installed
  containers and newly completed resource files -> replacement module index at
  the same precedence, with unchanged module serialization format. Native JSON is
  the previously tested common case; legacy GFF is the observed failing case.
  Files arrive only after bounded transfer validation. Refresh remains explicit,
  once per completed publication batch; steady lookup behavior does not change.
- Reuse the existing StaticDirectory type check (as browser_catalog.cpp already
  does) in the asset, publication and refresh boundaries. No format conversion,
  duplicated acquisition path, new protocol or resource-library network code.
  Retain frozen-registry/session-path validation and reject archive containers.
- Modify ResourceManager.cpp/.hpp, browser_assets.cpp, browser_session.cpp and
  their existing tests. The singleton registry refresh already handles a batch of
  all published rows. Existing borrowed keys require container lifetime until
  atomic publication; do not replace this ownership mechanism.
- Cost on this Linux client: one boundary RTTI type check per existing validation;
  unchanged O(published + installed resources) registry refresh and temporary
  replacement registry memory. No latency improvement is asserted. Simplification
  removes the unrelated serialization-format policy; no new state or branch per
  resource is added. Out-of-range, stale or non-directory input fails explicitly.
- Done: both native/legacy directory refresh preserve precedence and format, and
  failed refresh preserves generation/published data; frozen archives reject.
  The existing acquisition regressions and the real legacy process probes must
  pass. Any changed precedence, local replica or authored-area transfer fails the
  gate. GUI/GPU/Windows and the freeze cause remain unverified.
