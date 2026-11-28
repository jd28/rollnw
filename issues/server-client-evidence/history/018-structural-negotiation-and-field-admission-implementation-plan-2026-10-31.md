> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-structural-negotiation-and-field-admission--implementation-plan-2026-10-31"></a>

### Structural negotiation and field admission — implementation plan (2026-10-31)

**Tier 2 / Frame:** implement the next independent part of binding/baseline: a
canonical structural manifest, local bindings and explicit host-issued field
grants feeding the existing capture batch. This is a preflight boundary, not
live subscription activation. Failure preserves prior outputs and admits no data.
Semantic profile/rule verification and framed baseline/mirror installation remain
required before local rule interpretation or UI activation. No new game-specific
message kind, script annotation or authoring path is introduced.

**Patterns & Conventions Found:** `smalls/propset_snapshot.*` already owns bounded
immutable bindings, non-mutating capture and Runtime generation checks.
`view_protocol.cpp:39,44,111` has bounded little-endian Writer/Reader and atomic
batch codecs; extend them instead of another serializer. `view_subscriptions.hpp`
separates host grants from requests and requires exact source sequences. Its area
capability does not authorize arbitrary propset fields. `workspace_files.cpp:76`
has the existing SHA-256 byte digest; reuse it for structural binding identity,
not for claims about executable/profile compatibility. `dependency_protocol.*`
contains ordered names only, and package.json reports a version, neither proving
that installed rule bytes/code agree.

**Data / platform / cost:** owner-thread Linux C++/Smalls; native object slots can
be reused, transport queues are bounded, schema/type IDs differ between runtimes.
Observed schemas/fields and array distributions remain those measured above. The
common operation selects a few fields on one object. Declarations and canonical
metadata are stable per negotiated generation; object grants and source sequence
are volatile. Read reflection and explicitly selected values only; write owned
bindings/manifest/capture batches, no project/cache/database files. Binding pays
name lookup and sorting once; capture uses indices and a sorted grant table
(binary lookup per selection), plus the existing bounded capture costs. Manifest
wire <=256 KiB, owned manifest <=1 MiB, <=256 schemas/4096 total fields, identifiers
1..256 UTF-8 bytes and type chains <=8. Runtime description capacity increases to
4096 independently of the unchanged 128-selection capture cap; its existing four
owned names per field bound local metadata to roughly 5 MiB before allocator
overhead at worst-case identifiers. Trusted declaration building can temporarily
retain roughly 16 MiB of local descriptions plus an unvalidated candidate at the
maximum name/type-chain bounds, before the manifest codec rejects excess metadata;
this is an estimate excluding allocator overhead and previous outputs. Untrusted
manifest decoding separately checks its 1 MiB ownership budget before allocation.
This is startup storage, not per-frame data.
No latency/throughput claim is made. ASSUMPTION: trusted host callers issue grants
only after their existing session/object-scope policy — affects API trust; grant
creation is never a decoded client operation. Runtime confinement remains required.

**Architecture Decision / Component Design:** `server/propset_replication.*`
contains flat owned manifest records and immutable local bindings/grants. A host
export declaration supplies qualified schema/field names and a dynamic-array total
limit (1..65536); omitted fields are not exported. Canonical order is strict bytewise
schema name then field name. Network schema/field IDs are one-based indices in
those arrays, independent of source field order, offsets and TypeIDs. Include the
schema's native object restriction, primitive kind, scalar/fixed/dynamic shape,
fixed extent, effective total bound and complete declared element newtype/alias
chain down to its primitive. Compare these descriptions to installed declarations;
reject missing/unsupported/mismatched fields, even if local TypeIDs happen to agree.
Extra unrequested local fields do not affect compatibility. Full native handles
remain necessary for liveness/version checks; no native pointer is retained.

**Canonical wire:** RNPS, u16 version=1, u16 kind=1, world:u64 and schema-generation:
u64 (both nonzero), schema-count:u32. Each schema: bounded u32-length UTF-8 name,
object restriction:u8, field-count:u32. Each field: name, primitive:u8 (int=0,
float=1,bool=2), shape:u8 (scalar=0,fixed=1,dynamic=2), extent:u32, total-limit:u32,
type-count:u32; each type: kind:u8 (primitive=0,newtype=1,alias=2), name. Scalar
extent/limit=1; fixed extent 0..65536 and limit=extent; dynamic extent=0 and limit
1..65536. Only integer wrappers are supported in this gate. Canonical ordering,
chain terminator/primitive identity, tags, counts, UTF-8, trailing data, byte and
owned budgets are checked. At most 16 manifests per codec call, staged atomically.
The shared byte reader checks counts before allocation. No hash is a substitute
for comparing canonical descriptions. A digest of the full canonical manifest
binds grants to exactly that declaration, including world/generation/policy.

**Admission contract:** host grant creation takes a batch of exact
{ObjectHandle,schema-ID,field-ID} rows (<=4096), checks current native liveness and
schema object restriction, sorts, rejects duplicates, and produces immutable
context+structural-digest+Runtime-generation+source-sequence grants. Empty grants revoke all fields.
Capture requests contain the same world/generation, exact source sequence and
<=128 {owner,schema-ID,field-ID,first,count} rows. Check every requested field's
grant before any value capture; no descendant traversal or inferred grants.
Current host sequence is an explicit argument and must match request and grant.
Then translate through prebound indices into the existing capture operation,
validate each present total against export policy and publish atomically. World,
manifest, Runtime, object version, sequence or grant changes reject old requests.
This API returns owned values only, not a long-lived subscription/pin or a wire
baseline. The caller holds source lifetime through the owner-thread call.

**Implementation Map / Build Sequence:** extend Runtime description limit only;
add server manifest/binding/grant types and transforms; extend existing view codec
with manifest read/write/validate overloads; register source/build guards. Extend
native alternate-profile tests for name/order/type compatibility, rebind/restart,
grants, policy bounds, no unauthorized reads and atomicity. Add pure codec tests
for canonical round trips, truncation/tags/counts/UTF-8/caps. Build at -j2, then run
protocol and workspace tests sequentially after fixture copying completes.

**Simplification / done:** manifests and grants are true connection/configuration
singletons, while declaration, binding, grant and selection transforms consume
batches. Existing schema reflection, capture, codecs and digest are reused. No
second schema registry, per-feature family, permissive JSON snapshot, native
client replica or speculative worker is added. Done is canonical cross-runtime
binding plus explicit denial-before-capture, preserved source/output on errors,
bounded codecs and passing existing suites. A wrong-name/type binding, stale grant
accepted after rebinding or data obtained without a grant disproves this slice.

