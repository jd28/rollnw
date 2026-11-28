> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-typed-information-metadata--linux-network-evidence-2026-11-03"></a>

### Typed information metadata — Linux network evidence (2026-11-03)

The first delivery-contract step is implemented. RNPS v4 carries optional typed
record schema/columns/parameters in the existing information manifest. Shared
catalogues and object information reuse one column encoder/decoder; catalogues
retain their integer-key requirement, while ordinary record results impose none.
Profile record declarations merge with raw-field views by name, and record-only
views need no dummy fields. The standalone host explicitly reads both declaration
batches before registration/readiness. Provider function names and reflected
indices are omitted from metadata, and registration does not execute providers.

The client installs owned metadata in its existing cache, with nested column,
schema and parameter storage included in its retained-byte accounting. Changing
record metadata changes the canonical grant digest; the same numeric generation
cannot make an old grant or client installation accept different metadata. New
registration generations resync prior interests. The existing metadata permission
does not grant raw fields, presentation strings or selected record values.

**Verified:** all seven selected build targets pass with `-j2`: protocol, native,
transport, browser and main test executables plus client/server. An initial
signed-count warning was corrected; the final incremental build is warning-free.
**404 checks pass:** 153 protocol/cache/transfer, 124 native profile/propset/view
subscription/storage, 43 workbench, 80 browser lifecycle and four actual-host
startup checks. The initial browser filter matched zero tests; XML inspection
caught it and the corrected BrowserViewsTest, BrowserRuleViewsTest and
BrowserCatalogueAcquisitionTest run executed all 80. Zero matches are not counted.

New checks cover a profile-independent string-first schema with fixed float
arrays and booleans, record-only/mixed manifests, v1/v2/v3 layout preservation,
malformed counts/types/UTF-8/shapes/parameters, truncation/trailing bytes,
whole-batch preservation and byte/count limits. Native checks use the unrelated
profile with no NWN data: two peer manifests, no provider execution, no additional
native objects, record-only rebinding, atomic registration failure, generation
resync and digest-bound raw-field grants. Client cache checks verify ownership,
accounting, rejected same-generation replacement and reset. The actual host
transfers seven NWN information views, including three typed declarations; their
complete RNPS payload is **1,181 bytes** in DockerDemo. That is metadata only,
before the outer view envelope, compression or transport framing; it is not a
record-value transfer or end-to-end latency measurement. The deliberately
string-heavy alternate cache fixture retains **23,529 accounted bytes**.

Evidence is under `tmp/server-client-verification/information-record-metadata-*`
(build/recheck logs and protocol/native/ui/browser/host XML/logs). Formatting,
`git diff --check`, the common-profile boundary guard and the 129-command ledger
pass. The historical suffix still matches `04f0ccdee` byte-for-byte.

**Self-check / remaining work:** schema copying and cold manifest lookup stay
linear; no new pointer ownership, per-frame work, worker, registry or capability
was added. Disabled record metadata must be empty, malformed declarations reject
atomically and existing byte budgets remain enforced. This checkpoint completes
metadata discovery only. Implement the specified RNVI/RNWV selected-value path,
capture/admission and client install lifecycle next, then connect Spells and normal
application dispatch. No record values are yet sent by this path; editing,
graphical/GPU/Windows acceptance and assets-only startup remain unfinished.

<a id="legacy-selected-typed-information--implementation-sequence-2026-11-03"></a>

### Selected typed information — implementation sequence (2026-11-03)

Tier 2 continuation of the completed delivery contract. The next implementation
uses `workspace_views.cpp`'s existing retained-capacity Budget and native capture
boundary; no additional query-store module is needed. `view_protocol.cpp` shares
primitive-buffer read/write and shape validation between catalogue and selected
record pages. `propset_replication` validates view IDs, audience and parameter
counts against the installed manifest without a Runtime. The existing view
interest, transfer, subscription and GNS files handle kind 14 through the same
bounded queues and leases; no new capability or profile feature enum.

Capture preflights the complete metadata selection before provider execution,
checks live owners at the native boundary, and compares selected profile schemas
with the registered generation before and after evaluation. Only captured owned
values survive the root scope. One response contains 1..16 complete selected
results; scratch is one existing <=1-MiB RecordPage plus bounded declaration and
VM source batches, separately from the <=1-MiB owned response and old output.
Record-only profiles use declared record audiences with the existing host derived
information grant, without requiring the text-presentation hook. Rules generation
must be nonzero and exact, including an empty shared catalogue generation.

Build all changed targets with -j2, then verify protocol/transfer rejection and
completeness, native permissions before execution, schema/rules/source changes,
empty/large results, provider invocation counts, GC/owned lifetime, two-client GNS
capture/receipt/application/close and disconnect. Existing client consumers must
keep working. This gate does not yet install selected rows through BrowserViews
or connect the Spells widget; those remain required afterward. No graphical,
Windows, assets-only startup or editing acceptance follows from these checks.

**Observed teardown correction (selected-record verification):** kernel shutdown
retains the service generation until the next creation. Generation equality alone
therefore let subscription reconciliation call lazy Runtime/ObjectManager accessors
after shutdown and attempt an unwanted restart. Check the existing service table
for the ObjectManager before native access; absence invalidates subscriptions.
This adds one bounded lookup in the <=32-entry service table per authority check,
with no new kernel state or service-lifetime API. The shutdown test must verify
resync and pin release while copied records remain readable.

<a id="legacy-selected-typed-information--linux-delivery-evidence-2026-11-03"></a>

### Selected typed information — Linux delivery evidence (2026-11-03)

RNVI v13 and RNWV kind 14 now carry batches of profile-declared selected records
through the existing admission, compressed transfer, receipt and application
lifecycle. The common messages contain schema/view IDs, full ObjectHandles,
audiences, integer arguments, generations and primitive values; no Spells/Feats
enum, provider function name, GUI layout or executable rule code was added.
Catalogue pages and selected records share primitive-buffer encoding and shape
validation. Complete results have ordered 128-row pages, including one empty page
for an empty result; partial results, wrong shapes and mismatched identities
cannot be installed by the validation contract.

All selection metadata, host permissions, native scope, installed metadata parent
and exact schema/source/rules generations are checked before providers run.
Record-only profiles require no presentation-string hook. Native capture groups
shared providers once per request batch, roots VM sources only during copying,
and publishes owned results atomically. It reads declarations before and after
provider evaluation and rejects changes without a new registered generation.
This uses the existing bounded declaration reader, including its internal source
preflight; it adds cold metadata work rather than another cache or binding API.
The response remains <=1 MiB wire/owned, with separately bounded page/declaration
scratch and the previously documented, not RSS-proven VM producer allocation.

