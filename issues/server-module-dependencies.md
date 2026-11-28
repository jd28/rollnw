> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="server-module-dependencies"></a>

<a id="legacy-retained-record-server-module-dependencies"></a>

### Retained record: server-module-dependencies

<a id="legacy-shared-module-dependency-handshake"></a>

# Shared module dependency handshake

Status: dependency handshake implemented and simplified, 2026-10-27. Tier 2.
Follow-up work remains listed below.

<a id="legacy-framing-and-data-3"></a>

## Framing and data

Declare the module's required HAKs/custom TLK immediately after authentication,
then withhold world/editor data until loading succeeds. Existing resource APIs
must consume the decoded names directly. No core dependency model, second path
batch, fingerprint pass, worker thread, or kernel-held network identity.

Observed inputs: transforms.mod has no HAKs/TLK; the Awakening module has 40
ordered HAK names (including ~catacomb and pk_top_v2.2), and ta_tlk_v01. Archive
and unpacked HAK fixtures exist. There is no measured population distribution.
ASSUMPTION: local files are installed and stable during a connection — affects
name-based loading and reconnect reuse. Byte-identical content verification and
acquisition are deferred. Empty requirements are the common test fixture case.

<a id="legacy-patterns--conventions-found-10"></a>

## Patterns & Conventions Found

- ResourceManager.cpp:304 already accepts an ordered vector of HAK names and
  optional search roots, returning the number loaded.
- Strings.cpp:182 already loads a custom TLK and its feminine companion.
- Kernel.cpp load_module owns the existing pre/post resource initialization
  sequence. Expose its service-phase loop rather than duplicate the service list.
- server/protocol_json.hpp provides bounded, exact-field JSON decoding.
- Client bindings already track service generation and preserve reconnect intent.

<a id="legacy-architecture-decision-5"></a>

## Architecture Decision

Keep one owned decoded message in the protocol layer: world incarnation,
vector of HAK names, and TLK name (empty means none). The client passes those
names to existing loaders. Its session retains that message only to avoid
reloading an unchanged environment while reconnecting with live documents.
The core never stores a wire declaration or content fingerprints.

Linux/Windows desktop/server, one mutable kernel owner, ordered reliable GNS.
Loading remains cold synchronous owner-thread work. Cost is existing container
opening/indexing, TLK parsing, and profile initialization, plus O(name bytes)
wire parsing. Removing verification removes a full read of all archive bytes;
no latency or speed measurement is claimed. Large-module startup responsiveness
is unverified and remains an explicit issue below.

<a id="legacy-component-design"></a>

## Component Design

- Protocol: dependency_protocol.* owns names, validates bounded names/arrays and
  world ID, batch-encodes/decodes messages. No resource loading or filesystem paths.
- Transport: one cached declaration, one readiness bit per connection, existing
  authentication/permission checks. Early requests reject; wrong-world/duplicate
  acknowledgements reject. World data follows successful readiness.
- Client adapter: validates then calls existing HAK/TLK loaders between existing
  initialization phases. Session owns the decoded declaration for reconnect.
  A changed environment with live objects rejects before destructive reset.
- Core lifecycle: add Services::initialize(ServiceInitTime) using the existing
  ordered service loop; reuse it in module loading. No new service state.
- Core errors: existing TLK loader returns bool; strict module-load option checks
  existing HAK load count/TLK result before post-load rules or instantiation.
  Existing permissive offline loading remains the default.
- Factions: the post-load hook requires a module container. A resource-only
  environment has no module-authored faction table; do not demand repute.fac.

<a id="legacy-implementation-map-1"></a>

## Implementation Map

Remove resources/ModuleDependencies.*, resolved-path loader, extra TLK-pair API,
core dependency storage and its tests. Restore container resolution unchanged.
Simplify dependency_protocol.*, client adapter/session, transport entry points,
and server startup. Replace tests with checks of the actual loading pipeline.
Update server documentation and this issue; do not edit the client README.

<a id="legacy-data-flow--batch-contract"></a>

## Data Flow / Batch Contract

Module HAK vector + TLK name -> owned protocol message -> validated decoded
HAK vector + TLK name -> existing loaders -> profile initialization -> readiness.
HAK order is preserved. At most 128 HAKs, basenames 1..128 UTF-8 bytes; no
separators, drive prefixes, control bytes, dot/dotdot. Empty TLK is valid. World
ID is nonzero; message size <=64 KiB. Invalid/missing/unloadable input fails
explicitly and never acknowledges readiness. Failed loading restores base
services. Unknown fields/versions reject. Message fields own their strings;
loader calls borrow them only for the synchronous call. One kernel/environment
and one connection lifecycle are true singletons; HAKs and codecs are batches.
Native service/GNS pointers are existing cold API borrows, not a new hot path.

