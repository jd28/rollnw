> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-normal-authored-text-workbench--tier-2-integration-contract-2026-11-10"></a>

## Normal authored-text workbench — Tier 2 integration contract, 2026-11-10

Previous turn made verified progress: `1b61a5365`, 69 CPU checks and a clean
worktree. The architecture skill remains in use. This gate connects received
Details keys and selected text to the existing workbench; it does not enable
mutations. Continue without graphics or application installation.

<a id="legacy-patterns--conventions-found-6"></a>

### Patterns & Conventions Found

`browser_details.cpp:196,255` already fences the active root, full handle,
metadata, language, retained inventory/Store page and publication. Its separate
title-record and named-inspection requests can now share one record batch.
`browser_workbench.cpp:225,470` loads installed declarations atomically and advances
Details before selected children. `object_workbench_view.cpp:2350` owns the sole
displayed Details publication and protects colliding local handles. The new
`workbench_text.cpp` decoders supply validated owned snapshots, while
`browser_variables.cpp:16,83` provides the existing child request/cancel pattern.
`object_workbench_view.cpp:1702,2660` contains the current localized-text panel
and navigation. Reuse its template, language options and input controls. Do not
add a second editor, UI protocol, local replica or network-backed TLK lookup.

<a id="legacy-architecture-decision-component-design-and-implementation-map"></a>

### Architecture Decision, Component Design and Implementation Map

1. Extend `browser_details.hpp/.cpp` to own installed text bindings and two
   record selections (title, Details) in one request. Validate the complete
   receipt before decoding either result. Publish both owned values before one
   applied acknowledgement; retire that temporary interest through existing
   close handling. Existing root/page/metadata/publication fences remain.
2. Extend `browser_workbench.hpp/.cpp` to load/pass text bindings with the other
   installed declarations. Add a consumed, already-validated Details snapshot
   publisher to `object_workbench_view.hpp/.cpp`; the existing inspection wrapper
   uses that same publication path. One displayed workbench is a true singleton;
   acquisition/decoding remain batches. No duplicate renderer or text assembly.
3. Then add selected-text demand under that published root, using the existing
   generic record protocol and the same root/page ownership. Extend the existing
   panel state/presentation for received values, explicit loading/error state,
   source/gender changes and Back. Navigation remains enabled; actual writes and
   native object/TLK lookups remain forbidden for external snapshots. Capture
   publication identity across input dispatch so stale same-owner rows reject.
4. Update `tests/rollnw_client_browser_details.cpp` to model the combined request
   and test real controller/normal-composition paths, including standalone,
   placed/root Area, nested inventory and Store. Add focused headless panel and
   child-lifetime checks when connecting the selected-text stage. Retain prior
   decoder and native read-only regressions.

<a id="legacy-data-flow-cost-and-boundary-behavior"></a>

### Data Flow, Cost and Boundary Behavior

Actual common demand is one explicitly selected owner with one title and at most
128 visible Details rows. Installed declarations are stable until service/UI
replacement; root/page/metadata generations and selected language are volatile.
Two ordered record selections -> one bounded received batch -> exact validation
-> existing title/Details decoders -> atomic workbench publication -> applied ->
retirement. Use the current 16-selection, text-cell and inspection-output limits;
invalid, absent, stale or over-budget data fails visibly without partial values,
automatic retries or native fallback. Cancellation cannot close another
consumer's request or clear a newer publication.

On Linux CPU this is cold owner-thread work, linear in the selected text/rows.
The batch removes one open/receipt/applied/close lifecycle, a structural count
only, not a measured latency claim. Decoder inputs may temporarily copy the two
bounded result records; no whole document, translation catalog or unrelated
objects are acquired. Metadata/row borrows are call-scoped; persistent state owns
strings and uses full ObjectHandles plus generation fences. No shared mutable
worker state or new synchronization. ASSUMPTION: the existing widget language
set remains appropriate; this affects source options, not profile field identity.

<a id="legacy-simplification-build-sequence-and-done"></a>

### Simplification, Build Sequence and Done

Combine the title/Details lifecycle instead of maintaining two request families;
reuse the existing publisher and panel; acquire text only for explicit selection.
First build and verify normal Details composition, then selected-text navigation
and lifetimes. Tests are CPU/headless, sequential, <=25 cases/process under
60-second timeouts; builds use -j2. Verify full received pairs before publication,
malformed/stale batches, cancellation at each phase, root/page/service/metadata
replacement, read-only collision protection and independent ownership. Check the
129-command ledger and unchanged retained history at checkpoints. The gate is
not complete until the normal panel uses received values and source/gender/Back
behavior passes. Graphical/platform acceptance remains separately open.

<a id="legacy-normal-authored-details-integration--evidence-2026-11-10"></a>

## Normal authored Details integration — evidence, 2026-11-10

The first stage of the integration contract is implemented. Normal
BrowserWorkbench binding loads now include the installed text roles. BrowserDetails
requests the selected title and authored Details as one two-selection record
batch, validates the complete reply, decodes both results through existing
consumers, and publishes before one applied acknowledgement. Received field keys
reach the displayed snapshot. Its temporary request retires after acknowledgement;
copies retain the established root/page/metadata/publication lifetime. No named
Details request or second request state remains in this controller. Other named
information consumers retain their existing routes.

The existing workbench publisher now shares a consumed, validated owned-snapshot
path with its inspection wrapper. It preserves the same read-only tab, title,
publication and child-lifetime checks. Moving the two decoded result buffers into
the existing consumers avoids a second column-buffer copy during partitioning.
The preceding browser receive copy and bounded decoder staging still exist; no
latency or peak-memory improvement is claimed. The observed structural change
is one open/applied/close sequence for title plus Details, previously two.

Linux builds of `rollnw-client` and `rollnw_test` completed with `-j2` and exit 0.
**148 distinct checks pass:** 106 controller/composition cases, five existing
external-workbench publication/input cases using RmlUi's NullRenderInterface,
36 text decoder cases and the native read-only commit/history case. Tests ran
sequentially in batches of at most 25 with a 60-second external timeout. The
controller cases cover placed/root Area and standalone objects, equipped/grid
and nested Items, Store admission and Back, retained icons, language changes,
source/page/service/metadata invalidation, cancellation before acceptance,
receipt/acknowledgement timeouts, malformed pairs and same-owner replacement.
The owned-copy tests verify publication precedes applied and that root title and
Details do not depend on retired child interests. All final batches passed on
their first run; no validation limit was changed to accommodate a fixture.