**Verified:** all seven build targets pass at -j2; the final builds report no
compiler warnings/errors. **456 checks pass:** 159 protocol/transfer/cache,
137 native profile/admission/lifetime/storage, 43 workbench, 80 browser lifecycle,
and 37 GNS/host checks (including all four WorkspaceStartup cases). XML counts
were inspected; every selected suite ran. Initial test failures were corrected:
explicit ObjectHandle assignments, Smalls `elif` syntax, the actual 4096-byte
resource-reference limit, monotonic test clocks and prepared fixture visuals.
The shutdown case additionally exposed and verified the production correction
recorded immediately above; service teardown no longer causes reconciliation to
restart native services through a lazy accessor.

The unrelated profile and independent wire-schema fixtures verify string/scalar/
fixed-array handling,
permissions before provider execution, mixed selections sharing one provider,
empty/257/65,536-row results, oversized and malformed output preservation,
declaration changes during evaluation, owned values after GC/shutdown, Module
scope, and nested Items restricted to one installed inventory page. Another live
Item outside that page remains denied. Parent close, audience/scope revocation,
schema/rules/source/native/service changes and both transfer/install lease expiry
release the appropriate subscriptions and pins. Codec/transfer tests cover
truncation, trailing data, non-finite values, invalid booleans/resource references,
complete-only publication, interruption and wrong contexts.

Actual GNS clients independently request choices and selected rows for the wizard
and sorcerer fixtures. Each selected result contains **179 rows**; compressed part
payloads total **693 bytes** and **668 bytes**, respectively. These counts exclude
metadata/shared catalogue acquisition, control messages, outer transport framing
and assets; they are not an end-to-end latency measurement. Receipt/application,
closing one client's metadata and disconnecting the other release their own pins.
Existing local producer/presentation parity checks continue to pass.

Evidence: `tmp/server-client-verification/information-record-values-*` build and
test logs/XML, particularly `protocol-final`, `native-final`, `ui`, `browser` and
`gns`. Formatting, diff, common-profile boundary and all 129 command-ledger checks
pass. The retained historical suffix remains byte-identical to `04f0ccdee`.

**Self-check / next gate:** reuse avoided a per-peer query cache, another page
interest lifecycle and feature-specific message families. Batch capture and
complete atomic publication satisfy the delivery contract; no provider or VM
borrow survives into transport. Next implement BrowserViews request/installation
and the existing Spells widget's join with shared definitions, then normal
application activation. This checkpoint does not finish editing, prepared-route
graphical/GPU/Windows acceptance or assets-only startup.

**Remaining profile-boundary audit:** the new record contract does not prove the
entire older protocol independent of NWN. `WorkspaceInventoryPage::equipment`
still has 18 slots, and existing visual/component records retain fixed item-part
and PLT conventions. Distinguish supported asset-format rendering from gameplay
slot/part policy in the remaining design; do not promote these counts into a
requirement for other profiles or claim complete portability from the typed-record
tests. This remains explicit work alongside the existing core/profile issue.

<a id="legacy-browser-selected-records--ownership-and-installation-design-2026-11-03"></a>

### Browser selected records — ownership and installation design (2026-11-03)

**Tier 2 continuation / framing:** connect the verified generic record transport
to BrowserViews before adapting the existing Spells widget. The actual fixtures
produce 179 rows per selected network result; the complete-list contract allows
empty results and up to 65,536 rows within 1 MiB. Common demand is one selected
owner/view/argument batch, changed by owner or class/modifier selection. Metadata
and shared rules remain stable per generation; selection and object sequence can
change independently. No GUI, rule interpreter, server document graph or assets
enter this transform. Failure preserves the current usable selection or requires
connection reset for malformed replies, following the existing controller.

**Patterns / decision:** reuse `browser_views.cpp` slots, pending-state checks,
receiver, outgoing controls, install barrier and dependent close logic. Add two
record slots (current/replacement), ordered record selections and the existing
rules-manifest request identity as a third parent. Area/Module and information
parents already exist; inventory-scoped demand reuses the existing page parent.
An explicit batch open accepts 1..16 selections and requires live scope,
information and rules metadata; page-scoped demand admits only that page's Items.
Wire generation comes from installed rules metadata, never a caller guess.
ASSUMPTION: one active record batch with one replacement serves the existing
single active workbench — affects slot count and can be revisited from actual
simultaneous consumers. Selecting classes/modifiers first may produce a choice
batch; the consumer owns those choices while acquiring its selected state batch.

**Transform contract / ownership:** `open_browser_records` takes connection-owned
parent request IDs and borrowed selections, validates before queuing, then owns
its copied demand. Acceptance must match the frozen metadata/rules identities and
live parent's sequence. Complete receipt reuses `validate_information_records`
against that exact demand and metadata before ready. `build_browser_record_values`
copies one complete owned result at publication, without native lookup or profile
execution. Installation revalidates before any applied acknowledgement or prior
replacement close. Borrowed controller rows never survive its next mutation.
Closing, replacing or invalidating any parent, including rules metadata or an
inventory page, closes the selected records. Disconnect resets the existing owner;
opening/transfer/installation/closing retain existing finite leases.

**Cost / simplification:** Linux owner-thread work is linear in the selected
metadata/values; two slots retain at most two 1-MiB record results, plus the one
active existing transfer staging and a caller's owned publication. Add two fixed
row headers and bounded selection copies; extend the small control queue from 20
to 22 entries with the slot count. No query cache, additional threads, copied
catalogues or per-frame record reconstruction. Indices address slots; native
ObjectHandles remain server identities, and no native pointers enter this path.
No latency improvement is claimed. Out-of-range, denied, wrong-generation,
wrong-selection and incomplete values reject atomically rather than truncating.

**Implementation / done:** extend `browser_views.hpp/.cpp`, encoded lifecycle
fixtures in `server_browser_views.cpp` and actual BrowserConnection/GNS tests in
`server_view_transport.cpp`. Verify scope/metadata/rules parents, choices and
replacement, empty/multipage/malformed replies, cancellation, wrong identities,
queue rollback, invalidation, reconnect and native-object count stability. Preserve
existing browser/workbench/transport checks. Then join these values with shared
catalogues through the installed profile's existing Spells presentation binding;
that adapter and normal application activation remain required, not inferred from
controller tests. No editing or graphical/platform acceptance follows yet.

<a id="legacy-browser-selected-records--verified-controller-integration-2026-11-03"></a>

### Browser selected records — verified controller integration (2026-11-03)

