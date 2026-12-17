> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-real-legacy-area-asset-acquisition--implementation-and-evidence-2026-11-07"></a>

## Real legacy Area asset acquisition — implementation and evidence, 2026-11-07

The actual-process probe now opens selected catalog Areas through BrowserViews,
advances the existing CPU asset graph, hashes selected completed resource batches,
and verifies that publication yields the same bytes at existing precedence. It
never requests an applied scene acknowledgment or creates local Area/object
replicas. Each client releases its interests and services before cache removal.
The Python driver checks two independent clients sequentially against one server,
then another client after server restart. This is not concurrent-client evidence;
the earlier transport cohort supplies simultaneous-peer coverage.

The first real DockerDemo probe exposed a production defect that synthetic native
fixtures missed: cache acquisition/publication and registry refresh rejected GFF
metadata despite the module cache being a directory. All three boundaries now
check StaticDirectory storage instead of native_json serialization. The existing
refresh algorithm, atomic replacement, format, object lifetime and search order
remain unchanged. Frozen archive containers still reject refresh. No new wire
schema, profile rule, resource-library network behavior or persistent cache exists.

**Final Linux CPU evidence:**
- 64 native checks pass, zero failures/disabled/skipped: two ResourceManager cases
  (0.001 s, including both metadata formats and archive rejection) and 62 existing
  browser/model/tile/body/creature/area acquisition cases (1.312 s), including the
  new legacy precedence/publication regression. The selected acquisition cohort
  includes interrupted/cache-failure, stale-generation and >4 MiB coverage.
- Three complete process runs pass: DockerDemo, transforms, and the original
  48,973,071-byte Awakening CEP23 archive. Each run checks independent private
  caches, equal acquired asset fingerprints, published winners, attached-server
  survival, new incarnation after restart, cache removal and unchanged source
  hashes. Clients receive endpoint/assets/stdlib/cache/selected catalog paths;
  only the host receives the source archive path. No project copy is created.
- Awakening advertises 7,269 catalog rows (including derived maps), 40 HAKs and
  `ta_tlk_v01`; its client startup resource total is 622,114 bytes. Missing local
  dependencies reject before catalog readiness. Startup resource bytes exclude
  catalog/control/snapshot traffic and installed HAK/TLK reads.
- Every selected real Area reports zero unavailable model/helper rows, zero
  downloaded display-asset bytes, zero authored ARE/GIT/GIC/CAF bytes and unchanged
  local native-object count. Models/textures/SETs are installed winners for these
  source archives. The new legacy unit fixture separately proves actual selected
  module-asset transfer, override/HAK precedence and withholding unopened files.

| Selected archive Area | Tiles / placed rows | Acquired keys / installed bytes | Serialized snapshot bytes | CPU acquisition ms, range of three clients |
|---|---:|---:|---:|---:|
| DockerDemo `start.are` | 16 / 6 | 19 / 1,708,696 | 1,390 | 5.913–27.560 |
| transforms `area001.are` | 16 / 3 | 35 / 3,361,957 | 1,030 | 11.493–41.899 |
| Awakening `pl_krooks.are` | 4 / 26 | 61 / 4,345,251 | 4,308 | 15.474–40.468 |
| Awakening `rad_guild_002.are` | 25 / 149 | 343 / 33,140,635 | 26,754 | 57.287–198.971 |
| Awakening `pl_agents_002.are` | 50 / 13 | 72 / 9,974,388 | 3,460 | 31.534–57.863 |

These timings measure CPU acquisition after snapshot receipt, include the probe's
1 ms pacing sleeps, and exclude startup, evidence hashing rereads, scene building,
GPU upload and first rendered frame. The OS file cache was not cleared; these are
observations, not before/after speedup claims. Serialized snapshot sizes are
**before transport compression**, not wire totals. Maximum observed advance call
across these runs was 11.257 ms rounded up; individual synchronous reads/decodes
can exceed the cooperative 2 ms work target. No hard frame-budget claim follows.

**Build and retained failure evidence:** all requested application/probe/test
targets build at -j2. The rebuild emitted six GCC null-dereference warnings from
unchanged vendored Taskflow executor code instantiated in preview_scene.cpp; no
warning was emitted from the changed sources. This does not establish the desktop
freeze's cause. Initial probe compilation failed on a JSON/string comparison;
fixed with explicit extraction. The first repair build was stopped after review
found a test using nonexistent ByteArray::empty; corrected to size before its
final successful build. Both preliminary build logs and the original registry
rejection remain retained, with separate final evidence.

The profile/display boundary audit, Python syntax, clang-format, whitespace and
129-command coverage ledger checks pass. The retained historical suffix remains
byte-identical to `04f0ccdee`, SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
Evidence lives in `tmp/server-client-verification/legacy-assets-*`, the four
`legacy-area-assets-*build*.log` files, and
`legacy-area-assets-verification.json` with source/binary/artifact hashes.

**Simplification / self-check:** retained the existing batch acquisition and
single registry publication; removed an unrelated format restriction without
adding states or a second loader. The design documents real input bounds,
source/consumer ownership, existing container-key borrows, singleton exceptions,
error behavior and validation cost. The real-module failure demonstrated why the
extra process check was necessary. No source project, installed application or
NWN_HOME content was modified; no graphics device was created.

**Remaining:** this completes the selected legacy CPU acquisition/publication
check, not graphical parity or the full server-client plan. Live-desktop/GPU tests
remain suspended after the unresolved November 7 whole-desktop freeze. Actual
visuals, GPU/Windows, worst-case/loot-area opening latency, ancestor previews,
other document routes and the gated editing stages remain open. Installed tools
remain at `2730ba0cf`; nothing was installed or promoted. Next resume the remaining
headless document/preview coverage, retaining graphical/platform acceptance as a
separate gate rather than treating these asset hashes as rendered evidence.

<a id="legacy-remaining-document-publication--tier-1-design-2026-11-07"></a>

## Remaining document publication — Tier 1 design, 2026-11-07

**Frame / patterns:** browser_commands.cpp:237 still branches on metadata format
when a selected non-Area resource finishes acquisition. Native JSON uses the
validated atomic publication contract; legacy GFF unfreezes and replaces the
module container directly. This bypasses published-row accounting and the same
failure/retry boundary that already has a native regression in
rollnw_client_local_server.cpp:277. ResourceManager now supports refreshing both
directory formats, so the second path is obsolete. Failure must leave the prior
registry available and require an explicit retry. This fix does not migrate
standalone blueprints to server object subscriptions; that remains required.

**Data / transform:** one completed selected-resource closure (catalog indices,
validated complete files under the client session, installed HAK/override rows)
passes publish_browser_resources before the normal preview/dialog/resource tab
opens. Native and legacy metadata share the same StaticDirectory layout. Native
JSON was the covered common case; the observed unsupported path is legacy GFF.
Selections vary; catalog/incarnation and completed source bytes stay fixed.
Accept only the active frozen session registry and complete validated files;
reject stale/unfrozen/changed state without opening a tab or automatic retries.
The existing singleton active-tab demand consumes the existing resource batches.

