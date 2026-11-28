> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-native-interpretation-audit--language-boundary-plan-2026-10-31"></a>

### Native interpretation audit — language boundary plan (2026-10-31)

**Tier 1 / frame:** before recording interpretation settings, remove the observed
game-specific switch that should not affect Smalls syntax. `smalls/Lexer.cpp:387`
recognizes `r"..."` / `R"..."` only when the process game version is NWN:EE. The
same source is instead tokenized as an identifier plus string under other versions,
despite Smalls being the shared profile language. This slice removes that condition;
it does not redefine the separate NSS compatibility lexer or claim native identity.
Plan B for malformed strings remains the existing contextual lexical error.

**Patterns & Conventions Found / actual data:** `tests/smalls_lexer.cpp:112` already
tests both raw prefixes, multiline content, doubled quotes and missing terminators,
but only under the default game version. `Parser.cpp:644` already transforms raw
tokens into string values. `GameVersion` has four named values; the only global
configuration read in the Smalls lexer is this gate. Normal identifiers beginning
with r/R are the other branch. No production frequency distribution was measured.
Common valid input follows existing byte scanning, borrowing source/context only
for the lexer lifetime. Source bytes are stable during parsing; global configuration
can change independently and should not alter this syntax.

**Architecture Decision / Component Design / Data Flow:** remove the Kernel include
and game-version check from the existing lexer. Source byte batch -> existing raw
token scan -> existing parser/compiler/string value. Keep the same token layout,
owned-source lifetime, delimiters and diagnostics. No new option, profile hook,
metadata field or protocol family. Document raw syntax as language-wide. Extend
the existing boundary guard to reject kernel configuration access in this lexer.

**Implementation Map:** modify `smalls/Lexer.cpp`, the language spec, existing lexer
and script-source tests, and `tests/profile_display_boundary.cmake`. Record evidence
here; the wider native/profile isolation issue remains separate. Tests iterate
both prefixes, multiline/quoted content, identifiers and malformed input across all
four existing version settings, then compile/execute identical raw-string sources
and inspect retained source receipts under each setting. Restore configuration with
the existing scope guard so assertions cannot leak state into subsequent tests.

**Cost / simplification:** remove a global configuration dependency and branch;
there is no added retained data, hashing, native artifact copy or network payload.
The existing lexer consumes one source buffer as a batch; do not replace its token
iterator or parser. Borrowed context/source pointers are required by those existing
APIs and do not escape. No performance improvement is claimed or required.

**Build Sequence / done:** reproduce the cross-version failure, apply the removal,
build at -j2 and run lexer/parser/resolver/compiler, source-provenance, runtime and
workspace checks after fixture copying. Identical source must produce the same
raw tokens and string values for all four settings, with unchanged source receipts;
unterminated inputs must still reject and ordinary r/R identifiers must still work.
Any failure disproves this bounded fix. GUI/GPU/Windows remain outside this check.

**Native identity investigation retained:** existing tool metadata identifies a
commit plus dirty flag, not dirty content. This Linux core archive is approximately
22 MiB and depends on many separately linked support libraries. Hashing that archive
alone would omit those implementations; hashing whole executables would give client
and server different identities and would not establish cross-platform semantics.
No new build graph or incomplete admission digest is introduced. Native build/link
inputs, runtime interpretation beyond this removed gate, consumer declarations and
invalidation still require their own completed contract before live replication.

<a id="legacy-language-boundary--implementation-and-evidence-2026-10-31"></a>

### Language boundary — implementation and evidence (2026-10-31)

Smalls raw strings now use the existing scanner for every game version. The lexer
no longer includes Kernel or reads game configuration. The separate NSS lexer is
unchanged. The language spec states that raw strings are language syntax, and the
existing profile-boundary check now guards this file against game/configuration
dependencies. No interpretation flag, source-row field or wire change was added.

The two new regressions failed before the fix: the standalone lexer returned
identifiers instead of raw tokens, and the compile/execute fixture rejected the
source at the raw prefixes. Both now pass for all four named GameVersion values.
They cover both prefixes, backslash preservation, multiline/quoted token content,
unterminated-input rejection, ordinary r/R identifiers, compiled string results,
unchanged receipts and later inspection after configuration changes. Scope guards
restore the original configuration even after a failed assertion.

**Linux verification:** main and workspace targets build at -j2, including required
client/server relinks, with no warnings/errors in `raw-language-build.log`. Tests
ran sequentially after fixture copying. The focused pair passes; **433** main
language/runtime/config/source tests pass; **187** workspace/native tests pass with
**2** existing optional CAF corpus skips (`ROLLNW_WORKSPACE_CORPUS` unset). After
deduplicating repeated cases, **586 distinct tests pass**. Before/focused/runtime/
workspace logs and XML are retained under ignored
`tmp/server-client-verification/raw-language-*`. Formatting, profile-boundary guard,
`git diff --check` and the unchanged retained-ledger check pass. Initial fixture
build feedback corrected the scope guard namespace and a shadowed local name;
the final build is warning-free.

**Final self-check / simplification:** source bytes and existing token/value output
are the complete transform for this fix. Removing the global option removes the
need to record or negotiate it. Existing batch scanning, context borrowing and
error behavior are retained; no additional state, pointers or storage were added.
The regression demonstrates the behavior change; no speedup is inferred from test
duration. GPU/UI, Windows and complete semantic/native-build compatibility were
not verified. Native build/link identity and the remaining consumer/invalidation
contract stay open; this checkpoint does not authorize live replica installation.

<a id="legacy-native-build-input-observations--implementation-plan-2026-10-31"></a>

### Native build-input observations — implementation plan (2026-10-31)

**Tier 2 / frame:** retain evidence of the compiled native inputs shared by tools.
Commit/dirty labels do not identify dirty content; reading archives at connection
time can describe files newer than the running executable. Extend existing build
metadata with build-time artifact receipts, embedded before tool compilation.
This is a local observation prerequisite, not a compatibility grant. Plan B for
an unresolvable dependency is an explicit unresolved row; a missing declared build
artifact is a build error, never an invented receipt.

**Patterns & Conventions Found:** `cmake/ToolVersions.cmake:19` already refreshes
build-owned headers once per build, preserving their mtime when unchanged;
`BuildIdentity.cmake:142` owns the shared JSON/embedded tool metadata. Existing
`tests/build_identity.cmake` uses isolated temporary projects and verifies incremental
build/install behavior. `lib/nw/CMakeLists.txt` declares the common static core and
its support libraries. Reuse that target graph, CMake file hashing/JSON/generation,
the existing version target and CLI. No new crypto implementation, runtime Git,
runtime filesystem scanner or separate metadata library.