**Remaining semantic compatibility design:** schema comparison proves structure
only. Before rule-driven consumers activate, fingerprint the actual selected
profile executable/import closure, native contract/build revision, and resolved
rule-resource bytes under real module/HAK/override precedence; include interpretation
options (e.g. rules version) rather than package labels or filenames alone. The
exact resource-dependency discovery/invalidation contract remains open here; no
caller boolean or invented digest is accepted as proof in this slice. Consequently
this preflight is not connected to live client dispatch. Framed values, two-peer
installation and a partial mirror follow separately after that contract is settled.

<a id="legacy-structural-negotiation-and-field-admission--verification-2026-10-31"></a>

### Structural negotiation and field admission — verification (2026-10-31)

**Implemented:** `server/propset_replication.*` resolves explicit host declarations
through the existing reflected schemas, publishes canonical manifests and binds
received metadata against installed fields. IDs are positions in sorted schema and
field arrays; native TypeIDs and field ordinals never enter the manifest. Object
restrictions, scalar/array shape, extent, primitive identity and complete supported
newtype/alias chains are compared before binding. Omitted exports stay omitted.
The existing binary Writer/Reader now encode/decode bounded RNPS v1 batches; no
additional serializer or game-specific surface family was introduced.

Immutable host grants authorize exact native handles and exported fields at one
source sequence. Every requested grant is checked before capture. Grants bind the
canonical manifest digest and the local Runtime generation, so rebuilding bindings
after service replacement requires fresh grants even if the network world/schema
generation and structural bytes were accidentally reused. Existing bindings also
retain the capture reader's Runtime-generation fence. Native liveness/version,
world/schema generation, source sequence, export array bounds and all existing
capture limits remain checked; invalid input leaves prior bindings/grants/values
intact. An out-of-policy starting offset is rejected even when the propset is absent.
Revoking one peer's fields does not affect another peer's explicitly granted fields.

**Linux evidence:** final `-j2` build completed without compiler warnings/errors.
The protocol suite passes **88 tests** and the native workspace suite passes
**129 tests**, with **2 existing optional CAF corpus checks skipped**: **217 passed**
in total. This includes **18 added tests** (8 codec, 10 binding/admission) and the
previous capture tests. Profile-boundary guard, clang-format checks and
`git diff --check` pass. The retained issue ledger is byte-identical to `04f0ccdee`.

New evidence covers different Runtime TypeIDs and reordered source fields binding
to the same manifest; the same TypeID with a changed field type being rejected;
changed newtype chains and native restrictions; missing/unsupported declarations;
empty exports; duplicate and stale grants; Runtime replacement/rebinding; independent
peer grants and revocation; denial before reading a deliberately nonfinite admitted
field when another requested field is denied; export totals/ranges, including
absent propsets; and atomic failures. A 4096-field native schema is described and
exported once, permits 4096 explicit grants, and still rejects capture requests over
128 selections; 4097 declarations/grants are rejected. Codec tests cover known
little-endian layout, every truncated prefix, trailing data, malformed headers,
tags/counts/UTF-8/NULs, canonical ordering, type chains, schema/field/name/count/byte
and owned-memory limits, and atomic multi-manifest failures.

Measured encoded size for the synthetic compact 4096-field manifest: **127,016
bytes**. A separate synthetic manifest exhausts the **1 MiB owned-metadata budget**
while remaining below the wire byte cap, confirming that the ownership check is
independent. These are correctness/size observations, not latency or throughput
claims. Evidence lives in ignored `tmp/server-client-verification/`:
`propset-binding-workspace.{log,xml}`, `propset-binding-protocol.{log,xml}` and
`propset-binding-build.log`; earlier focused runs remain as
`propset-binding-native.{log,xml}` and `propset-binding-codec.{log,xml}`.

**Final self-check / limits:** observed inputs, explicit bounds, costs, source and
output lifetime, owner-thread assumptions and batch paths are documented above.
The simplification pass reused reflection, existing pool generations, capture,
SHA-256 byte digest and existing bounded codecs. No protocol policy names NWN
stats or features. The core changes are the separate 4096-field description cap
and a read-only accessor for its existing local generation; capture limits and
source mutation behavior remain unchanged. The live dispatcher, UI, native object
replicas and edit routes are not activated. No GUI/GPU, Windows or two-client GNS
acceptance is claimed for this preflight slice.

**Next:** finish the semantic profile/rule-content compatibility and invalidation
contract identified above, then implement framed values and bounded client baseline
installation using these bindings/grants and the existing paced transport. Integrate
trusted profile export configuration and live session/root grant issuance at that
boundary. Schema equality and the structural digest do not establish matching
rule meanings, trust, user identity, or permission to invoke local rule consumers.
The complete binding/baseline gate remains open until those checks and two-peer
installation pass; dirty publication and consumer migration follow afterward.

<a id="legacy-loaded-script-provenance--bounded-prerequisite-2026-10-31"></a>

### Loaded script provenance — bounded prerequisite (2026-10-31)

**Tier 2 / framing:** semantic compatibility must describe the code the engine
loaded. `Script::discard_source()` frees that input; `Runtime::get_module()` loads
on a miss, and hashing current files can disagree with cached bytecode. This step
retains source receipts and captures an already compiled import graph. It does not
complete semantic compatibility or activate network consumers. Plan B on unknown,
failed, oversized or invalidated input is an explicit diagnostic and no snapshot.

**Patterns & Conventions Found:** `smalls/Smalls.cpp:252` owns each source at all
three constructor boundaries; `:688` retains direct imports and implicit preludes;
`runtime.cpp:2824` caches compilation and verification results; `:2503` centralizes
module eviction. Reuse those caches, the existing XXH3 dependency used by
`runtime.cpp:1345`, and `util/error_context.hpp` for atomic failure diagnostics.
`server/workspace_files.cpp` has SHA-256, but pulling its OpenSSL dependency into
the core just for local receipts is unnecessary. There is no existing retained
source checksum. Keep this facility in Smalls, with no network/profile policy.

**Real data / platform / cost:** on this Linux checkout, bundled core has 29
`.smalls` files totaling 34,502 bytes (minimum 0, median 623, maximum 6,948);
NWN profile has 48 totaling 619,219 bytes (minimum 369, median 3,665, maximum
117,601). These are file observations, not the loaded closure or runtime timings.
The common case is immutable source with repeated imports and shared preludes;
source content changes on reload, while diagnostics can discard its buffer after
compilation. The existing owner-thread Runtime, synchronous local loading and
bounded process memory constrain the design. ASSUMPTION: callers use the existing
owner-thread boundary, with no concurrent module load/eviction or direct AST edits
— affects borrowed cache references during capture. No frame/VM dispatch hot path
is added. One linear checksum pass per constructed Script costs O(source bytes)
and 24 retained bytes per Script; graph capture costs O(V log V + E log V),
O(V + E + name bytes) temporary/output space, and no file I/O. Latency is unmeasured;
there is no performance claim or speculative optimization target in this slice.