Evidence lives under `tmp/server-client-verification/text-workbench-*`. The
verification manifest binds changed sources, built executables, fixtures,
installed-script copies, null-renderer UI inputs, exact test names/logs/XML and
the audit/format checks. The 129-command ledger, profile boundary and immutable
historical suffix remain verified. No GUI/GPU/offscreen execution, source-project
write, install or application promotion occurred.

**Simplification/final self-check:** one batch removes a request and its
independent receive/acknowledge/retire branches; no new transport, profile field
IDs or native replicas were introduced. The shared publisher consumes owned data,
while metadata/row references remain cold call-scoped borrows. Error, ownership
and capacity contracts remain explicit; no speculative performance claim.
This is not a completed Name/Description panel: selected-text acquisition,
received-value presentation, source/gender changes, input-publication fences,
Back and independent-client interaction still require integration and checks.
Module/Home text integration and graphical/platform acceptance also remain open.
The full plan remains active; installed applications remain at `2730ba0cf`.

<a id="legacy-selected-text-panel-integration--implementation-contract-2026-11-10"></a>

## Selected-text panel integration — implementation contract, 2026-11-10

Continue stage 3 of the normal-workbench contract from verified checkpoint
`bd9dbb9a6` (148 checks, clean worktree). This remains Tier 2 and uses the same
architecture skill. No live desktop, GPU, offscreen or install work.

**Reuse and transform:** embed one selected-text demand in BrowserDetails, whose
existing root/page/metadata/publication checks already establish its lifetime.
Reuse its record matching, timeout and retirement logic for the root batch and
the selected-field batch; do not create an independent root ownership system.
The displayed panel is a singleton. Its positive profile key plus full owner,
language and gender becomes one selection through the existing batch selector.
One exact reply becomes an owned value in ObjectWorkbenchViewState before applied.
Only the selected translation is acquired. References and resolved text arrive
in that same row; source switching can reuse it when the selection is unchanged.

**Lifetime and errors:** root validity is checked before child progress. A changed
field/translation closes the prior interest and clears prior text immediately;
Back cancels demand. Receipts for previous selections never install. Failure
leaves a visible diagnostic with source controls and Back available; unchanged
failed demand does not retry. An unclosable or foreign request requires connection
reset through existing cleanup. Replaced roots/pages/services/metadata clear
received values; old cleanup must preserve a newer publisher or connection.
Installed child copies retire their temporary interest and retain root lifetime.

**Existing UI:** extend `object_workbench_view.hpp/.cpp` state and helpers, reuse
`object_locstring_editor.rml` unchanged where possible, and preserve native behavior.
External fields use received values only, including present-empty versus absent
translations and the existing unsigned reference range. Initial source follows
the existing reference-first panel choice after the first reply. Explicit source
changes override that initial choice. Inline text and reference controls are
read-only; source, gender and Back remain navigable. Source/field input captures
the Details publication and profile key; stale DOM/reentrant dispatch must reject
without resolving an ObjectManager handle. The common widget language set is
unchanged. The source controls can remain available while acquisition is pending.

**Cost and done:** owner-thread work is linear in one bounded record's strings;
state owns one selected value plus one request, never the translation catalog or
native graph. Common frames compare scalar selection state; unchanged installed
values do not reopen or decode. Call-scoped DOM/metadata borrows follow existing
APIs; all retained data owns its storage. No latency/peak-memory claim. Extend
controller fixtures with selected-record delivery and null-renderer workbench
fixtures with actual template/input behavior. Verify source/gender/Back,
loading/error/malformed replies, stale publication, local handle collision,
root/nested/Store cancellation and no authored changes/history. Build -j2 and run
sequential CPU batches <=25 cases with external 60-second timeouts. Actual two-
client panel composition, Module/Home, graphics and platform checks remain required
where these bounded fixtures do not prove them.

<a id="legacy-selected-text-panel--evidence-2026-11-10"></a>

## Selected-text panel — evidence, 2026-11-10

Selected-text demand is now part of the normal BrowserDetails lifecycle. It
inherits the root, retained inventory/Store page, metadata and publication fences;
only an explicitly selected field/translation opens a record request. Values
publish before applied, retire their temporary request and remain owned until
selection or root replacement. Unchanged fields do not reopen. Back clears the
selected value and closes pending demand. Malformed values fail the panel visibly
without replacing valid root Details or retrying unchanged demand.

The existing localized-string template now presents received inline text,
unsigned references and server-resolved TLK text. It never resolves external
handles through ObjectManager or consults the client's TLK. Initial source choice
matches the preceding panel; an explicit source/gender choice made while loading
is preserved. Source/gender/keyboard/Back navigation remains enabled. Text and
reference inputs are disabled with a read-only explanation, and existing native
editing retains its controls and behavior. Absent and explicitly empty inline
values remain distinct. Data and diagnostics are escaped for RmlUi presentation.
Received field/source controls carry publication and profile-key facts; stale
captures, old DOM and service/owner replacement cannot redirect their actions.

Both client and test targets built with -j2 and exit 0. The final incremental
build emitted no diagnostics. **175 distinct tests pass:** 117 controller/
composition cases, five new normal-template/input cases under NullRenderInterface,
11 native localized-text regressions, five existing external-publication/input
cases, 36 decoders and one native read-only commit/history case. Every process was
sequential, at most 25 cases, with an external 60-second timeout. No live GUI,
GPU, offscreen renderer or installation ran.

New evidence covers late acceptance after translation replacement, explicit
source choice before receipt, installed-copy retirement, exact reference and
inline delivery, malformed replies, standalone cancellation, nested/Store source
retention, failed metadata/page/service roots, same-owner newer publication and
reconnected request IDs. The UI tests use the normal template and dispatch paths:
loading and escaped errors, source combobox, feminine selection, keyboard choice,
Back, stale field/source input, empty-versus-absent display, and a colliding native
Item with forced input events. The Item's authored text/reference, mutation epoch
and undo history remain unchanged. Native multiline/reference/gender editing
regressions continue to pass.