**Implementation / cost:** modify browser_commands.cpp and extend the actual-host
ClientLocalServer fixture to cover both import formats, unchanged published
resources/generation on rejection, successful explicit retry and idempotent reopen.
Add a normal legacy Creature/Item/Dialog opening case using repository fixture
bytes, compare loader results and cache bytes, and preserve source files. Reuse
project import, startup, command dispatch, document loaders and cleanup. The test
copies only small repository fixtures into its disposable project; it never
copies a user project or changes installed data. Linux owner thread, GNS loopback,
-j2 builds and sequential 60-second headless test cohorts remain fixed constraints.
The replacement retains the existing O(registry entries) successful refresh cost;
no latency claim. It removes the alternate unfreeze/load/build sequence and its
extra mutable state transitions. Existing container borrows remain fenced by the
same publication lifetime; no new pointer-heavy hot path or protocol is added.

**Done / verification:** first reproduce legacy failure handling through the
normal command route, then pass both formats plus selected real legacy document
loads, byte fidelity, no mutation/save, cache cleanup and existing startup/area
regressions. Failure of any assertion rejects the change. Run profile-boundary,
ledger, formatting and retained-history checks. No GUI/GPU/Windows result or
standalone server-object ownership is claimed. The full plan stays open.

<a id="legacy-remaining-document-publication--implementation-and-evidence-2026-11-07"></a>

## Remaining document publication — implementation and evidence, 2026-11-07

Removed the non-Area legacy unfreeze/load/build fallback from normal resource
opening. Both metadata formats now publish the completed selected-resource batch
through publish_browser_resources before opening a tab. The same validation,
atomic refresh, published-row accounting and explicit-retry behavior apply.
Already-published resource reopens preserve the registry generation and existing
document handle, avoiding needless consumer invalidation. No new state, protocol
or loader was introduced; no performance timing improvement is claimed.

**Reproduction:** expanded the existing actual-host failure/retry regression to
native JSON and legacy GFF module metadata. Before the production fix, JSON passed
and legacy failed: the unfrozen registry was accepted and no expected publication
error was emitted. Preserved `document-publication-repro.{log,xml}`. The test
injects an explicitly unfrozen registry and measures changes after that injection;
it does not claim the injected state itself retained the prior lookup registry.

**Verification:** all **13 ClientLocalServer cases** pass in 31.341 s, zero
failures/disabled/skipped. The failure case now verifies both formats preserve the
module container, generation and published-row accounting on rejection, emit one
error, do not automatically retry/open a tab, and succeed on explicit retry after
restoring the registry contract. Reopening then keeps the generation unchanged.
The additional normal-command case opens actual repository GFF Creature, Item
and Dialog resources in one disposable legacy project, verifies exact cached and
published source bytes, exercises the existing native object/document and Dialog
flattening loaders, compares names/text/row counts, rejects Save, preserves loaded
document handles on reopen and leaves later selections unfetched. Every captured
source fixture file retains its bytes after disconnect, and the session cache is
removed after document/service release. This is headless command/loader evidence,
not a graphical viewport check or server-owned standalone blueprint identity.
The broader cohort also rechecks startup, cancel/reconnect, normal and legacy
Area tabs, minimap-independent opening and owning/attached server shutdown.

Both application dependencies and rollnw_test build at -j2 with no compiler
warnings/errors in this turn's two build logs. Final XML/log use
`tmp/server-client-verification/document-publication-host.*`; the build logs and
reproduction remain separate. Python ledger/profile-boundary, formatting,
whitespace and retained-history checks pass. The 129-command ledger and historical
suffix remain identical to `04f0ccdee`, SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
`document-publication-verification.json` records source/binary/artifact hashes.

**Self-check / remaining:** input/output, batch reuse, lifetime, singleton demand,
error behavior and O(registry) cost are recorded above. Simplification removed a
serialization-dependent publication path and its unconditional mutable reload;
no speculative extension was added. Linux source/cleanup/retry criteria pass.
No user project, installed application or NWN_HOME files were modified. No GUI/GPU
was launched. The November 7 freeze remains unexplained, and live-desktop checks
remain suspended. Standalone blueprint server ownership, other document/inspection
coverage, graphical/GPU/Windows and the full editing plan remain open. This
checkpoint does not enable authoring or complete gate 2 or the overall objective.

<a id="legacy-standalone-blueprint-graph-roots--implementation-contract-2026-11-07"></a>

## Standalone blueprint graph roots — implementation contract, 2026-11-07

**Tier 1 prerequisite within Tier 2 / Frame:** standalone blueprints still create
client document objects. Before moving their ownership to the host, its existing
bounded graph validator must accept the same native types as independent roots
that it already traverses inside Areas. This step changes trusted graph validation
only. It does not admit network blueprint loads, transfer complete graphs for
display, change the UI or activate editing. Plan B is to retain rejected roots
until their existing native ownership can be represented faithfully.

**Patterns & Conventions Found:** `workspace_graphs.cpp:18` defines the nine
placed-object types; `:55` validates complete batches, `:103` traverses native
ownership and `:236` checks expanded instance snapshots. Only the root/profile
check restricts these graphs to Area/Creature. Existing component inventories,
store columns, equipment, ObjectHandle version checks, ERRARE and atomic output
publication already provide the required machinery. `tests/server_workspace_graphs.cpp`
provides ownership, snapshot, capacity and stale-handle regression fixtures.
Reuse these; retain local formatting and plural APIs.

**Data/platform/cost:** Linux CPU, synchronous kernel-owner execution, existing
ObjectManager allocations and immutable JSON DOMs. Input is at most 64 pinned
roots, 100,000 aggregate native nodes and depth 64. The nine existing blueprint
types are Creature, Door, Encounter, Item, Placeable, Sound, Store, Trigger and
Waypoint; Area accepts instance profile only. Existing repository GFF samples
include `storethief002.utm` with referenced stock, `cloth028.uti`,
`arrowcorpse001.utp` and the non-container types. The existing Creature JSON test
contains nine materialized nodes. Workload proportions are unmeasured.
ASSUMPTION: opening one standalone blueprint is the common demand — affects test
coverage only; a singleton uses the same batch path. Graph topology/handles are
stable during each call and may change between calls; outputs are transient
bootstrap coordinates, never persistent identities. Validation reads native
components and writes owned graph vectors only. It costs O(nodes + ownership
edges), with bounded O(nodes) temporary graph/hash/depth storage on the host.
No latency improvement is claimed and no additional per-node work is proposed.