**Architecture Decision:** retain byte count and canonical XXH3-128 checksum of
the exact owned source, including whitespace. This is a noncryptographic content
receipt for mismatch detection, not authentication, tamper proof, or a semantic
compatibility token. It survives source/AST compaction. Capture a canonical graph
from explicit host-selected root modules, including every direct/implicit import.
Do not infer roots from names or scan a project. Require cached, successfully
verified bytecode for every node; do not load or compile on a miss. If any cached
module was evicted in this Runtime, reject capture until service replacement:
existing single-module/user eviction can retain consumers containing older
inlined/constant information. Existing reload behavior itself stays available.

**Component Design / batch contract:** `smalls/script_sources.hpp` declares owned
source receipts and a snapshot of contiguous name-sorted rows, root indices and
flat dependency indices. Each row has its byte count/checksum and dependency
span offset/count; imports preserve resolution order, roots are deduplicated and
sorted. Indices address this snapshot only, not objects/TypeIDs/network IDs.
`Runtime::describe_script_sources(span<root names>, output, error) const` reads
cached source/bytecode metadata and replaces output atomically. Roots accept the
Runtime's slash/backslash-to-dot normalization. Limits: 4096 requested roots and
unique nodes, 65,536 dependency edges, 1..256 bytes per name without NUL, 1 MiB
owned metadata payload (rows, names, root and edge arrays, excluding allocator
bookkeeping/capacity). Temporary lookup/work queues are bounded by those same
counts; they borrow module keys only for this owner-thread call. Oversized names,
counts, missing/uncompiled/failed nodes and reload-invalidated runtimes reject,
with root/import/module/count context captured before unwind. Empty roots yield
an empty snapshot, which establishes no compatibility. Snapshots own their data
beyond Runtime lifetime but record only that instant; consumers must recapture
at their eventual compatibility boundary. Source getters are singleton metadata
accessors for an existing Script, not separate singular transform paths.

**Implementation Map:** create `smalls/script_sources.hpp/.cpp`; modify
`smalls/Smalls.hpp/.cpp` to retain receipts and return borrowed dependency names;
modify `smalls/runtime.hpp/.cpp` for the batch API and eviction fence. Register the
source in `lib/nw/CMakeLists.txt`. Add `tests/smalls_script_sources.cpp` to the
ordinary and focused workspace test targets, plus an alternate-profile check in
the existing propset fixture; extend the profile-boundary guard.

**Data Flow:** constructor-owned bytes -> one retained receipt; explicit root
batch -> read-only cached graph discovery -> verify/count/budget all nodes and
edges -> sorted rows and index remap -> atomic owned snapshot. A missing node or
invalid cache state reports the referring module and preserves prior output.
No source bytes or filesystem paths are transferred. Hash/graph equality alone
must not enable propset installation or local rule execution.

**Build Sequence / done:** implement receipt retention, bounded graph capture and
reload rejection; test cached source versus changed disk files, compaction,
transitive/selective imports and preludes, canonical root ordering, content changes
with identical declarations, reload/restart, no load/compile/VM side effects,
invalid inputs/count limits and atomic failures. Exercise the actual selected NWN
profile plus the existing feature-independent synthetic profile. Build at -j2,
then run focused tests and existing workspace/runtime checks after fixture copying.
A snapshot describing new disk bytes while old code runs, omitted dependency,
accepted failed/evicted bytecode, or an inspection that loads/executes code disproves
the approach. GUI/GPU, Windows and GNS are outside this internal prerequisite.

**Simplification:** compute each receipt once, keep no extra copy of source, reuse
existing dependency metadata, expose borrowed dependency arrays, use iterative
bounded discovery and index-based output. No observer framework, cryptography
implementation, persistent cache, wire format, game-specific list or compiler
rewrite. Cache pointer lookups are cold existing maps, borrowed within the call;
the resulting graph uses indices. Exact source matching deliberately rejects
comment-only differences; normalization would require additional compiler policy.
The current `.gitattributes` does not mandate LF for `.smalls`; CRLF/LF differences
can therefore produce different receipts across checkouts. Packaging/line-ending
policy remains part of cross-platform compatibility design, not a claim of this
local capture gate.

**Remaining compatibility contract:** actual root selection must include selected
profile/policy/bootstrap and exported schema consumers. Rule data still needs
receipts at the existing `load_data_sources`/config materialization boundary,
including active/base fallback and referenced tables plus the parsed data-spec
interpretation. Current config-array and native 2DA caches are not invalidated by
every ResourceManager generation; fresh-file hashes cannot substitute for loaded
inputs. Native contract/build content and interpretation options also remain
unbound (commit plus a dirty flag is insufficient). Resolve these and their
invalidation policy before connecting this to live baselines. No caller-provided
boolean, fabricated checksum, or structural schema match fills those gaps.

<a id="legacy-loaded-script-provenance--verification-2026-10-31"></a>

### Loaded script provenance — verification (2026-10-31)

**Implemented:** every Script retains the byte count and canonical XXH3-128 receipt
of its original owned source (24 bytes per receipt). All constructor paths use the
same transform; source/AST compaction preserves the receipt and dependency names.
`Runtime::describe_script_sources` captures selected already compiled closures in
one batch, including transitive imports and implicit preludes. Sorted owned rows,
root indices and flat ordered dependency indices contain no source bytes or local
filesystem paths. Capture never loads, compiles or executes a module. All inputs,
closure counts and owned metadata are checked before replacing the prior output.
Oversized name diagnostics show at most 256 name bytes plus the full actual length.

Module eviction records the first evicted name and makes capture fail until a new
Runtime is created. This conservative fence also covers single-module and user-cache
eviction that can retain consumers; no-op eviction leaves capture available.
Existing runtime/LSP reload operations retain their behavior. The batch output is
an owned observation of one instant, not a reusable compatibility authorization.
No networking or selected-profile policy was added to the core.

**Linux evidence:** final builds of workspace/native, protocol, VM and main test
targets pass at `-j2` (the main target also rebuilds the client dependency). The
broader rebuild emitted six GCC warnings from unchanged vendored taskflow /
`std::function` code; it had no errors. The final incremental build has no warnings
or errors. Test results, after all fixture copying completed:

| Suite | Passed | Skipped |
| --- | ---: | ---: |
| `rollnw_workspace_targets_test` | 142 | 2 existing optional CAF corpus checks |
| `rollnw_workspace_protocol_test` | 88 | 0 |
| `rollnw_smalls_vm_test` | 55 | 0 |
| `rollnw_test` — `SmallsRuntime.*:SmallsLspBootstrap.*` | 55 | 0 |
| **Total** | **340** | **2** |