The initial timeout test incorrectly attempted to reuse a transport after an
unacknowledged open expired. It is retained as evidence. The corrected tests
separately prove transport timeout/no retry and root clearing after failed-session
notification, versus ordinary Back cancellation and late acceptance on a live
connection. No transport timeout or validation limit was relaxed. Two newly
introduced test-variable shadow warnings were removed; unrelated prior warnings
in the initial build are retained without source churn.

Evidence is under `tmp/server-client-verification/text-panel-*`; its manifest
binds source, binaries, fixtures, script copies, UI inputs, exact test lists/XML
and initial/final logs. Command coverage (129), profile boundary, formatting,
whitespace and the immutable retained-history suffix are checked before commit.

**Simplification/final self-check:** the child reuses root matching, receipt,
retirement and batch cleanup, avoiding a separate ownership subsystem. One panel
and one selected translation constrain stored and transferred data. Stable frames
compare selection facts; decoding/copying occurs on receipt. All returned strings
are owned and all DOM/metadata borrows are call-scoped. No new profile field IDs,
wire format, replica, catalog or authoring command exists in generic C++. No
measured latency or peak-memory improvement is claimed. Module/Home text and
two live clients composed with the normal panel remain required, as do graphical/
platform acceptance and authoritative editing. Installed applications remain at
`2730ba0cf`; this does not complete the overall plan.

<a id="legacy-server-home-integration--implementation-contract-2026-11-10"></a>

## Server Home integration — implementation contract, 2026-11-10

**Tier 2 / framing:** the previous goal turn completed and checkpointed selected
text (`8809ecca0`, 175 headless checks). Current source inspection finds the
normal Home route still calls `ToolsetBackend::module_object()` and native
snapshot rebuilds. The existing server Module presentation is only used by
tests. Finish that normal route before claiming Module text integration. Preserve
Home cards, module properties, HAKs, Variables and the existing text panel.
Authoring, resource-bootstrap restructuring and graphical acceptance are outside
this step. If a parent cannot be established, show failure and release its owned
consumers; never fall back to the bootstrap native Module.

**Patterns & Conventions Found:** `browser_module_presentation.cpp:66` already
installs an owned Module snapshot before applied; `browser_views.cpp:1097`
already admits Module-scoped record batches. `browser_details.cpp:198` owns the
selected-text child and its exact receipt/publication fences. Variables already
admits Module/Home (`browser_variables.cpp:170`). The application Home path
(`client_application_workbench.cpp:98`, `workspace_view.cpp:1054`) still reads
native state. Extend the existing lifecycle with the same value ownership,
span-based transforms, `ERRARE`/captured-error conventions and clang-format.

**Real data and platform:** Linux owner-thread C++/Smalls/RmlUi, bounded GNS
queues, headless/null-renderer verification only. Each connection has one Module;
Home is one displayed inspector. Its identity arrives in the existing Module
snapshot; title/Details is one two-selection record batch and selected text one
row. Installed profile declarations supply field keys; no NWN keys in C++.
Most frames retain the same tab and translation; only transitions open requests.
Existing limits (16 selections, 128 visible Details rows, bounded text cells,
transfer lease) remain unchanged. Runtime handles/metadata/service generations
are volatile; installed declarations and dependency names are stable within their
generation. No frequency or latency distribution is assumed or claimed.

**Architecture Decision / Component Design:** add one CPU Home coordinator in
`browser_home.hpp/.cpp`, owning its Module presentation, BrowserDetails and
BrowserVariables. Extend BrowserDetails with Module entry points sharing the
existing record/text transform, retirement and cleanup. Its existing root context
fields describe Module request/scope with no resource or scene. Module validation
uses the live parent, full handle, snapshot context/language, session directory,
catalog/service generation and active Home tab, never a viewer or ObjectManager.
The Home coordinator opens only for active Home after metadata readiness, and
cancels child consumers before its exact root on tab/session replacement. Failed
unchanged demands do not retry. Cleanup of an old session cannot close a reused
request in a newer session. Foreign cleanup or unaccepted timeout requires reset.

**Implementation Map / Data Flow:** modify BrowserDetails and module presentation
validation; add the Home coordinator to client/test builds. Integrate it into
application state/frame/release, bypass native Home synchronization on server
workspaces, and use server readiness for Home cards/search. Retain dependency HAK
presentation from the validated startup manifest. Root open -> complete owned
Module snapshot -> applied/live -> declared title/Details batch -> publication ->
selected text or Variables. Controls remain read-only. Test in existing controller
and normal-template fixtures; add no GUI, renderer, worker or protocol framework.

**Cost / simplification:** one retained Module snapshot plus the already-bounded
Details/text/Variables owned copies per active Home; no full document acquisition
for inspection. Linear scans of the fixed BrowserViews slots only at controller
steps, contiguous record decoding on receipt. Stable frames compare identity and
phase facts. Non-owning references are call-scoped because existing UI/transport
APIs own the storage; no persistent pointer-heavy hot path. Reusing the shared
Details state machine removes duplicate text receipt/retirement implementations.
Home and Module are true singletons; records and cleanup remain batch operations.
No speed or peak-memory improvement is claimed. The bootstrap native Module still
exists for resource initialization; this step removes its presentation authority.

**Build Sequence / done:** (1) shared Module Details and Home coordinator;
(2) normal application routing/cleanup; (3) sequential -j2 CPU build and tests,
<=25 cases/process with external 60s timeouts. Prove loading, Details/text/Variables,
source/gender/Back, tab/service/metadata/session replacement, old cleanup and
read-only local-collision behavior. Retain previous root/nested regressions.
Bind evidence to exact sources/binaries/fixtures and preserve the 129-command
ledger/historical suffix. Two actual clients composed through the normal panel
and graphical/platform acceptance remain separately required; unit composition
alone cannot close those gates.

<a id="legacy-server-home-integration--evidence-2026-11-10"></a>

## Server Home integration — evidence, 2026-11-10

Home now acquires the existing server Module view and uses its live identity for
the same title/Details and selected-text state machine used by areas and standalone
objects. The new CPU Home coordinator has no viewer or native-object lookup. It
keeps the Module parent while navigating Details, localized text, Variables and
HAKs, and releases dependent interests before closing that exact parent. Module
presentation now retains its language and rejects cancelled or replaced parents.
A full pair of Module slots waits for closure; transport reset requirements cannot
be bypassed by changing services or tabs. Failed unchanged demands do not retry.