**Architecture Decision / Component Design:** extend the existing root/profile
predicate to the existing placed-type table, permitting blueprint or instance
profiles for those types. Keep Area instance-only. Module/Player and unsupported
types remain rejected. Native full handles are necessary to resolve the existing
ObjectManager; graph traversal thereafter uses contiguous rows and parent
indices. Access follows linear breadth-first rows with native component lookups;
type branches follow the object's actual component layout. Native borrows and
JSON pointers never escape the owner-thread call. All roots remain pinned by the
caller. Existing ownership, provenance, coordinate, world and document bounds
remain mandatory, with contextual errors and no partial publication.

**Implementation Map / Data Flow:** modify `workspace_graphs.cpp` root admission
and document supported roots in `workspace_graphs.hpp`. Extend
`tests/server_workspace_graphs.cpp` with real blueprint batches, expanded snapshot
checks, nested Item/Placeable/Store ownership, invalid root/profile rejection and
failure atomicity. Input roots -> native breadth-first traversal -> complete
layout validation -> publish the whole graph batch. Immutable expanded snapshots
must match those graphs without allocating/mutating native objects. Source files
are read only; fixtures release their native allocations after validation.

**Simplification / Critical Details:** no new graph format, loader, protocol,
registry or type switch; use the existing small type table. No full-state display
replication is introduced. Preserve serial execution and existing bounds rather
than adding queues or synchronization. Separate source preflight is still needed
before untrusted blueprint materialization: recursive inventory/equipment
references can cycle, exceed budgets or fail to resolve. Network root scope and
admission must be designed and verified before enabling this route.

**Build Sequence / Define done:** add meaningful rejection/acceptance tests,
build rollnw_workspace_targets_test at -j2, then run the headless WorkspaceGraphs
cohort under a 60-second bound (the optional external CAF corpus is separately identified).
Reject the change if any supported root loses topology/provenance, unsupported
roots/profiles pass, failure changes published output, or validation changes
native counts. Check profile boundary, command ledger, formatting and retained
history. Record exact results below. GUI/GPU and Windows remain unverified; the
desktop freeze is not attributed to or claimed fixed by this change.

<a id="legacy-standalone-blueprint-graph-roots--evidence-2026-11-07"></a>

## Standalone blueprint graph roots — evidence, 2026-11-07

The existing root/profile predicate now uses the existing nine placed-type table.
Area remains instance-only; blueprint/instance are accepted for those nine types.
No layout, traversal, serialization, protocol or subscription behavior changed.
The header explicitly distinguishes validation of materialized native graphs from
preflight of recursive blueprint source references.

**Verification:** 40 headless tests pass in 1.129 s (17 WorkspaceGraphs and 23
CatalogAreaLoading), zero failures/disabled/skips. The optional external CAF corpus
test was excluded, not counted as a pass. The new real-file case loads all nine
repository GFF blueprint types, including populated Store stock, and validates
their expanded snapshots together with an Area in one batch. Repeating with
instance provenance also passes. Native node counts match the complete owned
allocation count; validation leaves that count unchanged and releasing the roots
returns it to the pre-load count. A separate nested Item/Placeable/Store batch
checks coordinates, reference provenance and store infinite flags, rejects
changed snapshots and cross-document shared ownership, preserves the previous
published batch and reports the offending document. Invalid profiles, unsupported
root types and blueprint Areas reject. Existing cycle, stale-handle, replica-map,
depth/capacity, native/legacy area source and rollback checks also pass.

Both application-dependency and dedicated graph-test builds completed at -j2,
without compiler warnings/errors. The first build targeted rollnw_test; inspection
of tests/CMakeLists.txt identified that WorkspaceGraphs belongs to the separate
rollnw_workspace_targets_test target, which was then built and executed. Only
that dedicated executable supplies the 40-test result. Evidence is retained in
`tmp/server-client-verification/blueprint-graphs-{app-build,build,tests}.log` and
`blueprint-graphs-tests.xml`; `blueprint-graphs-verification.json` records final
source, binary, fixture and artifact hashes.

**Self-check / remaining:** framing, bounded batch contracts, native borrow
lifetime, actual sample inputs and unmeasured workload assumptions are recorded
above. Simplification reused the type table and all existing traversal/error
machinery; the only production behavior change is root admission. No performance
improvement is claimed. Source fixture hashes, profile-boundary audit, the
129-command ledger, formatting and retained-history checks pass. No source
project, NWN_HOME or installed application was changed; no GUI/GPU run occurred.
The November 7 desktop freeze remains unexplained. Bounded blueprint source
preflight, explicit wire scope/admission and client integration remain required;
this prerequisite neither activates that route nor completes gate 2/the full plan.

<a id="legacy-blueprint-source-admission--implementation-contract-2026-11-07"></a>

## Blueprint source admission — implementation contract, 2026-11-07

**Tier 2 / Frame:** trusted graph validation is now available, but calling the
ordinary blueprint loader first is unsafe for source admission. Inventory and
equipment instantiate recursively through ResourceManager; missing references
can be logged and omitted, and cycles can recurse before graph validation runs.
The required transform is frozen source bytes -> validated direct references ->
resolved source-index graph -> bounded expanded object counts -> native loading.
This step implements the middle two pure preflight transforms for both native
JSON and legacy GFF. Catalog acquisition, frozen-byte native materialization and
wire scope/admission follow; no network blueprint loading is enabled here.

**Patterns & Conventions Found:** `Inventory.cpp:323` and `Equips.cpp:127` read
blueprint references, while `workspace_graphs.cpp:175` already validates native
ownership containers and snapshot coordinates. Reuse that visitor for JSON.
`profiles/nwn1/area_gff_ownership.cpp:70` validates bounded GFF table ownership and
payloads; reuse it in that same profile adapter for blueprint reference extraction.
GFF field names, slot masks and Store buckets stay there. Existing toolset
`blueprint_references.cpp:753` finds update targets in documents; it is UI-side,
JSON-only and lacks bounded pre-allocation admission, so it cannot serve this
host boundary. Existing flat vectors, spans, ERRARE/captured exception context,
atomic publication and GoogleTest fixtures remain the implementation conventions.

**Data / platform / cost:** Linux CPU and the synchronous kernel-owner thread;
source DOM/GFF borrows remain immutable for each call. Actual repository inputs
include all nine blueprint types, Store item references and Creature equipment.
Reference frequency/distribution is not measured. ASSUMPTION: most selected
blueprints have a shallow reference graph — affects fixture selection only;
the algorithm handles bounded worst cases. JSON uses string item references in
inventory/equipment/store components; GFF uses InventoryRes/EquippedRes. Inventory
coordinates are uint16; repeated source references are separate future object
allocations. Empty equipment entries mean absence; empty inventory references,
inline instances in blueprint slots and malformed ownership fields reject.
No files or native objects are written by either preflight.

**Architecture Decision / batch contracts:** JSON extraction takes <=64 typed
source DOM borrows and aligned owned reference vectors; total references <=100,000.
GFF extraction takes <=64 file borrows and aligned reference vectors, with caller
budgets for references, table/edge work and encoded payload bytes. Existing GFF
validation runs before ownership reads; unsupported type/version and malformed
tables reject. Both produce references in native ownership order (inventory,
equipment slot, normalized Store bucket), retaining duplicates. Parsing/source
byte limits remain the caller's responsibility; this is ownership preflight,
not validation of every authored property.