The native suite includes **13 new tests**. They cover all source constructor
paths, same-size content changes, source/AST compaction, transitive/selective and
implicit imports, canonical duplicate root aliases, closure exclusion of unrelated
modules, owned observations across Runtime replacement, changed/deleted files while
old code still executes, unknown/uncompiled/failed modules, no VM allocation or
cache/execution side effects, all three eviction routes, root/name/module/edge and
independent owned-memory limits, atomic failure and bounded diagnostics for a
1 MiB invalid name. The complete 4096-module closure succeeds; oversized closure,
edge and name-metadata batches fail without replacing its predecessor. The alternate
profile changes executable code while keeping its structural manifest identical;
its source observation changes without requiring NWN feature names.

The installed NWN profile's observed closure contains **68 scripts, 428 dependency
links and 646,986 original source bytes**. Only receipts and graph metadata are
captured. These are counts/byte observations, not latency or throughput claims.
No performance benchmark, graphical/GPU, Windows or two-client GNS acceptance is
claimed for this internal prerequisite.

Evidence is retained in ignored `tmp/server-client-verification/`:
`script-sources-{workspace,protocol,vm,runtime}.{log,xml}` and
`script-sources-build{,-final,-check}.log`. An initial synthetic fixture attempted
to use an implicit user-prelude constant and exposed a separate existing compiler
error. Its initial `script-sources-focused.{log,xml}` is retained; the reduced-scope
import-capture fixture passes in the final native run. The exact reproducer and
remaining compiler work are filed in
[Implicit user-prelude constants](../../smalls-user-prelude-constants.md), not hidden as
an accepted capture failure.

**Final self-check:** real source volumes, constraints, owner-thread lifetime,
explicit failure policy and costs are documented above. Source receipts are computed
once, dependency names are borrowed only within existing lifetimes, discovery is
iterative and output relationships are indices. Captured data survives service
replacement. The source getter is an existing-object singleton accessor; the
inspection path always accepts a root batch. No added native dependency, script
execution, observer framework, persistent cache or game-specific wire family.
clang-format checks, the profile-boundary guard and `git diff --check` pass; the
retained issue ledger remains byte-identical to `04f0ccdee`.

**Next / gate remains open:** retain provenance for the rule data actually
materialized and cached (spec interpretation, active/base/reference resources),
settle invalidation and native build/interpretation identity, and resolve packaging
line-ending policy. These source receipts are noncryptographic local observations;
source/structure equality does not establish semantic compatibility or trust.
Complete that contract before adding framed propset baselines, client installation
or live grant dispatch. No live rule consumer is enabled by this checkpoint.

<a id="legacy-structured-config-provenance--implementation-plan-2026-10-31"></a>

### Structured config provenance — implementation plan (2026-10-31)

**Tier 2 / frame:** retain evidence for the structured rule arrays the Runtime
actually materialized. Fresh resource reads cannot describe an existing cached
array. This gate covers structured DataSpecs and their already loaded table batches;
legacy script-config arrays, the separate native TwoDACache, native build identity
and live network admission remain explicit gaps. Plan B is failed provenance
inspection with context; existing missing-data/empty-array behavior stays available.

**Patterns & Conventions Found:** `data_transform.cpp:622` already discovers active,
base fallback and referenced 2DAs through ResourceManager precedence. StaticTwoDA
owns their original bytes. `runtime.cpp:7401` builds structured config arrays,
`:7156` returns cached HeapPtrs, and `:3337` clears that cache when module paths are
added. Registered DataSpecs are private immutable copies. Reuse those boundaries,
the previous script receipt's XXH3 implementation, existing nlohmann JSON and
`require_with_context`/`ERRARE`; do not create another resource loader or dependency
scanner. Follow current snake_case files, owned value batches and clang-format.

**Real data / platform / cost:** the installed profile has 23 DataSpec JSON files,
32,834 source bytes in this checkout. Real specs combine scalar fields, native and
script field groups, referenced tables, fixed/dynamic arrays and sparse row holes.
The common case is one materialization followed by repeated config-cache hits.
Source files/registries may change while those arrays stay alive. Linux owner-thread
services and synchronous ResourceManager loading constrain this step; no worker or
network lookup is introduced. ASSUMPTION: hosts serialize load/refresh/capture on
the owner thread and do not mutate cached config arrays — affects provenance of
inputs, not a claim of current-value integrity. Costs are one linear checksum pass
across already loaded input bytes plus bounded spec encoding per materialization,
O(resource slots + spec bytes) retained cold metadata, and O(selected metadata) per
inspection. The existing hot cache remains HeapPtr-only; a separate cold table is
bound to its exact HeapPtr and resource generation. Latency is unmeasured.

**Architecture Decision:** factor the existing 24-byte noncryptographic receipt
into `util/content_receipt.*`, retaining the script-facing alias and checksum
algorithm. A batch function hashes borrowed byte views; its singular wrapper is
strictly count one. Expose StaticTwoDA's existing owned bytes as a const borrowed
view, without adding networking or receipt state to the resource library.

Capture a canonical receipt of the *parsed* DataSpec, excluding its diagnostic
filesystem path. A versioned JSON array projection includes every interpretation
field, vector order, scalar variant tag and exact float bits; ordinary JSON source
formatting has no effect. This is internal identity input, not a new network
serializer. Table rows record logical resource/reference-column names, active/base
layer, parse validity and exact input receipts. Missing/empty versus nonempty
invalid tables remain distinguishable. Include loaded base inputs conservatively,
even when no fallback column is ultimately needed. No second demand occurs.

**Component Design / batch contracts:** `smalls/data_sources.hpp/.cpp` describes
batches of borrowed DataSpec/DataSourceBatch pairs into owned descriptions. These
pairs borrow existing move-only table batches for one cold call; no pointer-heavy
hot loop is introduced. Output resources are sorted by reference column, resource
and layer; duplicate identities fail. Input/output spans must match. Limits are
128 configs, 4096 resource slots, 256-byte names and 1 MiB owned metadata payload
per batch (row/name storage, excluding allocator bookkeeping and capacity slack);
spec projection separately allows 4096 structural entries and 1 MiB budgeted input
metadata, checked before JSON construction. JSON scratch storage scales with that
bounded input; escaping can expand it before the separate 1 MiB encoded-size check.
Out-of-range enums/names/counts, nonfinite defaults, invalid primary tables or unsupported encoding reject
atomically, with bounded parameter diagnostics. Actual table byte size is not a
metadata limit. Empty requested batches produce empty observations only.

`Runtime::describe_config_sources` takes a batch of local path/TypeID selections
and returns owned canonical descriptions without loading, compiling, materializing,
or executing. It checks the exact cached HeapPtr, live heap header, source resource
generation, recorded completeness, and existing script-eviction fence. A config
cache clear fences inspection until Runtime replacement because previously rooted
arrays/native consumers may still exist. A ResourceManager generation change
rejects stale provenance; an unrefreshed external file edit leaves the observation
of already loaded bytes intact. No invented caller digest or boolean authorizes
compatibility. Failed materialization/metadata capture is recorded as unavailable,
including the historical cached-empty case. Successful provenance is stored only
alongside a successfully published config array. Queries never return partial output.