**Implemented:** `open_browser_records` now queues ordered profile-defined batches
against a live Area/Module or inventory page, information manifest and rules
manifest. Two controller slots retain the current result while receiving its
replacement. The request owns selections and freezes schema/rules identities;
complete receipt, owned publication and installation each revalidate the exact
selection, context, typed buffers and live parents. Rules identity comes from the
installed manifest, not a caller-provided generation. No provider names, NWN
feature enums, local object lookup or downloaded code enter BrowserViews.

The existing `browser_views.cpp` slot and parent checks (lines 32/66), transfer
receipt (line 355), and installation barrier (line 1141) were extended rather than
replaced. `build_browser_record_values` owns one complete batch; it neither applies
nor draws it. Parent close/resync and inventory replacement release dependent
records; cancellation preserves frozen identity for closing a late acceptance.
Wrong demand, malformed data and exhausted control capacity preserve prior usable
state or return the existing connection-reset-required failure. These are explicit
owner-thread transitions with no added thread, retry policy or query cache.

**Verification:** the client, browser/transport tests and main workbench test
executable built with `-j2`, without compiler warnings. **172 checks pass:** 91
browser lifecycle/catalogue checks (including 11 new selected-record cases), 43
workbench checks, and 38 GNS/host checks. The latter include four actual workspace
startup checks and the new two-BrowserConnection test. It requests class/modifier
choices, retains them while a multi-page selected state arrives, installs the
replacement, reconnects one client while the other continues using its result,
and rejects both results after a server rules-generation change. Native object
counts remain unchanged across record acquisition/reconnection while the other
client pins the shared area. The unrelated schema fixture exercises strings,
fixed float arrays, booleans, integers and resource references through encoded
receipt, not an NWN-shaped client replica.

Browser cases also cover invalid opens/acceptances, semantic errors in otherwise
valid wire data, empty results, ownership after close, queue rollback, install-time
revalidation, Module scope, selected inventory membership, interrupted transfers,
cancel-before-acceptance and installation leases. Outputs and earlier live batches
survive failed publication. No rendered/GPU/Windows result is claimed.

Evidence: `tmp/server-client-verification/browser-records-{browser,ui,gns}.xml`
and corresponding logs; focused tests and build logs use the same prefix.
Formatting, the profile-boundary guard, all 129 command-ledger entries and diff
checks pass. The retained historical suffix still matches `04f0ccdee` exactly.

**Simplification/self-check:** reuse the existing receiver, semantic validator,
control queue, dependent close traversal and leases. Store selections plus parent
IDs instead of duplicating the whole request; reconstruct its bounded metadata
only at validation. Slot traversal remains a fixed 22-row scan; record processing
is bounded by the existing 1-MiB contract. No per-frame copies or latency claim.
Native handles are identity data; transient references borrow controller storage
only during a call. The new APIs process batches, including a batch of size one.

**Remaining:** implement the installed Spells presentation binding and owned
record/catalogue join, then its demand/publication lifecycle and normal application
activation. The current Spells widget still uses its local producer. Existing
broader editing, legacy profile-boundary, assets-only startup and graphical/platform
gates remain open. This controller checkpoint does not complete the plan.

<a id="legacy-spells-records-and-catalogue-presentation--implementation-contract-2026-11-03"></a>

### Spells records and catalogue presentation — implementation contract (2026-11-03)

**Tier 2 continuation / frame:** the controller now receives owned selected
records. Connect those values to the existing Spells presentation, preserving its
class/modifier choices, names, alphabetical ordering, level/search filters and
memorized/known values. The limit of this stage is an owned presentation adapter;
Browser demand, widget ownership/selection changes, normal activation and graphics
remain required next. Do not add a new editor or a game-specific packet family.

**Patterns & conventions found:** `workbench_catalogues.cpp:39` loads installed
UI declarations and resolves generation-local IDs; `:136` joins owned object
values with complete cached definitions. `smalls_creature_spells.cpp:170` currently
combines native row reads with naming/sorting, while `creature_feat_presentation.cpp:59`
already separates native acquisition from owned presentation. Reuse the existing
record validator, catalogue page reader, string service, error context and widget
snapshot. Keep profile names in `toolset/ui.smalls`, with no NWN imports in the
new C++ adapter. There is no existing record-to-Spells consumer to reuse.

**Real data / platform / cost:** Linux desktop, owner-thread C++/Smalls, asynchronous
bounded transport and synchronous presentation. The NWN fixtures are wizard_pm,
sorcrdd and pl_agent_001; they include prepared/spontaneous casters and zero casting
classes. Existing GNS fixtures returned 179 selected state rows. Class/modifier
choices and state are independent complete record batches; rules definitions are
stable per generation, whereas owner/selection/source sequence can change. The
wire permits 65,536 rows per result within 1 MiB. Accept at most three complete
responses/three role results, one complete catalogue (<=65,536 definitions), and
<=16 MiB retained presentation row/text capacity. Wrong types, missing/duplicate
roles/keys, stale provenance, unsupported widget values and over-budget data fail
without replacing prior output. Current widget IDs/counts are nonnegative and
levels are 0..9; these are widget compatibility checks, not protocol constraints.
Names use installed TLKs, including custom strings. No new client rule evaluation.

**Architecture decision / batch contract:** an installed UI hook returns zero or
four bindings: classes, modifiers, state and definitions. Each contains a role,
source name, ordered column names, and ordered parameter names. Column roles are
those the existing widget consumes; names/order in the source remain profile data.
Resolve once per schema/rules generation into view/catalogue IDs, primitive-buffer
column offsets and state parameter positions. Metadata-only resolution owns no
VM data and changes outputs atomically. Empty declarations omit this widget for a
profile; partial or repeated declarations reject. ASSUMPTION: the shipped Spells
widget is the intended presentation for profiles opting into these four roles —
affects UI compatibility only; profiles with different UI needs do not declare it.

**Transform / ownership:** first copy the two complete choice results into owned
choice rows and select a requested offered value (negative means first choice).
No classes produces the existing ready/empty diagnostic without catalogue pages.
Otherwise choices remain a loading presentation until selected state is available.
For final publication, validate all three role results against the advertised
schema and require one owner, scope, world, sequence, information parent and rules
generation. Join state IDs to complete shared definitions using sorted indices,
then build the same owned names/rows as local loading. Unknown IDs reject; never
synthesize missing rules. Pure presentation helpers serve both native loading and
the server adapter. Snapshot text owns strings and survives cache/VM/object release.
Each transform is batch-based; the single output represents one active widget.