<a id="legacy-build-sequence--define-done"></a>

## Build Sequence / Define Done

1. Remove core dependency representations; implement only the generic lifecycle
   and error-reporting gaps. Preserve unrelated pending work.
2. Pass decoded names directly into loaders. Keep authentication/readiness gates.
3. Build headless and graphical targets. Test HAK order before rules, TLK loading,
   missing/invalid files, no local module requirement, reconnect, all authentication
   paths and real process handshakes. Confirm no core includes protocol types.
4. Check the final diff against the simplified contract and report verification
   limits. A required core dependency object would disprove this design.

<a id="legacy-selected-resource-reference-contract-1"></a>

### Selected-resource reference contract

Selected catalog ID batches first acquire complete files, then inspect the existing
native JSON/GFF inventory, equipment and store fields without instantiating objects.
Referenced module items use the same bounded transfer path; installed items use
existing resource lookup. `module_can_override` preserves HAK/override priority.
The client completes the dependency closure before synchronous object loading.
Missing, malformed or cyclic references reject opening with a diagnostic. Each
published module document is inspected at most once per session. This is ordinary
resource preparation; none of the deleted equipment editing protocol is reused.

Observed `pl_agent_001.utc.json` refers to `handwish`, `dk_agent_thread2` and
`pl_slam_1d2`; its referenced module item bytes were absent in the initial browsing
cache. Cost is one parse per acquired document plus closure traversal and acquired
item bytes. The transient JSON traversal borrows node pointers because nlohmann's
immutable parse tree owns the nodes; no mutation/insertion occurs while borrowed.
Persistent session references are catalog indices. Legacy store inventories are bounded to five buckets, with nested store lists rejected; no recursive traversal of potentially cyclic GFF lists is needed. Native compact map sources are
requested for the visible row range multiplied by the current grid column count.

<a id="legacy-simplification-pass-1"></a>

## Simplification Pass

Removed whole-file identity hashing, directory enumeration/sorting, cancellation,
future/promise/thread state, resolved dependency structs and kernel identity cache.
Reuse existing container/TLK loading and the existing service ordering. Encode
once per host; retain a decoded message only where reconnect needs it. No generic
resource package manager, downloader, cache or filesystem mirror.

<a id="legacy-open-work-1"></a>

## Open Work

- Content identity/version agreement and acquisition policy.
- Startup responsiveness with large HAK sets; synchronous loading is retained.
- Complete server catalog/module properties and normal workbench integration.
- Live dependency replacement and interactive GUI validation. No demo relaunch.

<a id="legacy-verification-and-final-self-check-2026-10-27-1"></a>

## Verification and final self-check (2026-10-27)

- Linux headless server, wire probe, test runner and graphical client builds pass.
- 54 focused tests pass: protocol (8), existing module loading (5), strings (3),
  HAK loading (5), transport (10), broker (6), admission (5), collaboration (7),
  and decoded client resource loading (5).
- Both separate-process tests pass, including standalone archive/directory
  startup and durable restart/reconnect.
- Resource tests prove decoded HAK order reaches profile appearance rules,
  TLKs/feminine companions load through the existing API, a client needs no local
  module/faction file, invalid requirements fail, and reconnect preserves objects.
- Strict server-loading tests retain module factions and reject missing HAK/TLK
  requirements before world instantiation. Client reset clears its old object-ID
  table before initializing the new generation.
- Formatting checks and git diff --check pass. No resources/ModuleDependencies
  files, core dependency records, resolved-path loaders or fingerprint workers
  remain. ResourceManager and Container changes were fully removed.
- Batch ownership, singleton exceptions, bounds and errors were checked against
  the contract above. The simplification pass removed duplicate representations
  and file scans; no measured performance claim is made.
- Not verified: interactive GUI behavior, Windows execution, large-module startup
  responsiveness, content identity or downloads. Existing unrelated work is
  preserved; nothing was committed or pushed for this step.

<a id="legacy-goal-completion-audit-initial-handshake-and-authentication-cutout"></a>

## Goal completion audit: initial handshake and authentication cutout

The previous implementation turn made progress: it simplified the data path and
produced passing build/test evidence. Current-source audit still finds two gaps:
three duplicated admission-success blocks, and no separate-process test that
loads nonempty requirements through the actual client adapter. Existing process
probes deliberately accept only empty lists; the resource tests cover loading
without a network connection. Neither alone proves the full nonempty handshake.

Tier 1 follow-up within this Tier 2 work:

1. Isolate admission completion behind one transport-local function, called only
   after the existing local token or broker-ticket checks and grant validation.
   ASSUMPTION: those existing checks remain the development admission mechanism;
   future authentication replaces that stage. Add no pluggable auth framework or
   new handshake states. Cost is one cold function call per successful admission.
2. Extend the existing process probe to prepare a minimal native module from the
   actual module.ifo fixture, and to run the real EditConnection client adapter.
   Ordered HAK names and optional TLK remain the existing decoded message data.
   Client roots contain only HAK/TLK files; the server owns the module directory.
3. Add a process test using the real archive HAK and TLK fixtures. Verify successful
   hello -> dependencies -> loading -> readiness, missing client HAK/TLK closing
   before readiness, and missing server HAK/TLK preventing the listener opening.
   Startup/fixture copying is cold test-only disk work; no runtime hash pass.
4. Rebuild and run admission/resource/protocol tests and all process checks. Done
   requires both source evidence of the cutout and a nonempty end-to-end loading
   test. A failed dependency must never release world content. Keep GUI, downloads,
   content hashes and the broader editor catalog outside this initial handshake.

Simplification: reuse the existing probe, client adapter, module serialization,
loaders and temporary-process harness. One success function replaces three code
blocks; decoded messages still feed existing loader inputs directly.

<a id="legacy-local-authentication-bypass-tier-1"></a>

## Local authentication bypass (Tier 1)

Patterns & Conventions Found: `tools/server/main.cpp:275` parses startup flags;
`lib/nw/server/transport_gns.cpp:430` owns admission; `protocol.cpp:55` validates
hello fields; `tools/client/edit_commands.cpp:29` validates connection files.
Reuse these paths, the existing batch decoder and process probe.

Architecture Decision: add explicit `--bypass-authentication` for the loopback
standalone host. Normal startup retains its generated credential. The bypass
accepts a hello without a token and follows the same dependency/readiness gate.
Reject this flag with configured direct or broker modes. This is local development
configuration, not a public authentication system; reverting to normal startup
is the fallback.

Component Design / Implementation Map: add one immutable transport flag and a
shared standalone-mode predicate; extend the existing standalone open function.
Generate the owner credential only when needed. Permit an omitted token in the
versioned hello and graphical connection file; supplied malformed tokens still
reject. No core-library changes or new protocol representations.

Data Flow: startup flag -> admission policy -> existing completion -> dependency
declaration -> client resource loading -> readiness. Inputs are one startup boolean
and a bounded hello with either no token or 64 hex characters; zero bytes represent
absence in the existing decoded token slot. Startup policy is stable for the
process; hello changes per connection. Existing local standalone capacity is eight.
ASSUMPTION: local development commonly uses this bypass; no usage distribution is
available. The usual path skips credential generation/comparison, with no extra
per-message allocation. No performance requirement or measured claim applies.

Critical Details: Linux builds and loopback process tests are available; Windows
execution is not. The owner thread retains all transport state. Cost is one flag,
one cold admission branch and an existing capacity scan, not a new auth state
machine. Startup policy is a true singleton; decoded hellos remain batch inputs.
Simplification removes unused credential generation in bypass mode and reuses the
existing admission and resource path. No separate bypass handshake.

Build Sequence / Done: build host, client and tests; prove tokenless bypass still
gates world data, normal hosts reject absent credentials, malformed hellos reject,
and real HAK/TLK loading works in both modes. Missing resources must still prevent
readiness. A credential-free normal admission falsifies this implementation.

<a id="legacy-completion-evidence-after-admission-and-local-bypass-additions"></a>

## Completion evidence after admission and local-bypass additions

- Headless host/probe/test runner and graphical client builds pass on Linux.
- 56 focused tests pass across the nine suites listed above. New checks cover
  tokenless hello schema/version handling and the bypass's dependency/world gate.
- All three process tests pass: editor/broker collaboration, standalone modules,
  and nonempty dependency loading through the real client adapter. The latter
  covers normal and bypass modes, no-credential rejection by a normal host,
  invalid flag combinations, and missing client/server HAK/TLK failures.
- The authentication cutout has one admission completion path. No core dependency
  model, file fingerprints or download/mirror path was reintroduced. The separate
  server key fingerprint identifies a server instance, not resource contents.
- Final self-check: framing/data/cost and assumptions are above; the bypass adds
  only startup policy and reuses the normal handshake. Batch contracts, singleton
  exceptions, failure behavior and existing cold API borrows remain explicit.
  Formatting and diff checks pass. No performance improvement is claimed.
- Windows execution, interactive GUI behavior and large-module responsiveness
  remain unverified. No GUI was launched; nothing was committed or pushed.