**Implementation Map:** create the shared receipt utility and data-source metadata
files; adapt script receipts to the shared utility; add the const StaticTwoDA view;
extend Runtime with the cold receipt table, publication hooks and inspection API.
Register sources and profile-boundary guards. Add focused generic config/source
fixtures and exercise actual installed profile data alongside existing data-transform,
config, VM/runtime and workspace tests. Use `path_to_string` for touched diagnostics.

**Data Flow:** existing loaded table batch + registered effective spec -> bounded
canonical spec/table receipts -> existing VM row writes -> cold record bound to
published array. Query batch -> cache/completeness/generation checks -> canonical
owned copies. Loader failures keep their existing behavior but cannot supply a
successful compatibility observation. Failed row installation must not be recorded
as successful publication.

**Build Sequence:** implement utility/pure source capture; integrate publication
and invalidation; test actual cached values against file/spec/reference changes,
base fallback, empty/invalid inputs, failed writes, bounds, generation changes and
atomic inspection. Build at -j2, then run tests only after fixture copying ends.

**Critical Details / simplification / done:** reuse existing resource precedence
and discovery, hash inputs once, avoid keeping raw table/source copies, keep cold
receipts out of the hot cache, and reuse deterministic JSON encoding instead of
adding a binary serializer. Exact float bits avoid losing negative zero; NaN/Inf
are not accepted as spec evidence. Done is reliable bounded observations for
successfully materialized structured caches, with no demand/VM side effects during
inspection and unchanged ordinary cache behavior. Reporting new disk bytes while
cached values remain old, accepting failed/stale arrays, or missing a spec/table
input disproves this slice. Hashes are mismatch evidence, not authentication or
proof of unmodified mutable VM values. GUI/GPU/Windows and live GNS are not covered.

**Remaining questions:** native TwoDACache provenance and consumers, script-config
membership/materialization, selected root/domain declaration, build/options identity,
mutable config-array policy and cross-platform line endings still need contracts
before live semantic compatibility or baseline installation. The resource-generation
fence is intentionally coarse: an unrelated renderer asset publication can also
reject inspection. Dependency-aware invalidation must be designed before connecting
this to a live client that acquires assets incrementally. Keep those gates open.

<a id="legacy-structured-config-provenance--implementation-and-evidence-2026-10-31"></a>

### Structured config provenance — implementation and evidence (2026-10-31)

The Runtime now records the effective structured DataSpec and the primary,
base-fallback and referenced tables already used by materialization. Source checksums
remain attached to the published cached array after the source files change or
disappear. Inspection reads those cold records; it does not rediscover dependencies,
read files, allocate VM objects or execute scripts. Ordinary config cache hits still
read the existing HeapPtr-only table. This is local input evidence, not a wire
message or authorization to install replicated values.

The shared XXH3-128 receipt preserves the previous script receipt representation
and canonical byte order. The version-1 parsed-spec projection covers all effective
members, preserving scalar variant tags, exact float bits and vector order. Tests
change each interpretation member independently and check that JSON formatting and
diagnostic source paths do not affect the receipt. No profile names, rules or
game-specific field families are introduced in the shared code.

Failed table materialization remains distinguishable from a valid empty table even
when the ordinary loader returns a cached empty array. Failed VM field/row writes
cannot publish a provenance record. Exceeding a metadata limit makes inspection
unavailable, with contextual diagnostics; it does not impose a table-size limit or
prevent an otherwise valid ordinary config array from loading. A valid source over
5 MiB passes the source-description test. Selection batches fail atomically for
missing/duplicate/stale records, cleared caches and evicted scripts. Legacy
script-config arrays continue to load but deliberately cannot claim a structured
source record.

The installed NWN profile exercised all **23 structured config domains**, with
**128 resource slots** covering **26,340,171 source bytes including repeated inputs**.
The resulting owned description payload is **18,744 bytes** on this Linux build
(row/string storage; excludes allocator overhead, capacity slack and map storage).
Those source bytes were already local loader inputs, not network transfers. The
generic fixture independently verifies base-column fallback, referenced table
values, unchanged cached VM values after disk edits and inspection after input-file
deletion with unchanged Runtime statistics/VM allocation counts. This is correctness
and volume evidence, not a latency or throughput benchmark.

The first full workspace run found a fixture mistake in the unsupported script-config
test: its directory lacked the package marker needed to retain hierarchical resource
names. The corrected fixture uses the existing package discovery path and verifies
an actual loaded value before checking that inspection rejects the unsupported source.
No production discovery change was needed.

Linux verification (builds at `-j2`, tests run only after fixture copying ended):

- `rollnw_workspace_targets_test`: **160 passed, 2 skipped**. Both skips are the
  existing optional real CAF corpus cases; the fixture was not supplied.
- `rollnw_smalls_vm_test`: **55 passed**.
- `rollnw_test`, selected data-transform/config/engine/runtime/LSP and new source
  suites: **184 passed**, including the final bounded failure diagnostics.
- `rollnw_workspace_protocol_test`: **88 passed**.
- **469 distinct passing tests**, excluding the 18 new source tests exercised in
  both the workspace and general test executables; **2 optional skips**.
- Profile-boundary guard, clang-format and `git diff --check` pass. The retained
  requirements/coverage suffix is byte-identical to `04f0ccdee`.

Logs/XML are retained under `tmp/server-client-verification/data-sources-*`:
`workspace`, `vm`, `runtime` and `protocol` are the final test results;
`build-reviewed.log` is the final incremental build. All requested targets built,
including relinked client/server dependencies. The initial rebuild emitted six
existing GCC warnings through vendored Taskflow/std::function; later incremental
builds emitted none. The final source tests reran after diagnostic review; VM and
workspace coverage did not need repetition for that message-only adjustment.

**Final self-check / simplification:** the recorded plan names real data, owners,
bounds and costs. Batch contracts, atomic errors, source lifetime and cold borrowed
pointer justification are documented. The added shared utility replaces the existing
private checksum implementation; source capture reuses loader results and retains
only receipts, removing duplicate resource reads and raw-source retention. The
ordinary hot cache layout is unchanged. Generic fixtures plus the installed profile
exercise meaning and invalidation; the boundary guard rejects profile dependencies.
No new scheduler, loader, protocol family or persistent cache was added. Latency and
heap-overhead measurements remain unverified; the payload counts above are not a
performance claim. GUI/GPU, Windows, live GNS compatibility and subsequent mutable
config values were not verified by this slice.

