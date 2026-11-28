> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-legacy-equipment-retirement--implementation-and-evidence-2026-11-10"></a>

## Legacy equipment retirement — implementation and evidence, 2026-11-10

The preceding removal contract is implemented. `World` now contains only the
incarnation, kernel generation and session epochs; object maps, registration,
equipment receipts/history, EquipmentView/request codecs and transport publication
are gone. The server no longer imports the NWN equipment bridge or instantiates
configured creatures. Common views continue to use full ObjectHandles and their
existing explicit grants. Native equipment/inventory operations are unchanged.

Credentials and broker memberships now admit sessions independently of any object.
Revocation disconnects admitted peers even before they open a view. Token-configured
and brokered hosts share normal catalog startup, and brokered readiness waits for
registration. Host config v3, broker config v2 and broker wire v3 deliberately
reject old actor/permission contracts. Normal hello/dependency wire v2 is unchanged.
`tools/server/DEVELOPMENT.md` documents the new versions and limits. The earlier
review's legacy-removal finding is resolved; JSON trial parsing, string validation,
parsed-blueprint reuse and propset/storage simplifications remain separate work.

**Verified:** Linux Release builds passed with -j2 and no warnings/errors.
**356 distinct CPU/headless tests passed:** 20 common/world/broker unit, 14 native
equipment/inventory, 86 wire, four broker admission, 60 transport/workspace/view,
six actual-host startup, 28 subscriptions, 120 browser, 17 read-only panel/command
and one independent two-client process test. New checks cover epoch bounds and
exhaustion, retired messages, forged broker replies, admission without native
objects, revocation/reconnect, actor-free configured startup and old-config refusal.
Existing scoped inventory views, workspace recovery, separate caches/translations,
attached-server survival and owned-server shutdown still pass. Test processes were
sequential, <=25 cases each, with external 60-second limits; none skipped.

Nine additional actual-executable configuration cases passed: eight invalid/legacy
configs reject before readiness, and a separate broker plus module host registers,
publishes readiness and exits cleanly with the broker surviving host shutdown.
The source module hash is unchanged. Logs and fixture configs remain under
`tmp/server-client-verification/retire-equipment-hosts`; the runner is bounded to
60 seconds and records every child terminal. No real project/database was removed.

Evidence manifest: `tmp/server-client-verification/retire-equipment-verification.json`.
It binds source/binary/fixture/script/process/configuration hashes and logs/XML.
Final checks include formatting, whitespace, the 129-command ledger, profile
boundaries expanded to World/Transport, no retired server API symbols, and the
unchanged historical suffix. The simplification pass removed roughly a thousand
net lines in this change; no latency or memory improvement is claimed. No GUI,
GPU, offscreen execution or install was performed. Installed applications remain
at `2730ba0cf`; platform/graphical promotion, gameplay simulation and authoritative
editing remain unverified and the overall plan remains active.

<a id="legacy-allocation-free-utf-8-validation--contract-2026-11-10"></a>

## Allocation-free UTF-8 validation — contract, 2026-11-10

**Tier 1 / framing:** replace temporary JSON serialization used only to validate
binary-protocol strings, rule export names and workspace paths. Keep all wire
versions, byte/row budgets, NUL rules, contextual errors and atomic publication.
No other codec, ownership or authority redesign. Plan B is to retain the old
validation if strict acceptance parity fails.

**Inputs and platform:** Linux x86-64, Ryzen AI 9 HX 370, Release `-O3 -DNDEBUG`,
CPU only. Inputs are borrowed contiguous byte strings already bounded by their
caller: short resource identifiers, profile names/cells and relative paths.
Current contract fixtures contain mostly ASCII resources and both ASCII and
multibyte labels. Live frequency/distribution has not been measured.
ASSUMPTION: valid ASCII names dominate normal views — affects workload selection,
not correctness. Strings change with selected snapshots/metadata; there is no
persistent validation cache. Reads borrow only during the call; output is a bool,
with existing caller-specific errors on failure. No resource/VM/filesystem writes.

**Transform and cost:** reuse vendored Nowide's strict `utf_traits<char>::decode`
in `nw::string::valid_utf8` (`util/utf8.hpp`). Linear byte traversal, constant scratch, no allocation;
ASCII has a predictable one-byte branch. Empty input and Unicode scalar values
(including NUL/noncharacters) are valid UTF-8; callers retain their own NUL policy.
Reject overlong, truncated, surrogate, stray-continuation and above-U+10FFFF
encodings. This is a byte-batch predicate, not a separate per-string object system;
existing snapshot/export batches remain unchanged. String-view iteration is a
contiguous borrowed range, with no pointer graph or retained reference.

**Simplification:** remove JSON construction, escaping, output allocation and
exception translation from validation. Reuse the existing decoder instead of
adding another UTF implementation, LUT, cache or SIMD path. Do not remove checks
or weaken input limits. Error wording becomes subsystem-specific UTF-8 text,
retaining active error-context breadcrumbs.

**Done / evidence:** measure current and changed area encode/decode at synthetic
128/4096-object workloads and catalogue encode/decode at 1/16 synthetic 128-row
pages using committed feat.2da labels/icons. Report fixture sizes, Release flags,
CPU medians/dispersion across repeated runs; these are steady-state codec costs,
not area-opening latency. Compare strict acceptance to the previous JSON validator
for boundary sequences and short exhaustive/random byte batches, and exercise
malformed multibyte strings and embedded NUL in atomic multi-snapshot rejection.
Run relevant core strings, view/interest/rule codecs, rule freeze and workspace
path regressions, audit and format checks. Windows runtime remains unverified.

<a id="legacy-allocation-free-utf-8-validation--evidence-2026-11-10"></a>

## Allocation-free UTF-8 validation — evidence, 2026-11-10

Replaced all five JSON-only validation sites in `view_protocol.cpp`,
`rule_catalogues.cpp` and `workspace_files.cpp` with the same small Nowide-backed
`nw::string::valid_utf8` predicate. Those files no longer include JSON for this
work. No protocol versions, limits, grant rules, NUL policy, file operations or
publication ordering changed. The predicate is in focused `util/utf8.hpp`; adding
it to the broad string header initially invalidated 648 compile steps, so that
header change was removed. No persistent validation cache or new decoder exists.

**Correctness:** 263 distinct Linux CPU/headless tests passed, in sequential
processes of at most 25 tests with a 60-second timeout: String 10; complete
workspace/view/interest/propset/rule codec executable 172; rule storage/subscription
and propset capture/declaration checks 47; workspace storage/file/error checks 34.
There are no skips in those selected results. The optional private-project corpus
case was discovered as skipped and explicitly excluded; no project copy was made.

The utility compares acceptance to the former strict JSON check for all 256
single-byte inputs, all 65,536 two-byte inputs, empty input, and 16,384 fixed-seed
longer inputs (82,177 comparisons). Explicit scalar-boundary/noncharacter,
multilingual, overlong, truncated, surrogate and above-U+10FFFF cases also pass.
Area and rule-page tests corrupt the second snapshot and prove both encode and
decode preserve the entire prior output batch. Resource/cell NUL rejection and
the existing diagnostic-string embedded-NUL allowance remain intact. Rule export
failures preserve the prior generation; workspace errors retain the rejected path
and context. An initial corruption-test marker matched an integer byte instead
of text; the test now locates a unique text prefix, and the full codec suite was
rerun successfully. No production acceptance bug was found in that failure.