The common closure transform takes a contiguous table of reference-index arrays,
<=100,000 sources/edges, <=64 distinct root indices and aligned count/depth output.
All indices must resolve in that frozen table. Iterative depth-first traversal
with per-source state rejects cycles and computes each source's subtree count
once; repeated edges add the count again. Per-source and aggregate requested
objects <=100,000; maximum ownership edge depth 64 (root depth zero). Overflow,
missing indices, cycles, duplicate roots and exceeded bounds reject atomically.
No pointers, UUIDs, NWN rules, network fields or object allocations are needed.
Source graph rows are stable for the call; all output is owned. The native-object
budget must later include existing resident roots before admission.

**Cost/access:** extraction visits ownership entries once plus GFF table work.
Closure validation costs O(sources + edges + roots), including repeated edges,
with O(sources) count/state storage and a depth-bounded index stack. It does not
expand the object graph in memory. Array scans are linear; child-index accesses
follow the actual reference graph. Unvisited/visiting/complete state branches
are explicit; no worker synchronization. Immutable DOM/GFF pointers are required
by the existing parsers and confined to extraction, never retained. No latency
improvement claim is made.

**Component Design / Implementation Map:** extend workspace_graphs.hpp/.cpp with
JSON reference extraction and source-index counting, reusing its ownership
visitor and bounds. Extend profiles/nwn1/area_gff_ownership.hpp/.cpp with the GFF
reference batch API, reusing table validation and native profile slot conversion.
Extend server_workspace_graphs.cpp tests with real GFF/JSON parity, unchanged
object counts, invalid reference/coordinate/slot/table cases, atomic outputs,
cycle/missing-source/depth/count limits and multiplicative duplicate references.
The shared dependency counter is format/profile-agnostic.

**Simplification / follow-through:** no new loader abstraction, resource resolver,
serialization, protocol or recursive object tree. Counts are memoized per source
and multiplied by actual use, avoiding expanded temporary objects. Source reads
must later bind exact catalog roots and dependency winners under existing
precedence, retain those exact bytes, then materialize children from the frozen
pool before invoking normal instantiation; do not re-demand mutable files after
preflight. Network admission stays closed until that path and rollback are tested.
Object counts alone do not bound resident native memory: admission must also
account for repeated decoded/source payloads, not only unique downloaded bytes.
That byte-accounting contract remains required before actual loading is enabled.

**Build Sequence / Define done:** implement the extraction and graph checks;
build the dedicated rollnw_workspace_targets_test at -j2, then run the headless
graph/area cohorts with a 60-second bound. Real source formats must agree with
existing native serialization and all malformed/over-budget batches must leave
previous outputs unchanged without native allocations. Recheck profile boundary,
command ledger, formatting and retained history. Record results and remaining
integration gates; GUI/GPU/Windows and the desktop-freeze cause remain open.

<a id="legacy-blueprint-source-admission--evidence-2026-11-07"></a>

## Blueprint source admission — evidence, 2026-11-07

Implemented the two preflight stages above. Native JSON extraction reuses the
existing snapshot ownership visitor. The NWN GFF adapter reuses its table/payload
validator and owns the legacy field/slot/bucket rules. Both preserve duplicate
references and native enumeration order, and publish only complete reference
batches. The common source-index counter uses iterative traversal and memoized
subtree counts without allocating the expanded object graph or native objects.
It counts repeated uses separately and rejects missing indices, cycles, excessive
depth, oversized source/edge tables and per-root/aggregate object limits.

**Verification:** final **46 headless tests pass in 1.248 s**, zero failures,
disabled tests or skips (23 WorkspaceGraphs and 23 CatalogAreaLoading). The optional
external CAF corpus case is excluded and not counted as acceptance. All nine
repository GFF blueprint types produce reference lists identical to their native
JSON serialization and the loaded native graph's direct ownership rows. Store
bucket order is normalized; empty equipment entries are absent. Tests reject
inline/empty/mistyped inventory references, illegal coordinates and infinite
flags, unknown/duplicate equipment slots, duplicate/out-of-range Store buckets,
malformed GFF payload/table ownership, and reference/table/payload budget failures.
The JSON aggregate reference bound rejects across 64 sources atomically. Graph
tests cover shared source reuse, multiplicative repeated edges, self/mutual and
unreachable cycles, unresolved root/child indices, output shape, source/edge bounds,
depth 64 versus 65 in both traversal orders, exact 100,000 objects and aggregate
overflow. Failed calls preserve previously published outputs; native object counts
are unchanged by all preflight paths. Existing area admission/cleanup tests pass.

Both dedicated test builds at -j2 completed without compiler warnings/errors.
Initial 45-case and final 46-case runs remain separate evidence in
`tmp/server-client-verification/blueprint-preflight-{build,tests,final-build,final-tests}.log`
and corresponding test XML. `blueprint-preflight-verification.json` records final
source, binary, fixture and artifact hashes. Source fixtures are unchanged;
profile-boundary, 129-command ledger, formatting and retained-history checks pass.

**Self-check / remaining:** explicit batch/borrow/output contracts and costs are
recorded above. Simplification reused existing format validators and avoided
recursive native loading, source expansion, new protocol/UI and a second resolver.
No performance improvement is claimed. These APIs validate ownership/reference
work, not every authored property or native resident memory. Source byte and
repeated-payload accounting, exact frozen source acquisition under existing
precedence, native materialization/rollback, wire scope and client integration
remain required before enabling server-owned standalone blueprint opens. No user
project, installed application or NWN_HOME data changed; no GUI/GPU test ran. The
desktop freeze remains unexplained. Gate 2 and the complete plan remain open.

<a id="legacy-bounded-blueprint-source-reads--implementation-contract-2026-11-07"></a>

## Bounded blueprint source reads — implementation contract, 2026-11-07

**Tier 1 prerequisite within Tier 2 / Frame:** catalog roots already have bounded
exact reads, but dependency ResourceManager::demand allocates whole resources
before returning their size. Post-read rejection cannot enforce the blueprint
source budget. Add byte ceilings to the existing readers and an atomic batch
read to ResourceManager; extend the existing dependency counter to account for
repeated encoded source bytes. Catalog closure acquisition/materialization will
then use these bounded paths. Plan B is to reject a dependency when its winning
source cannot be read within budget, never fall back to lower-precedence bytes.

**Patterns & Conventions Found:** browser_catalog.cpp:272 already reads exact
catalog batches atomically. ResourceManager.cpp:509 and assets.cpp:182 dispatch
through existing registry keys. StaticDirectory uses ByteArray::from_file;
StaticErf, StaticKey/BIF and StaticZip allocate from their entry metadata. There
are four concrete Container implementations and one test double. No existing
API caps those allocations. The smallest change adds a size argument to those
existing reads (default unlimited for existing call sites), without changing
registry layout, adding a resolver or putting server protocols in the core.