**Next gate:** finish the actual loaded-input/native build compatibility contract,
including native TwoDACache and script-config consumers, profile-selected domain
roots, mutable config policy and dependency-aware invalidation. The coarse global
generation fence is not suitable as final live admission during incremental asset
publication. Complete those decisions before framed propset baselines, replica
installation or live grant dispatch; this checkpoint enables none of those consumers.

<a id="legacy-native-table-provenance--implementation-plan-2026-10-31"></a>

### Native table provenance — implementation plan (2026-10-31)

**Tier 2 / frame:** retain the actual inputs observed through TwoDACache for the
next compatibility prerequisite. Native consumers may retain table pointers or
values derived from a missing/invalid table. Fresh filesystem hashes cannot recover
that history. Limit this slice to native-cache observations and fail-closed
inspection; native build identity, complete domain selection and live admission
remain separate gates. Plan B is an explicit unavailable observation while ordinary
cache loading keeps its existing behavior.

**Patterns & Conventions Found:** `kernel/TwoDACache.cpp:27` demands only on a cache
miss and caches valid immutable StaticTwoDAs; failed parses are retried. The cache
has no refresh relationship with ResourceManager generation. `rules/effects.cpp:139`
loads table indices and referenced tables, then retains pointers/derived definitions.
`profiles/nwn1/propset_gff_importer.cpp:844,874` derives object fields from two tables
and uses defaults on failed lookups. These observations make successful-only records
insufficient. Reuse StaticTwoDA::source_bytes, ContentReceipt, Resource identity,
ResourceManager generation and ERRARE/require_with_context. Do not introduce another
loader, scanner, profile policy or wire format.

**Data / platform / cost:** Linux owner-thread services with immutable cached tables
and synchronous resource demand. Common case: repeated lookups of valid cached
inputs; cold case: first demand, or repeated failed demand. Source changes can occur
between failed attempts, and registry publication can happen independently of an
existing consumer. Resource names are interned locally (up to 4096 bytes), so owned
observations must copy names rather than expose Resource/Resref lifetimes. The existing
cache returns stable pointers until clear/destruction; replacing these with indices
would change all consumers and is outside this slice. No new pointer-heavy hot path
is needed. ASSUMPTION: demand/clear/inspection are serialized on the service owner
thread — affects all lifetime checks. Actual installed input counts will be recorded
from the existing item-property consumer graph; no distribution is assumed.

**Architecture Decision / Component Design:** keep the existing hot table map
unchanged. Add a cold per-resource record containing the first demanded byte receipt,
parse validity, resource generation and a conflict flag. Include missing/empty and
nonempty invalid inputs. On another failed-demand retry, preserve the first record;
mark it conflicted if bytes, validity or generation differ. Successful cache hits do
not hash, look up metadata or re-read files. Record at most 4096 resource identities;
overflow makes inspection unavailable until service replacement but leaves ordinary
loads available. A throwing demand/publication also fences inspection and rethrows
unchanged. Clear after any observation fences inspection until service replacement
because existing derived consumers can survive clear; an unused clear remains a no-op
for provenance. No retained raw byte copy is added.

`TwoDACache::describe_sources` accepts a batch of already requested Resource identities
and returns owned name/validity/receipt rows in canonical name order. This is a local
observation, not authorization or a proof of native interpretation. Validate twoda
type, nonempty names of at most 256 bytes without NUL, at most 4096 selections and
1 MiB logical output storage (row/name payload, excluding allocation overhead).
Reject unknown sources, duplicates, conflicted histories, stale registry generations
and fenced caches atomically with contextual diagnostics. Missing/invalid observations
are explicit rows, never inferred to be valid tables. Empty batches describe nothing.
The existing singular get calls remain cache accessors; the new inspection transform
is batch-only and hashing reuses the count-one wrapper over content_receipts.

**Cost / access:** one linear checksum pass over demanded bytes per uncached attempt,
plus a cold map entry per observed resource (bounded at 4096); no extra resource I/O.
The common hot path remains one predictable hit branch and its existing map/pointer
access. Inspection performs keyed record lookups, bounded name copies and one sort:
O(selected rows log selected rows), O(selected payload) staging. Native inputs may
exceed the metadata bound; raw resource size is not newly capped. No latency or
throughput improvement is claimed; measure counts/payloads, not invented timings.

**Implementation Map / Data Flow:** extend `kernel/TwoDACache.hpp/.cpp` with the cold
record and batch inspection. Existing demand -> parse -> record observed input ->
existing cache publication. Selection batch -> record/history/generation validation ->
owned sorted rows -> atomic publication. Extend `tests/kernel_twoda_cache.cpp`, include
it in the focused workspace target, and add the cache files to the profile-boundary
guard. Update this plan with verification and unresolved native-consumer contracts.

**Build Sequence / done:** implement, build at -j2, then test without overlapping
fixture copying. Exercise actual cache values after disk change/deletion, base versus
override precedence, missing/invalid/valid-empty tables, repeated failed loads with
same and changed inputs, registry changes, clear/reload, oversized batches/names/output,
record-budget overflow, exceptions, output lifetime and atomic failure. Capture the
installed consumer's already loaded references. Run native/workspace and relevant
format/kernel/effect/object regressions. Wrong source bytes for an existing cached
value, a hidden retry conflict, changed ordinary load behavior, or inspection loading
resources disproves this slice. GUI/GPU/Windows and live compatibility are not tested.

**Simplification / remaining gates:** keep one receipt per observed identity instead
of an event history; conflicts reject rather than replaying old consumers. Do not add
observers, reload coordination or cross-session caches. Native build/options identity,
consumer/domain declarations, mutable config and dependency-aware live invalidation
remain unresolved here. The existing item-property policy in `rules/effects.cpp` is
pre-existing profile-boundary debt; this slice adds no names or interpretation there.

<a id="legacy-native-table-provenance--implementation-and-evidence-2026-10-31"></a>

### Native table provenance — implementation and evidence (2026-10-31)

TwoDACache now retains a bounded cold record of each first demanded input: its
receipt, parse validity and ResourceManager generation. Missing/empty and nonempty
invalid inputs are included because native consumers can derive fallback values
from them. A failed-demand retry preserves that first record and marks the resource
conflicted when its input or generation changes. A successful later load cannot
hide the earlier failed input. Cached successful lookups retain the existing hot
map/pointer path and never look up or update source metadata.

Batch inspection returns sorted owned logical names, validity and receipts. It
rejects unknown resources, duplicates, invalid selection names/types, conflicting
histories, stale generations and metadata limits without replacing prior output.
The 4096-record limit, a throwing load, or clear after any observation fences
inspection until a fresh cache is created. Existing loads/retries remain available;
exceptions propagate as before. A fresh cache alone does not prove that previously
derived native consumers were rebuilt; that binding remains part of the open
consumer/domain contract. These rows are observations, not compatibility grants.