**Measurement:** the reusable CPU-only `rollnw_server_protocol_benchmark` target
requires no kernel startup, renderer or networking. Area inputs are synthetic
128/4096-object views with 256 tiles; catalogue inputs are synthetic 1/16-page
views populated from the first 128 rows of committed `feat.2da`. Each page has
256 ASCII strings, seven empty values, 2,971 text bytes and maximum length 17.
These fixture counts are not a claim about production area distributions.
Setup/file reads are outside timing; each iteration includes owned output
allocation/replacement through the ordinary batch API (one snapshot per batch).

Release `-O3 -DNDEBUG`, Ryzen AI 9 HX 370, Linux x86-64, pinned CPU 0; CPU frequency
scaling remained enabled. Seven repetitions of at least 0.1 seconds per case.
The original binary was retained before production edits. Initial full sweeps
and an old-binary repeat showed scheduling/frequency variation; final measurements
pair the two binaries per case and alternate their order. All wire sizes match.
The later benchmark-source change only adds fixture validity guards outside timing.

| Workload | Wire bytes | Before CPU median, µs | After CPU median, µs | CPU CV before / after |
|---|---:|---:|---:|---:|
| AreaEncode/128 | 26,624 | 131.67 | 101.04 | 2.81% / 1.59% |
| AreaEncode/4096 | 697,216 | 3607.45 | 2725.81 | 1.22% / 18.85% |
| AreaDecode/128 | 26,624 | 150.91 | 59.44 | 18.30% / 0.74% |
| AreaDecode/4096 | 697,216 | 2315.19 | 1618.07 | 0.90% / 12.44% |
| CatalogueEncode/1 | 4,583 | 24.66 | 12.63 | 1.23% / 2.78% |
| CatalogueEncode/16 | 72,548 | 389.79 | 194.08 | 0.57% / 1.08% |
| CatalogueDecode/1 | 4,583 | 43.56 | 20.29 | 0.85% / 0.55% |
| CatalogueDecode/16 | 72,548 | 701.83 | 305.15 | 2.26% / 1.37% |

The catalogue cases show 49–57% lower median codec CPU time with CV below 3%.
Three area measurements still have 12–19% CV; retain their observed medians above
without treating their exact ratios as stable gains. These measure steady-state
codec work, not complete area-opening latency or frame rate. No GUI/GPU run,
Windows runtime check, install or promotion occurred.

**Artifacts/reproduction:** build with
`env CCACHE_DIR=/tmp/ccache CCACHE_TEMPDIR=/tmp/ccache-temp cmake --build build --target rollnw_server_protocol_benchmark -j2`;
run `build/benchmarks/rollnw_server_protocol_benchmark --benchmark_min_time=0.1s --benchmark_repetitions=7`.
Bounded test runner, baseline/current binaries, paired benchmark runner/results,
XML, logs and hashes are under `tmp/server-client-verification/utf8-*`.
`utf8-verify.py` records the final source/artifact manifest before checkpoint.
Builds succeeded; the broad rebuild also reported existing Taskflow/std::function
null-dereference warnings from unchanged `preview_scene.cpp` and the existing
`root` shadow warning in `server_browser_item_preview.cpp`. Changed sources and
the final incremental benchmark/protocol builds introduce no warnings.

**Final self-check:** framed input/output/owner/lifetime and linear cost, preserved
bounded batches and explicit error policy, reused existing UTF decoding, retained
no borrowed data and added no pointer graph/cache/identity. Correctness and measured
CPU evidence are above; platform and end-to-end latency limits remain explicit.
The command ledger remains 129, profile boundary and formatting checks pass, and
the immutable historical suffix remains unchanged. Blueprint parsed-data reuse,
JSON control dispatch and the other structural-review items remain later work.

<a id="legacy-reuse-parsed-blueprint-batches--contract-2026-11-10"></a>

## Reuse parsed blueprint batches — contract, 2026-11-10

**Tier 2 / framing:** remove the repeated JSON/GFF parse and closure count between
acquisition and materialization, including selected preview dependencies. Preserve
exact acquired bytes, resource precedence, aggregate admission, current profile
layout checks, atomic native publication and both ownership walks surrounding
profile instantiation. Authority registration's additional walk remains separate.
Plan B is the existing checked loader if immutable handoff cannot preserve these
contracts. No networking, authoring or core resource-library redesign.

**Patterns & Conventions Found:** `catalog_blueprints.cpp:114` already produces
owned JSON/GFF plus references/costs; `:262` discards the parsed image after
acquiring dependencies, and `:432` reconstructs it from public mutable fields.
`catalog_views.cpp:364` checks shared resident quotas between those calls; `:514`
uses the same flow for preview assets. Existing `RuleCatalogues` demonstrates
private owned data with const inspection and atomic replacement. Reuse the actual
parsers, batch readers, count transform, contextual errors and ObjectManager.
GFF is nonmovable and already requires unique ownership of its parsed image.

**Architecture Decision / Component Design:** turn the existing source batch into
an owning, move-only prepared value. A flat `CatalogBlueprintData` retains its
current epochs, exact resource bytes, root IDs, reference-index rows and costs;
callers receive one const data accessor. Only acquisition functions construct it.
A private contiguous parsed-image vector retains the original JSON/GFF results.
Neither parsed documents nor mutable source/cost aliases escape. This ownership
boundary removes the need to prove byte/metadata equality again by reparsing;
no checksum, validation token, second loader route or cross-request cache is added.
The default/epoch constructors describe genuinely empty batches for the existing
resident validation call. Borrowed inspection data expires on replacement/move.

**Data/platform/cost:** Linux Release, one kernel owner thread, CPU only. Inputs
are at most four exact catalog roots or four registry-root requests, each closure
bounded by the existing 64 MiB byte columns, 1,048,576 structural entries and
100,000 sources/edges/expanded objects, depth 64. Observed fixtures include JSON,
GFF, repeated winning references, distinct same-key roots and changed layouts.
ASSUMPTION: live source/closure-size distribution is unknown — benchmarks describe
fixed fixture workloads, not representative production latency. Epochs/layouts
change less often than selections; resources and native objects stay pinned during
each call. Retain all parsed images from acquisition until the batch dies rather
than discard/reparse them. This increases acquisition-only retained memory but
removes its second parse/allocation; the former materialization already retained
all images. Structural/payload/source limits still bound both. There is no new
unbounded cache. Metadata and source indices are linear; GFF's unique_ptr is
required by its nonmovable API, and its pointee is borrowed only for deserialization.