**Real data / platform:** Linux Release build, static core approximately 22 MiB,
CMake >=3.21 and Ninja, separately linked vendored support libraries and platform
link items. The common case is unchanged built artifacts across repeated builds;
changed native code rebuilds an archive. Interface libraries and aliases appear
in the actual declarations. System libraries and some generator expressions cannot
be treated as resolved implementation bytes. Exact graph volume, artifact bytes,
metadata bytes and capture cost will be measured, not assumed. ASSUMPTION: source,
build configuration and produced artifacts are not concurrently modified outside
the build during capture/link — the normal build-system invariant, affecting how
the receipts bind to linked inputs. Runtime replacement of shared libraries is
not covered by a build-time receipt.

**Architecture Decision / Component Design:** add a build-only native-input helper
used by ToolVersions. At configuration, accept a batch of explicit root targets
(currently the common `nw` target), walk aliases and direct declared target links,
and retain sorted target rows plus ordered declared links and their resolved target
bindings. Register after the complete native target declarations. Recognize
plain targets and simple LINK_ONLY/BUILD_INTERFACE wrappers; record all other
link items/expressions as unresolved rather than guess their semantics. Record
unsupported/imported artifact kinds explicitly. Interface targets have no artifact.
Core-profile isolation is not inferred from target names; this does not split nw.

Keep the declaration descriptor common, with separate configuration/path files and,
for multi-configuration generators, separate generated headers/JSON per configuration.
Debug and Release builds must not overwrite each other's embedded native inputs.
Generate separate target path files; paths
remain build-local and never enter embedded metadata. The existing identity target
depends on the selected roots, then hashes the completed static/shared artifacts
with CMake SHA-256. Shared artifacts remain labeled build-time observations, not
runtime loader identity. Output schema 1 includes roots, canonical artifact names/
kinds, byte counts/digests, a receipt of the declared graph/configuration, and hashed
unresolved items with owner/reason. No boolean called compatible or verified.
Only configured builds without registered roots have null native metadata.

**Batch contract / ownership / bounds:** <=16 unique roots, <=256 discovered targets,
<=4096 declared link items, names 1..256 bytes, <=1 MiB descriptor and embedded native
metadata. These bounds limit build observations, not game resources or documents.
Unknown roots, malformed descriptors, missing/empty artifacts and bound
violations fail with target/path/count context. Resolve single roots through the
same batch path. Capture reads each selected artifact once per identity refresh;
no complete source/project copy. All generated files belong to the build directory;
the executable owns immutable embedded bytes for its lifetime. No native pointer
or VM state crosses this boundary. CMake configuration/generation and build order
serialize publication; unchanged generated headers retain mtimes. Configuration
validates release/source inputs and creates missing files; only the post-build
refresh replaces existing metadata, avoiding provisional null observations on
reconfiguration.

**Implementation Map / Data Flow:** add `cmake/NativeBuildInputs.cmake` and focused
CMake integration fixtures; update ToolVersions/BuildIdentity and register the nw
root after its target exists. Target roots -> bounded declared closure -> local
descriptor/path files -> completed artifact hashes -> existing JSON/header -> tool
compile/link/install. Preserve numeric versions, release approvals and existing
package validation. Extend tests to compare embedded native observations across
two tools that share the same native input.

**Cost / simplification:** build-time sequential hashing costs O(total artifact
bytes); graph discovery visits each target once and inspects each declared link.
CMake list membership/copying and repeated JSON parsing add bounded build-time work;
this implementation does not claim a linear-time graph parser. Retained output is
O(targets + unresolved items), with bounded names. Cost is paid once per build
refresh, not per connection or object update.
Measure it on the actual Linux build. Reuse dependency declarations and the existing
header publication path; do not invent a build UUID, whole-executable compatibility
hash, source watcher or general generator-expression interpreter. Exact artifact
equality can conservatively reject equivalent builds and is not cross-platform
semantic equality. There is no requested throughput/latency optimization here.

**Build Sequence / done:** first exercise an isolated native/core/support/interface/
alias fixture, two probe tools, no-Git sources and paths containing spaces. Verify
changed implementation and compile definitions change receipts, rebuilt support
libraries are included, unchanged refresh preserves header mtime, current files
cannot alter a previously built executable, unresolved inputs remain explicit,
missing artifacts/bounds reject, and installed tools retain their observations.
Then build real client/server at -j2 and compare their embedded native payload with
the actual artifacts; run existing version/release/package checks. No tests overlap
fixture copying. Missing transitive target bytes, silently accepted unsupported
links, stale embedded receipts after rebuild, or runtime reads disprove the design.

**Remaining contract:** observations do not identify final link transformations,
runtime-loaded system libraries, custom application native registrations or prove
equivalent behavior on different toolchains/platforms. Native ABI/contract matching,
profile-selected consumers, dynamic initializer inputs, mutable values, scalar
configs and invalidation still need binding before live baselines. Windows runtime,
GPU/UI and live replication are outside this build-evidence slice.

<a id="legacy-native-build-input-observations--implementation-and-evidence-2026-10-31"></a>

### Native build-input observations — implementation and evidence (2026-10-31)

**Implemented:** `cmake/NativeBuildInputs.cmake` observes the selected native root
batch through the existing ToolVersions/BuildIdentity pipeline. The `nw` root is
registered after the repository's native target declarations. The compiled tools
and installed build-identity JSON retain the same immutable artifact receipts.
Neither connection startup nor `--build-info` reads native archives or Git. The
change adds no runtime/core/profile policy or network fields.

**Observed Linux Release data:** 104 target rows (54 interface, 50 static),
50 artifact receipts covering 28,781,886 bytes, a 50,737-byte build-local descriptor,
and 10,051 bytes of compact embedded native metadata per tool. All six tools
returned identical native observations. Independent Python SHA-256/size checks
matched every artifact and the descriptor/configuration receipt against the actual
build files; no repository/build path appears in the embedded output.

The 20 unresolved entries include scoped imported thread targets and platform
generator expressions in Abseil links. They include repeated declarations and
inactive alternatives; this is not a count of 20 missing runtime libraries.
Unsupported targets and shared-library runtime binding also remain explicit gaps
when present. Artifact equality is evidence about build inputs, not admission or
proof of equivalent interpretation. Final link transformations, system/runtime
libraries and application-specific native registration remain outside this receipt.

**Verification:** all six real tools built at `-j2`. Eight targeted CTest entries
passed: `native-build-inputs`, `build-identity` and the six tool version checks
(6.39 seconds total). The isolated native fixture covers changed source and compile
definitions, transitive archives, aliases/interfaces, unresolved-expression changes,
alias rebinding with an unchanged artifact set, multiple roots, shared/object
targets, no-Git sources, paths with spaces, unchanged reconfigure/build, immutable
old executables, missing/empty artifacts, malformed descriptor fields and configured
bounds. An empty build configuration and an aliased target named `OFF` also pass.
Ninja Multi-Config Release/Debug headers remain separate, and both single-config
and Release-after-Debug installed packages pass the existing package validator.
A subsequent real six-tool build performed no compilation or linking.