**Data / constraints / cost:** Linux CPU, synchronous owner-thread file reads,
existing installed game/HAK archives and directory resources. Actual test inputs
include DockerDemo.mod, module_as_zip.zip, game KEY/BIF data and directory
fixtures. Runtime size distributions are unmeasured. ASSUMPTION: selected
dependency batches are small — affects tests, not correctness. The caller owns
the batch-count bound; byte limits apply across the batch and before every data
buffer allocation. Reads cost O(returned bytes + requested keys), with temporary
storage <=the byte ceiling plus O(batch size) metadata and the previous output
retained until publication. Native resources/registry remain unchanged. No
performance improvement is claimed.

**Architecture Decision / Component Design:** Container/ResourceRegistry demand
accept max_bytes, forwarded by all four containers; directory reads use the same
ByteArray file loader with a ceiling. Limit rejection captures error_context at
the allocation boundary with expected size and available budget. Read failures
retain existing empty-data behavior; short archive reads must not return padded
partial content. Bounded directory reads check size/mtime before and after the
read. File/entry borrows are required by existing I/O APIs and remain call-local.
No persistent cache or file writes are added.

ResourceManager::read_resources takes resource-key and output spans plus an
aggregate byte ceiling. It reads nonempty resources from the winning registry
entry (including an absent-key parent lookup), preserves order/duplicates, and
publishes only after every read succeeds. Missing, empty, corrupt, oversized or
short resources reject the whole batch with context. A failed winning entry
does not silently fall through to a parent. Input/output shape mismatch rejects;
an empty batch is valid. The generic API has no network IDs or server limits.

The dependency counter gains aligned positive source-byte weights and returns
expanded bytes alongside count/depth. Unique source and per-source/aggregate
expanded bytes are bounded at 64 MiB, matching the existing resident Area source
budget. Repeated references add their entire subtree byte weight again. This is
an encoded-source budget, not an RSS estimate; decoded/event/native memory
accounting remains required at materialization. Unknown/zero/overflow weights
reject atomically. The same iterative indexed traversal computes both costs,
adding one integer per source and constant work per edge.

**Implementation Map / Build Sequence:** modify Container, its four concrete
readers, ResourceRegistry and ResourceManager signatures/implementations plus
ByteArray file reads and the test double. Extend workspace_graphs count inputs,
outputs and tests. Add resource tests for all container kinds, exact/over/zero
limits, atomic batch failure, duplicate charging, existing precedence, failed
winner behavior and truncated archives. Build at -j2 and run bounded headless
resource and graph/area cohorts sequentially. No source edits during builds.

**Simplification / done:** retain one read path per storage format and the
existing precedence/graph traversal; no new source registry, generalized loader
or protocol. This modest API extension is not an interior-library restructure.
Done requires complete byte fidelity within bounds and unchanged published output
on every rejection, plus existing resource/area regressions. Verify formatting,
profile boundary, ledger and retained history. Source acquisition, resident-memory
admission, native rollback and network/client integration stay explicit remaining
work. GUI/GPU/Windows and the desktop-freeze cause remain unverified.

<a id="legacy-bounded-blueprint-source-reads--verification-2026-11-07"></a>

### Bounded blueprint source reads — verification, 2026-11-07

Implemented the byte ceiling through all four existing containers and the
ResourceRegistry, with atomic ordered ResourceManager batches. Directory reads
check size/mtime stability; short ERF/BIF reads discard their partial buffers.
ZIP reads require both the exact cached size and end-of-entry, rejecting stale
metadata in either direction. Existing unlimited call sites retain their default
API behavior. The bounded batch deliberately rejects failed winning entries
instead of substituting a lower-precedence parent resource.

The existing indexed blueprint counter now charges positive encoded source-byte
weights for unique sources, every repeated reference and the complete root batch.
Exact 64 MiB boundaries succeed; zero, oversized and overflowing batches reject
without changing the caller's output. No native object materialization or network
activation is included in this prerequisite.

**Evidence:** both test targets built successfully at `-j2`. The first build was
deliberately interrupted (exit 130) to add the ZIP end-of-entry check; the final
incremental build exited 0. The sequential, CPU-only, 60-second-bounded cohorts
passed **93 distinct tests**, with no failed, disabled or skipped tests:

- Resource readers and existing resource regressions: **45**, 0.825 s.
- WorkspaceGraphs **24**, CatalogAreaLoading **23**, and the throwing-resource
  NativeTableSources regression **1**: **48**, 1.495 s total. The optional external
  CAF corpus case was explicitly excluded, not counted as a pass.

Checks cover all container types, exact/over/zero ceilings, duplicate charging,
atomic output, failed winners, missing/invalid keys, truncated archives, ZIP
size disagreement and module/HAK precedence. The six recorded source fixtures
remain byte-identical. Formatting, whitespace, profile-boundary and 129-command
ledger audits pass; the retained historical suffix remains byte-identical to
`04f0ccdee`. These are correctness results, not latency or RSS measurements.

**Simplification/self-check:** reused the existing readers and iterative graph
traversal; removed a redundant registry-presence lookup during review. No new
resolver, source cache, profile policy or transport path was introduced. Calls
borrow immutable registry/container state on the owner thread; byte data belongs
to staged results until complete publication. Existing per-entry container APIs
remain the I/O leaves of the new plural ResourceManager read operation.

Logs, XML, fixture records and final hashes are recorded under
`tmp/server-client-verification/blueprint-byte-budgets-*`, with the manifest at
`blueprint-byte-budgets-verification.json`. No application was installed or
launched, and no GUI/GPU checks ran. The November 7 whole-desktop freeze remains
unexplained; these changes are not evidence of its cause or a fix.

**Remaining gate:** acquire the exact catalog roots and resolved dependency
closure into a frozen, generation-checked source batch. Encoded-byte limits do
not bound decoded/native memory: parse-event and resident-memory admission,
materialization/rollback, and network/client ownership integration still need
completion. The read API requires stable borrowed containers; it does not prove
whole-project snapshot identity against external disk changes. GUI/GPU/Windows,
Gate 2 and the full server-client plan remain open.

<a id="legacy-frozen-blueprint-source-acquisition--implementation-contract-2026-11-07"></a>

## Frozen blueprint source acquisition — implementation contract, 2026-11-07

**Tier 2 / Frame:** connect the verified source readers and reference preflight
into one owner-thread acquisition transform. Input is <=4 distinct catalog IDs;
output is an owned byte pool, aligned source-index dependency rows, root document
IDs and expanded counts. This closes source acquisition, not native allocation
or wire admission. A failed request preserves the previous output and creates no
native objects. Missing, malformed, changing or over-budget sources reject; no
fallback to a shadowed resource and no project writes.