**Batch contract / Data Flow:** catalog/resource request arrays -> bounded exact
bytes -> one parse per unique acquired source -> reference indices/costs and one
expanded closure count -> immutable prepared batch -> shared quota check ->
current epoch/layout/resident validation -> native allocation/deserialization from
retained images -> bind -> before/after instantiation ownership validation ->
atomic owner/handle publication. Reject invalid input before publication; cleanup
all newly allocated objects on native/profile failure. Changed resources/kernel
or reflected fixed costs still reject before allocating. Reading a failed batch
preserves the prior prepared value; failed loading preserves both it and the
native owner/output. No scalar-only path; an individual root uses a one-row batch.

**Implementation Map / Build Sequence:** (1) add a CPU-only blueprint benchmark
using the committed Item fixture and a labelled synthetic nested JSON workload,
and record baseline read+load and prepared-load timings; (2) change only
`catalog_blueprints.*` ownership/preparation and adapt `catalog_views.cpp` plus
existing tests; (3) verify and measure the same workloads. Keep compatibility
at the wire and native serializer boundaries, not for mutable internal test data.
Replace impossible post-acquisition mutations with const/move contract assertions,
stale live epochs/layout tests and malformed acquisition rejection tests; retain
existing source-disappearance, resource precedence and full rollback tests.

**Simplification / Done:** retain parser output instead of recreating it, count the
immutable closure once, and keep source inspection in one accessor rather than
many forwarding getters. Do not add a public parsed-image API or callback to bypass
quotas. Required evidence: JSON/GFF/native parity, distinct repeated instances,
move/retry lifetime, no source re-demand, invalid/stale/layout rejection before
native allocation, instantiation rollback, preview/catalog isolation and measured
baseline/current CPU costs. Format/profile-boundary/129-command audit and immutable
history checks before checkpoint. Build -j2 and sequential headless tests <=25 per
process with 60-second limits. Graphical/Windows and authoring gates remain open.

<a id="legacy-modern-server-document-formats--user-steering-2026-11-10"></a>

## Modern server document formats — user steering, 2026-11-10

The user explicitly requests removing GFF from the modern server path, while
leaving a clear place to add a different binary document format later. This
supersedes the GFF-acceptance portions of the parsed-blueprint contract above and
prior server catalog/area acceptance requirements. Core legacy import/game asset
support is a separate boundary; no user project or installed HAK is rewritten.
The user clarified: **keep legacy HAK/base-game reads only**. Therefore exact
project/catalog roots require native JSON. Registry-selected legacy blueprints
remain readable only when their winning container belongs to the module-dependency
(HAK) or base-game layer. Module, custom and override winners do not fall through
to a lower layer merely to find an allowed GFF copy. JSON winners retain ordinary
precedence. Source origin is established from registry/container membership,
never resource names or path guesses.

**Revised scope:** native project entry, authored catalog documents, area loading,
minimap extraction and blueprint preparation should use the native JSON format.
Remove authored-project GFF decoding, ARE/GIT/GIC companion assembly and legacy
catalog label extraction. Retain the bounded GFF blueprint decoder only behind
the explicit HAK/base-game provenance gate. Reject unsupported document formats with a visible resource/path
error before native allocation. Ordinary binary render assets and existing binary
wire frames are unaffected; document format is distinct from asset type and wire
version. Keep format dispatch at acquisition/decoding and the prepared-image owner,
so a later explicitly versioned binary document decoder can feed the same bounded
native admission/publication path. Do not invent a plugin registry, reserved codec,
virtual archive interface or require a future binary codec to round-trip JSON.

**Verification revision:** replace obsolete modern-server GFF acceptance cases
with explicit rejection and no-publication checks. Preserve unrelated legacy
import/core behavior and the historical evidence. Existing JSON/native fixtures,
resource precedence, current-layout/epoch checks, ownership/rollback, preview and
two-client contracts remain required. Initial GFF benchmark results are historical
baseline only; compare supported JSON cases after removal. Cover a HAK/base-game GFF winner successfully loading, a project/custom winner
rejecting without fallback, and an exact project GFF root rejecting even when a
HAK contains the same resource key. This revision is incomplete until all live server routes
are checked; passing the prepared-blueprint tests alone does not close it.

**Provenance contract:** add a generic resource-layer batch query alongside the
existing winning-container query. Equal key/output spans, duplicates retained;
unknown/invalid keys produce `unknown`; a size mismatch returns false without
writes. Owner-thread read, no allocation/retention, parent lookup follows the same
winner as `read_resources`. Cost is one registry lookup and a cold scan of known
container memberships per key; no per-resource registry-memory increase. Pointer
comparison is required to identify existing Container instances, not object identity.
The resource library reports origin only; the GFF exception remains server policy.
The prepared source owner still retains JSON/GFF images once, but the permitted
input boundary changes as above. No GFF authoring, saving or native-project fallback.

<a id="legacy-import-cleanup--contract-2026-11-10"></a>

### Import cleanup — contract, 2026-11-10

Tier 2 continuation of the native server document contract. User explicitly removes the legacy import option.

- **Patterns & conventions:** `tools/client/project.cpp:247` already selects native module/blueprint/dialog/faction serializers and `write_json_areas` combines ARE/GIT into CAF. `tools/client/project_import.cpp` runs import in a child to preserve the UI runtime. `client_cli.cpp:83` currently requires two mutually exclusive format flags; tests in `rollnw_client_application.cpp` exercise literal paths and headless launches. Reuse these paths, error returns, native serializers, and platform path helpers.
- **Architecture decision / framing:** one import output: native JSON documents plus unchanged assets. Remove `ProjectImportFormat`/`ProjectImportOptions`, legacy extraction branch, and both format flags. Import remains the explicit legacy-module conversion boundary; server documents do not silently invoke import. Keep unsupported auxiliary legacy artifacts as source material, labelled GFF and unavailable through server resource reads; no silent deletion. Palettes already have a native JSON serializer and will use it. Journal has no native JSON reader/writer; adding its authoring support is separate coverage work.
- **Real data:** committed DockerDemo.mod supplies module metadata, paired area resources, scripts and support resources; tests add creature blueprints. Native conversion is the supported common path. Archive sizes and inventories vary; no frequency distribution is claimed. Inputs are stable local files for one import job; dependency registry comes from the opened module. Missing dependencies/invalid documents fail with context and preserve diagnostic partial output, as today.
- **Component design / batch contract:** `import_module_project(module_path, project_dir)` transforms the archive's resource batch into the existing native project hierarchy; one module container is a true singleton per job. Resource rows own bytes through conversion; area groups own their temporary native handles and release them after serialization. UI owns one child process; no new shared state or pointer-heavy hot path. CLI and API have no format selector. `initialize_project` writes a native module path in its manifest.
- **Cost / platform:** Linux CPU and filesystem IO, with Windows/macOS path support retained; import reads source/resources and writes only the chosen destination. Work scales with archive bytes plus expanded area graphs. Removed output mode adds no runtime memory; conversion cost was already paid by native imports. No latency claim; graphical checks remain excluded.
- **Implementation map / sequence:** remove options and legacy branch in project.hpp/cpp; update CLI, child argv, documentation and callers; enforce modern server formats separately at module/catalog acquisition; verify CPU import, native project loading, malformed inputs, literal paths, unsupported flags, and allowed installed-resource GFF reads. Preserve source files and unrelated destination files.
- **Simplification:** questions 1 and 8 remove the output mode and separate extraction visitor; question 2 retains one conversion path. No codec registry or proposed binary format is implemented. The prepared-document boundary is sufficient for a later explicit codec.
- **Done / disproof:** no legacy import API/CLI option remains; current native import fixtures load under server native policy; deprecated flags reject before output creation; HAK/base GFF exception and failed-batch atomicity still pass. Any lost authored values, implicit GFF server decode, or mutation of source inputs fails acceptance. Windows runtime remains unverified here.