**Measured build cost:** on this Linux development host, after one warmup per
case, three alternating identity refreshes without native capture took
0.059827/0.059441/0.051248 seconds; with capture they took
0.269242/0.257778/0.270123 seconds. This includes existing identity/header generation
in separate temporary output directories, not configuration, tool compilation or
connection latency. It adds approximately 0.20–0.22 seconds in these samples;
cold-cache, Windows and other generators are unmeasured. Native artifacts are
hashed once per refresh; all tool headers reuse that result.

**Evidence / final self-check:** logs and independent measurements are under
`tmp/server-client-verification/native-build-inputs-{build-verified,ctest,noop}.log`
and `native-build-inputs-measurements.json`. The checked-in fixture is
`tests/native_build_inputs.cmake`. The plan's input/ownership/bounds and batch
contract are implemented; the simplification pass reused the existing build and
package pipeline and avoided runtime work, a general expression interpreter and
new compatibility policy. Artifact hashing is sequential; bounded CMake lists/JSON
are build-only, with no pointer-heavy runtime path. The profile boundary guard and
diff whitespace check pass; the retained historical ledger remains byte-identical.
No GPU/UI session was launched and Windows runtime was not verified.

**Next gate recorded at that checkpoint:** finish native ABI/platform and consumer-
domain binding, dynamic/mutable inputs and invalidation. The server-driven correction
below supersedes these prerequisites for ordinary replication; they remain relevant
to optional local rule execution. This slice supplied observations only; the client
remains read-only and normal area opening is still outside the prepared route.

<a id="legacy-server-driven-propset-baselines--design-correction-and-implementation-plan-2026-10-31"></a>

### Server-driven propset baselines — design correction and implementation plan (2026-10-31)

**User direction / Tier 2:** the server owns schemas, exported fields, permissions,
rule execution and authoritative values. The client receives bounded selected state
and server-derived presentation, then renders using installed assets. Matching
native library receipts, client rule inputs or a local copy of a server propset
schema is not required for ordinary read-only replication. The earlier semantic
compatibility prerequisites are superseded for this path; observations already
implemented remain diagnostic evidence and possible inputs to a separately designed
local-rule/prediction capability. Stop the proposed initializer-provenance follow-up;
no Runtime/initializer changes have been made for it.

**Architecture Decision:** the server advertises its existing bounded structural
manifest. Its schema/field IDs are authoritative within world/schema generation.
The client recognizes supported primitive/array shapes and retains newtype names
as opaque identities; it does not infer game rules from numeric values or names.
Server-only local bindings resolve storage. `bind_propset_schemas` remains an
optional structural binding helper, not a receiver admission requirement.
Rule-dependent labels, summaries and derived values come from server profile
projections through the existing display/inspection contracts; installed client
renderers consume presentation data and resources. No schema code is downloaded
or executed. Prediction/local rule execution needs a future explicit contract.

**Frame / Patterns & Conventions Found:** implement the missing bounded baseline
between existing granted capture and later paced installation. Reuse
`propset_replication.cpp:220` permission/sequence checks, `propset_snapshot.hpp:70`
owned primitive buffers and `view_protocol.cpp:40` explicit endian codecs, budgets
and pre-unwind error context. Existing manifest codec already runs without Runtime
or ObjectManager. No new schema registry, serializer or client native replica.
Plan B for unsupported, stale, unsolicited or malformed data is atomic rejection.
Live dispatcher/partial mirror installation and dirty publication are subsequent
gates, not implied by a working baseline codec.

**Real data / platform / cost:** the existing capture accepts 128 fields/pages,
16 full ObjectHandles and 128 values per page; earlier corpus evidence remains
applicable. Small scalars/short primitive arrays are the common path. Linux owner-
thread capture and portable fixed-width wire values constrain the transform.
Descriptors are stable per advertised generation; values belong to one committed
source sequence. Copy selected headers, move primitive buffers, then encode/decode
linearly by field/primitive. Validation uses bounded pair scans for overlapping
pages (at most 8,128 pairs per group), not object lookup on clients. Stage whole
batches before publication, temporarily retaining old output and new staging.
No performance improvement is claimed. ASSUMPTION: the host changes world/schema
generation when its advertised descriptor changes and publishes only committed
state — affects the outer lifecycle; live dispatch remains disabled until tested.

**Component Design / batch contract:** add `PropsetBaseline` with nonzero world/
schema generation, source sequence <=INT64_MAX, rows carrying full ObjectHandle,
schema/field IDs, primitive kind, presence, total, first and contiguous-buffer
offset/count, plus owned int32/float32/bool buffers. No TypeID, VM pointer or local
binding index crosses the boundary. Batch capture reuses host grants and converts
canonical local bindings to requested advertised IDs. Inputs borrow Runtime and
request batches only for the owner-thread call; outputs survive service teardown.
Each baseline has <=128 rows/16 owners/128 values per page and <=1 MiB encoded/owned
data. Batches contain <=16 groups. These are existing selected-state bounds, not
document/resource-size limits. No new pointer-heavy hot path: source borrows use
existing capture, wire relationships and owned buffers use indices.

**Data Flow / wire:** request batch -> existing granted capture -> owned advertised-
ID baselines -> RNPB v1 codec -> owned receiver baselines -> validate against the
server manifest and exact pending request. Little-endian header: magic u32,
version u16=1, kind u16=1, world u64, schema generation u64, source sequence u64,
row count u32. Each row: handle u64, schema/field u32, primitive/presence u8,
total/first/count u32, followed by count primitive values (int32/float32/bool u8).
Offsets are rebuilt locally; no native padding is sent. Preserve signed extremes,
finite negative zero, duplicate values and page order. Reject nonfinite floats,
invalid bool bytes, bad handles/tags/counts, unused/overlapping buffer data,
inconsistent presence/totals, overlapping pages, trailing bytes and stale context.
Before installation also require exactly the requested fields/ranges in request
order, matching schema shape/primitive/owner restrictions and exact clipped page
counts. Absent propsets carry total/count=0; first retains the requested page.
An empty/end page is present with count=0. Unrequested data is never installed.

**Implementation Map / Build Sequence:** extend `propset_replication.hpp/.cpp`
with owned baseline rows and batch capture; extend existing `view_protocol.cpp`
with baseline codec and manifest/request validation; add protocol cases in
`tests/server_propset_protocol.cpp` and actual alternate-profile capture/teardown
checks in `tests/server_propset_replication.cpp`. Update API comments to distinguish
server local binding from receiver validation. No build target or UI changes.
Build relevant tests at -j2, then run sequentially after fixture copies finish.