The normal frame/release paths own this coordinator. Server Home no longer runs
native Module snapshot refresh, and the Module Properties command no longer
publishes the bootstrap Module into scripts. Its heading uses the received title,
including an explicitly empty value, with the connection's module name while that
publication is pending. Area cards/search use server readiness. Loading/failure
text is escaped and existing module properties, HAK tabs and dock behavior remain.
Startup still creates a native Module for resource-service initialization; this
step removes its presentation authority, not that bootstrap implementation.

**Verification:** final client/test builds and the browser-test target pass with
-j2. The final builds have no diagnostics. **196 distinct cases pass:** ten Home
controller cases, eight Module transport/presentation regressions, six received
text-panel cases, eleven native text regressions, 117 existing root/nested/Store/
area-controller cases, five external publication/input cases, 36 declaration/
decoder cases, one read-only commit/history case and two real-server/dock cases.
Each process ran sequentially with <=25 cases and an external 60-second timeout.
No live GUI, GPU, offscreen rendering or installation ran.

The real-server check imports DockerDemo only into the build test workspace,
starts an owned headless GNS server, connects through normal backend startup,
executes Module Properties, acquires profile-declared Details, dispatches the
normal localized-field click, and displays the received text through the existing
Rml template under NullRenderInterface. Inputs remain disabled and history stays
empty. The companion dock test verifies visibility, resize, focus loss, retained
search and retained control contents across toggles with asynchronous server
startup. It previously assumed a synchronous local module open; that stale fixture
was updated without relaxing those acceptance checks. A separate normal-panel
fixture verifies a colliding native Module's name/reference and mutation epoch
remain unchanged, including forced input events.

Controller cases cover late acceptance after leaving Home, metadata loss,
service replacement, old-session cleanup with reused request IDs, newer widget
publication, foreign cleanup, timeout/no retry and two occupied closing slots.
Selected translations retain exact server text/reference/resolution and gender;
Back clears demand. Variables/HAKs retain the parent and no native objects are
created by these mock-controller transforms. The real-server check is one client;
it does not prove two independent normal panels or graphical parity.

The first sandboxed loopback startup exited; the same real-server case passed
outside the sandbox, using the test-only cache root. Failed initial logs are
retained, including the stale dock fixture and one mock test that expected a
cancel flag instead of the transport's existing closing phase. Initial compile
errors and the unrelated previously recorded shadow warning are retained too;
final runs do not contain new compiler warnings. Evidence is in
`tmp/server-client-verification/home-panel-*`, with exact XML case lists,
source/binary/fixture/script/artifact hashes, command audit (129), profile boundary,
formatting, whitespace and historical-suffix checks before checkpointing.

**Simplification/final self-check:** the Module overload shares record decoding,
text selection, publication, retirement and cleanup with BrowserDetails; it does
not duplicate that state machine or introduce a wire message. The Home singleton
only owns the real parent/child lifetimes; record and cleanup operations remain
batch-based. Failure retains only identity fields, not a copied Module snapshot.
DOM and transport borrows are call-scoped; displayed strings own storage. Native
mutations remain blocked, profile keys remain outside generic C++, and new path
conversion uses `path_to_string`. Costs and bounds remain those in the contract;
no latency or peak-memory improvement is claimed. Two-client normal-panel
composition, graphical/platform acceptance and authoritative editing remain open.
Installed applications remain at `2730ba0cf`; the overall goal is not complete.

<a id="legacy-independent-panel-clients--implementation-contract-2026-11-10"></a>

## Independent panel clients — implementation contract, 2026-11-10

**Tier 2 / framing and reuse:** previous checkpoint `0e1fb5ae3` is verified
progress (196 cases, clean worktree). Current two-peer transport tests share a
process-global kernel; they cannot prove normal panel independence across client
processes. Reuse `LocalServer`, SDL process launch/environment ownership from
`tests/rollnw_client_application.cpp:22`, the existing null Rml renderer, backend
endpoint startup, BrowserHome and actual workbench input/markup. Continue using
the C++ architecture skill. No production CLI, network protocol, GUI/GPU or
installation changes are intended. Do not claim graphical/platform completion.

**Input/data/platform:** one Linux integration test coordinates one small imported
DockerDemo fixture (one 16-tile area) and two client actors in separate processes.
The inspected IFO JSON stores localized names as `{strings:[{lang,string}],strref}`;
add known English and French/gender translations in the temporary server fixture.
Clients receive only a loopback endpoint, actor/report directory and selection;
no source-project path or copied authored project. Each uses its own process-global
services and session cache. Stable frames retain one selected translation; the
volatile events are peer disconnect, reconnect and explicit source selection.
Reports contain scalar identities, cache paths and bounded selected text, never a
whole document. JSON reports are capped at 64 KiB; missing reports/process exits
or malformed values fail the test, and all phase waits have deadlines.

**Architecture Decision / Component Design:** add a test-only actor mode to the
existing UI-linked test executable, gated to the client+server build. It initializes
the ordinary test services but runs no GoogleTest suite in actor mode. One sequential
integration test launches a batch of two bounded client actors, not parallel test
suites or builds. Extract the existing NullRenderInterface unchanged into a shared
test header. Each actor drives the normal Module Properties command, profile-owned
Details, actual field/source/gender input and the existing text template. Calls
borrow Rml-owned DOM elements only within an event; all reports and received values
own storage. File rendezvous belongs only to this test, separate from session
caches, with one writer per marker/report and complete-file publication via rename.

**Implementation Map / transform:** modify `tests/main.cpp` and CMake for the
private actor dispatch; add `tests/rollnw_client_panel_processes.cpp` for the two-
actor workload and its integration test, and `tests/client_null_render.hpp` for
shared CPU UI infrastructure. Update the existing UI fixture to use that renderer.
Start server -> launch two endpoint clients -> publish different selected text ->
disconnect A while B retains its value/publication -> reconnect A into a new cache
session -> confirm B remains unchanged -> close both attached clients -> confirm
server survives -> owner stops server. Compare authored fixture bytes before/after.
The driver alone knows the project path. Actor code must not read it; only acquired
startup resource files may be complete in its browser cache during text inspection.