<a id="legacy-integration-review--contracts-and-remaining-limits-2026-11-10"></a>

### Integration review — contracts and remaining limits, 2026-11-10

Native module startup also reads `repute.fac` through FactionSystem. That input
must follow the same provenance policy: native FAC JSON in ordinary winning
layers, legacy GFF only from the winning installed HAK/base layer. Validate FAC
version and array shapes before decoding; stage the faction table and name index
before publication. Malformed replacements retain both prior tables. The legacy
module import path retains its existing decoder. This is a singleton startup
service, not a new protocol or resource-library decoding policy.

The committed custom creature palette has no RESTYPE metadata but does contain
CR=14 and faction `Hostile`. Native palette conversion must preserve those actual
node values rather than infer their presence from a filename or palette type.
Read optional JSON fields by presence and emit meaningful stored values, retaining
the existing explicit UTC defaults. Verify values directly against the imported
GFF node; comparing two JSON serializations alone would miss the same omission
on both sides. Reuse the existing serializer, with no new format version or mode.

**Remaining follow-up:** ResourceManager's existing `load_module` and
`load_module_haks` mutators do not themselves reject a frozen registry;
`build_registry` returns without rebuilding when frozen. A test setup exposed
this misuse. Normal kernel startup constructs an unfrozen manager, and this slice
keeps callers on that lifecycle. A later bounded resource-lifecycle change should
make the mutator contract enforceable and test stale winner/generation behavior.
Do not silently expand this format-removal slice into a registry rewrite.

**Import durability limit:** imports still write destination resources in place.
Conversion/resource-write failures do not switch an existing manifest to the new
native module path, and source archives/unrelated destination files are preserved;
this is not a whole-project transaction. Partial diagnostic output remains on
failure. Journal has no native codec and remains preserved source material,
unavailable through the server's authored-document route. Future native Journal
support and a future binary document codec remain separately designed work.

<a id="legacy-authoring-priorities--user-directed-design-revision-2026-11-10"></a>

## Authoring priorities — user-directed design revision, 2026-11-10

**Status and precedence:** add these five work items to the authoritative plan.
After the current native-document/import cleanup, design the shared mutation
contract and slot-level conflict/history model before adding more editing
families. Then design compact durable commits/checkpoints, sparse area deltas,
and transient presence, in that order. This revises the earlier bespoke
three-field rollout and the intended long-term per-edit file-drain policy;
it does not replace the currently verified implementation or its durability
contract until the replacement passes its own gates. Read-only behavior remains
in force. No claim here that enabling writes is a switch.

**Tier 2 framing / observed inputs:** Linux owner-thread native objects,
profile-declared propset schemas and named information, selected authored text,
129 audited command registrations plus direct UI/script writers, and ordinary
version-controlled JSON project files. Reuse existing ObjectHandles, grants,
request streams, batch codecs, bounded transfers, native prepare/apply routines,
SQLite storage and the normal client. No widget-specific wire protocol, alternate
editor, EntityId allocator or network logic in the core resource library.

Current source inspection confirms `workspace_protocol.hpp` still has two fixed
text operations and three `ObjectTextField` identities. `WorkspaceStore` stores
complete replacement bytes and drains the accepted batch before another mutation.
However, `WorkspaceObjectBinding` already has field versions, and the existing
design explicitly distinguishes field conflicts from document revisions/file
hashes. Preserve and generalize that requirement; do not describe whole-file
hashing as the intended user-conflict unit. The current read-only subscription
code uses baseline capture and `reconcile_view_subscriptions` resync; the cited
`refresh_view_subscriptions` / `PropsetDeltaView` path is not present in this
revision. Sparse updates need implementation and acceptance, not just renaming.

ASSUMPTION: “roughly 80%” field/array editing, 8–64 concurrent editors and a few
hundred bytes per operation batch are proposed workload estimates, not measured
usage. Classify the complete audit ledger before using that coverage estimate.
Schema/layouts are stable per generation; slot values and presence vary per edit
or tick. Project checkpoints change less frequently than accepted edits.

<a id="legacy-1-shared-schema-driven-mutation-batches"></a>

### 1. Shared schema-driven mutation batches

Define one versioned batch contract around live target, negotiated component/
propset and field identity, optional element/text-slot selector, expected version
and before/after typed values. Reuse `PropsetManifest`, declared shapes/extents,
and the native authored-text/resref adapters. The suggested
`{target, component_kind, field_id, before, after}` is a semantic sketch, not an
approved packed layout: current manifest IDs are uint32 and generation-scoped;
local Runtime TypeIDs, offsets and field indices must not leak into the wire.
Resolve schema bindings once per generation; validate each whole request's live
scope, write grants, types, sizes, references and profile rules before publication.
Read exposure/audience never implies write permission. Unknown schemas/fields,
wrong generations/types, invalid handles and exceeded byte/row budgets reject.

Use flat target rows with offsets into bounded typed value buffers, following
existing propset snapshots. Individual edits use the same one-row batch path.
Server-owned inputs/outputs outlive decoding and asynchronous delivery; no VM or
native pointers cross the boundary. The common scalar/fixed-element path visits
changed rows; ordered-array insertion/removal needs explicit collection identity
and structural-version rules. A raw index alone is insufficient after reordering.

Capture the actual complete effects, including profile side effects, and derive
inverse rows from those effects. Swapping validated before/after values works for
reversible field assignments; it is not permission to reverse an arbitrary
command or bypass policy. Inventory transfers, create/delete, terrain constraints,
blueprint propagation and other compound operations still need audited semantic
adapters/read-write sets, carried through the common request/outcome machinery.
Gameplay/console and toolset reuse the same admitted transforms where applicable.

**Cost and gate:** owner CPU and owned memory scale with touched rows, value bytes
and actual policy work. No performance result yet. Demonstrate scalar, array,
text/resref and compound-effect cases under two differently shaped profiles,
including one without NWN feats/classes; migrate existing text intent without
adding a protocol per tab. Audit every enabled direct writer and command route.

<a id="legacy-2-slot-conflicts-and-personal-compensating-undoredo"></a>

### 2. Slot conflicts and personal compensating undo/redo

Use `(world, full ObjectHandle, component/schema, field, selector)` as the live
conflict unit, plus structural/ownership and cross-field dependencies where a
policy reads them. Independent objects and independent fields in one CAF must
not conflict merely because the document revision advanced. Keep document
revisions for checkpoint/view ordering and hashes for external-file integrity.
Compare expected slot versions as well as canonical values: change-away-and-back
must not erase an intervening write. Object generation and incarnation prevent
slot reuse from becoming accidental identity continuity.