**Simplification / done:** drop ordinary receiver rule/native equality and local
schema binding, reuse existing capture/primitive codecs, and defer mutable mirrors
and network routing. Verify encode/decode and exact-request validation without any
Runtime, server capture followed by service teardown, independent grants, all
supported primitive shapes, absent/empty/end pages, multi-owner limits, malformed
wire, stale/wrong request metadata, bounds and atomic batch failure. Compare source
values/dirty state and measure emitted byte counts. No GNS, graphical/GPU, Windows
or activation claim in this codec gate. Failure to decode a server-only schema
without local rules, or acceptance of unrequested values, disproves the design.

<a id="legacy-server-driven-propset-baselines--implementation-and-evidence-2026-10-31"></a>

### Server-driven propset baselines — implementation and evidence (2026-10-31)

Implemented owned baseline rows with server ObjectHandles and advertised schema/
field IDs, batch capture through the existing host grants, RNPB v1 encoding/decoding
and a separate manifest/exact-request validation boundary. Receiver operations use
no Runtime, ObjectManager, installed profile schema or rule lookup. Local binding
indices and VM values remain server-side. Unsupported primitive/shape descriptors
fail; newtype identities do not grant permission to run local rules.

The existing endian reader/writer, bounded staging, primitive buffers and error
contexts are reused. Invalid/truncated/trailing payloads, stale world/generation/
sequence, wrong owner/version/field, incomplete coverage, conflicting presence or
totals, overlapping ranges, invalid bools/nonfinite floats and unused buffer data
reject without replacing prior output. Exact pending-request validation is required
before a future receiver installs decoded data; structural decoding alone does not
authorize it. Baselines use one committed source sequence; dirty revisions/deltas
and live transfer routing are not enabled by this codec.

**Linux verification:** client, server, protocol and workspace/native targets build
at `-j2`; the final build logs have no compiler warnings/errors. Sequential final
runs pass **97 protocol tests** and **189 workspace/native tests**, with **2 optional
CAF corpus checks skipped** because their corpus setting was absent. Eleven new
cases cover a schema unknown to the client, all primitive types and array shapes,
signed extremes/duplicate values/negative-zero bits, absence/empty/end pages,
exact request and schema validation, per-group/batch bounds and atomic failures.
An actual alternate-profile server capture remains encodable/decodable/validatable
after all Runtime services and native objects are destroyed. Source storage bytes,
dirty flags and VM allocation count remain unchanged during capture. Independent
field grants still deny data and preserve every earlier output in the batch.

The alternate-profile fixture's **10 fields encode to 393 bytes**. A protocol fixture
with **5 fields encodes to 215 bytes**; the boundary case with **128 pages, 16 owners
and 16,384 int32 values encodes to 69,412 bytes**. These are measured fixture payload
sizes, not production traffic, heap usage or latency measurements. No data resources
or full module/character copies are transferred. Future framing must split such
groups into the existing paced compressed frames; it must not enqueue a whole
group into GNS at once.

Evidence is under `tmp/server-client-verification/` in
`server-propset-baselines-{protocol,workspace}.{log,xml}` and build logs. Initial
test failures exposed a test-only ObjectHandle initializer and argument-evaluation
ordering in the new diagnostic wrapper; both were fixed before final tests. The
access-denied regression now checks that its original diagnostic survives.
clang-format, the profile-boundary guard, `git diff --check` and the byte-identical
retained-ledger check pass. No graphical/GPU, Windows or two-client GNS acceptance
is claimed for this internal boundary.

**Simplification / final self-check:** the server-driven correction removes native
binary equality, source provenance and local schema binding from normal receiver
admission. Those existing observations remain separate diagnostics. The baseline
transform reuses the server's grants/capture and common codec; outputs are indexed,
owned buffers with explicit bounds, lifetimes, failure behavior and batch paths.
No initializer changes, new profile feature IDs, interpreter, native client replicas,
UI replacement or persistent cache were added. Validation pays bounded field-pair
scans and primitive-buffer passes; no speed improvement is claimed.

**Next gate:** integrate server-described manifests and selected baselines with
existing paced/compressed transfer, scoped subscriptions and a partial read-only
client mirror. Preserve receipt/install barriers, generation/restart invalidation
and independent two-client behavior. Migrate rule-dependent display lookups to
server profile projections as each consumer is connected; the existing Classes/
local-rule adapters remain migration debt, not a requirement for this receiver.
Then verify the original UI against the selected data. Local prediction or rule
execution needs a separate design if requested. The client stays read-only.

<a id="legacy-propset-paced-delivery-and-owned-mirror--implementation-plan-2026-10-31"></a>

### Propset paced delivery and owned mirror — implementation plan (2026-10-31)

**Tier 2 / frame:** deliver the completed server-described manifest/baseline through
the existing paced transport and install an owned read-only selected-page mirror.
The server remains authoritative. No local profile schema, native replicas, rules
matching or renderer changes. Live grant/subscription issuance and UI dispatch are
the following gate; this step uses the existing trusted host-offer seam. Plan B on
invalid, stale or incomplete input is rejection retaining the prior installed data.

**Patterns & Conventions Found:** `view_transfer.cpp:48,88` already implements one
pulled 24 KiB decoded Zstd chunk, a cached last reply, 120-second progress lease,
cancellation and complete receipt. `transport_gns.cpp:801` owns the dependency-ready
host offer and queue/memory checks. `view_protocol.cpp` owns fixed-endian envelopes
and bounded batch codecs. `propset_replication.*` owns exact manifest/request
validation and primitive buffers. Reuse these directly. Existing BrowserViews is
toolset presentation state, so put the new mirror in shared `server/propset_replica.*`
for gameplay and toolset clients; no second transport or client VM is needed.

**Data / platform / cost:** existing fixtures measured 393-byte ten-field and
69,412-byte maximum selected baseline payloads; a descriptor is <=256 KiB wire/
1 MiB owned. Linux owner-thread networking, GNS's 256 KiB queue and 24 KiB decoded
frames constrain delivery. Common case is a single selected object with a few
scalar/short-array pages, one active transfer per peer. Manifest data is stable
within world/schema generation; complete baselines change with the committed
source sequence. Reads: admitted server payloads and client request metadata.
Writes: private receiver staging and owned selected state only, no disk or VM.
Cost is linear codec/compression/copy work in selected bytes, plus existing bounded
field-pair validation; page lookup is <=128*128 comparisons per query group. Stage
complete output batches for atomic publication; report actual fixture bytes/frames,
not an unmeasured latency improvement. ASSUMPTION: host-issued expectations and
monotonic subscription/capture sequence come from the enclosing admitted lifecycle;
the existing live interest protocol continues rejecting the new kinds until its
field-grant and scope contract is implemented.