**Cost / simplification:** this deliberately pays for three process-global runtimes
(server plus two clients) and one test coordinator on CPU, using the small fixture
and no scene preparation. Exact peak memory/latency is unmeasured; this is correctness
acceptance, not a performance benchmark. Fixed arrays hold two process rows; batch
launch/poll/teardown uses indices. Per-actor UI/backend state and each rendezvous
report are true singletons. Reuse avoids a second client implementation, new app
options, generic IPC framework, transport mock or persistent test service. The
rendezvous only sequences the required lifecycle and does not carry application
values into clients.

**Build Sequence / done:** implement the bounded actor and driver, build -j2, then
run one external-timeout integration workload (<=60 seconds) with no other test or
build active. Capture both child exit codes, distinct live process IDs/session paths,
identical server-owned Module identity, exact different translations, unchanged B
state across A reconnect, zero history/read-only controls, no downloads beyond the
existing startup set or authored writes, cache cleanup and attached-server survival. Then run relevant sequential
CPU regressions (<=25 cases/process, timeout 60s), audit/profile/format/history
checks and bind evidence to exact binaries/fixtures/reports. Windows execution,
full desktop composition, GPU rendering and authoring remain separate gates.

<a id="legacy-independent-panel-clients--evidence-2026-11-10"></a>

## Independent panel clients — evidence, 2026-11-10

**Implemented:** the UI-linked test executable has a private actor mode, enabled
only when client and server targets are built. One test coordinates two actors;
each starts its own kernel, endpoint backend and normal Home/text panel using
the shared null renderer. Normal widget input receives the active workspace/tab
context. No production command, wire schema, renderer or profile policy changed.

**Observed Linux results:** `ClientPanelProcesses.IndependentTranslationsReconnectAndAttachedServerLifetime`
passes against a real server. A and B have distinct live PIDs and cache roots,
share the same full server Module ObjectHandle, and display respectively
`Module <English>` and `Module français féminin`. A disconnects and reconnects
into a new session; B's text, publication, parent request and sequence remain
identical. Both processes exit zero and remove their session caches. The attached
server survives both closures; its owner then stops it. Authored fixture bytes
match before, during and after server shutdown; controls stay disabled and
history stays empty. Actors receive an endpoint and private report directory,
without a project path or copy. This is process isolation, not an OS filesystem
access-denial test.

Completed resources are the existing 11-row startup set: bootstrap
`module.ifo.json`, factions and nine palettes. Selected text inspection adds no
Area/blueprint document downloads. This does not remove startup Module loading.
The final scenario process took 4.48 seconds including test initialization and
cleanup; this is correctness-run duration, not a client latency benchmark.

**Verification:** the final -j2 build has no compiler diagnostics. All **35 distinct
headless checks** pass: process composition (1), normal shell/server integration
(2), Home lifecycle (10), received-text panel (6), native text controls (11), and
attached/owned server lifecycle (5). Each test process has an external 60-second
timeout and at most 25 cases. The scenario driver also has a 45-second deadline;
actors run no GoogleTest suites. Invalid SDL video drivers enforce headless actor
startup. Initial fixture failures exposed missing layout/input context and were
corrected; their logs remain separate from final passing evidence.

Evidence is retained in `tmp/server-client-verification/panel-process-*`, including
the runner, XML/logs, process reports and hash-bound verification manifest. The
command ledger remains 129 entries; profile boundary, formatting, whitespace,
fixture/script-copy and immutable historical-suffix checks pass. The final
self-check retains batch process ownership/polling, bounded reports/waits and
cleanup on failure. Reuse removed a separate actor executable, mock transport and
new IPC abstraction; no production optimization or performance gain is claimed.

**Remaining:** two complete graphical clients, rendering parity, hardware GPU,
Windows runtime checks and authoring are unverified. The process fixture explicitly
skips macOS, whose cache root cannot use XDG_CACHE_HOME/LOCALAPPDATA. No desktop,
GPU/offscreen or install execution occurred; installed applications remain
`2730ba0cf`. This closes the independent-process selected-text composition check,
not the overall server-client plan. Continue the remaining normal resource and
workbench routes within the existing headless restriction.

<a id="legacy-retire-fixed-name-views--implementation-contract-2026-11-10"></a>

## Retire fixed Name views — implementation contract, 2026-11-10

**Tier 2 / framing:** checkpoint `c7fb5380e` is verified progress. Current-source
inspection finds no `tools/client` caller of `ViewKind::names`; the host still
advertises/captures it. Its fixed Area/Creature field codes and complete
language/gender dumps duplicate the now-installed profile-declared selected-text
read path. Retire this obsolete read protocol before authoring integration. The
separate, disabled workspace edit protocol retains its existing field vocabulary
until its authority design is implemented; this change does not claim that
editing migration is complete. No UI changes or editor activation.

**Patterns / real data:** `view_interest.hpp:29` advertises bit 2;
`view_transfer.hpp:15` assigns kind 2; `workspace_views.cpp:320` captures all
translations for selected fixed name fields. Production references are in the
existing codec, transfer, subscription and host-discovery files, with zero normal
client callers. Current text reads instead use bounded typed information records
and installed profile/UI declarations. Existing transport tests use Name snapshots
as sentinels for unrelated atomicity/lifecycle checks; replace those sentinels with
supported object-root identity snapshots, retaining their assertions. Do not drop
shared transfer tests just because their old fixture is obsolete.

**Transform / ownership / ranges:** remove the Name snapshot/capture and interest
field rows from the read protocol. Reserve numeric kind 2 and capability bit 2
permanently; reject old RNVI/RNWV/RNWT name packets and grants containing that bit.
Other wire identities/layouts/versions retain their meanings. Codec batch APIs,
atomic output preservation, snapshot ownership, paced delivery and per-peer
lifetime stay intact. Profile-declared selected text remains the sole authored-text
read route; generic core changes introduce no profile keys. Remove `ViewNames` and
`ObjectTextSelection` if no callers remain, while preserving edit row types used by
workspace operations. Existing selected-record protocol tests supply the positive
replacement evidence, including alternate declarations and two-client delivery.

**Implementation Map:** modify `object_properties.hpp`, `workspace_views.*`,
`view_protocol.*`, `view_transfer.*`, `view_interest.hpp`, `view_subscriptions.cpp`
and `transport_gns.cpp`. Update affected protocol/capture/subscription/transport
fixtures and add explicit retired-ID rejection checks. Capability-fixture audit
also covers `tests/server_browser.cpp`, `server_browser_views.cpp`,
`server_nwn_area_scene.cpp` and `server_workspace_transport.cpp`: their numeric
masks must remove the retired bit while preserving every supported family. Reuse
the existing C++ architecture skill, error-context reporting, codec validators
and batch tests.