**Implementation map / build sequence:** add `workbench_spells.hpp/.cpp` for local
binding acquisition, resolution and complete-record joins; add
`creature_spell_presentation.cpp` for the extracted naming/sorting/filtering and
bounded owned builders. Refactor `smalls_creature_spells.cpp/.hpp` to feed those
builders, extend `toolset/ui.smalls` with declarations, and register sources in
client/test CMake. Add adapter and native-parity tests. Next extend the existing
widget and BrowserViews demand controller, then activate the normal path.

**Simplification / verification:** acquire catalogue rows only when a casting class
exists; reuse one shared cache, not per-character copies. Publication sorts S state rows, scans D catalogue definitions against those keys
(O(S log S + D log S)), and retains one catalogue page of scratch; no per-frame rule
join, new thread, server change or reflective GUI engine. Transient references are
call-scoped; stored relationships are integer indices and server ObjectHandles.
Done evidence: renamed/reordered non-NWN schemas and parameters, sparse IDs, empty
choices, malformed/stale/partial inputs preserving output, custom strings, bounded
output and parity for all offered selections of the three native fixtures after
native destruction. Re-run existing Feats/Spells/workbench and browser regressions
with builds completed first at -j2. No unmeasured speed or graphical claim.

<a id="legacy-spells-records-and-catalogue-presentation--verified-adapter-2026-11-03"></a>

### Spells records and catalogue presentation — verified adapter (2026-11-03)

The installed `__toolset_spell_bindings_v1` declaration now maps four existing
widget roles to profile-owned source/column/parameter names. The adapter resolves
those names to generation-local IDs and primitive-buffer positions; it contains
no NWN source names, imports, feature tags or rules evaluation. Empty declarations
omit the widget; malformed/partial declarations reject without replacing bindings.
The static profile-boundary guard now covers both new adapters and the extracted
presentation source, alongside the unrelated-schema runtime checks.

`build_workbench_spell_choices` builds owned choices before acquiring definitions.
A non-caster is ready with the existing empty diagnostic. Otherwise the snapshot
remains loading until all selected state is present. `build_workbench_spells`
requires exact owner, scope, sequence, information parent, schema and rules
provenance, then joins selected keys with complete shared definitions. Unknown or
repeated keys, missing/stale data, incompatible columns and unavailable explicit
choices fail atomically. Source parameter order may differ from widget role order.
The catalogue scan retains only selected labels plus one page of scratch; there is
no additional complete catalogue copy per character.

Local native loading and the new adapter now feed the same owned choice/row
builders. Names, fallback labels, alphabetical sorting and level/search filters
are shared. Snapshot rows carry a read-only flag for the forthcoming external
widget owner; this adapter checkpoint does not itself activate or enforce the
normal widget's remote event path. Native loading retains its existing fallback
to the first offered choice. The owned builders reject invalid rows, duplicate
keys, invalid text slices and row/text capacity above the documented limit.

**Evidence:** **143 tests pass**: 52 workbench/presentation checks (including nine
new adapter/declaration/budget/parity checks), and all 91 browser lifecycle checks.
Native parity covers every offered class/modifier selection in wizard_pm,
sorcrdd and pl_agent_001: **7 selections, 1,078 state rows, 834 shared definitions**.
Areas and their contents are explicitly destroyed before building each remote
presentation; object counts remain unchanged during presentation. Choices, names,
counts, levels, known/prepared state, ordering and filter indices match local
loading. The renamed-schema fixture changes column order, adds an unused fixed
integer-array column, reverses argument order and uses sparse keys. Custom names
remain owned after TLK unload. A verified 8-KiB label repeated across 3,000 input
rows exercises the 16-MiB retained presentation limit and preserves prior output.

Client/server, main tests and browser tests build at -j2; the final build is
warning-free. Tests run after shared fixture copies finish. Formatting, diff,
profile-boundary and all 129 command-ledger checks pass. Evidence is under
`tmp/server-client-verification/workbench-spells-{ui,browser}.xml`, matching logs,
`workbench-spells-budget.*` and `workbench-spells-build-final.log`. Earlier failed
fixtures/builds remain as separate logs: a missing include, a fixture subscription
that preceded its metadata, explicit Area content cleanup and TLK fixture creation
were corrected before the final checks. Retained historical plan text is unchanged.

The TLK fixture exposed independent existing save boundary defects, recorded in
[TLK save boundaries](../../tlk-save-boundaries.md). Its implementation is unchanged;
the budget test now edits a fixture in its own temporary directory and asserts
the loaded string length before exercising the cap.

**Simplification/self-check:** no new protocol, native replica, reflection-driven
GUI, per-frame join or per-character definition cache. Existing record validation,
cache readers, strings and presentation contracts are reused; source names stay in
installed UI data. Batches are bounded, source links are indices, borrows are
call-scoped, failures preserve output and no speed claim is made. This is adapter
and lifecycle evidence, not graphical/GPU/Windows acceptance.

**Next required work:** implement Browser Spells demand/cancellation/publication
and the existing widget's remote selection/read-only event handling. Class/modifier
changes must request new state; text/level filters remain local. Then activate and
verify the normal application route, including graphics and the remaining plan
gates. The full plan remains incomplete.

<a id="legacy-live-spells-demand-and-widget-ownership--implementation-contract-2026-11-03"></a>

### Live Spells demand and widget ownership — implementation contract (2026-11-03)

**Tier 2 continuation / frame:** connect received choices and selected state to the
existing Spells widget. Class/modifier selection requests new server state; text
and level filters stay local. Preserve the displayed selection until its complete
replacement is available. No editing, normal-route activation or downloaded code
is added by this step. Failure releases this consumer with contextual diagnostics;
the fallback is an unavailable view, never local rule evaluation.

**Patterns & Conventions Found:** `browser_feats.cpp:17` correlates session,
selection and widget revision and publishes before applied. `browser_views.cpp:930`
already owns the two current/replacement record slots and exact-request validation;
`:1141` installs a replacement and closes its predecessor atomically.
`browser_catalogues.cpp:61` freezes demand identity without downloading pages.
`creature_workbench_view.cpp:497` owns filter events, while `:935` and `:1002`
must reject remote spell edits before native reads. Reuse these APIs, the existing
Spells adapter, contextual errors and repository formatting. A dedicated demand
controller is needed because Feats collects paged assignments, whereas Spells
retains two choice results and replaces one argument-selected complete result.