**Architecture Decision / wire:** append ViewKind 8 (propset manifest) and 9
(propset baseline), preserving existing IDs. RNWV v1 envelopes carry ordinary
world/subscription/sequence context followed by unchanged RNPS/RNPB payloads.
Require inner world to equal the envelope world and baseline source sequence to
equal its capture sequence. Manifest payload additionally stays <=256 KiB and
baseline <=1 MiB, plus the 32-byte envelope. Keep inner/outer context verification,
per-peer storage bounds, one-frame pull pacing and final receipt. Receipt validates
complete bytes, not manifest/request matching or installation. No new RNVI version,
capability advertisement or automatic document opening in this slice.

**Component Design / batch contracts:** one mirror owns one server manifest and
one selected baseline/request group, like the current selected inspector. Batch
APIs operate on <=16 independent mirrors/peers; one peer uses size one. Manifest
installation requires its expected transfer key, validates before copying, and
clears old values on each new manifest installation (an exact repeat is a no-op). A changed
descriptor under the same world/generation rejects. World changes require explicit
reset. Baseline installation requires completed received data, the exact admitted
transfer key and original request; validate using the owned manifest. Reject old
subscription/capture sequences; exact repeat installation is harmless and changed
data under the same key rejects (float bits, including negative zero, matter).
Each mirror owns bounded metadata/primitive buffers and retains no native pointers.
Per-mirror retained logical/capacity storage <=4 MiB; replacing it may temporarily
retain old and staged copies, within the existing 16 MiB connection budget for this
manifest-plus-selected-group scope. Independent mirrors represent independent
connections, not an unbounded per-connection cache.

Read batches copy only exact installed field/page selections, possibly reordered
or a subset; unrequested ranges, missing fields and stale world/schema/source
sequences fail atomically. Absence, present-empty and end pages remain explicit.
No merging across pages/revisions, implicit defaults or full-object materialization.
Reset batches release all owned state on close/disconnect/service replacement.
Accessors expose immutable metadata only; future display adapters consume owned
typed page copies. This scope intentionally does not accumulate tab histories or
provide arbitrary-range slicing before a consumer needs it.

**Implementation Map / Data Flow:** extend `view_protocol.*` and `view_transfer.*`
with the two envelopes/variant kinds. Add shared `propset_replica.hpp/.cpp`, register
the source and profile boundary guard. Expected key + paced compressed frames ->
complete owned view + receipt -> explicit validated mirror installation -> bounded
page reads. Retain live interest rejection. Add fixtures and protocol/mirror tests,
then use the existing GNS host-offer fixture for two clients, one delayed/cancelled
transfer and independent complete installation. Build at -j2; tests run only after
build/fixture copying finishes. No pointer-heavy hot path: output relationships use
indices and temporary batch borrows address existing owned inputs only.

**Simplification / done:** reuse compression, pacing, receipt and error-context
machinery; retain one complete selected group instead of page-merging/delta caches.
Verify multi-frame descriptors/baselines, wrong inner/outer contexts, unsupported
types/kinds, stale generations/sequences, malformed/interrupted transfers, bounded
storage, exact duplicates/conflicts, subset/reordered reads, atomic batch failure,
reset and two independent GNS peers without local schemas. Measure wire bytes and
frame counts. Existing protocol/native/browser/transport regressions must pass.
Receipt exposing values before installation, missing data reading as zero, or one
peer blocking/corrupting another disproves the gate. GUI/GPU and Windows runtime
remain unverified; no activation claim until scope/grants and UI parity are tested.

<a id="legacy-propset-paced-delivery-and-owned-mirror--implementation-and-evidence-2026-11-01"></a>

### Propset paced delivery and owned mirror — implementation and evidence (2026-11-01)

Implemented RNWV v1 kinds 8/9 around the existing RNPS manifest and RNPB baseline.
The common RNWT sender/receiver retains one pulled 24 KiB decoded Zstd frame,
checksum/offset/extent validation, progress lease, cancellation and receipt.
Inner world and baseline sequence must match the outer envelope. Unsupported kinds,
corrupt frames and mismatched inner/outer keys preserve the previous complete view.
Legacy RNVI admission still rejects both new kinds; no capability is advertised.

The shared `server/propset_replica.*` owns one validated server manifest and one
selected baseline/request per connection. Batched installs validate all peers
before publication. Exact repeat keys preserve data; conflicting values (including
positive versus negative zero), old subscriptions, decreasing source sequences,
changed same-generation descriptors and old generations reject. Each replacement
requires a greater subscription; this is complete baseline replacement, not a dirty
revision/delta update within one subscription. Each newly installed manifest clears
values, including same-generation readvertisement; its exact repeat does not.
World replacement requires reset. Metadata accessor borrows last only until the
next install/reset/destruction; selected read outputs own their values and outlive
reset. Close/disconnect/service replacement must call the explicit reset batch when
this mirror is connected to the application lifecycle.

Reads return exact installed pages, including reordered subsets. Missing ranges
never become default values, and absent/empty/end pages remain distinguishable.
Replacement does not retain pages from an earlier baseline. The mirror requires no
Runtime, local schema, native object replica, rule-code match or profile lookup.
Its fields use server ObjectHandles and advertised IDs. Host grant selection and
rule-dependent display projection remain server responsibilities.

**Linux verification:** client/server and relevant test targets built at `-j2`
without compiler warnings/errors; fixture copying finished before sequential tests.
All **111 protocol/mirror tests**, **189 native/profile tests**, **135 browser
regression tests** and **45 transport tests** pass (480 passing total).
Two optional CAF corpus cases skip because no corpus was
configured. The fourteen new protocol/mirror cases cover multi-frame transfer,
explicit installation, exact key/request matching, malformed bytes/contexts,
staleness, atomic batch failure, peer-count bounds, complete replacement and reset.
The sandbox initially denied the GNS loopback listen socket with EPERM. The
approved unsandboxed focused test and complete transport suite pass. Two peers
install independently through the existing trusted host-offer seam: one completes
while the other does not pull, cancels and retries. Complete receipt alone leaves
the mirror unreadable; explicit validated installation exposes values. Reset of
one mirror leaves the other intact. Live field-grant negotiation remains disabled.

Measured deterministic fixture results (not production traffic or latency):

| Payload/state | Raw envelope bytes | Zstd payload bytes | Pulled frames |
|---|---:|---:|---:|
| 1,003-field descriptor | 69,216 | 1,408 | 3 |
| 128 pages / 16 owners / 16,384 int32 values | 69,444 | 37,404 | 3 |

Compressed sizes exclude RNWT's 48-byte header per frame, control messages and
GNS overhead. The GNS retry fixture uses subscription 3 and measures **37,405 bytes**
in the same three frames. Conservative retained-capacity accounting reports **1,045 bytes**
for the small installed mirror and **246,144 bytes** for the large descriptor plus
maximum-page fixture, against a **4 MiB per-mirror cap**. These counters include
owned vector/string capacities and inline state conservatively; they are not
allocator/RSS measurements. Staging duplicates bounded selected state temporarily;
a batch's independent mirrors belong to separate connections, not a growing cache
within one connection.