**Cost / simplification:** Linux CPU/headless only, builds -j2 and sequential test
processes of <=25 cases with external 60-second limits. Removal eliminates an
unused capture, codec variant and dispatch branches; no latency or memory
improvement is asserted without measurement. The existing supported paths keep
their bounded linear batch processing. No new state, buffer, pointer-heavy hot
path, protocol capability, compatibility shim or networking abstraction is needed.
The normal remaining Item section is already served by BrowserDetails' selected
text path; the prior generic remaining-section note is stale. Dialog/other-file
loading remains permitted by the read-only milestone and is not migrated by this
retirement.

**Done / evidence:** compile all affected targets; test rejection of retired kind
and grant bit before capture/allocation, output preservation for invalid batches,
shared delivery/lease/duplicate/error regressions with their replacement fixture,
and current profile/native selected text through two peers. Audit the absence of
retired production symbols, command ledger, profile boundary, format and immutable
historical suffix. Update measured results and remaining failures here before
checkpoint. Graphical/platform and editing gates remain explicit, unverified work.

<a id="legacy-retire-fixed-name-views--evidence-2026-11-10"></a>

## Retire fixed Name views — evidence, 2026-11-10

**Implemented:** removed the unused fixed Name capture, snapshot, codec and
subscription dispatch. Numeric view kind 2 and capability bit 2 remain reserved;
they are rejected, never reassigned. RNVI and RNWT reject the retired kind from
an eight-byte header before reading selections/chunk extents. Batch codec failures
preserve earlier output; rejected subscriptions do not pin native roots. Catalog
discovery and trusted grants reject the retired capability. Supported wire
layouts, versions, full ObjectHandles, profile declarations and UI remain intact.
The separate disabled workspace edit vocabulary is unchanged and remains deferred.

**Verification:** 356 distinct Linux CPU/headless checks passed, with no skipped
cases in the selected cohorts: protocol/transfer/interest 69, subscriptions 28,
area capture 18, profile/authored records 19, GNS transport 41, browser/capability/
record consumers 120, headless area presentation 43, Home/text panels 16,
real-host startup 1 and independent client processes 1. Processes ran sequentially,
with at most 25 cases each and an external 60-second limit. The optional real-CAF
corpus case and every GPU/offscreen case were excluded deliberately. The process
scenario uses the normal Home/text panel and a real server: separate translations
and caches, unaffected second client across reconnect, zero undo history, unchanged
authored fixture bytes, attached-server survival and owning-client shutdown pass.
It supplies no project path/copy to either actor; this is not an OS access-denial
test. Downloads remain the existing startup assets; selected text does not acquire
area or blueprint files.

**Initial failures retained:** the first build command named a nonexistent target
and stopped before compilation. Subsequent fixture checks exposed an inspection
grant that invalidated a denial test, numeric masks still containing the retired
bit, and an old startup expectation omitting existing standalone object support.
Those fixtures were corrected without weakening the assertions. The startup check
now pins the observed supported mask to 16253 (both retired bits absent). A compiler
warning in a pre-existing character initializer was corrected; final rebuild logs
contain no compiler warnings/errors. Initial logs remain beside the final evidence.