Record exact effect/inverse batches by stream. Undo requests select a retained
server history entry; the server validates its inverse against current affected
slots. Unrelated remote edits survive. Overlapping edits reject cleanly, and
redo is based on the accepted undo effects/guards. Define consecutive personal
undo/redo rebasing, structural arrays, side effects, history expiry and restart
before enabling controls; do not blindly swap a client-supplied batch.

**Cost and gate:** compare/version storage scales with admitted slots/dependency
sets, not whole area contents. Verify two users changing disjoint objects in one
area, distinct fields on one object, overlapping/ABA changes, owner changes,
deleted/reused handles, and multiple undo/redo steps with interleaved remote edits.
All failures preserve authoritative state and return one durable stream outcome.

<a id="legacy-3-compact-durable-commits-coalesced-native-file-checkpoints"></a>

### 3. Compact durable commits; coalesced native file checkpoints

Keep automatic saving server-side and ordinary JSON files as the editable/VCS
project representation. Replace per-edit serialization/hashing/full replacement
storage only after a completed recovery design. Proposed flow: validate/prepare
bounded effects -> durable SQLite operation/outcome transaction -> publish native
effects and subscribed deltas -> mark owning documents dirty. Temporary mutation
used for preparation must be invisible and reversible. Never broadcast success
or leave observable effects before durability; uncertain SQL outcomes fence new
writes until reconciliation. A post-commit publication failure remains committed
and must recover, not be reported as rejection.

The cold path coalesces dirty documents into versioned native snapshots, serializes
CAF/UTC/etc., and publishes a coherent checkpoint through the existing atomic
file/durability principles. A captured snapshot may be serialized off-thread only
if it owns all needed data; workers must not borrow mutable native graphs/VM state.
Track checkpoint commit and dirty generation so a late write cannot clear newer
changes. Keep accepted operation records until the complete checkpoint and its
metadata are durable. Explicit save/files-written and future version-control
commit barriers wait through a selected commit; clean shutdown drains, but crash
recovery cannot depend on shutdown. No automatic VCS actions.

**Mandatory design decisions:** live ObjectHandles do not survive process restart.
Specify durable operation targets/rebinding, checkpoint identity, schema/profile
compatibility and exact replay without rerunning nondeterministic policies before
relying on an operation log. UUID remains undecided; do not persist raw handles
as though they were stable identities. Specify idempotent outcomes, multi-document
atomic recovery, replay bounds, journal compaction, external file changes and
files-only copying while dirty. Bound journal/snapshot memory and disk growth;
disk-full/checkpoint failure requires visible status and defined admission
backpressure, not unlimited accumulation or loss of acknowledged edits.

**Evidence/cost:** the retained area-save probe measured a 4,291,769-byte output
at 19.001 ms median / 24.279 ms p95, including serialization/write/rename but
excluding fsync-backed commits. Smaller observed areas took 0.183–0.924 ms median.
This supports removing large-file work from each edit, not a general latency
claim. “Sub-millisecond hot path” is an unverified target for validation/native
work, not a promise for durable SQLite/fsync acknowledgement. Measure owner CPU,
Saved p50/p95/p99, journal bytes, checkpoint/replay time and peak memory separately,
with one/two/multiple editors and small/median/largest fixtures. Crash every
acceptance/checkpoint boundary and prove no acknowledged edit is lost or replayed
twice before replacing the current pending-file store contract.

<a id="legacy-4-sparse-areaobject-presentation-deltas"></a>

### 4. Sparse area/object presentation deltas

Add bounded inserted/updated/removed object and model-reference rows keyed by
full ObjectHandle, with independent changed tile/environment rows where needed.
Reuse the shared game/toolset presentation structures and transport compression;
carry data, not GUI descriptions. Capture from the committed touched-object set
rather than rescan/encode every area per peer. Share source capture among peers
where grants/selections permit, then filter authorized payloads. Account for
appearance dependencies, model lifetime, area membership and removal cascades.

Require baseline identity, world/subscription/source generation, ordered sequence
and commit barriers. Install the complete validated delta atomically. Unknown
models, stale handles, invalid extents, missing/out-of-order data or backlog
failure trigger explicit resync; retain full snapshots for initial load/recovery.
Never silently discard an update or install a half-updated scene.

**Evidence/cost and gate:** the recorded synthetic `AreaEncode/4096` is 697,216
bytes (about 681 KiB), with an observed 2.72581 ms CPU median and 18.85% CV. It is
codec-only evidence, not a reliable per-edit/network latency estimate. A proposed
48-byte object/~64-byte update is a sizing target pending layout/version/framing
and compression measurements. Prove byte-identical final views versus full
recapture after movement, rotation, insert/remove, model/appearance changes and
mixed tile/object batches; benchmark sparse and dense changes across peer counts,
including recovery after interrupted/reordered transfers.

<a id="legacy-5-bounded-transient-peer-presence"></a>

### 5. Bounded transient peer presence

Use an owner-thread contiguous session table plus dirty flags, provisioned for an
explicit negotiated host cap (proposed 8–64). Rows contain session, catalog/root,
selected ObjectHandle and optional finite cursor position; include incarnation
and sequencing in the surrounding protocol. Broadcast only changed rows at bounded
tick cadence to authorized peers subscribed to the same root. Disconnect, timeout,
root close and permission revocation remove presence. No SQLite records, history,
locks, persistent collaboration objects or separate pub/sub framework.

Keep presence advisory: selection badges and gesture ghosts never mutate authored
objects or grant access. Coalesce intermediate cursor updates and use bounded
queues. Zero allocations is a goal for steady-state row updates, not a claim
about the entire encoder/transport. The sample struct's proposed 36-byte footprint
is not a wire/ABI guarantee; measure actual layout, framing, allocations and bytes
for the chosen cap. Linear table scans are appropriate at that bounded scale;
no pointer graph is needed. Verify no cross-root information leakage, stale-session
reuse, invalid coordinates, disconnect cleanup and independent client presentation.

**Simplification / next design gate:** reuse the schema and one mutation envelope;
retain exact changed effects once for durability/history/delivery; coalesce file
materialization and cursor traffic; keep full snapshots only for initial load,
dense-change decisions and recovery. Do not build a generic GUI server, promise
all commands are field writes, or introduce a scheduler/VM rewrite. Before coding
these replacements, finish explicit layouts, limits, permissions, lifetime,
crash/replay/identity and slot-version contracts plus a measured validation plan.
The open decisions above live here in the single plan; historical evidence below
is unchanged. This addition records direction and acceptance gates, not completion.


<a id="legacy-native-documents-and-prepared-blueprints--evidence-2026-11-10"></a>

## Native documents and prepared blueprints — evidence, 2026-11-10

**Implementation:** acquisition now owns immutable parsed blueprint images and
validated closure counts through materialization, with live epoch/layout and
resident-budget checks retained. The before/after native ownership checks remain;
authority registration still collects its own graph. Exact project roots, area
loading/minimaps, startup metadata and client authored-document requests require
native JSON. Winning installed HAK/base GFF dependencies remain supported; a
project/custom/override winner does not fall through to a lower allowed copy.
Faction startup applies the same native/provenance policy and publishes only
validated complete tables. The resource manager reports generic origin; it owns
no server protocol policy.