Evidence is in `tmp/server-client-verification/propset-delivery-*.{log,xml}`.
Formatting, profile-boundary guard and `git diff --check` pass. The retained issue
ledger remains byte-identical to `04f0ccdee`. No GUI/GPU or Windows runtime was
launched or verified, and no normal UI dispatch or editing is enabled by this slice.

**Simplification / final self-check:** extended the existing envelope, codec,
compression and transfer machinery. Kept one owned selected group instead of a
page-merging cache, native replicas or a receiver interpreter. Skipped copying
absent values. Retained bounded linear primitive passes and at most 128-by-128
selection lookup; no speculative lookup tables or speed claim. All state changes
have plural APIs, indexed owned storage, explicit caps and atomic error behavior;
metadata getters are genuine per-connection singleton reads. Error-context frames
capture rejected identities and both incoming/installed sequence values before
unwinding. No core/profile data model, filesystem storage or presentation changes.

**Next gate:** complete live host scope/grant issuance and manifest/baseline
negotiation through the existing subscription lifecycle, then connect the shared
mirror to BrowserViews. Preserve exact interest correlation, receipt versus install
acknowledgment, pin cleanup, revocation and reset on world/service replacement.
Keep ordinary receiver admission independent of local rule code. Replace dedicated
Classes/local-rule display paths with server-owned results as consumers migrate,
then verify the original read-only UI. Dirty revisions/deltas and editing remain
separate gated work.

<a id="legacy-propset-subscription-admission--implementation-plan-2026-11-01"></a>

### Propset subscription admission — implementation plan (2026-11-01)

**Tier 2 / frame:** extend live RNVI admission so trusted hosts can advertise a
server schema and capture only explicitly granted fields in registered scopes.
Reuse receipt/install barriers and the shared mirror. This gate proves native and
GNS admission; catalog policy/export declarations and BrowserViews/UI activation
follow separately. Failure rejects the request and preserves earlier snapshots;
invalidated subscriptions emit resync and release pins. No profile feature names
or local receiver code become permission policy.

**Patterns & Conventions Found:** `view_subscriptions.cpp:233` already combines
capabilities, registered root/module scope, exact source sequence, capture and pins.
`transport_gns.cpp:126,801` routes admitted interests into paced sends; its pump
reconciles generations and revokes sessions. `propset_replication.cpp:181,209`
validates exact host field grants before reading values. The shared mirror already
requires explicit validated installation. Extend these modules, using their batch
spans, staged output, full handles, indexed roots and error-context conventions.

**Data / platform / cost:** inputs are host exports (<=4096 fields), per-peer exact
owner/schema/field grants (<=4096), one connection manifest, and baseline requests
of <=128 pages/16 owners/128 values per page. Common case remains one selected
object with a few scalar/short-array pages. Existing fixture measurements are
69,444 raw / 37,404 compressed baseline bytes in three chunks; no new latency goal
is inferred. Linux owner-thread C++/Smalls, 24 KiB decoded chunks and bounded GNS
queues remain fixed constraints. Schema is stable until explicitly replaced;
source sequence changes at publication, grants at admission/revocation. Read only
registered native ownership, host grants and selected propset storage; write owned
protocol/state rows and snapshots. No disk/database/UI writes.

Cost: manifest resolved once on registration; each baseline validates bounded
field grants and selected pages using existing capture, then copies selected bytes.
Keep sorted grant rows for binary searches, <=32 subscription scans and <=128
observed field targets per baseline. Cold grant validation may scan 64 registered
roots; no new index/cache is justified by measurement. After permission checks,
temporary capture grants contain at most 128 selected targets; reuse those rows
for subscription invalidation rather than revisiting all 4096 grants. No native
graphs are copied. Schema metadata uses one
connection subscription without pinning a native object. Baselines pin only their
registered Module/Area root. Full ObjectHandles are the required remote identity;
local relationships use root indices, with no retained native object pointers.

**Architecture Decision / Component Design:** RNVI v7 is specific to kinds 8/9;
older kind versions remain unchanged. Append source_sequence:u64, schema_generation:
u64, manifest_subscription:u64 and count:u32 after the common 50-byte prefix;
baseline-open rows are (owner:u64,schema:u32,field:u32,first:u32,count:u32).
Maximum message is 3,150 bytes; owned batch decode remains bounded before allocation.
Manifest open has no native scope/rows/source/schema/parent; accepted and controls
carry its advertised nonzero generation. It is a genuine connection singleton,
independent of actors or documents. A baseline has Module or Area scope and names
the exact installed manifest subscription/generation, plus current source sequence.
Controls retain generation/parent correlation but no pages or source sequence.
Reject wrong kind/version, handles, IDs, ranges, duplicate/overlapping selections,
>16 owners, unexpected data and malformed/trailing bytes atomically.

`ViewAuthority` owns server bindings registered from a batch of explicit exports;
replacement requires a greater generation. Compare the server's local pool identity
on admission/reconciliation so replacement cannot leave live borrowed bindings.
This local identity never crosses the wire. `ViewReadGrant` adds one propset
capability, schema generation and sorted exact field targets; no capability alone
grants values. Validate declared IDs/native scope at trusted grant installation.
Before any capture require every requested target in both the scope and field grant.
A manifest requires the capability and current generation, but no object grant.

One manifest and one selected baseline may exist per peer. A baseline requires
its manifest to be live (receipt followed by applied), not merely received. Each
baseline retains only the selected field identities and observed owner handles.
Manifest close/replacement, grant loss, pool/service/world change, source-sequence
change for baselines, destroyed/reused owners or lease expiry invalidate affected
rows. Manifest metadata may remain live across increasing source sequences.
Manifest close immediately reconciles dependents before another queued pull can
send bytes. Existing session-generation revocation disconnects and releases all.
Trusted grant replacement can retain only a manifest interest; active baseline
changes use close/regrant or existing session revocation. No per-field mutation API.

**Batch contracts / lifetimes:** existing <=16 peer admission/control paths return
per-row outcomes, preserve old snapshots on failed capture, and publish pins only
after allocation succeeds. Configuration exports are a batch into one world
singleton; peers own grant vectors and subscription metadata. Received snapshots
and mirror reads own their buffers. A receiver retains its original selectors,
validates/installs, then sends applied. No automatic client opens or server field
inference. ASSUMPTION: host policy publishes committed/tick-boundary state and
advances sequence for ownership/value changes — affects invalidation; dirty deltas
are still separate work. ASSUMPTION: installed server exports are trusted policy;
this step does not choose which NWN or alternate-profile fields to publish.