**Architecture Decision / real data:** Linux desktop owner-thread event loop,
bounded GNS queues, two record slots and synchronous RmlUi publication. Existing
fixtures cover no casting classes, prepared/spontaneous classes, seven selections,
1,078 aggregate state rows and 834 shared definitions; no population distribution
is assumed beyond them. Schema/rules and choice records are stable at their source
generation/sequence; owner and class/modifier selection vary independently. Common
installed frames only validate identity; acquisition and failure are separate paths.
The existing record caps remain 1 MiB/response and 65,536 rows/result, with at most
two owned response buffers and the <=16 MiB widget snapshot. Bad choices, stale
parents, mismatched replies and expired progress reject and close owned requests.

**Component Design / batch contract:** `BrowserSpells` owns one selected widget,
its four bindings/resolved indices, shared catalogue demand, two choice results,
and current/pending record request identities. Dependencies are BrowserViews,
BrowserCatalogues and workbench_spells; no native objects, VM or DOM references
are retained. Begin validates before replacing an existing demand and publishes
a read-only loading snapshot. Advance requests the two choices as a batch, then
acquires definitions only for casters, and requests selected state as a batch of
one. Each complete snapshot publishes before applied; installation closes the old
interest. Retained choices expire with the exact parent/schema/rules identities.
Cancellation closes only owned requests and releases only the owned widget revision.
Cleanup queue failure requires connection reset; no implicit retries.

The widget owns one optional class/modifier intent, coalescing successive changes.
Published rows and their labels remain paired while a replacement loads. Obsolete
pending requests close before another opens, including late acceptance. Level and
text filtering do not create intents. Read-only capture and execution guards block
both new and previously captured edit commands, and native refresh cannot replace
a server snapshot. Snapshot publication/clear increments its ownership revision.
This controller/widget is a true singleton; all acquisition and presentation
transforms use the existing batch APIs. ObjectHandles identify server objects;
all row relationships are indices, and transient service/DOM borrows last one call.

**Implementation Map / Data Flow / Build Sequence:**

1. Extend `creature_workbench_view.hpp/.cpp` with publication revision, selection
   intent, exact-object matching and read-only event guards.
2. Add `browser_spells.hpp/.cpp` with begin/advance/cancel; reuse shared caches and
   record lifecycle. Register in client/test CMake and the profile boundary guard.
3. Add encoded browser lifecycle tests in `rollnw_client_browser_spells.cpp` and
   real RmlUi read-only/filter tests in `rollnw_client_browser_workspace.cpp`.
   Build at -j2, then run focused and surrounding regression suites sequentially.

**Critical Details / simplification / done:** no query cache, per-character rule
copy, worker, new wire message or per-frame record copy/join. Choices are acquired
once at the pinned source; definitions use the shared cache and non-casters skip
them. Work scales with acquired rows and selection changes on the client CPU;
memory includes the existing two BrowserViews snapshots plus two owned response
buffers and widget storage. No latency claim without measurement. Tests must prove
publish-before-applied, independent local filters, replacement/coalescing, cancellation
before acceptance, wrong/stale data, lease expiry, owner/session changes and cleanup
failure. Actual UI tests must prove inspectable values and disabled mutations,
including stale commands, native refresh and object destruction. Normal-route,
graphical/GPU/Windows and assets-only acceptance remain separate required gates.

<a id="legacy-live-spells-demand-and-widget-ownership--verified-controller-2026-11-03"></a>

### Live Spells demand and widget ownership — verified controller (2026-11-03)

`BrowserSpells` now coordinates the existing record and catalogue controllers for
one external Creature. Initial demand sends two choice selections together; a
non-caster publishes its ready empty view without acquiring definitions or state.
Casters reuse shared definitions and acquire one selected state result. Publication
precedes applied, and replacement installation closes the preceding interest.
Choice receipts remain owned at the exact source/schema/rules identities; state
receipts are released after presentation. No profile names or rules execution were
added to the controller, transport or generic library.

The existing widget now owns a publication revision and a coalesced class/modifier
intent. It keeps displayed rows and labels paired while loading a replacement,
shows loading feedback, and applies search/level filtering locally. A superseded
request closes before another opens; late acceptance and in-flight chunks cannot
publish it. Exact object matching prevents a snapshot from serving another owner.
Native refresh is blocked for received snapshots. Known-spell toggles and both
memorized-use buttons reject new and previously captured edit commands; values
remain visible and the list explains read-only inspection.

**Verification:** **162 tests pass**: 71 workbench/presentation/lifecycle checks
and 91 browser receiver/catalogue checks. The 19 additions comprise 18 controller
tests and one RmlUi test exercising both prepared and spontaneous spell modes.
The encoded fixture uses unrelated schema names, reversed parameter order, sparse
keys and 260 state rows across three pages. Initial acquisition uses five opens
(choices, three definition pages, selected state); changing class/modifier adds
only one state open. Stable frames preserve the row buffer and publication revision.
No-caster acquisition uses one choice open. Tests also cover coalescing/reversion,
late and malformed replies, rules/parent invalidation, reconnect identity, invalid
replacement preservation, widget ownership, timeouts and exhausted close capacity.
The actual RmlUi check proves disabled mutations, local filters, native-refresh
isolation, retained display after native object destruction, pending-selection
feedback and equal-count replacement invalidation.

Builds finish at -j2 before tests and have no compiler warnings. Profile-boundary,
formatting, diff and all 129 command-ledger checks pass. Evidence:
`tmp/server-client-verification/browser-spells-{ui,browser}.xml`, matching logs,
and `browser-spells-build{,-final,-recheck}.log`. The initial focused run passed
15 tests. The first broader run's incorrect queued-chunk fixture assumption is
retained in `browser-spells-ui-initial.*`; the corrected test holds a real emitted
chunk and delivers it after cancellation. Final runs have no failed/disabled tests.
The retained historical suffix remains byte-identical to `04f0ccdee`.

**Simplification / cost / self-check:** reuse removes a new codec, rule cache,
thread, per-frame record join and native replica. Stable frames read small bounded
request tables, plus the existing selection validator's linear scan of A area
objects (O(A)); this is not a constant-time or measured frame-budget claim. Source
and row storage use contiguous arrays and indices; all references are call-scoped.
The owner-thread common path does not reacquire or republish unchanged rows.
Capacity, identity, choice and failure policies are explicit, and the single
controller/widget exception to plural transforms is documented above.

**Next required gate:** integrate the prepared scene and these consumers into the
normal application lifecycle, including section demand, resync/teardown, remaining
native consumers and visible diagnostics. Measure large-area frame cost and verify
graphical/GPU/platform behavior on that route. Assets-only startup, the older
profile-boundary audit and the broader editing/history stages remain incomplete.
These headless/RmlUi checks do not claim graphical or new real-network acceptance.

<a id="legacy-normal-workbench-route-audit-and-remote-filter-dispatch--contract-2026-11-03"></a>