Import now has one output mode and one CLI:
`rollnw-client import <module.mod> [project-dir]`. Both old format flags reject
before creating output. Palettes use native JSON and retain actual CR/faction
values even when source RESTYPE is absent. Existing unrelated/legacy destination
files and source modules are preserved; successful reimport switches the manifest
to the native module path. Partial output on failure remains the documented
nontransactional limitation. No project migration or user-data deletion occurred.

**Verification:** successful Linux Release builds of client, server, general
and focused test targets, and the blueprint benchmark, using `-j2`. **380 distinct
headless tests passed**, in sequential processes of at most 25 tests with external
60-second limits: imports/CLI/child import 34; resource/faction/palette 26;
blueprints 30; area/preview loading 31; profile displays 63; helper previews 12;
subscriptions 28; browser/cache/assets 103; transport 39; local server 13;
independent panel processes 1. Coverage includes GFF rejection before native
allocation/cache publication, installed-resource precedence, immutable move/retry,
source removal, current layout/epoch rejection, rollback, native parity, two
readers, reconnect and owned-server shutdown versus attached-server survival.
No authored documents are transferred for projected object/area views.

Review additionally caught and fixed custom-palette metadata omission and malformed
native faction array acceptance. Verification initially exposed a missing complete
Gff test include, frozen-registry setup, positive fixtures that still assumed GFF
project/override admission, comparison through resource keys invalidated by kernel
restart, and a test-only Area cleanup leak. Corrected fixtures preserve value,
ownership and object-count assertions; saved initial failures remain in evidence.
The final build reports the existing `root` shadow warning in unchanged
`server_browser_item_preview.cpp`; no new production warning is introduced.

**CPU measurement:** retained the original benchmark binary and compared supported
JSON cases only. Source fixtures: Item root 1,297 bytes; synthetic 128 references
to one Item, root 5,919 bytes / two sources / 129 native objects. Setup is excluded;
both paths include native load and release, and AcquireLoad includes acquisition.
Linux x86-64 Ryzen AI 9 HX 370, Release, pinned CPU 0, frequency scaling enabled.
Initial seven-repetition sweeps showed substantial variation; a second comparison
pairs binaries per case, alternates order and uses nine repetitions of at least
0.2 seconds. Recorded paired CPU medians:

| Workload | Before, µs | After, µs | CPU CV before / after |
|---|---:|---:|---:|
| Acquire/load, one Item | 189.07 | 177.78 | 8.27% / 9.07% |
| Acquire/load, 128 references | 19,209.13 | 18,361.41 | 12.67% / 12.33% |
| Prepared load, one Item | 171.81 | 154.24 | 11.45% / 13.00% |
| Prepared load, 128 references | 18,713.18 | 19,563.15 | 12.56% / 14.15% |

These noisy/mixed results do **not** establish a stable end-to-end speedup or
regression. The verified change removes repeated parsing and closure counting;
no area-open/FPS claim follows. Acquisition retains parsed images longer under
existing structural/source budgets; peak memory was not measured. Further latency
work must measure the remaining native/ownership work on representative graphs
before removing checks or changing scheduling.

**Evidence and limits:** `tmp/server-client-verification/blueprint-*` contains
build logs, initial failures, final XML/test lists, bounded runners, baseline and
paired benchmark outputs, and the final source/artifact/fixture hash manifest.
`blueprint-verify.py` checks the 129-command ledger, profile boundary, formatting,
whitespace, removed legacy-import API symbols, expected test coverage and fixture
integrity. It also verifies the retained historical suffix is byte-identical to
`04f0ccdee` (SHA-256 `f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`).
No GUI/GPU, Windows/macOS runtime, private-project corpus, install or promotion
was run. Installed applications remain unchanged. Final self-check: batch limits,
ownership/lifetime and rejection behavior are explicit; existing serializers and
path helpers are reused; no codec framework, persistent identity or new authoring
route was introduced. The user-directed authoring priorities above are recorded
as the next completed-design requirement, not implemented by this checkpoint.

<a id="legacy-shared-mutation-foundation--native-primitive-contract-2026-11-10"></a>

## Shared mutation foundation — native primitive contract, 2026-11-10

**Tier 2 / Frame:** first build the checked native batch primitive needed by the
schema-driven authoring design. This is a prerequisite, not the writable server
or completion of the mutation/conflict design. Reuse existing propset descriptions
and owned typed snapshots; do not add a widget edit opcode or a second schema.
The present scalar/fixed/existing dynamic primitive storage can be updated without
allocating after preparation. Structural arrays, text/resref, compound policy,
server slot versions, undo and persistence remain explicit subsequent steps.
Plan B is to leave unsupported storage read-only; never route it through unchecked
JSON deserialization or claim rollback through allocating setters is atomic.

**Patterns & Conventions Found / actual data:**
`smalls/propset_snapshot.hpp:11` sets existing 128-row, 16-owner, 128-value/page,
65,536-element and 1 MiB capture bounds. `propset_snapshot.cpp:56,135` binds and
captures int32/newtype, float and bool in scalar/fixed/dynamic shapes without
creating absent propsets. `Runtime::write_struct_value_field` and the integer
array helper are trusted scalar setters, not checked transactions. The component
array setter allocates a temporary vector (`ObjectValueComponent.cpp:83`), and
ordinary propset writes may allocate profiling entries. Retrying those setters
in reverse cannot guarantee atomic rollback after allocation failure.
`PropsetPool` already owns live entry/field layout and dirty masks; component
arrays already own contiguous primitive element storage. Reuse that storage.

Inputs seen in NWN include abilities int[6], class slots int[8], scalar challenge
rating and dynamic integer skills/feats. Existing alternate `Resonance` fixtures
have charge/int, phase/float, awake/bool, bands[3] and dynamic history/samples/gates,
without NWN feats or classes. TextRef, ResRef, strings, structured collections and
reference collections are distinct unsupported snapshot types; this native API
must reject them instead of reinterpretation. ASSUMPTION: production edit-size
and type frequency distributions are unmeasured — retain current snapshot caps,
make no “80% of edits” or latency claim, and use fixtures for correctness only.

**Architecture Decision / batch transform contract:** add
`Runtime::apply_propset_fields(bindings, expected, desired, error) -> bool`.
The two snapshots use the existing field rows and typed value buffers; no new
public value union or mutable binding wrapper. Rows/metadata must match exactly
(owner, binding, primitive, present, total, first, offset, count). Both inputs
are caller-owned and immutable for the call. Count-one is the same batch path;
zero fields with empty buffers is a successful no-op with a valid binding epoch.
Nonempty rows require existing components, exact nonempty ranges and unchanged
array extent: no implicit creation, resize, insertion, deletion or clipped writes.