**Patterns & Conventions Found:** `browser_catalog.cpp:272` supplies exact root
bytes; `ResourceManager.cpp:520` supplies bounded winning dependency batches;
`workspace_graphs.cpp:299` and `profiles/nwn1/area_gff_ownership.cpp:268` extract
references; the existing indexed graph counter validates closure. The area
loader already bounds JSON events/depth and uses the same GFF adapter. GFF copies
header-indexed tables during construction, so check their aggregate entry count
before construction, then use the adapter's full ownership/payload validation.
Existing GFF budgets are per call; make their remaining values atomic in/out data
so successive closure reads share one budget. No replacement parser or resolver.

**Data / platform / cost:** Linux CPU, synchronous kernel owner thread and its
frozen ResourceManager. Repository fixtures include nine legacy blueprint types,
native Creature equipment/inventory, nested Items, and repeated Store references.
ASSUMPTION: common selections have shallow dependency graphs — affects test
selection only. The source-byte and object/depth bounds apply to worst cases.
Catalog roots retain their exact identities even when their Resource keys collide;
dependency winners are read once per key and retain duplicate ownership edges.
Root records and dependency records deliberately remain separate: at most four
root byte buffers may also occur as dependency data, and both copies are charged.
This removes byte-comparison/coalescing rules and preserves shadowing correctly.

Retained source buffers total <=64 MiB, exact root reads total <=16 MiB, sources
and edges <=100,000, expanded objects <=100,000, ownership depth <=64. Across the
whole closure: JSON events <=1,048,576, JSON depth <=256, GFF table/edge work
<=1,048,576 and encoded payload <=64 MiB. Pre-construction GFF table counts use
widened arithmetic. Parsing is transient one source at a time; no DOM/GFF borrows
escape. Worst-case temporary encoded storage adds one source copy (<=64 MiB),
plus bounded parser tables/DOM and O(sources + edges) metadata. These are bounds,
not measured RSS. Later materialization parses frozen bytes again; retaining all
DOMs now would add resident memory without a consumer. No speedup is claimed.

**Architecture Decision / batch contract:** `CatalogBlueprintSources` owns
contiguous ResourceData rows, aligned index-edge vectors, ordered root document
IDs and count rows. The first root-count source rows are exact catalog roots;
subsequent rows are resolved Item dependencies. Capture world, catalog, kernel
service and resource-registry generations; recheck before publishing. Catalog,
registries and containers remain immutable for the call. Capture is not proof of
an atomic external filesystem snapshot; already-read bytes are never re-demanded
by preflight. Native loading must consume this pool and validate its generations.
Kernel services are genuine process singletons, not a new per-source abstraction.

Walk the growing source table by index. Parse/extract direct references, collect
unseen keys, read them in <=4-key batches, then map all references to source indices.
Reuse cached indices for repeats. The final existing graph pass rejects cycles,
depth/object/expanded-byte excess before any output is published. Access is linear
over source rows/edges with hash lookups for dependency keys; immutable parser
pointers exist only during the existing extraction APIs. Cost is O(bytes parsed +
sources + edges), excluding existing file/registry lookup costs. No worker thread,
UUID, profile-specific gameplay rule or UI/protocol extension is introduced.

**Implementation Map / Build Sequence:** add server/catalog_blueprints.hpp/.cpp
and dedicated tests; register both in existing CMake targets. Extend the legacy
reference API to consume budgets atomically and update its callers/tests. Pass
the known catalog row size to archive demand so exact root reads also cap buffer
allocation. Use existing serializers, format/type mappings and path utilities.

**Simplification / done:** root and dependency namespaces remove ambiguous
coalescing; one dependency index avoids repeated disk reads; one transient parser
avoids retained DOMs; iterative closure/counting avoids native recursive loads.
Done requires real JSON/GFF closure parity, exact shadowed roots, nested/repeated
references, frozen-byte survival after source changes, missing/cyclic/stale/invalid
and budget rejection with unchanged output/native counts. Build at -j2 and run
bounded CPU-only cohorts sequentially, then formatting, profile/ledger/history and
fixture-integrity checks. Resident-memory admission, frozen-source materialization
and rollback, explicit wire scope and client integration remain required. No
GUI/GPU runs while the desktop-freeze investigation remains open; Windows remains
unverified. The original full-plan gates remain unchanged.

<a id="legacy-frozen-blueprint-source-acquisition--evidence-2026-11-07"></a>

### Frozen blueprint source acquisition — evidence, 2026-11-07

Implemented `read_catalog_blueprints`: exact catalog roots feed an owned source
pool, unseen dependency keys use the bounded ResourceManager batch reader, and
duplicate references map to existing source indices. The final graph pass admits
only complete, acyclic closures within source/expanded-byte, object and depth
limits. Root and dependency namespaces remain distinct, preserving exact selected
files even when another container wins the same Resource key. Archive root reads
now pass the catalog size as their allocation ceiling.

JSON event/depth and GFF table/edge/payload limits span the whole acquisition.
GFF table counts are checked before parser table allocation. The legacy reference
API consumes its remaining budgets only on success; failure preserves both its
output and budgets. Acquired bytes remain owned after source deletion. Resource
names still use the engine's interned Resrefs, so release the batch before kernel
shutdown and check captured generations before consuming it. This is source and
ownership preflight, not validation of every authored property or native memory.

**Verification:** both builds at `-j2` exited 0. Final CPU-only cohort:
**58 tests passed in 5.423 s**, no failures, disabled cases or skips: 24
WorkspaceGraphs, 23 CatalogAreaLoading and 11 CatalogBlueprintReading. The optional
external CAF corpus test was excluded explicitly. The first 57-test run remains
separate evidence; final coverage adds the aggregate GFF payload regression.

Real fixtures cover all nine GFF blueprint types, whose acquired expanded counts
match independently loaded native ownership graphs, and native Drorry with eight
owned Items resolved from installed dependencies. Generated cases cover duplicate
catalog Resource keys, shadowed roots, mixed JSON/GFF nested Items, one read per
dependency key, stable captured bytes after source deletion, self/mutual cycles,
missing/empty dependencies, oversized root/dependency reads, repeated-payload byte
excess, JSON event/depth excess, GFF table allocation excess and shared GFF payload
exhaustion. The latter uses two approximately 1 MiB files with aliased fields:
each fits alone, but their combined encoded-payload accounting must reject.
Invalid catalog IDs, paths, types, formats, duplicate/oversized root batches,
changed files, zero world/generation, unfrozen registries and generation changes
during acquisition all reject without replacing published output. Acquisition
does not change the native object count.

Thirteen source fixture hashes are unchanged. Formatting, whitespace, profile
boundary and 129-command ledger checks pass. The historical suffix remains
byte-identical to `04f0ccdee`. Logs/XML/fixture records and final source/binary
hashes are retained as `tmp/server-client-verification/blueprint-acquisition-*`;
the manifest is `blueprint-acquisition-verification.json`.