**Observed real data:** the installed module's existing item-property consumer had
already loaded **66 distinct primary/index/referenced tables**, totaling **277,515
source bytes**. Their owned description payload was **5,074 bytes** on this Linux
build (row/name storage, excluding vector capacity, allocator overhead and the
record map). The test confirms the four roots are recorded before consulting their
cached index columns, then inspects the complete referenced set without loading it.
This measures that consumer graph, not every native profile dependency. It adds no
resource download and makes no latency/throughput claim.

The new tests cover real override precedence and unchanged cached values/receipts
after file edits and deletion; explicit missing/invalid/valid-empty input rows;
identical and conflicting failed retries; missing-to-valid transitions without a
registry refresh; registry invalidation; clear/reload after both valid and failed
loads; canonical ordering; duplicate case aliases; unknown and malformed selections;
atomic output; exact 4096-record capacity and overflow; independent 1 MiB owned-payload
rejection; a valid source larger than 5 MiB; and owned output after cache/service
destruction. A throwing test container verifies that inspection does not demand,
while an actual throwing get propagates and invalidates later inspection. Diagnostics
include selected resource/type/length, relevant generations, budget counts, duplicate
identity or the first incomplete input, with bounded name text and ERRARE breadcrumbs.

**Linux verification:** final `rollnw_workspace_targets_test` and `rollnw_test`
builds pass at `-j2`, including their client/server relinks, with no warnings/errors
in `native-table-sources-build-verified.log`. Tests began after fixture copying ended:

| Suite | Passed | Skipped |
| --- | ---: | ---: |
| Focused native-cache tests | 13 (12 new, 1 existing) | 0 |
| Complete workspace/native target | 173 | 2 existing optional CAF corpus checks |
| Main target: formats, native sources, resource manager, kernel/module lifecycle, rules, effects and items | 78 | 0 |
| **Distinct final test cases** | **238** | **2** |

The focused cases repeat in both final executables and are counted once in the
distinct total. Evidence is retained in ignored `tmp/server-client-verification/`:
`native-table-sources-{focused,workspace,consumers}.{log,xml}` and build logs. Initial
build attempts exposed ambiguous Resource literal constructors in fixtures and an
owning-string argument to ERRARE; both were corrected to the existing StringView
convention before all tests. The initial broader rebuild also emitted six existing
vendored Taskflow/std::function warnings. clang-format, the profile-boundary guard,
`git diff --check` and the unchanged retained-ledger check pass.

**Final self-check / simplification:** the plan describes real inputs, explicit
failure behavior, ownership and batch limits; actual consumer counts are above.
Retaining one first-input record and a conflict bit removes an event history and
consumer replay. Existing table bytes, hashing, diagnostics and precedence are
reused. Cold records stay separate from the hot pointer map, and owned output avoids
interned-string lifetime leaks. There is no new profile branch, resource loader,
network path or speculative scheduler. No performance claim is inferred from test
duration; exact heap overhead, GUI/GPU, Windows and live admission remain unverified.

**Next gate:** complete source provenance for legacy script-config arrays and native
build/options interpretation, then bind complete profile-selected consumer/domain
dependencies and settle live invalidation and mutable-config policy. This cache's
global generation check is intentionally conservative during incremental resource
publication. Replacing a cache/Runtime is not by itself proof that every downstream
consumer was rebuilt. Keep live baselines, replica installation and grant dispatch
gated until those contracts and their acceptance tests are complete.

<a id="legacy-script-config-array-provenance--implementation-plan-2026-10-31"></a>

### Script-config array provenance — implementation plan (2026-10-31)

**Tier 2 / frame:** record the membership and actual compiled inputs of the existing
script-config array loader. A directory scan or fresh file hash cannot describe an
already cached array or a cached generated wrapper. This slice adds owned observations
and rejects incomplete evidence; it does not establish deterministic initialization,
current-value integrity or native compatibility. Ordinary loading stays available
when source metadata cannot be described. Plan B is contextual inspection failure.

**Patterns & Conventions Found:** `runtime.cpp:7149` caches arrays by canonical path
and TypeID; `:7264` enumerates direct children in the Runtime resource registry;
`:7055` separately reads filesystem module paths in order, trims trailing whitespace,
and compiles `var __config = <expression>;` under `__config.<member>`. The existing
module cache can return older wrapped source even after that read changes. Entries
are sorted by resource name, indexed by the annotated integer, with holes and
last-wins duplicate indices. Failed entries are skipped. Reuse this exact loader,
`describe_script_sources` and its owned indexed closure, the existing cold config
record, batch selection API, metadata budget and error-context utilities. Reuse
`util/scope_exit.hpp` for temporary prelude restoration on exceptions.

**Real data / platform:** the installed NWN script calls currently resolve to all
23 registered structured configs; this checkout contains zero scripts in its data
folder. The legacy array path is exercised by the generic fixture already added in
`smalls_data_sources.cpp`; scalar native config fixtures also demonstrate struct and
closure expressions. New tests use explicit alternate-profile-like package data,
not invented production volumes. Linux owner-thread synchronous loading and cached
module/global lifetimes constrain the work. Common case is load once, then repeated
HeapPtr cache hits. Files, package roots and registries can change while cached values
remain alive. ASSUMPTION: loader/inspection/invalidation are serialized on the owner
thread — affects lifetime checks; expressions may execute code, and this slice does
not assume their external inputs or mutable globals are deterministic.

**Architecture Decision / Component Design:** extend the existing owned
DataSourceDescription with an explicit structured/script discriminator, an indexed
ScriptSources closure and member rows `{script_index, array_index}` in original
sorted membership order. Structured rows keep their existing spec/resource fields
and empty script fields; script rows keep empty structured fields. All names and
relations in returned data are owned strings/indices, not Script pointers, TypeIDs
or filesystem paths. A shared cold cache record remains bound to the published
HeapPtr; script records also retain the Runtime resource-registry generation used
for membership, alongside the existing kernel resource generation. No second cache,
loader, schema registry or wire family is introduced.

Capture only after all discovered entries loaded with the expected type and a
nonnegative index, all array writes succeeded, and the array is ready to publish.
Capture the actual generated modules plus the entry-type declaration module, reusing
the compiled import/prelude closure. Record every member, including overwritten
indices; the loader's existing last-wins order stays visible. Empty directories can
produce a valid zero-member observation if the entry-type source is available.
Skipped/failed/type-mismatched entries keep the ordinary partial-array behavior but
make source inspection unavailable. Failed array writes cannot publish evidence.
Check type before reading the target struct layout. Calculate max-index-plus-one
in size_t to avoid signed overflow; no new ordinary array-size limit is introduced.