### Normal workbench route audit and remote filter dispatch — contract (2026-11-03)

**Tier 1 within Tier 2 / frame:** the normal application has not opted into
BrowserViews. `browser_commands.cpp:193` still acquires authored area files;
`client_application_frame.cpp:344` still uses document-backed rendering and
`:405` publishes native script objects before activating their workbench. Remaining
native consumers include Appearance summaries/colors/body-part lists, Item preview
mannequins, nested-item navigation, placed-object names/lists and root workbench
refresh. Preserve these acceptance requirements; switching only the renderer would
break existing sections and is not an acceptable activation shortcut.

**Patterns & data:** the completed Spells controller publishes an owned read-only
snapshot and revision. Its direct widget tests do not exercise the normal mouse
wrapper. `object_workbench_view.cpp:2650` rejects all combobox clicks without a
native object; `:2742` also requires the script host's active native object.
The application uses the capture/prepare/apply/finish dispatcher at
`client_application_release.cpp:374`, so received Spells filters currently fail
there. The existing `ObjectWorkbenchComboClick` already owns tab, query, selection
and local generation facts across SDK release; extend that cold record rather
than adding another input route or publishing server handles into native scripts.

**Transform / ownership / cost:** Linux SDL/RmlUi owner thread; SDK release can
replace the widget or selection before apply. One click is a true singleton over
existing bounded choice arrays. For read-only Spells, capture the widget revision,
read-only source, pending class/modifier intent and service generation, then require
the same owner/tab/surface, module/resources/services and snapshot revision on apply.
Class, modifier and level selections still use the existing validated widget path.
Native property/class editing keeps its native/script checks. Invalid choice,
changed source/revision/intent or stale tab rejects without network/native work.
Do not use local mutation epochs as authority for remote display navigation.
Cold cost is a few scalar/optional copies and comparisons per event, plus existing
choice lookup; no per-frame transform, new row store, wire fields or rule lookup.

**Implementation / simplification / done:** modify `object_workbench_view.hpp/.cpp`
and the existing RmlUi tests. Exercise the complete workbench click dispatcher for
read-only class/modifier/level filters with absent and colliding native handles,
stale same-value publication, pending-intent changes, native/source replacement,
tab changes and unrelated local mutations. Verify keyboard selection and preserve
native combo/editor regressions. No new ownership framework: reuse the established
snapshot revision and primitive event records. Build at -j2, then test; record this
as input-route evidence, not normal application activation or graphical acceptance.
The broader ownership/Appearance/nested-item work remains required above.

<a id="legacy-normal-workbench-remote-filter-dispatch--verified-input-route-2026-11-03"></a>

### Normal workbench remote filter dispatch — verified input route (2026-11-03)

The existing capture/prepare/apply/finish dispatcher now accepts received Spells
filters without consulting native object ownership or requiring the script host
to publish the server handle. Its cold click record captures the published widget
revision, source, pending selection and service generation. Apply compares those
facts with current owner/tab/surface and module/resource generations before using
the existing choice validator. Native property/class edits retain their native
ownership and mutation-epoch checks. Remote class/modifier choices produce demand
intent; the complete old rows and labels stay displayed until replacement. Level
filtering remains local. The application keyboard route already uses the same
received choices and needs no new input path.

**Verification:** Linux client, main tests and browser target build at `-j2`;
the build logs contain no compiler diagnostics. Six new RmlUi tests exercise
the whole workbench mouse dispatcher, including replacing the DOM between capture
and apply, class/modifier/level choices, absent and colliding native handles,
same-value republication, changed pending selection, native/remote source switches,
stale scope/service facts, invalid choices and unrelated native mutation epochs.
Keyboard selection uses the application-called begin/finish handlers. No new
native objects, native script selection, undo entry or native mutation is produced
by the successful remote mouse selections. Replayed click descriptors do nothing.
The initial focused seven-test run passes; after the validation simplification,
the wider 143-test run passes 142 tests across input, object/Creature/inventory
workbenches, native/profile Spells, and the Feats/Spells demand controllers.
The final seven-test rerun also passes after strengthening the tab-change case
to capture fresh matching filter state and explicitly checking that successful
remote navigation never dirties its document.