**Self-check / remaining:** the batch/ownership/range contracts and costs above
match the implementation. Simplification reused readers, parsers and graph
counting; no second resolver, native recursive load, retained DOM cache, wire field
or gameplay policy was added. Neither correctness timings nor byte budgets are
RSS/latency claims. Next is decoded/native memory admission and materialization
from these exact source bytes, with recursive reference loads disabled and full
rollback on failure; explicit server-owned blueprint scope and client integration
follow. No application install or GUI/GPU run occurred. Windows and the unexplained
November 7 desktop freeze remain unverified. Gate 2 and the full plan remain open.

<a id="legacy-blueprint-materialization-admission--implementation-contract-2026-11-08"></a>

## Blueprint materialization admission — implementation contract, 2026-11-08

**Tier 2 / Frame:** frozen source acquisition is complete, but encoded bytes alone
do not bound repeated GFF payload decoding or profile defaults. Before native
loading, extend the existing source-index accounting with per-source payload,
structural-work and fixed object/propset layout charges. This is the admission
phase of native materialization; do not activate network loading on its own.
Missing metadata or exceeded limits fail before creating objects. Native loading
will then bind child handles before instantiation and roll back partial batches.

**Patterns & Conventions Found:** Inventory::instantiate and Equips::instantiate
resolve Resrefs recursively and can log/omit missing Items. Their blueprint
deserializers retain Resrefs without loading children, permitting a separate
binding stage. The source-index counter already memoizes expanded costs without
creating objects. JSON parsing counts events; the GFF adapter now consumes exact
table/edge/payload budgets. Runtime::object_propset_types and StructDef::size expose
the active profile's layouts; PropsetPool uses aligned PropsetHeader + struct size.
Reuse those facts; no NWN field lists or alternate serializer is needed.

**Data / platform / cost:** Linux CPU, frozen owner-thread sources, active profile
metadata and existing native object types. Actual sources include the nine GFF
fixtures, native Drorry, nested inventory/equipment and aliased GFF fields. The
current acquisition test proves two small GFF sources can exceed a shared payload
budget. Reusing one such source many times must charge its payload many times too.
ASSUMPTION: runtime/profile type metadata remains unchanged during each synchronous
owner-thread call — affects admission validity. Service generation alone does not
fence new schemas. Compute costs afresh on acquisition; later materialization must
revalidate current layouts before allocating, alongside generation checks. No
native object allocations or file writes in this phase.

**Batch contract / Architecture Decision:** retain a positive encoded byte count,
decoded payload-byte count, structural-work count and fixed layout-byte charge
for every owned source row. JSON charges decoded string/key bytes and parse events;
GFF charges the adapter's consumed payload bytes and table/edge work. Both formats
consume the same remaining entry/payload budgets before graph expansion. Fixed layout
charges use sizeof(native object + ObjectArrayPayload) and the active registered
propsets' aligned entry sizes, including transient propsets. Native type sizes
are a small bounded table; runtime layouts are read once per encountered type.
No profile names, feats/classes fields or gameplay policy enter this accounting.

The existing iterative graph pass sums all four charges per subtree and for the
complete root batch, retaining duplicate uses. Encoded, payload and fixed-layout
charges are separately capped at 64 MiB; structural work at 1,048,576 units.
Existing 100,000-object and depth-64 limits remain. Checked subtraction rejects
overflow before addition. All outputs remain atomic; invalid shape/indices/cycles
continue to reject. The same source table/edge walk computes every charge, adding
constant arithmetic per edge. Acquired pools retain a 16-byte cost row per source;
expanded traversal/count rows grow by 12 bytes. The prior temporary encoded-size
column is removed. Fixed layouts use an 18-entry stack cache during acquisition.

These are explicit admission units, not a claimed process RSS ceiling. Fixed
charges exclude pool spare capacity, allocator metadata, component buffers and
trusted profile callback work. Structural/payload/object limits bound source-driven
growth separately; materialization still needs resident-owner accounting and
cleanup verification. Do not disguise an RSS estimate as measured memory usage.
No allocator/VM rewrite is justified by this task.

**Implementation Map / Build Sequence:** extend workspace_graphs cost/count data
and its existing traversal; populate aligned source costs during catalog blueprint
parsing; use Runtime/PropsetHeader metadata for fixed charges. Extend graph and
acquisition tests with exact/over-budget costs, aggregate roots, duplicate-use
amplification, unchanged failures and reflected-profile layout evidence. Build at
-j2 and run headless cohorts sequentially with a 60-second bound.

**Simplification / done:** compute costs once per source and aggregate by index;
do not allocate representative native objects merely to estimate them, decode a
source for each repeated use, retain another DOM cache, or add a generic allocator
framework. Done for admission requires repeated-use failures that unique-source
checks cannot catch, real-fixture success, atomic outputs and no native allocation.
Next materialization must use the recorded bytes, validate generations, account
for resident roots, bind all children before callbacks, and prove rollback of
objects/tags/propsets. GUI/GPU/Windows and the desktop freeze remain unverified;
the full plan and its native/client integration gates remain open.

<a id="legacy-blueprint-materialization-admission--evidence-2026-11-08"></a>

## Blueprint materialization admission — evidence, 2026-11-08

Implemented the preceding admission contract. The frozen pool now retains aligned
encoded/payload/structural/fixed-layout charges. JSON and GFF consume one shared
parser budget; the indexed graph pass checks unique sources, every expanded
subtree and all roots together. It charges every ownership occurrence while
acquiring each dependency winner once. Checked arithmetic captures source/edge,
current and accumulated costs, and limits through ERRARE before unwinding.

Fixed charges use existing native type sizes and active registered propset
layouts, including transient layouts. The profile test adds unrelated Creature
and optional schemas alongside two Item schemas: only the two auto-initialized
Item layouts add **72 bytes per use** (32 persistent + 40 transient). The kernel
service generation does not change, confirming that later materialization must
revalidate current layouts; a service-generation check alone is insufficient.
No feats/classes field lists or new profile policy were added.

**Verification:** the dedicated native target built successfully at **-j2**.
One sequential CPU cohort, bounded by `timeout 60s`, passed **61 tests in 6.598s**:
24 WorkspaceGraphs, 23 CatalogAreaLoading and 14 CatalogBlueprintReading. XML has
zero failures/errors/skips/disabled cases; the existing optional real-CAF corpus
case was explicitly excluded. Tests cover all four exact cost limits, overflow,
root aggregation, cycles, atomic failure, decoded JSON keys/UTF-8, shared parser
budgets, one aliased GFF source used twice, repeated JSON structures, frozen bytes,
no native object-count growth and all nine legacy fixture types plus native Drorry.
A small JSON fixture charges 45 decoded bytes and 15 parser events independently
of its escape-encoded length. The aliased GFF is below 2 MiB encoded but above
32 MiB charged payload, so using it twice is rejected before native creation.