**Audit / self-check:** no retired read symbols remain in production or test C++;
all 129 static command IDs remain in the reviewed ledger; profile-boundary,
clang-format and whitespace checks pass. The retained historical suffix is byte
identical to `04f0ccdee` (SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`).
The batch/ownership/range contracts are preserved; no new hot path, pointer-based
ownership, cache, protocol abstraction or profile key was introduced. Simplification
removed the competing capture/read path. No performance improvement is claimed.

Evidence and exact source/binary/fixture hashes:
`tmp/server-client-verification/retire-names-verification.json`; bounded runner and
verifier: `retire-names-run.py` and `retire-names-verify.py` in that directory.
This is verified progress only. Full graphical clients/parity, Windows runtime,
worst-case area measurements and authoritative editing gates remain open. No
GUI/GPU/offscreen execution, install/promotion, source-project writes or NWN_HOME
writes occurred. Installed applications remain at `2730ba0cf`. The overall plan
and active goal are not complete.

<a id="legacy-shared-native-localized-text-changes--implementation-contract-2026-11-10"></a>

## Shared native localized-text changes — implementation contract, 2026-11-10

**Tier 2 / framing:** `0abd10c2f` is verified progress. The next foundation
prerequisite is the native localized-field transform required by the normal
property gate. Its current implementation lives in `tools/client/object_edits.cpp`
and `object_locstring.cpp`; the server cannot reuse it without depending on client
code. Extract that existing behavior, keeping normal controls read-only. This is
not permission to connect an incomplete durable editor or to revive fixed NWN
field IDs. If publication unexpectedly fails, report explicit failure; a future
server transaction must fence rather than claim acceptance/rollback success.

**Patterns & Conventions Found:** `object_locstring.hpp:20` declares explicit
native storage targets; `object_edits.cpp:5511` preflights whole before/after
LocStrings, language/strref scope, duplicate targets and exact current values,
then writes with rollback. `Strings::authored_text` distinguishes invalid references
from an empty authored value; `Runtime::find_propset_ref` avoids creation and the
existing write API preserves dirty tracking. `equipment_changes.hpp` supplies the
existing owner-thread/service-generation lifetime convention, not an equipment
session or protocol to reuse. `core_text_values.cpp` supplies captured error-context
and authored-read conventions. Apply the existing C++ architecture skill.

**Real data / bounds / cost:** native rows contain a full ObjectHandle, explicit
storage kind, current local propset TypeID/field index where applicable, two owned
LocStrings, edit kind, language/gender and optional stable TextRefs. The normal UI
submits one changed field; its existing limit is 128 unique rows on one owner.
The shared primitive accepts mixed native owners in the same bounded batch; the
client adapter preserves its existing one-owner rule. Authored values remain stable
between owner-thread changes; preparation, readback and undo vary per action.
The previously recorded blueprint corpus has mostly zero/one inline translation
and a largest observed entry of 11,503 bytes; this extraction adds no network
content budget or profile language policy. Caller-admitted native LocStrings retain
their existing content semantics; network size/UTF-8 limits remain at admission.
Linux CPU, single kernel owner, allocation-capable Strings/VM APIs and no
GUI/GPU/offscreen execution constrain this work. Owned copies cost the sum of
selected authored bytes; uniqueness checks cost at most 8,128 comparisons for
128 rows. No latency or peak-memory improvement is claimed.

**Architecture / batch transform contract:** add `objects/ObjectText.hpp/.cpp`
with the existing explicit storage/target/edit row types, batch authored reads
and batch native application. TypeIDs/field indices/TextRefs are trusted local
bindings for the active Runtime, never wire IDs or permission grants. Reads take
0..128 targets and equally sized output slots; stage complete owned LocStrings,
then publish all outputs. Invalid owners/types/fields or stale nonzero TextRefs
reject without creating components or replacing prior outputs. Zero TextRef
means an empty authored value; runtime overrides do not become authored text.
Application takes 0..128 edit rows, direction and captured service generation.
Validate the full batch before interning replacement TextRefs or writing fields.
Reject duplicate targets, foreign/stale handles, generation mismatch, wrong field
storage, invalid language/gender, unchanged values and changes outside the selected
translation/strref. Preserve explicit stale-value versus malformed-input results.
Existing TextRef interning and native write APIs remain responsible for storage.
No native object or pointer escapes; temporary native/propset borrows are confined
to the owner-thread call because these stores are not one index-addressable array.
Unexpected write failure attempts reversal, reports failure and never publishes
success. Allocation-failure/power-loss atomicity is not claimed by this primitive;
those are later server staging/durability gates.

**Implementation Map / Data Flow:** add the shared header/source and core CMake
entry; turn `tools/client/object_locstring.*` into a batch-of-one read adapter;
replace the client mutation body with a call to the shared transform and retain
client-only mutation notification/history. Client batch aliases retain existing
call sites; capture service generation on first application and retain it for
undo/redo. Add core tests to the dedicated headless workspace target (linked
without client UI), and retain local Details/save/undo/read-only regression tests.
No wire, profile declarations, database, serializers, renderer or application
installation changes. Server operation metadata, authorization, durable staging,
typed updates and UI activation remain separate gates in this plan.

**Simplification / done:** one shared implementation, no parallel client/server
setters, new RPC, field-reflection framework or extra identity type. Keep existing
serializers and Strings. Verify mixed direct/propset owners, alternate profile
field names, empty/absent translations, reference replacement, override exclusion,
stale generations/handles, invalid later rows preserving earlier native values,
no implicit component creation, maximum/rejected batch sizes and local save/undo
parity. Preserve read-only command gates. Build -j2; run sequential CPU/headless
processes with <=25 tests and external 60-second limits. Record actual results,
format/profile-boundary/129-command audits and immutable historical suffix before
checkpoint; graphical/platform and full authoritative editing remain unfinished.

<a id="legacy-shared-native-localized-text-changes--evidence-2026-11-10"></a>

## Shared native localized-text changes — evidence, 2026-11-10

The existing client storage/edit implementation now lives in
`lib/nw/objects/ObjectText.*`. The client delegates to its batch path and retains
only UI owner checks, mutation notification and history. It captures the kernel
generation for undo/redo. New core checks distinguish empty from stale TextRefs,
reject irrelevant propset metadata on direct targets, validate every row before
interning, and reject failed VM value allocation before assigning a field.
The simplification pass removed the second setter implementation and a redundant
owned LocString copy used only for comparing an interned replacement.

Linux Release build of the client, server and three requested test targets passed
with `-j2`. **104 distinct CPU/headless checks passed:** nine native/alternate-profile,
seven client save/undo/read-only, eight authored-text capture, 63 workbench,
16 normal Home/text-panel and one independent two-client process check. The
process check verifies separate caches/translations, reconnect, unchanged authored
fixtures, attached-server survival and owned-server shutdown. Each process was
sequential, capped at 25 cases and externally limited to 60 seconds.

The first client run found an old TLK-first assertion in the existing save/undo
test. The unchanged production helper already implements the user's inline-first
policy. The corrected test checks both inline preference and TLK fallback; final
runs pass. The initial failure is retained in the evidence. The initial full build
also reports an existing shadow warning in untouched
`tests/server_browser_item_preview.cpp:274`; no new-code warnings were reported.
The final incremental build has no warnings/errors.

Evidence: `tmp/server-client-verification/native-text-verification.json`, with
source/binary/fixture/script/report hashes and individual logs/XML. Formatting,
profile-boundary (now including ObjectText), whitespace, the 129-command audit and
the immutable historical suffix are checked before checkpoint. Native read copies
and bounded duplicate comparisons are the stated cost; no performance gain is
claimed. Allocation-failure rollback injection, graphical/platform validation and
the authoritative server transaction/UI remain unverified. Installed applications
remain at `2730ba0cf`; no GUI/GPU/offscreen run or installation was performed.

<a id="legacy-structural-review-disposition--2026-11-10"></a>

## Structural review disposition — 2026-11-10

The user's review identifies a real unfinished removal gate: `world.hpp` still
allocates EntityId tables, `protocol.hpp` retains Equipment messages, and configured
host startup still registers actors. The earlier statement that the equipment
prototype was removed applies to normal browsing startup/UI, not all server code.
Retire that legacy route before further authoring integration. Preserve ordinary
native equipment gameplay, common dependency/authentication transport and explicit
peer scope admission. Do not migrate the prototype's commands to raw handles and
call that removal. Inventory the Broker/session dependencies before deleting them;
the replacement uses existing full ObjectHandles and common grants, without a
second allocator. This is Tier 2 and requires its own implementation contract and
authentication/dependency/two-client regression evidence.

Verified findings and constraints for subsequent bounded cleanup:

- `ERRARE` links a scoped context frame; it does not log on construction.
  `view_subscriptions.cpp` therefore does not emit false errors for adjacent
  inventory members. Moving context creation onto the conflicting-parent branch
  is possible cleanup, not a correctness fix or measured performance gain.
- Binary string validation allocated temporary JSON. This is now addressed by
  the [UTF-8 validation checks and codec measurements](039-legacy-equipment-retirement-implementation-and-evidence-2026-11-10.md#legacy-allocation-free-utf-8-validation--evidence-2026-11-10)
  below; input acceptance and atomic publication are preserved.
- `read_catalog_blueprints` and `load_catalog_blueprints` parse the same frozen
  source in separate admission/materialization phases. A parsed-source handoff
  can remove duplicate work only if its budgets and lifetime remain explicit.
  The ownership walks surrounding `instantiate()` deliberately reject profile
  hooks that change ownership. Retain that protection; investigate reusing the
  post-instantiation graph during authority registration separately.
- Propset wrapper and repeated grant validation costs are real candidates for
  simplification. The current digest binds grants to exact manifest contents;
  equal caller-supplied world/schema generations alone do not prove equality.
  Any replacement must reject changed bindings under reused generations before
  reading fields. Remove wrappers only with that behavior covered.
- `poll_transport` trial-decodes browser, workspace and legacy JSON controls.
  Retiring equipment removes its branches; the common handshake decoder remains.
  Evaluate a single parsed envelope without silently changing wire compatibility or admission behavior.
- `ViewInterestMessage` retains nine selection vectors, and subscriptions retain
  a full accepted message. Separate selection storage only after measuring actual
  subscription counts/size and preserving retry/reconciliation behavior. The
  review's hash-table memory figure is an estimate, not measured evidence.
- `ViewRootSource` also represents standalone roots and defaults `toolset=false`;
  `WorkspaceAreaSource` is Area-only and defaults it true. Their current fields
  are handle/document/revision/toolset, not the byte spans quoted in the review.
  A conversion is removable only with those different contracts preserved.
- Encoder round-trip validation and duplicated byte/hex helpers warrant follow-up
  after retirement. Share struct validation rather than deleting validation, and
  keep malformed-input and atomic-output tests. Avoid unrelated alias churn.

The in-progress native localized-text extraction remains a separate checkpoint.
No performance numbers from the review are treated as measurements. These cleanup
items do not enable authoring or close the outstanding platform/graphical gates.

<a id="legacy-legacy-equipment-retirement--implementation-contract-2026-11-10"></a>

## Legacy equipment retirement — implementation contract, 2026-11-10

**Tier 2 / framing:** remove the unused equipment authority and identity allocator
from the running server, not merely from the client UI. Preserve the current
ObjectHandle-based view/workspace APIs, native gameplay equipment, GNS queues,
dependency handshake and broker ticket security. No authoring route is enabled.
Plan B for unsupported legacy configuration is explicit startup rejection; do not
silently reinterpret equipment permissions as module-wide browsing permission.

**Patterns & Conventions Found:** `world.cpp:20` resolves an exported index through
an unnecessary native-handle table; `read_equipment_views` registers Items during
reads. `transport_gns.cpp:417` already has one dependency-first admission cutout.
`workspace_targets.hpp` and `ViewReadGrant` already bind full native handles and
explicit visibility. Broker tickets already bind player/member/incarnation/attempt
and expire after 30 seconds. Reuse those mechanisms, captured diagnostics, batch
spans, owner-thread access and existing codec/test conventions. No new identity,
permissions framework, editor, native equipment setter or resource-library network
dependency is needed.

**Data/platform/cost:** Linux Release CPU/headless only; GNS owns its worker buffers
and one kernel thread owns application state. Normal browsing uses eight sessions,
no actor, and selected catalog views. Existing admission allows at most 1,024
sessions, 1,024 broker players, 64 members and 4,096 player/member memberships.
Keep those admission bounds and 64-KiB messages/256-KiB queues. Session generations
change on admission/revocation, membership at startup, and ticket attempts during
connection; catalog selection remains independent. Remove per-world object maps,
equipment receipts and subscriber snapshots. Session renewal is an indexed O(n)
pass over at most 1,024 requested rows with no allocation; cold credential lookup
retains its existing bounded linear scan. No measured latency/memory claim.

**Architecture / batch contract:** World retains only incarnation, kernel service
generation and contiguous session-generation rows. Replace equipment grants with
`advance_session_generations(World&, span<const uint32_t>, span<Status>)`;
equal-sized 0..1,024 batches, independent row results, reject bad indices, stale
worlds and UINT64_MAX exhaustion without changing that row. Repeated indices
advance repeatedly in input order. No native identity is created or resolved.
Transport captures the resulting generation on authentication and disconnects
revoked peers. Credentials authenticate sessions; only existing common view grants
authorize object reads. Native objects never cross this boundary as pointers.
The existing owner World/authority/catalog borrows remain cold singleton lifetime
dependencies; GNS handles are required by its external API, not object IDs.

**Protocol/startup:** retain hello/dependency wire v2 and reject retired `inspect`,
`subscribe` and `equipment` kinds at decode. Broker protocol v3 returns player,
world and attempt only; older redeemed actor/permission fields reject. Broker
memberships become player/member pairs, not object grants. Host config v3 explicitly
selects read-only module access through either 1..8 tokens or a broker link plus
1..8 session capacity; old actor configs reject. Broker config v2 declares only
player/member memberships; old configs reject. All module host modes load only
module/dependencies at startup and attach the same catalog/view authority before
readiness. Catalog attachment is explicit and grants authenticated peers normal
read-only module browsing; gameplay hosts without it still require explicit common
view grants. A successful dependency acknowledgement without a catalog sends no application
data until a granted view is requested; no object opens automatically.

**Implementation Map / Data Flow:** reduce `world.*`, `protocol.*`, `transport_gns.*`
and broker structs/codecs; simplify `tools/server/main.cpp` provisioning and share
catalog startup after all admission variants. Update common world initializers and
catalog attachment callers. Replace obsolete equipment harness tests with session
generation, retired-message, admission/reconnect/revocation and broker isolation
checks; preserve native equipment tests. Document new configuration versions in
server development docs. Historical plan suffix and evidence artifacts remain
unchanged; replace current claims that the legacy route is still supported.

**Simplification / done:** delete registration/resolve/export maps, equipment
requests/views/history/presence, startup actor instantiation and direct token
wrappers. Keep lifecycle checks that protect common reads. Prove full removal by
symbol audit, compile all relevant targets with -j2, and run sequential <=25-case,
timeout60s headless tests: common codecs, world/session bounds, broker issuance/
expiry/replay, actual configured startup, two clients, dependency gates, selected
view scope/revocation, workspace recovery and native gameplay equipment. Verify
rejected old wire/configuration leaves authored/native data unchanged, and retain
129-command/profile-boundary/history checks. GUI/GPU/platform promotion and all
authoritative editing gates remain open.