The remaining failure is the previously recorded
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves`: its synchronous
project-open/save fixture again stops at the sandbox's application-cache write
restriction before its assertions. It is neither disabled nor counted as passing.
The isolated-cache rerun outside the sandbox again fails canonicalizing the
unconfigured `build/tests/rollnw-client` executable, before inspection assertions.
Its server-lifecycle/authoring migration remains required at the later gate;
this failure does not arise from the changed input handlers.

Evidence under `tmp/server-client-verification/`:
`remote-spell-input-{build,final-build,test-build}.log`,
`remote-spell-input-focused.{log,xml}`, `remote-spell-input-ui.{log,xml}` and
`remote-spell-input-{final,module-recheck}.{log,xml}`.
The profile display boundary, 129-command ledger, touched C++ formatting and
`git diff --check` pass. The retained historical suffix is byte-identical to
`04f0ccdee`.

**Final self-check / scope:** this reuses the existing singleton event record,
snapshot revisions, batch-produced choices and dispatcher. It adds no wire fields,
feature flags, per-frame work or rule lookup. The simplification pass separated
native-ownership validation from snapshot validation; no second navigation route
or ownership framework was introduced. No performance improvement is claimed.
This is headless input evidence, not normal application activation, graphics or
Windows acceptance. Remaining activation work includes source-aware root workbench
refresh/headers, Appearance/body-part/color data, nested-item navigation/preview,
and composing the existing request controllers with scene lifecycle and teardown.

<a id="legacy-received-workbench-details-ownership--implementation-contract-2026-11-03"></a>

### Received workbench Details ownership — implementation contract (2026-11-03)

**Tier 1 within the activation gate / frame:** preserve admitted server Details
and names through the existing workbench's refresh/section/header functions.
`rebuild_object_workbench_snapshots` currently always invokes the local producer;
`refresh_object_workbench_snapshots` can therefore replace server rows when native
handle bits collide. Five workbench header paths independently read local names.
Do not activate the prepared application route with these ownership ambiguities.
Plan B for invalid publication is to retain the previous complete workbench.

**Patterns & Conventions Found:** `tools/ui/object_inspection_details.cpp:26`
already validates/copies a batch of owned rows without native lookup, while
`smalls_object_properties.hpp:80` lacks a source marker. Other received child
snapshots already reject native rebuild through their read-only flag.
`object_workbench_view.cpp:1827,1862,2273,2523` owns section refresh, root refresh,
activation and section navigation; reuse those functions and the existing clear
helpers. `RmlSmallsBridge::publish_creature_sheet_inspections` demonstrates the
zero/one publication contract for one displayed consumer. Existing RmlUi fixtures
exercise real templates and these shared application functions.

**Data / platform / cost:** Linux owner-thread SDL/RmlUi presentation; one active
workbench, at most 128 received rows including headings and 1 MiB validated batch
storage. Title is independent server name data (at most 16 KiB), never inferred
from row labels. A read-only workspace receives zero/one complete Details
inspection plus its title; the existing source request remains responsible for
session/sequence/selection admission. Common case is publication followed by many
unchanged draws. Add one scalar source marker, an owned title and the external
resource detail (the existing Area/Preview slots reuse tab IDs); publication is
linear in selected row/text bytes and uses the existing batch copier. No new wire
fields, object replicas, rules lookup or per-frame acquisition. Active external
owner checks compare the resource detail, costing O(resource-path bytes) per
check; `WorkspaceTab` has no existing resource revision token to reuse. No latency
or memory improvement is claimed.

**Architecture Decision / Component Design:** mark snapshots built from external
inspection values explicitly. Add a zero/one publication entry to the existing
workbench: zero releases only external state; one stages/validates Details, title
and tab/resource before replacing state. A changed owner/tab/resource/source
clears native children and starts their existing read-only state. Same-owner replacement preserves the
chosen section/query and child rows. Caller must release on session/selection
invalidation, even if a subsequent server reuses handle bits. Invalid surface,
batch count, workspace/tab, UTF-8, NUL or bounds rejects before changing output.
Native activation explicitly releases the external source. Native refresh does
not rebuild externally owned Details or enter local section producers. Headers
use the received title without consulting native object storage.
Captured native property commands and old editable DOM/key/slider callbacks must
also reject the external source, independently of handle collisions or a later
change in workspace read-only policy. Search and received Spells navigation retain
their separate existing paths.

**Implementation Map / Data Flow / Build Sequence:** modify
`tools/ui/smalls_object_properties.hpp`, `object_inspection_details.cpp`,
`tools/client/object_workbench_view.hpp/.cpp` and existing property-tree/workbench
tests. First propagate source through the batch adapter; then publish into the
existing root, preserve it across refresh/navigation and supply header titles;
then test absent/colliding handles, same-count replacement, invalid-input atomicity,
source/owner transitions, section preservation and native regressions. Build at
`-j2` before testing. Shared UI/renderer borrows stay call-scoped; no new pointer
ownership or concurrent work.

**Simplification / done:** one source marker replaces inference from editable
row kinds or local object validity. Reuse existing row builders/clears and
read-only child states; do not add a second root row store or owner registry.
This establishes the publication/refresh boundary only. Appearance/body-part/color
hydration, managed lists, nested Item preview/navigation and root scene/controller
composition still require their own received data paths before activation. No
unported panel is accepted as complete, hidden, or replaced by a different UI.

<a id="legacy-received-workbench-details-ownership--verified-boundary-2026-11-03"></a>

### Received workbench Details ownership — verified boundary (2026-11-03)

**Implementation:** the existing inspection batch copier marks its outputs as
external. The workbench accepts zero/one admitted Details inspection with an owned
title and active tab/resource identity. It stages all validation before publication,
releases only external state on an empty batch, preserves child navigation for the
same owner, and clears child rows and pending selections when ownership changes.
Received headers no longer query local objects. Native activation explicitly
restores native ownership; native refresh cannot replace external rows. Captured
property commands and old DOM/key/volume events reject the external source even
if the workspace policy changes or a local object has identical handle bits.

**Verification:** `rollnw-client`, `rollnw_test` and `rollnw_browser_test` build
at `-j2`. The first compilation caught a non-trivially-copyable `ERRARE` argument;
it now borrows the live tab's ID as `string_view`. The initial focused test run
passed 11/13 and exposed a real owner-identity bug: Area tabs reuse their ID when
their resource changes. Publication and active-owner checks now include resource
identity. Two fixture assumptions were also corrected: hidden Details need not
redraw while Classes is selected, and returning to native state must call the
production activation function rather than a test-only rebuild helper.

The corrected focused run passes all 13 tests. The broader run passes 171 tests
across external/native object, Creature and inventory workbenches, property-tree
adapters, input, remote Spells dispatch, and the Sheet/Feats/Spells controllers.
All 66 `BrowserViewsTest` checks pass in the browser binary. The five new external
workbench tests cover five object families with both absent and colliding native
handles; owned/escaped titles through real templates; refresh and section
preservation; same-count replacement; malformed input preserving prior output;
resource/owner/source changes and explicit release; and rejected old edit events
without native mutations, undo entries or dirty documents. They do not allocate
native replicas for received objects.

The previously documented `ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves`
failure was explicitly excluded from this regression selection; it was not rerun,
disabled or counted as passing. Its server-lifecycle/authoring fixture migration
remains required. This run does not establish normal application activation,
graphical parity, GPU behavior or Windows runtime acceptance.

Evidence under `tmp/server-client-verification/`:
`external-workbench-{build,build-final,recheck-build}.log`,
`external-workbench-focused.{log,xml}`,
`external-workbench-focused-final.{log,xml}`,
`external-workbench-regression.{log,xml}` and
`external-workbench-browser.{log,xml}`.
The profile boundary check, all 129 command ledger entries, touched C++ formatting
and `git diff --check` pass. Retained requirements/history remain byte-identical
to the suffix in `04f0ccdee`.

**Final self-check / remaining gate:** reuse of the existing batch copier, clears,
source flags and widget functions avoids a new row store or ownership registry.
Validation/rejection behavior and the resource comparison cost are stated above;
no performance improvement is claimed. The caller still owns session/sequence
admission and must release on reconnect. Appearance/body-part/color hydration,
managed list/script ownership, nested-item navigation/preview and root scene/
controller composition remain required before the prepared application route is
enabled. Existing UI sections are not removed or accepted as placeholders.

<a id="legacy-received-managed-list-ownership--implementation-contract-2026-11-03"></a>

### Received managed-list ownership — implementation contract (2026-11-03)

**Tier 1 within gate 2 / frame:** let the existing managed-list host retain
admitted server presentation rows while native refresh and stale UI callbacks
continue to exist. Without a source boundary, item-property/collection refreshes
can overwrite received rows and activate local edit handlers with server keys.
Keep the current widgets, selection and scrolling. Plan B is atomic rejection
with the previous complete lists retained; do not activate incomplete application
integration or change list pagination/truncation policy in this step.

**Patterns & Conventions Found:** `tools/ui/object_list_presentation.cpp:7`
already copies validated pages into `UiListItem` batches. `ui_v1.cpp:94` validates
and installs native rows, but setters and callbacks have no ownership distinction.
`tools/client/smalls_view.cpp:10` dispatches queued callbacks through that host;
the bridge also accepts explicitly captured callback names. `toolset_backend.cpp:460`
and `item_editor.cpp:262` already create the real lists and configure their rows.
Reuse those lists, their render/selection APIs, the existing error-context helper,
and native callback registrations; add no second list store or GUI protocol.

**Data / cost / platform:** Linux, one owner-thread RmlUi host. Input is a batch
of already admitted UI list IDs, titles and copied presentation rows; output is
the same host's owned rows plus an external-source marker. Existing lists have
1..4 display cells, unique string keys, at most 65,535 rows, and up to 512 queued
events. Object-list network pages have their independent 128-row/1 MiB validation;
this trusted UI API does not admit wire data or infer permission. Publication
accepts at most 16 distinct existing lists and rejects malformed rows, unknown
or duplicate IDs. Common case: one complete displayed-list replacement followed
by many unchanged draws. Schema/config/callback registrations are stable; rows,
selection and pending events change. No workload frequency has been measured.
Publication costs expected O(new row/text bytes) plus bounded event filtering and retains
one replacement batch during staging. It neither copies unrelated lists nor
rebuilds rows per frame. No speed or memory improvement is claimed.

**Architecture Decision / Component Design:** add a batch publication/release
boundary to `VirtualListHost`. Stage all replacements before committing; same
external-list replacement preserves selection by key when still present. A native
to external transition clears native selection. Preserve native callback names
but suppress their invocation and all source-changing setters while external;
local selection/scroll still works without callbacks. Reorder rejects. Release
clears external rows and queued events, restores native ownership, and leaves
unrelated/native lists alone; the existing native producer repopulates on refresh.
Runtime reset clears both sources. Caller owns session/generation/owner admission
and releases before changing those identities; the host contains no ObjectHandles,
profile names or network policy. Staged map-entry borrows are call-scoped and
stable because publication only replaces existing entries; no pointers survive
the owner-thread call. Native dispatch and direct bridge callback invocation both
respect the source marker.

**Implementation Map / Data Flow / Build Sequence:** extend `tools/ui/ui_v1.hpp/.cpp`
with owned publication and reuse one row-validation/installation helper for native
and external rows. Update the bridge callback boundary and existing virtual-list,
RmlUi/Smalls tests. Exercise the real object-list adapter and shared widget input
path with external keys. Build `rollnw-client`, `rollnw_test` and browser tests at
`-j2`, then run focused and relevant native list/workbench regressions sequentially.
Invalid-input checks must preserve the complete prior batch; source switches must
clear queued native events and reject captured callbacks/reorder while external.

**Simplification / done:** reuse one row store and key index, source metadata and
existing callback registrations. Do not add server-selected handlers, another
registry, an alternate renderer or new list features. Done means actual managed
widgets retain received rows across native refresh attempts, remain navigable,
and cannot dispatch native edits, with native behavior restored after explicit
release. Full collection acquisition/paging, parent-owner reconciliation, script
producer avoidance and normal application dispatch remain part of the activation
gate; this step does not claim those complete.

<a id="legacy-received-managed-list-ownership--verified-boundary-2026-11-03"></a>

### Received managed-list ownership — verified boundary (2026-11-03)

**Implementation:** `VirtualListHost::publish_lists` stages titles, rows and key
indices for up to 16 existing lists before committing any replacement. The
source marker protects received contents from native setters/destruction and
suppresses native callback lookup, queued callbacks, direct bridge invocation
and reorder. Selection/scroll remain local and usable. Same-source replacement
preserves a surviving selected key; native selection does not cross into received
state. Explicit release clears only external contents/events, retains configured
native callbacks and permits the next native refresh. Runtime reset clears both
sources. No wire fields, profile identifiers, server-chosen callbacks or local
object replicas were added.

The common row installer now builds one validated key index before publication;
native and external sources reuse it. Invalid keys, cell counts and masks report
the offending row and actual values, with the surrounding external list ID/count
captured through the existing error context. Duplicate/missing list IDs and batch/
row limits reject before any consumer changes. Commit moves are statically checked
as non-throwing. Existing hash-map entries are only borrowed during this owner-thread
call, with no insertion or erasure during commit.

**Verification:** Linux client, main tests and browser tests build at `-j2`.
The first build found a new fixture's implicit `ObjectHandle` assignment; the
fixture now explicitly constructs its handle. The corrected build has no compiler
diagnostics. All 26 focused tests pass across the list host, RmlUi managed widgets
and external workbench. The four new tests cover whole-batch rejection, owned
text after input destruction, same-host borrowed publication, selection by key,
unrelated list/event preservation, blocked setters and old reorder, callback
suppression, release and reset. The real-widget case uses all four existing
object-list surfaces with colliding native owners, calls their native refresh
producers, and selects received rows through the application's shared managed-list
handler. Native object count, mutation epoch, undo and dirty state remain unchanged.
A captured callback name is also suppressed at the bridge boundary while external.

All 114 selected native workbench/input/Item-editor/list regressions pass,
including real Encounter checkbox edits, Store removal, collection persistence,
registered editor scripts and runtime replacement. All three browser object-list
presentation checks pass. The known synchronous project-open/save failure
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` remains explicitly
excluded from this selection, unchanged and unresolved; it is not counted as passing.

Evidence under `tmp/server-client-verification/`:
`external-managed-lists-{build,final-build}.log`,
`external-managed-lists-focused.{log,xml}`,
`external-managed-lists-regression.{log,xml}` and
`external-managed-lists-browser.{log,xml}`.

**Final self-check / remaining gate:** the simplification pass reused the host's
row store, key index, configuration, callbacks, rendering and event paths. It
removed the separate validation set formerly built before the key index; no
performance improvement is claimed. Publication alone owns the additional staging
work; no new per-frame row preparation was added. Profile-boundary checks, all
129 command-ledger entries, touched formatting and `git diff --check` pass;
retained historical requirements remain byte-identical to `04f0ccdee`.
The host intentionally does not infer session, source sequence or parent ownership.
The application must still release/reacquire on those changes, assemble its
complete selected collection, avoid native script producers for external owners,
and route nested Item navigation to admitted server data. These headless checks
do not establish normal application activation, graphical/GPU parity or Windows
runtime acceptance. Appearance and the other outstanding integration work remain
part of the full plan.