Profile-boundary, **129-command** coverage ledger, clang-format and whitespace
checks pass. All **13** baseline fixture hashes are unchanged. The retained
historical suffix matches `04f0ccdee` byte-for-byte with its existing SHA-256.
Evidence: `tmp/server-client-verification/blueprint-admission-{build,tests}.log`,
`blueprint-admission-tests.xml`, boundary/ledger/integrity logs and the
`blueprint-admission-verification.json` manifest.

**Simplification / final self-check:** reused the existing traversal, GFF validator,
JSON callback and runtime reflection; removed separate per-format entry budgets
and the temporary source-size vector. No new allocator, DOM cache, parser, network
message or native preview objects were introduced. Work stays O(sources + edges +
visited registered layouts); no timing improvement or process-RSS ceiling is
claimed. Layout borrows are confined to the owner-thread call and source-index
rows remain contiguous. Source/layout ranges and rejection are explicit; native
pool spare capacity and trusted callback/component allocation remain outside these
admission units. The documented admission done-criteria pass; this does not
complete native materialization or enable authoring.

**Next gate:** load frozen bytes under resident-root budgets, bind every child
ObjectHandle before callbacks, verify ownership, and roll back objects, tags and
propsets on failure. Explicit server scope and client integration then follow.
No install, promotion, GUI or GPU launch occurred. The user confirmed the November
7 event froze the whole desktop and required a restart. A fresh read of the
previous-boot kernel log found no recorded GPU reset, OOM kill, panic or lockup
around the event; suspend/resume and bus-lock warnings do not establish causality.
The desktop-freeze investigation, graphical/GPU/Windows validation, gate 2 and
the full plan remain open.

<a id="legacy-frozen-blueprint-native-ownership--implementation-contract-2026-11-08"></a>

## Frozen blueprint native ownership — implementation contract, 2026-11-08

**Tier 2 / Frame:** admission alone does not move standalone blueprints to the
server. Materialize the captured batch into owned native roots, reusing the normal
serializers and instantiation hooks. Failure must preserve published roots and
outputs and remove every new object/tag/propset. Network admission and client
routing remain subsequent integration work. No filesystem rereads, source writes,
GUI/GPU validation or kernel allocator rewrite belong in this step.

**Patterns & Conventions Found:** `catalog_blueprints.cpp` owns frozen exact bytes
and bounded JSON/GFF reference/cost extraction; `workspace_graphs.cpp:collect_workspace_graphs`
validates complete native ownership. `ObjectManager::load/load_file` use blueprint
deserialization then tag registration and instantiation. Inventories/equipment
retain Resrefs until instantiate, which otherwise loads dependencies recursively.
`ObjectManager::destroy` removes tags, propsets and components; repeated destruction
of stale full ObjectHandles is benign. `objects_array_.alloc` must be recorded
before `initialize_new_object`, because the latter can throw before make returns.
Reuse these existing boundaries and ERRARE, not an alternate editor object model.

**Actual data / cost / platform:** synchronous Linux kernel-owner thread, <=4
requested roots, <=100,000 expanded objects, <=64 ownership depth. Dependencies
are predominantly repeated Item sources; observed Drorry owns nine native nodes.
Distribution beyond fixtures is unmeasured. ASSUMPTION: selected sources and trusted
profile metadata remain stable during the call; profile instantiation operates on
its supplied new object graph and has no external irreversible side effects.
The graph can change between calls only through its owning server stage. Admission
costs are not a process-RSS bound. One temporary parsed source per unique row costs
O(unique payload + parser entries); it is released after the call. This temporary
batch is needed to reject tampered cost/reference metadata before native allocation
without reparsing per object. No persistent DOM cache is added. Native allocation and
serialization work scale with expanded objects; planning/verification is O(nodes
+ edges). No measured speedup is claimed.

**Architecture Decision / batch contract:** add a flat server owner with world,
catalog/resource/service generations and 64 indexed root slots (document ID, full
ObjectHandle, admitted count/cost). Load <=4 distinct captured roots atomically,
reuse matching resident document handles, and enforce all cost/object caps over
resident plus new roots. Retain an 18-entry fixed-layout receipt: any later layout
change for a resident type rejects even freshly acquired inputs until all resident
roots are released. Check layouts again after callbacks. Release explicit batches of distinct document IDs after
all are validated; reject stale kernel generations without interpreting handles.
This scope does not impersonate an Area or create subscription/pin policy yet.

Validate pool shape/identities, every bounded parsed source's ordered references
and recorded costs, current reflected layouts and expanded counts. Build one
contiguous breadth-first node plan per missing root, with source and child-range
indices. Allocate and immediately record every native handle; initialize propsets
and deserialize through existing type/format adapters. Bind inventory, equipment
and normalized Store slots to the prepared child handles, checking every expected
reference exactly once. Dependency instances clear copied UUIDs as the ordinary
reference loader does; root UUID behavior is unchanged and no UUID identity is
introduced. Capture complete graphs, register tags, instantiate children before
parents, then reject changed ownership. Publish slots/outputs only after success.
Reverse-plan destruction rolls back recorded handles, including partial bindings.

**Failure propagation prerequisite:** Runtime::profile_object_instantiated and
ObjectManager::run_instantiate_callback currently discard hook failures. Return a
boolean through the existing Creature/Item/Placeable/Door instantiation paths;
failed callbacks must not leave instantiated_ true. Preserve the existing soft
NWN Item-compatibility diagnostics: making that named helper mandatory would
couple non-NWN profiles to NWN data. Its removal/migration belongs to the existing
[native profile-isolation issue](../../closed/nwn-profile-core-isolation.md); this loader's
native serializers retain that known limitation. Preserve detailed existing logs and
server source/handle context. Other existing no-op instantiators retain their
behavior. No new hook interface or profile gameplay policy is required. Hooks are
per-object lifecycle calls; the outer loading/rollback transforms are batches.

**Implementation Map / Build Sequence:** extend catalog_blueprints.hpp/.cpp with
owner/load/release and reuse/refactor its parser into a temporary parsed result.
Change only the existing Runtime/ObjectManager hook result and its four callers.
Extend catalog blueprint tests for nine native types, frozen-file removal, repeated
and nested references, identical root names, resident reuse/capacity, stale inputs,
partial deserialization and release. Add a controlled failing profile hook test
using the existing temporary-package fixture; verify object/tag/component/propset
cleanup and retry. Build serially at -j2; run bounded headless native cohorts.

**Simplification / done:** no dependency loads during instantiate, no representative
allocations for costing, no pointer graph, no per-use parsing, no new serializer or
network scope. Native pointers are short borrows required by current serializers;
all planning/ownership stores indices or full versioned handles. Common dependency
nodes are Items and repeated immutable parsed sources are reused. Invalid shapes,
indices, counts, identities, costs, ownership and failed hooks reject explicitly.
Done requires native/local fixture parity and atomic cleanup evidence, then the
server scope/client integration gates continue. The desktop freeze and graphical,
GPU and Windows validation remain open.