**Implementation Map / Data Flow / Build Sequence:** extend `view_interest.hpp`,
`view_protocol.cpp`, `view_subscriptions.*`, the binding identity accessor and
`transport_gns.cpp`; reuse existing native/protocol/GNS test targets. Add protocol
and admission tests plus an actual two-client manifest -> receipt -> install ->
selected baseline path into the shared mirror. Keep catalog capability discovery
unchanged until export policy and BrowserViews consumers exist. Build at -j2;
run tests sequentially after fixture copying, no GUI/GPU launches.

**Simplification / done:** no second grant service, transport, receiver VM or page
cache. Reuse root scopes and existing trusted field validation. Keep one manifest
and selected group, require explicit close/reopen for replacement rather than add
update queues. Verify native and alternate schemas, no-scope manifest, denied fields
and foreign owners, stale identities/generations/sequences, exact control matching,
receipt/install barriers, parent close, revocation, service/pool replacement, lease,
atomic/capacity failures and independent peers. Existing protocol/native/browser/
transport regressions must pass. Any value read before full authorization or a
child sending after its manifest closes disproves the gate. Record measured bytes
and remaining application/GPU/Windows limits below.

<a id="legacy-propset-subscription-admission--implementation-and-evidence-2026-11-01"></a>

### Propset subscription admission — implementation and evidence (2026-11-01)

RNVI v7 now negotiates a connection manifest and admitted selected baselines
through the existing subscription/transfer lifecycle. Earlier kind versions remain
unchanged. The manifest needs no actor, document, native scope or root pin; its
server generation is retained in replies and controls. Baseline requests name that
exact installed manifest and current source sequence. They also require a registered
Module/Area scope and an explicit sorted grant for every owner/schema/field target.
The server resolves exports locally; neither capability nor metadata grants values.
No named game features, rule tables or receiver Runtime matching were added.

Trusted hosts register export batches into one world binding set and grant fields
to admitted peers. A peer may receive metadata first, then gain field scope while
retaining that manifest. Active data interests must close before grant replacement;
existing session-generation revocation still disconnects and releases all interests.
Baseline capture checks all permissions before reading values and prepares only
the selected <=128 target rows. Those same rows become revocation metadata; the
capture path does not revisit unrequested grants or materialize object graphs.

Receipt and installation remain distinct: a baseline cannot open until the server
has both complete manifest receipt and applied acknowledgment. Closing a manifest
immediately reconciles children, clears their sender and releases their pins before
a queued pull can continue. Schema/pool/service/world replacement, selected-field
grant loss, owner reuse and leases invalidate affected interests. Source-sequence
changes invalidate selected values but may retain installed schema metadata.
New manifest registration requires a greater generation; stale field IDs cannot
silently acquire a new meaning under an old grant.

**Linux verification:** the final client/server/test build succeeds at `-j2`
without compiler warnings/errors. Sequential runs pass **113 protocol/mirror
tests**, **198 native/profile tests**, **135 browser tests** and **46 transport
tests** (**492 passing total**). Two optional CAF
corpus cases skip because no corpus was configured. Nine new native cases cover
metadata-only grants, receipt/install barriers, wrong field/owner/generation/source,
native scope enforcement, parent close, revocation, native handle reuse, pool/service
replacement, leases and alternate-profile Module scope. Protocol tests verify the
3,150-byte maximum interest, v7 round trips, exact controls and malformed/truncated
or overlapping selections without replacing prior output.

The focused actual two-client GNS admission test passes with local-socket access.
It negotiates a server-only schema, installs metadata before fields are granted,
denies an ungranted field to one peer, and installs that peer's scalar while the
other pauses. Closing the paused peer's manifest cancels its dependent sender even
with a pull already queued. Reopening completes **128 pages / 16,384 int32 values
in three frames**, with **37,422 compressed payload bytes** in the final full-suite
run (**37,409** in the focused run), excluding RNWT headers/control messages/GNS
overhead. These are fixture sizes, not a production estimate. Session revocation
releases that peer's pins; the other mirror retains its values. This is actual RNVI
admission, rather than the earlier trusted host-offer-only seam.
The final complete transport regression run passes with the same local-socket
access; the sandbox's socket restriction requires this test permission.

Initial test harness initializer/comparison/namespace errors and a malformed-byte
test targeting an object version instead of its wire type were corrected before
final verification. Evidence is under `tmp/server-client-verification/` in
`propset-admission-*.xml`, protocol/native/browser logs and build logs. Formatting,
the expanded profile-boundary guard and `git diff --check` pass. The retained issue
ledger remains byte-identical to `04f0ccdee`. No graphical/GPU or Windows
runtime acceptance is claimed, and no application/catalog capability is enabled.

**Simplification / final self-check:** reused common admission, root registration,
receipt/install state, compressed pacing and reconciliation. One connection schema
is explicitly a singleton; its exports and all peer/state transforms remain batched.
Removed validation/copying of unrequested grant targets during capture and reused
selected targets for invalidation. Retained linear bounded row scans and sorted
grant searches, with no new cache, scheduler, interpreter or protocol family per
game feature. Full handles cross the wire; root indices and owned buffers organize
local state. Temporary subscription-row borrows are owner-thread only and never
retained. Costs/bounds/failure behavior and deferred UI activation are documented;
no throughput, frame-rate or production compression-ratio improvement is claimed.

**Next gate:** supply explicit profile/host export policy and integrate manifest/
baseline negotiation and the shared mirror with BrowserViews, including close,
resync, reconnect and service-reset cleanup. Keep field choices and rule-dependent
results server-owned, migrate the dedicated Classes/local-rule display path as its
consumer connects, and verify the existing read-only UI. Catalog discovery must
advertise only capabilities the application can consume. Dirty revisions/deltas,
authoring and GPU/Windows parity remain separately gated.

<a id="legacy-client-information-needs--priority-correction-2026-11-01"></a>

### Client information needs — priority correction (2026-11-01)

The user clarified the immediate design goal: **make it easy for a profile to
express what information the toolset needs and what information a game client
needs.** Focus on that author-facing contract and its actual consumers before
settling annotation syntax or extending lower-level machinery. The exploratory
annotation changes were set aside; no annotation implementation is part of this
checkpoint.

**Frame / data:** current native APIs accept explicit schema/field exports and
per-owner grants. Those are useful enforcement primitives, but making every host
or client reconstruct these lists is not the desired profile-facing interface.
Actual profile data includes appearance, health, authored script references,
progression, nested collections and transient rule caches. Existing renderers and
inspectors consume subsets of this data; a declaration must follow those needs,
not merely the primitive types currently supported by the baseline codec.
ASSUMPTION: shared presentation data is a common overlap between the two clients;
verify its exact fields against one real renderer/inspector before implementing.

**Required contract:**

- The profile declares shared information once and explicitly identifies game,
  toolset, or both as its consumers. Unselected information remains server-side.
  Appearance/current health, authored script assignments, and internal caches
  are illustrative categories, not a hardcoded engine field list or default grant.