Validate 0..128 rows across <=16 live full handles, count 1..128 per row,
<=65,536 elements per source array, <=1 MiB owned input bytes per snapshot;
reject unused/overlapping/out-of-range typed payload and overlapping native field
selections. Each primitive column is packed in request-row order with contiguous
offsets beginning at zero, exactly as capture emits; reordered payload slices
reject even when they cover the same values. Reuse the capture path for
authoritative expected-value checking without repair/materialization. Validate current Runtime/pool identity and live
reflected binding layout before storing. Integers retain exact int32/newtype
storage; expected and desired booleans must be 0/1 and floats finite. Native
boolean object representation follows the existing Runtime invariant; this is not
a corrupted-memory recovery API. Compare/copy float bits, preserving signed zero
and rejecting NaN/infinity. Profile value ranges, permission and
cross-field policy belong upstream; this function grants none of them.

**Component Design / Data Flow:** checked batch shape and bound -> current layout
and native destination/header preparation -> authoritative owned snapshot -> exact
expected-value/extent comparison -> prepared changed spans -> nonthrowing stores -> mark
only changed owning fields dirty. All allocation, diagnostics, type lookup and
possible failure occur before publication. Publication runs no script, callback,
GC, formatting, allocation or container growth; do not call the existing allocating
component setters in that phase. Values and dirty metadata are unchanged on any
reported failure. Skip unchanged selections; copy each changed contiguous span
as a whole (unchanged elements within it retain identical bits), then mark its
field. This needs only <=128 replacement spans, not one allocated record per
element. An entirely unchanged batch sets no additional dirty flags. Swapping
expected/desired reverses values through the same checked path, with normal dirty marking; this is not personal undo or ABA
protection. No slot counters, network packets or persistent writes are added.

**Implementation Map / ownership:** extend `smalls/runtime.hpp` with the checked
batch API, implement alongside existing snapshots or in `smalls/propset_edits.cpp`,
and add only narrow internal primitive-storage access in `PropsetPool.*` /
`ObjectValueComponent.*` if necessary. No mutable IArray cast or broad new virtual
array API. Native addresses are temporary borrows resolved after checking full
handles/types and held only within this synchronous owner-thread call. This is
the justification for pointers in the final store loop: they address existing
chunk/component allocations, avoiding repeated lookup after publication begins;
no pointer is retained by a caller or transmitted. Bindings and values otherwise
use contiguous rows and indices. Tests belong to the existing focused workspace
native test target, with a dedicated propset-edit source if that keeps fixtures
local. Extend CMake only to include that source.

**Platform/cost/simplification:** Linux Release on the current host, one kernel
owner; no concurrent VM execution, service replacement, object destruction or
array mutation during the call. Preparation visits selected rows/values and uses
bounded prior-row checks already present in capture; publication is linear in
values within changed selected spans and their field marks. Temporary memory is
bounded by selected snapshots and <=128 resolved destination spans, not the full objects/areas. A
destination pointer is a borrowed address, not an ownership allocation. Questions
1/2/8 remove per-widget protocol structs, re-parsing, rollback machinery and general heap-value
mutation from this step. No performance target is asserted; measure before making
latency/allocation claims beyond inspection of the publication loop.

**Build Sequence / done:** implement native stores and separate tests, then review
publication for all possible failures; build -j2 and run sequential CPU/headless
batches <=25 tests with external 60-second limits. Cover both profiles, mixed
owners/types/shapes, fixed elements beyond index zero, exact reversible values,
empty/no-op, unchanged siblings, dirty-mask semantics, malformed payload/overlap,
absent component without creation, missing/changed array storage, stale values,
wrong owner/runtime/bindings and numeric/batch limits. A failure after any visible
store or lost dirty notification disproves the design. Existing snapshots/text,
profile-boundary and 129-command audit must remain passing; no GUI/GPU or install.

<a id="legacy-shared-authority-design-facts-and-remaining-decisions"></a>

### Shared authority design facts and remaining decisions

The first primitive does not close these required decisions. `WorkspaceBindings`
still has three fixed field versions; generalize to declared slot identities and
bounded changed-slot version storage separately from object/document ownership.
Pool dirty bits are not versions (fields >=64 share an all-dirty marker), and some
reads dirty heap fields; they cannot detect ABA. Every enabled native/script/
console writer must participate in authoritative version publication. Version
exhaustion rejects before publication; unexpected untracked writes must invalidate
affected editing scopes rather than silently keep valid-looking conflict tokens.

Remote Details currently drops local TypeIDs/offsets and supplies profile-authored
text keys. Those keys are not `ObjectTextField` wire enums. Add explicit mapping
from selected information fields to generation-scoped writable identities,
operations, selectors and current typed values/versions. Keep widgets/layout local,
write permissions separate from read audience, and profile policy server-owned.
Native text preparation must group changed selectors against current complete
LocStrings; replaying an old whole string would overwrite unrelated translations.
Empty present text remains different from absence. Retain read-only policy guards
alongside write effects, and design consecutive personal compensation/redo rebasing
before implementing history. Current server tests do not yet prove ABA or personal
undo semantics. The store has no typed history-read/guard-update API today.

Ordered Sound references, Encounter structures and variables need structural
revision/selection semantics; class slots and appearance have policy side effects;
inventory changes ownership, tile erasure may remove doors, and lifecycle/import
can span documents. Reuse one mutation/outcome mechanism without pretending these
are arbitrary scalar writes. Compact operation-log recovery still requires durable
target rebinding and schema/profile/checkpoint identity. Live ObjectHandles and
graph parent/index coordinates are not persistence identities; UUID stays undecided.
These open contracts remain here for the next design gate, with no live authoring
exposed by the native primitive prerequisite.

<a id="legacy-native-primitive-mutations--implementation-and-evidence-2026-11-10"></a>

### Native primitive mutations — implementation and evidence, 2026-11-10

Implemented `Runtime::apply_propset_fields` in `smalls/propset_edits.cpp` over the
existing owned snapshot columns. Selected live descriptions, original pool field
offsets, full native handles, component owner tuples and exact array extents are
validated before capture or publication. Private pool/component helpers expose
only synchronous primitive byte spans. The final phase copies changed selections
and uses the existing dirty-mask behavior, including static-flag clearing and the
all-fields fallback above index 63. No new wire message, server command, UI route,
persistence representation or profile-specific field policy was introduced.

Source review confirmed that allocation, diagnostics and potentially failing
operations precede the first store. At most 128 replacement spans are prepared;
the earlier per-element temporary store vector was removed. Invalid numeric
payload diagnostics identify expected/desired input and the column index/value,
capturing context before unwinding. Canonical payload order and exact finite
float bits are checked, including signed zero. Reversal through swapped snapshots
is tested as a value transform, not claimed as personal undo or ABA protection.

**Verification:** Release `rollnw_workspace_targets_test` built with `-j2`.
The first build exposed a possible null dereference in the new test helper;
one checked local header borrow fixed it, and the final incremental build had no
warnings. All **65 distinct tests passed**, zero skipped, in four sequential
processes capped at 25 cases and an external 60-second timeout: 21 new native
mutation cases, 36 existing propset snapshot cases, and 8 authored-text cases.
The new tests use both a profile without NWN classes/feats and real NWN
stats/levels. They verify mixed primitive shapes/owners/newtypes, nonzero fixed
indices, reversible values, no-op/empty batches, dirty flags, canonical packing,
native overlap, absent/changed/missing storage, wrong component ownership,
forged/stale handles, stale Runtime/layout bindings and all declared numeric,
row/page/owner/array/payload bounds. Numeric diagnostic context is asserted.