**Contracts / bounds / cost:** the new internal capture accepts parallel member-name
and index batches for one array, output staged atomically. Existing public inspection
still accepts <=128 config selections and copies <=1 MiB logical payload. Combined
resource/member rows <=4096; each script closure uses existing <=4096 module, <=65536
edge and 1 MiB bounds. Names remain <=256 bytes without NUL. Budget all script rows,
root/dependency indices and member rows across the selected batch. Capture also uses
a conservative 1 MiB preflight for member/wrapper name scratch; this
can reject capture before the owned-output limit is reached. These are observation
limits, not limits on ordinary config values or a process heap quota. Metadata failure
must not prevent normal config loading. Preserve one source record per loaded array;
repeated cache hits perform no added observation work. Cold capture copies/sorts the
compiled graph once and maps members by binary search; inspection copies bounded
metadata. Additional empty vectors/discriminator add per-config cold storage, which
will be measured with the installed structured-config test. No raw file/source copy
is retained, and no latency/throughput improvement is claimed.

**Implementation Map / Data Flow:** extend `smalls/data_sources.hpp/.cpp` and Runtime
cold metadata/legacy publication hooks; keep structured capture on the same path.
Existing membership enumeration -> ordinary loads and index checks -> array writes
-> owned compiled closure/member capture -> publication bound to array/generations.
Inspection -> common cache/history/type/generation checks -> bounded owned copy.
Restore temporary user prelude with existing RAII on every exit. Add generic
`tests/smalls_config_sources.cpp`, update the former unsupported-path assertion,
register it in main/focused tests and retain the profile-boundary guard.

**Build Sequence / done:** build at -j2, then run tests only after fixture copying.
Verify sparse/duplicate indices and membership order, direct-child discovery,
actual module-path precedence, warm wrappers with changed source files, file deletion,
new file membership after the original scan, empty directories, compile/type/index
failures, metadata bounds, atomic batch errors, prelude restoration, eviction/cache
clear, compaction and owned output lifetime. Run config/runtime/VM/engine and workspace
regressions, including the installed structured-config volume check. A fresh-file
receipt for old cached code, hidden skipped entries, changed ordinary ordering,
source reads/execution during inspection or lost structured receipts disproves this
slice. Dynamic initializer inputs, scalar `load_config<T>` consumers, mutable values,
native build/options identity and live invalidation remain explicitly open.

**Simplification:** reuse the compiled wrapper receipt instead of hashing source
files again; reuse one compiled closure per config instead of one closure per member;
keep member relationships as indices and leave the hot cache unchanged. Incomplete
loads reject inspection instead of storing a partial success or replay log. No new
interpreter, filesystem watcher, cross-session cache or game-specific policy.

<a id="legacy-script-config-array-provenance--implementation-and-evidence-2026-10-31"></a>

### Script-config array provenance — implementation and evidence (2026-10-31)

Legacy script arrays now publish a cold source record alongside the existing cached
HeapPtr. It records direct-child membership in sorted load order, assigned integer
indices (including overwritten duplicates), and the actual compiled wrapper/type/
import/prelude closure. The shared batch inspection API returns owned indexed data
for both structured and script configs. Filesystem edits, deletion and a newly read
file cannot replace the receipt of an older compiled wrapper. No inspection reads
files, compiles, executes script code or allocates VM values.

Capture checks exact entry type before reading its index layout, nonnegative indices,
successful array writes, metadata bounds and unchanged resource registries. A skipped
entry makes inspection unavailable even if ordinary loading produces a partial or
empty array. Missing records, stale generations, cache clearing and module eviction
reject inspection without replacing existing output. Temporary user preludes now
restore through the existing scope guard on all exits. The empty-directory case
uses the same array publication/capture path and retains entry-type inputs.

**Measured payload:** the generic sparse fixture has **3 members, 7 compiled modules
and 10 dependency edges**. This is test data, not a measured production distribution
for legacy configs. Installed NWN structured configs remain **23 configs / 128
resource slots / 26,340,171 input bytes with repeats**. Their logical owned description
payload is now **21,136 bytes**, previously **18,744 bytes**: the new discriminator
and empty script containers add **104 bytes per description** on this Linux build.
The cold cache also stores one extra generation integer per array. These payload
figures exclude vector capacities, allocator/map overhead and temporary allocations;
they are not heap measurements or wire sizes. No new source copies or downloads
are retained, and no performance improvement is claimed.

**Linux verification:** final builds of `rollnw_workspace_targets_test`,
`rollnw_smalls_vm_test` and `rollnw_test` pass at `-j2`, including the required
client/server relinks. `script-config-sources-build-final.log` has no warnings or
errors. Tests ran sequentially after all builds and fixture copying completed:

| Suite | Passed | Skipped |
| --- | ---: | ---: |
| Focused config-source tests | 23 (13 new script-config cases) | 0 |
| Complete workspace/native target | 186 | 2 optional CAF corpus checks |
| Complete focused VM target | 55 | 0 |
| Main target: sources, configs, runtime, LSP, engine integration, transforms and reentrant VM | 200 | 0 |
| **Distinct final test cases** | **410** | **2** |

Repeated cases are counted once in the distinct total. The corpus checks require
`ROLLNW_WORKSPACE_CORPUS`, which was unset. Evidence is retained in ignored
`tmp/server-client-verification/script-config-sources-{focused,workspace,vm,runtime}.{log,xml}`
and build logs. Coverage includes sparse/duplicate ordering, direct children only,
filesystem precedence, warm-wrapper receipts, file changes/deletion/new membership,
valid empty directories versus all-failed members, wrong types/negative indices/
compile errors, name and combined metadata limits, atomic batch rejection, mixed
source kinds, registry/cache/eviction rejection, prelude restoration, automatic
source/AST compaction and output survival after shutdown. clang-format, the profile
boundary guard, `git diff --check` and the retained-ledger comparison pass.

**Final self-check / simplification:** real inputs, bounds, failure policy, costs,
ownership and the batch contract are documented above. Reusing the compiled closure
removes fresh hashing and separate per-member dependency graphs. Reusing the empty
array path removes a second publication path. The hot HeapPtr cache is unchanged:
that existing VM identity is needed to bind observations to the actual GC-owned
array; returned rows use indices and owned strings. Source inspection remains a
cold owner-thread batch operation. There is no new network family, loader, profile
policy, initializer replay or speculative cache. GUI/GPU, Windows, live replication
and exact heap overhead were not verified in this slice.

**Remaining gate:** native build/options interpretation identity, complete
profile-selected consumer/domain declarations, scalar config consumers, dynamic
initializer inputs, mutable config policy and dependency-aware live invalidation.
The existing ordinary legacy array extent is still driven by its nonnegative int32
indices and allocator behavior; this source-metadata slice adds no value/extent
quota and makes no extreme-allocation claim. Initializer execution success is not
attested by these source records. Replacing a Runtime/cache does not by itself prove
that downstream consumers were rebuilt. Live baselines, replica installation and
grant dispatch remain gated until the complete compatibility contract is verified.