- A client requests the relevant view of selected server ObjectHandles and pages
  of visible collections. It does not duplicate the profile's schema/field list.
  Shared declarations must not require a second copy for the toolset.
- The server resolves that declaration into the existing bounded export/capture
  path. A client's requested audience is not permission: existing host scope and
  field admission remain authoritative. No implicit inventory/descendant grants.
- Rule-dependent display results are computed on the server. The client uses
  the received values and existing presentation; it does not need matching local
  rule execution to display them.
- Both clients share schema negotiation, selected-state replication, compression
  and lifecycle machinery. Profile-specific fields, labels and rules stay in the
  profile; the transport must not acquire separate NWN feature message families.
- Eligibility is distinct from a subscription. Declaring that a consumer needs a
  field does not transfer every object or collection at startup. Retain bounded,
  selected demand, paging and later dirty-update publication.

**Cost / simplification:** on the existing owner-thread runtime, resolve stable
profile declarations once per schema generation and reuse their field indices.
Capture/copy/network work stays proportional to selected objects and requested
pages. The declaration's representation and any cached indexing cost must be
specified from actual call sites before implementation; no performance result is
claimed here. Reuse existing propset schemas, manifests and grants rather than
introducing a second schema registry or exposing manual permission bookkeeping to
profile authors. Annotation spelling, grouping syntax and audience storage are
not decided by this note.

**Next gate / done:** trace one representative existing view from its UI data
requirements through the profile declaration, host admission, BrowserViews and
owned presentation, including close/disconnect/reconnect cleanup. Demonstrate
shared fields without duplicated declarations and toolset-only data without
sending it to an ordinary game-client request. Verify rule-dependent output is
server-owned. Preserve the current UI and profile independence. Unsupported text,
reference or collection shapes encountered by that consumer must be identified
explicitly; do not silently omit them or declare this usable based only on the
primitive handshake tests. Further annotations, protocol expansion and editing
remain separate work until this consumer contract is concrete and verified.

<a id="legacy-profile-information-declarations--implementation-plan-2026-11-01"></a>

### Profile information declarations — implementation plan (2026-11-01)

**Tier 1 prerequisite within the Tier 2 consumer gate / frame:** implement the
profile-facing declaration and its server-side resolution before expanding the
wire. Profiles define named views of existing propset fields, with explicit game,
toolset, or shared membership. A caller selects view/owners/pages instead of
repeating field names. This is the declaration/capture prerequisite, not completion
of the BrowserViews/UI gate above. Plan B is the existing explicit export API.

**Patterns & Conventions Found:** `runtime.cpp:480` loads optional typed profile
hooks; `profile_displays.cpp:40,203` executes bounded owner-thread projections and
copies VM results into owned rows. `nwn1/propsets.smalls:134` contains actual health
fields; `nwn1/inspection.smalls:302` derives displayed HP through profile rules.
Therefore raw health fields do not replace that rule-derived presentation.
`propset_replication.cpp:109,181,209` already resolves export fields, grants exact
owner/field reads and captures bounded pages. Reuse these paths, immutable compiled
indices and error_context. No new schema registry, editor UI or serialization.

**Input / platform / cost:** selected profile returns <=256 named views with <=4096
field declarations total. Each row names an existing qualified propset and field,
client mask 1=game, 2=toolset, 3=shared, and an array maximum <=65,536. Names are
1..256 bytes; duplicate view names or repeated fields within a view reject. The
same field may appear in different views only with identical storage limits.
Profiles without the optional hook expose no views. Declarations are stable per
runtime generation; captured values/owners remain volatile. Linux owner-thread VM,
service-owned schemas and bounded capture are fixed constraints. Read declaration
metadata and explicitly selected source fields; write owned metadata/baselines,
never authored resources. Common case: one selected owner with a few scalar fields.
ASSUMPTION: this remains common for first integration; no production workload
frequency has been measured. Cold declaration cost is O(F log F) sorting plus
existing field binding; request expansion walks selected view fields and checks overlaps with at most
8,128 field-page pairs, bounded by the existing 128 selections/16 owners/128 values
per page. Declaration
storage is bounded to 1 MiB; compiled indices/names add at most 256 views/4096
member rows alongside the existing 1 MiB manifest/binding bounds. No per-object
schema copies or performance claim.

**Architecture Decision / Component Design:** add the small declaration vocabulary
under `core.replication`, with an optional `replication_views()` profile hook. Each
view has a name and field rows (schema, field, clients, maximum). Shared is a single
mask, not duplicated rows or inheritance. The VM copies declarations into an owned
Smalls metadata batch; the server resolves their union once through existing
`declare_propset_fields`, retaining view-to-manifest field indices. Schema remains
the existing propset manifest. Annotation syntax may later produce this same data.

**Batch contract / Data Flow:** profile hook -> validated owned declaration batch
-> atomically compiled server view bindings -> <=16 selections of (full owner,
view index, client audience, first, count) -> one existing capture-request batch.
Use first/count only for array pages; scalar fields always select one value. Empty
or unknown audience/view, unsupported field/type, wrong owner type, excessive
expansion, overlaps and stale bindings reject without publishing partial output.
No object lookup is needed to expand requests; existing capture checks live handles,
source sequence and every host grant before reading any value. View selection and
audience are information requests, never permission. No implicit grant issuance.
All outputs own data; runtime borrows end at each call. Indices connect compiled
views to immutable manifest rows; existing VM pointers are cold, call-scoped only.

**Implementation Map / Build Sequence:** add `smalls/propset_views.hpp` and
`smalls/scripts/core/replication.smalls`; extend `runtime.hpp/.cpp` and
`profile_displays.cpp` for the optional hook. Extend `server/propset_replication.*`
for compiled declarations and plural selection; add a minimal profile-owned
`nwn1/replication.smalls` declaration and delegate from its profile hook. The first
real declaration exposes current/temporary health state shared and authored base
health/base-max metadata toolset-only; rule-derived HP display remains on the
existing server projection. Add alternate-profile, malformed declaration,
compaction/lifetime, permission, page and source-preservation tests to
`server_propset_replication.cpp`; document the author-facing syntax and limits.

**Simplification / critical details:** no field-name tables in clients, no audience
inheritance, no automatic all-fields export, no changed wire IDs/format, and no
rule recomputation on receivers. Reuse explicit exports/grants/capture instead of
new access machinery. Build at -j2 and run tests sequentially. Verify real-profile
and alternate-profile selections differ only by declared membership, shared fields
are declared once, ungranted captures fail, invalid inputs preserve outputs, and
owned results survive source/VM teardown. Run protocol/native/browser and affected
profile checks, formatting and profile-boundary guard. This prerequisite leaves
wire discovery, BrowserViews integration, normal UI activation, graphical/GPU and
Windows verification explicitly open; it does not establish a usable new editor.