Evidence is retained under `tmp/server-client-verification/propset-edits-*`:
initial/final build logs, exact test selections, process records and XML results,
plus the final source/artifact hash manifest. The 129-command audit, profile
boundary, formatting and whitespace checks are required by that manifest.
Source fixture hashes and the immutable retained-history suffix are checked
against the preceding checkpoint. No GUI/GPU, Windows/macOS runtime, installation,
promotion or private-project execution is part of this verification. No allocation
failure injection or latency/throughput benchmark was run; the no-failure
publication conclusion is source review plus rejection tests, not an injected
allocator-failure result or a performance claim.

**Final self-check:** input/output ownership, bounds, common present-field path,
owner-thread lifetime and rejection behavior match the contract above. One batch
API handles count one and empty input. Temporary pointers are justified only for
the synchronous final stores; existing indexed bindings and typed columns remain
the external contract. The simplification removes per-element store records and
fallible rollback. Unsupported storage stays outside this primitive. The next
design gate remains writable profile schema/selection mapping and authoritative
slot versions, followed by personal history and compact durable logging; existing
read-only application guards remain in place.

<a id="legacy-profile-assignment-declarations--contract-2026-11-10"></a>

## Profile assignment declarations — contract, 2026-11-10

**Tier 2 / Frame and Architecture Decision:** make raw primitive assignment an
explicit selected-profile declaration, compiled with the existing information
bindings. The completed native storage primitive does not decide which fields
are semantically assignable. This configuration gate supplies that missing fact;
it does not enable mutation requests or replace the remaining slot/version,
policy-effect, text, history and durability gates. Plan B for a field with rules
or side effects is to leave it undeclared until its semantic adapter is designed.

**Patterns & Conventions Found / data:** `smalls/runtime.cpp:550` signature-checks
optional profile hooks; `profile_displays.cpp:765` copies rooted, bounded owned
declaration arrays. `propset_replication.cpp:310` resolves/sorts names once into
the existing manifest and native field bindings; `view_subscriptions.cpp:471`
publishes them atomically under a greater schema generation.
`tools/server/main.cpp:344` reads the selected profile before readiness. Reuse
these paths, `require_with_context`, `string::valid_utf8` and the existing
4,096-field/256-byte-identifier/1 MiB metadata bounds. No new field-ID universe,
schema copy, callback dispatcher, operation bitmask or wire format is needed.

Real fields include scalar, fixed and dynamic primitive storage; an alternate
Resonance profile supplies unconstrained charge/phase/awake fields and primitive
arrays. NWN appearance invokes policy and captures additional effects
(`nwn1/creature.smalls:1803`, `tools/client/object_edits.cpp:5922`); Sound mode
changes two fields, and class-level checks read class IDs and rule ranges. None
becomes assignable from its primitive type or UI editor. ASSUMPTION: the size and
frequency of actual assignment declarations are unmeasured — this is stable
per-generation startup metadata, bounded by existing exported field limits.
The common current production case is an absent hook: no eligible fields.

**Component Design / batch contract:** add optional
`propset_assignments() -> array!(core.replication.Assignment)`, whose rows contain
only `schema:string` and `field:string`. Provide the matching native owned
`PropsetAssignmentDefinition` rows and
`Runtime::profile_propset_assignments(output, error)`. The hook/type explicitly
means direct assignment of the native primitive domain with no required profile
callback or dependent authored write; it is not arbitrary command execution.
Native newtypes may still have semantic constraints, so profiles must not opt
them in merely because their storage is integer. Missing hook/empty output means
none; malformed signature fails profile startup. Hook failure or invalid output
preserves the caller's previous rows with captured diagnostic context.

Accept 0..4,096 unique schema/field pairs; each identifier is 1..256 valid UTF-8
bytes without NUL, and total owned declaration storage is <=1 MiB. Reject invalid
text, duplicates or bounds before publication. Strings are copied while rooted
and survive compaction/service destruction; no VM borrow escapes the call.
Singleton cases use this same list path; only the per-world configuration is a
true singleton.

Extend `declare_propset_views` and `register_view_information` with the optional
declaration span. Every pair must already be exported in the staged existing
manifest; unknown/unexported names reject rather than silently exporting them.
Compile one byte per existing local field into `PropsetBindings`, with a bounded
`assignment_allowed(schema, field)` metadata query that returns false for unknown
IDs. Primitive type, shape, extent and maximum come from the existing manifest.
Keep dynamic primitive eligibility representable here; remote element admission
still requires structural and slot versions. Do not invent a smaller reflection
schema for this configuration gate.

The eligibility vector is owned beside existing bindings, at most 4 KiB, and
changes only with the world/schema/runtime generation. Publish it with the same
staged information registration; a change requires a greater schema generation.
Local binding of received read metadata and ordinary field-only declarations
default to no eligibility. Eligibility is server-local and never an object grant:
read audience neither grants nor denies assignment by inference. Host grants,
scope, profile operation policy and conflict validation remain separate.
No production NWN field is opted in by this checkpoint.

**Implementation Map / Data Flow:** extend `smalls/propset_views.hpp`,
`scripts/core/replication.smalls`, `smalls/runtime.hpp/.cpp` and
`smalls/profile_displays.cpp` for declaration type, signature and owned copy;
extend `server/propset_replication.hpp/.cpp`, `view_subscriptions.hpp/.cpp` and
`tools/server/main.cpp` for cold compilation and startup publication. Tests reuse
`tests/server_propset_replication.cpp` alternate-profile and native NWN fixtures.
Flow: selected hook -> rooted owned named rows -> bounded validation -> existing
staged manifest lookup -> aligned eligibility bytes -> atomic authority publish.
No object, authored component, dirty flag, project file or permission is written.

**Cost / simplification:** Linux owner-thread startup, no concurrent service
replacement. Name validation/sorting and lookup are bounded by 4,096 declarations
and existing manifest size; retained cost is <=4 KiB per compiled binding set.
Identifier strings are cold owned data; hot eligibility lookup uses schema/field
indices and the existing flat field offsets, with no pointer graph. No benchmark
or performance improvement is claimed. Simplification questions 1/2/8 remove
another schema/ID system, copied value-type declarations, mutation dispatch and
per-widget permission machinery. Compilation happens once per generation.

**Build Sequence / done:** implement runtime and server integration in separate
owned files, then tests and source review before a sequential `-j2` build. Verify
missing/empty/malformed hooks, scalar/fixed/dynamic/native-newtype references,
unknown/unexported/duplicate/oversized declarations, strict identifiers, output
preservation, compaction, runtime replacement, reordered fields and independence
from read audience. Registration failure must preserve prior eligibility and
generation. Confirm normal NWN defaults to none and read-only host behavior is
unchanged. Run headless batches <=25 cases/process with external 60-second limits,
existing snapshot/native-edit/text and information-registration regressions,
profile boundary and the 129-command audit. No GUI/GPU or installation.
