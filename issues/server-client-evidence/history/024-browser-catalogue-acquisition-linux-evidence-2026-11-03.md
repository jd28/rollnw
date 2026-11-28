> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-browser-catalogue-acquisition--linux-evidence-2026-11-03"></a>

### Browser catalogue acquisition — Linux evidence (2026-11-03)

BrowserViews now owns one connection catalogue cache and explicit metadata/page
request slots. Discovery acquires no records. Complete, correlated snapshots stay
staged until explicit installation; metadata becomes accessible through the live
manifest identity after the server acknowledges application. Page installation
preflights the control queue and all transitions before publishing into the
existing atomic cache. Closing page interests preserves acquired records; closing
or invalidating metadata clears them and closes pending children. Area lifetimes
remain independent. Disconnect uses the existing connection-owner reset.

Explicit capability refresh uses a fresh request ID and the existing discovery
state to renew exact-generation server grants without reconnecting. It acquires
no records and blocks new opens until the correlated reply. Older discovery
replies cannot replace the refreshed capabilities. Catalogue generation now
appears alongside propset generation in interest diagnostics.

Verification is **106 passing tests** on Linux:

| Check | Result |
|---|---|
| BrowserViews and browser protocol, including seven new catalogue controller cases | 75 passed |
| Catalogue GNS, including new two-BrowserConnection cache lifecycle coverage | 4 passed |
| Existing Area/inspection/collection/Module/information/inventory/icon GNS regressions | 27 passed |

The new checks cover passive discovery; separate receipt, installation and applied
barriers; acquisition/reuse across page closes and Area lifetime; malformed,
stale, duplicate or out-of-range requests/replies; cancellation before acceptance;
metadata resync during transfer; repeated keys across acquired pages; queue-full
atomic failure; and explicit refreshed discovery. The GNS test acquires different
pages in two real BrowserConnections, cancels one independently, reuses installed
records without another request, replaces the rules generation, refreshes both
grants and reacquires metadata without reconnecting. Disconnect clears only its
owner; copied consumer records outlive the old generation. Native object count
is unchanged by these catalogue operations.

The Linux client and both relevant test targets build at -j2. Tests ran after
builds completed so shared fixture copies were stable. One new malformed-reply
fixture was corrected to remain individually encodable while naming the wrong
parent; the existing queue-full fixture now derives its fill count from capacity
instead of assuming the former 18 slots. The resulting 75-test browser run is
clean. Profile-boundary, formatting and diff checks pass; retained historical
requirements/evidence remain byte-identical to their authoritative suffix.

Evidence: `tmp/server-client-verification/browser-catalogues-browser-final.{log,xml}`,
`browser-catalogues-gns.{log,xml}`, `browser-catalogues-gns-regression.{log,xml}`;
builds `browser-catalogues-build-final.log` and
`browser-catalogues-browser-build-verified.log`. Earlier failed fixture/build logs
are retained separately. GNS tests used permitted local loopback sockets outside
the restricted sandbox.

**Simplification / final self-check:** reuse the existing codec, paced transfer,
cache installers, bounded control queue and connection reset. Add no worker,
per-object cache, implicit retry or local rule evaluation. Two fixed request slots
and acquired page storage are the added client costs; cache updates do not copy
the previously acquired cache. Batch/ownership/range/error contracts are recorded
above and in browser_views.hpp. This is correctness/lifetime evidence, not a
latency or rendering benchmark. Normal workbench catalogue joins, complete
search/sort, object-state/rules-generation correlation, prepared-route graphical
parity, GPU/Windows and the remaining editing gates remain open.

<a id="legacy-complete-requested-catalogue-acquisition--contract-2026-11-03"></a>

### Complete requested-catalogue acquisition — contract (2026-11-03)

**Tier 1 within Tier 2 / frame:** normal Feats/Spells search and alphabetical sort
need their whole shared catalogue before publishing a list. BrowserViews now
transfers selected pages but consumers would otherwise each implement demand,
missing-page traversal, receipt/install/close and cancellation. Add one connection
acquisition controller using those existing transitions. Object-state joins and
widget publication remain the next boundary; no local rules fallback.

**Patterns / data / platform:** browser_sheet.cpp and browser_inventory.cpp use
explicit begin/advance/cancel on the client owner thread with bounded leases and
session-directory identity. BrowserViews owns transfer state and RuleCatalogueCache
owns indexed page slots and acquired counts. Reuse them. Input is a live installed
manifest request and 1..16 unique catalogue IDs selected from it. Each catalogue
has 0..65,536 records in canonical 128-row pages, including one empty page; the
loaded NWN fixture has 1,072 feat and 834 spell rows. Ordinary demand repeats the
same catalogue across objects. IDs, metadata and values stay stable within their
manifest/generation; session replacement and metadata invalidation terminate the
demand. Unknown, duplicate, wrong-audience IDs or stale sessions reject explicitly.

**Cost / batch constraint:** retain only <=16 IDs, session/manifest identity and
linear traversal indices; records remain in the existing <=16 MiB connection
cache. A traversal visits each requested page once and reads its presence in O(1).
Ready frames inspect <=16 completion counters and the live manifest. No cache copy,
VM/object/resource access, network wait or per-frame scan of catalogue rows.
A canonical page and an aggregate reply may each occupy the full 1 MiB allowance;
metadata currently has no per-page byte sizes. Therefore use the existing plural
page request with count=1 as a bound-driven degenerate batch, not a separate single
resource protocol. Cost: one request/receipt/application/close exchange per missing
page (nine for the fixture's complete Feat catalogue), once per connection. No
latency improvement is claimed. Page-size advertisement or another proven means
of packing multiple pages is an open measurement/design item before claiming
wide-area catalogue acquisition performance; do not guess text sizes or retry
failed oversized batches blindly.

**Transform / interfaces / ownership:** add browser_catalogues.hpp/.cpp to the
client core; expose begin/advance/cancel plus a complete-only cache accessor.
Begin validates the whole ID batch before cancelling its prior page request.
Advance waits for shared transfer/control capacity, skips installed pages, opens
the next missing page, installs only a completed validated reply, waits for the
application acknowledgment and closes that page interest. Then continue traversal.
Declare ready only after all selected catalogues are complete and the last page
interest closes. Cancellation/failure retains already acquired pages and the
connection manifest. An old session must never close a same-numbered request in
a replacement connection. Failed cleanup requires connection reset; ordinary
failure is terminal until explicit begin. Metadata replacement invalidates ready
consumers before the next draw. Borrowed cache references end at controller/view
mutation; owned page reads use the existing batch API.

**Simplification / done:** cache presence needs one bounds-checked indexed query;
reuse existing complete counters rather than another missing-page vector or row
store. Add headless wire-driven tests for complete multicolumn acquisition,
partial-cache reuse, multiple/empty catalogues, frame idempotence, capacity waits,
invalid inputs, cancellation before acceptance, same-server reconnect, metadata
invalidation, leases and explicit failure cleanup. Exercise the controller with
real BrowserConnections as well. Compare outputs with fixture source pages; verify
builds/profile isolation and retain existing browser/GNS regressions. This closes
the acquisition prerequisite only; rules-generation/object-state correlation,
profile-owned consumer bindings, local-string resolution, full-list search/sort,
normal workbench integration and graphics/Windows acceptance remain required.

<a id="legacy-complete-requested-catalogue-acquisition--linux-evidence-2026-11-03"></a>

### Complete requested-catalogue acquisition — Linux evidence (2026-11-03)

BrowserCatalogues now accepts a bounded batch of catalogue IDs from a live
manifest and drives the existing BrowserViews page lifecycle to completion.
It stores no record copies. A direct bounds-checked cache-presence query lets
its linear cursor skip cached holes; empty catalogues still require their one
canonical page. Consumers receive a cache borrow only when every requested
catalogue is complete and the final page interest has closed. Already acquired
demands complete without another request even when unrelated controls are queued.

Cancellation retains acquired pages and the shared manifest. A stale manifest
or session invalidates the complete accessor immediately, before advance runs.
Old-session cleanup cannot close reused request IDs in a replacement connection.
Capacity/receipt/application/close waits have leases; failures are terminal until
explicit begin, and failed cleanup reports reset_required. A page closed before
installation cannot be mistaken for successful acquisition. Context diagnostics
identify world, rules generation, manifest, page request and traversal cursor.

Linux verification: **118 tests passed**: 81 browser/controller/protocol tests
(including six new acquisition cases), six receiver-cache regressions and 31
actual GNS view/catalogue tests. Complete fixture reads match every integer,
float, bool and string buffer, including fixed-array cells and the final partial
page. Tests cover two requested catalogues including an empty one, cached gaps,
repeat demands, queued unrelated controls, invalid replacements, cancellation
before acceptance, lease failure, generation invalidation, session replacement
and queue-full cleanup. The GNS test now advances two BrowserCatalogues owners
through all three pages of the 300-row selected catalogue, leaves unrelated
catalogues unacquired, checks the final records and proves a repeat demand issues
no requests. Prior independent cancellation, generation refresh and disconnect
checks remain intact.

The client, server and relevant test targets build at -j2. The first focused run
caught a test fixture supplying a sequence older than its already cached middle
page; rejection was correct, and the fixture now preserves the actual monotonic
sequence contract. Final browser/cache/GNS runs are clean. Evidence:
`tmp/server-client-verification/catalogue-acquisition-{browser,cache,gns}.{log,xml}`
and `catalogue-acquisition-build-final.log`. Tests ran after fixture-producing
builds; GNS used permitted loopback access. Profile-boundary, formatting, diff
and retained-history checks pass.

**Simplification / final self-check:** cached demand no longer waits for unrelated
network capacity; page presence and completion use existing index/counter data.
No duplicate record store, worker, UI, local rule execution or automatic retry.
The controller adds a bounded ID list and cursor/session state; the one-page
request cost and unresolved multi-page packing decision remain explicit above.
This checkpoint proves acquisition correctness and lifecycle, not WAN latency,
normal workbench activation or graphical/GPU/Windows parity. The next required
work remains profile-owned consumer bindings and the exact rules-generation join
with selected-object state, followed by existing Feats/Spells presentation.

<a id="legacy-object-statecatalogue-generation-correlation--contract-2026-11-03"></a>

### Object-state/catalogue generation correlation — contract (2026-11-03)

**Tier 1 within Tier 2 / frame:** a live schema generation proves field layout,
not which shared rules were active when object state was captured. Before Feats
can join assigned IDs with a catalogue, carry an explicit catalogue-generation
stamp through server capture, wire receipt and owned client reads. A mismatch
must fail before widget publication. This is a common propset boundary; no
Feat/Spell-specific payload, capability or core policy.

**Patterns / real data / cost:** PropsetBaseline owns <=128 selected field pages
with primitive buffers (<=16 owners, <=128 values/page and <=1 MiB per batch).
ViewAuthority owns immutable RuleCatalogues separately from PropsetBindings;
subscriptions already preserve accepted identities and expire on replacement.
PropsetReplica copies/subselects these baselines; BrowserViews correlates receipt
with the accepted interest and live native/schema parents. Reuse those paths.
Actual NWN Feats need integer catalogue keys plus assigned integer IDs; the
existing generic fixture has charge/history values suitable for an independent
profile regression. Common rules stay fixed across many object edits; volatile
object sequence and schema generation retain their existing independent meaning.
Linux/GNS owner-thread capture permits reading the rules generation atomically
with snapshot publication. Cost: eight uncompressed bytes per baseline and
baseline-interest message, one u64 per owned baseline, O(1) subscription-generation comparison;
owned joined reads retain the existing bounded field/value copying cost.

**Transform / version contract:** add catalogue_generation to PropsetBaseline
(default zero: no authoritative catalogue association). RNPB v2 inserts the u64
after source_sequence; v1 is rejected explicitly so peers must update together.
RNWV baseline envelopes keep their versioned inner payload. RNVI baseline v12
adds the same u64 after manifest_subscription; propset manifests stay v7, other
families unchanged. Open zero requests current state; nonzero requires that exact
current rules generation before capture. Replies/controls preserve the accepted
stamp. Host capture stamps from its matching-world catalogue store; zero remains
valid when no store is registered. A changed/removed rules generation invalidates
baseline interests, including receiving transfers, without changing the schema
manifest. Metadata presence alone grants no catalogue or object values.

**Client / batch ownership:** BrowserViews optionally requests the known rules
generation, verifies acceptance and received stamp, and preserves it in existing
owned reads. PropsetReplica duplicate checks and subset reads preserve it too.
Add a bounded joined-read adapter: a ready BrowserCatalogues demand (its live
manifest and 1..16 unique complete catalogue IDs) plus one selected propset batch
(<=16 owners/128 field pages) -> owned baseline. Require nonzero matching
world/rules generation and stage the whole <=1 MiB batch before publication.
The connection has one baseline slot, so an additional batch of request IDs would
be unusable generality; the existing owner/field batch is sufficient. No records
are copied from the catalogue. This validates provenance/completeness, not profile-specific
key interpretation; unknown keys and field bindings remain widget-adapter work.

**Implementation / simplification / done:** extend existing baseline/protocol,
subscription, replica and BrowserViews files; reuse accepted.catalogue_generation
rather than another context/token or extra catalogue parent subscription. One
stamp per batch replaces per-field rule references. Keep the shared cache
independent of object sequence. Test binary version/offset/truncation validation,
accepted/payload mismatch, optional exact-generation requests, preservation in
owned/subset reads, invalidation while receiving and after installation, atomic
mixed-generation join failure, incomplete caches, independent schema generations,
and real GNS capture/refresh. Compare baseline values before/after stamping and
retain prior protocol/browser/native/GNS checks. Profile boundary and existing UI
remain intact. Normal workbench bindings, full-list publication, dynamic spell
results and graphical/platform acceptance remain subsequent required work.

<a id="legacy-object-statecatalogue-generation-correlation--linux-evidence-2026-11-03"></a>

### Object-state/catalogue generation correlation — Linux evidence (2026-11-03)

Implemented the preceding contract through the existing capture, subscription,
codec, replica and BrowserViews paths. A baseline's schema generation, object
sequence and rules generation remain independent. Exact nonzero rules requests
reject before capture when stale; zero accepts the host's current generation.
Changing or removing the catalogue store invalidates receiving and live baselines
without discarding the field-layout manifest. No rules are copied into objects.

The client verifies the accepted stamp against receipt and owned reads. The
complete-catalogue read adapter stages the selected owner/field batch and
publishes only when its world and nonzero rules generation match the current
complete demand. Missing, incomplete, zero-stamped, mismatched and invalidated
inputs leave the caller's owned output untouched. This checks provenance; it does
not interpret record keys or implement a workbench binding. Diagnostics preserve
error_context and include the received and expected generations.

Verification after two-job builds, with no tests running during fixture copying:

| Coverage | Result |
| --- | --- |
| Full workspace/view protocol, replica and catalogue-cache target | 147 passed |
| Native propset capture/admission, catalogue and existing view/module subscriptions | 86 passed |
| Browser protocol, existing view reception and complete catalogue acquisition | 83 passed |
| Existing and new two-client GNS view/catalogue lifecycle tests | 32 passed |

The wire tests assert RNPB v2 and RNVI baseline v12, exact offsets, rejection of
actual old layouts and malformed/truncated packets, and atomic failure. The
representative baseline is now 223 bytes versus its previous 215; a maximum
128-selection baseline interest is 3,158 bytes versus 3,150. These are codec
sizes before compression, not measured bandwidth or latency improvements.
Native tests cover rule replacement/removal and exact-generation rejection.
The actual GNS test pauses one client during transfer while another installs;
both receive invalidation on rule replacement, retain schema metadata, reject
old-generation requests and acquire new stamped values. The requested object
values remain identical. Client tests also use different schema/rules generations,
refuse partial/stale joins and verify useful mismatch diagnostics.

Evidence: `tmp/server-client-verification/rule-state-join-{protocol,native,browser,gns}.{log,xml}`;
build logs `rule-state-join-build.log`, `rule-state-join-final-build.log` and
`rule-state-join-final-incremental-build.log`. Linux client and server binaries
build. GNS checks used approved loopback-capable execution. Formatting, diff and
profile-boundary checks pass; the retained historical suffix remains unchanged.

Simplification/final self-check: one u64 per existing owner/field batch replaces
per-field rule references; reuse accepted-interest identity, the shared cache
and the existing propset copy path. No extra request collection, record store,
subscription phase or profile-specific protocol is added. Preserve an existing
contextual failure directly instead of throwing and catching it again. Borrowed
cache access ends within the owner-thread call; published values are owned.
The bounded contracts and explicit rejection behavior remain as designed.

Next: profile-declared workbench bindings and key interpretation, complete-list
publication/search/sort, remaining server-derived dynamic results and normal
application dispatch. Prepared-route graphical/GPU/Windows verification remains
open. This checkpoint does not enable editing or complete the overall plan.

<a id="legacy-profile-declared-feats-catalogue-consumer--implementation-contract-2026-11-03"></a>

### Profile-declared Feats catalogue consumer — implementation contract (2026-11-03)

**Tier 1 within Tier 2 / frame:** consume complete shared definitions and selected
object assignment pages in the existing Feats presentation. The UI package names
the view/catalogue/label column; common server code never recognizes these names.
This checkpoint supplies the declaration, complete-data adapter and read-only
widget protection. The request driver, selection lifecycle and normal application
activation remain required; incomplete data must not become a partial list.

**Patterns / actual data / ownership:** workbench_information.cpp loads installed
UI declarations; BrowserCatalogues owns a complete acquired cache; propset
baselines carry world/schema/sequence/rules provenance. Reuse all three. The
existing smalls_creature_feats.cpp joins sorted integer assignments with loaded
FeatEditorRow{id,name_strref}, resolves installed TLK strings and sorts/filters
names. The verified fixture has 1,072 catalogue rows across nine pages; source
keys are not positions. Assigned IDs vary per selected creature while the rules
remain immutable for their generation. Linux owner-thread execution, bounded
page copying and installed dependency strings constrain this consumer. No native
object lookup or client rule execution is needed for received data.

**Contract / transform:** add an installed __toolset_catalogue_bindings_v1 hook
with zero or one Feats binding: surface, view, catalogue and label_strref strings
(1..256 UTF-8 bytes without NUL). Resolve against validated server manifests:
exact language-independent catalogue, toolset audience, first integer key column,
explicit integer scalar label column, and exactly one toolset integer-array
member in the named object view. A profile without this widget declares an empty
binding list. Add the assigned-array view to the NWN profile declaration.

The complete-data adapter takes the binding, live schema/cache, one selected
Creature identity and ordered received baseline batches. One selected widget is
a UI singleton; input records, field pages and values remain batches. Up to 512
baseline batches cover the existing 65,536-value array limit without truncation;
each baseline retains the existing 128-field/128-values-per-page limits. Require
identical world/schema/sequence/rules generation, exact owner/field, present pages,
contiguous coverage from zero to the declared total, and no unrelated values.
Reject missing/overlapping pages, mixed totals/generations, negative or duplicate
assigned IDs and assignments absent from the complete catalogue. The Feats widget
requires nonnegative signed-int keys; this does not change generic signed wire
keys. Output changes only after the whole list succeeds.

Reuse one UI presentation transform for local and received definitions, preserving
TLK resolution, fallback labels, ASCII case-insensitive search, name/key tie-break
sorting and total assigned count. Bound rows to 65,536 and owned row/text storage
to 16 MiB; oversize input fails with actual counts/budget context. Received rows
are explicitly read-only, cannot trigger native refresh/commands and must match
the full selected handle. Caller remains responsible for connection/selection
lifetime and publishing before applied. No markup arrives over the network.

**Implementation / cost / simplification:** add workbench_catalogues.hpp/.cpp in
the existing client core and creature_feat_presentation.cpp beside the existing
UI adapter. Extend the UI snapshot and installed profile/UI declarations; retain
the native adapter while normal dispatch is gated. Cache pages copy through the
existing bounded reader; scratch is one page plus <=65,536 definitions and keys.
Projection/join costs O(N log N + A log A), sorting displayed rows O(N log N),
and owned output <=16 MiB. This is a cost model, not a measured speed claim.
No extra wire kind, executable download, field-schema registry, generic join
language or persistent UI catalogue cache. A single declared array member removes
redundant schema/field names from the binding. Reuse existing contextual errors.

**Done / verification:** test shipped and unrelated declarations, renamed fields,
empty/malformed manifests, >128 catalogue/assignment rows, incomplete and stale
input, unknown keys, complete-list search/sort, output preservation and ownership.
Compare every loaded-profile row and assignment with the old local-loading fixture,
including filtered output and fallback/custom strings. Verify read-only command
admission and native-refresh isolation in the existing headless widget harness.
Build at -j2, tests after builds, profile boundary/format/diff/historical checks.
Network orchestration and graphical/GPU/Windows acceptance remain explicit next
work; this adapter alone is not application acceptance or overall completion.

<a id="legacy-profile-declared-feats-catalogue-consumer--linux-evidence-2026-11-03"></a>

### Profile-declared Feats catalogue consumer — Linux evidence (2026-11-03)

The installed UI now declares its view, catalogue and string-reference label
column. The NWN profile exports its assigned-ID array through the existing raw
propset contract. Another UI can use unrelated view/catalogue/field names or omit
the widget with an empty declaration. Metadata resolution checks shape/audience
and uses current manifest indices; no NWN name enters common server code.

The complete-data adapter rejects partial catalogues/assignments, changed worlds,
schema/rules/object sequences, wrong owners, overlapping/missing pages, inconsistent
totals, negative/duplicate assignments and keys absent from the complete catalogue.
Sparse keys and unsorted source records are joined by ID, not physical position.
A present empty list is distinguished from absent data. Previous output survives
failure. One shared presentation transform serves local and received definitions,
using installed strings and the existing fallback/search/sort semantics. The
received snapshot owns its values and is explicitly read-only. Native refresh
cannot replace it, full-handle mismatches do not render it, and both newly captured
and previously captured mutation commands are rejected before local execution.
The existing list exposes its read-only state through its tooltip.

| Coverage | Result |
| --- | --- |
| Complete-data consumer, declarations, local Feats and existing creature workbench checks | 21 passed |
| Native propset/catalogue and view/module subscription regressions | 86 passed |
| Independent-client GNS view/catalogue regressions | 32 passed |
| Actual-server startup and advertisement checks | 4 passed |

The loaded fixture produces **1,072 catalogue rows** and **one assignment page**.
Every published ID, name and assigned flag equals the local-loading presentation,
including filtered output after destroying the client-side Creature. Separate
260-row fixtures exercise three assignment/catalogue pages, sparse reversed keys,
complete-list filtering, atomic rejection and empty lists. Installed custom-TLK
strings and fallback labels retain owned text after the source is released.
Headless RmlUI tests render received rows after native-object destruction, reject
stale handles/commands and preserve mutation/undo counters. This is not graphical
or normal-application acceptance. No latency/throughput improvement is claimed.

Linux client/server and relevant test targets build at -j2; tests ran after builds.
The first compile exposed a missing relative UI-header include, and the first
synthetic tests used an invalid dynamic-array extent. Both are corrected; final
builds and tests pass. Evidence:
`tmp/server-client-verification/workbench-catalogues-{ui,native,gns,host}.{log,xml}`;
`workbench-catalogues-{build,build-recheck,final-build}.log`. GNS/host tests used
approved loopback execution. Formatting, profile-boundary and diff checks pass;
the retained historical suffix is unchanged.

Simplification/final self-check: declarations select the sole integer-array member
of a named view instead of duplicating field/schema names. Reuse frozen cache
reads, propset validation, installed strings and one presentation transform; no
wire message, field registry, downloaded executable, extra UI or renderer is
added. Page scratch stays bounded by the existing copier. The <=16-MiB row/text
output budget is checked before publication, including retained capacities;
this is not a process-RSS bound. Access is by indices and owned batches; Runtime
borrows occur only while reading installed declarations or the retained native
adapter. Bounds and failure behavior are explicit as specified above.

Next implement the request driver and selection lifecycle using the existing
catalogue/propset controllers: collect every assignment page at the same source
sequence/rules generation, publish before applied, retain the final live interest,
and release owned rows on cancellation/invalidation/reconnect. Publication must
invalidate virtual-list rendering even when row count is unchanged, and cleanup
must not clear a newer consumer's rows. Recompute filtered rows on query/source
changes, not each draw. Normal dispatch, the remaining dynamic consumers,
prepared-route graphical/GPU/Windows checks and assets-only startup remain open.

<a id="legacy-client-installation-boundary--user-clarification-2026-11-03"></a>

### Client installation boundary — user clarification (2026-11-03)

The intended connected-client dependency is the client software plus rendering,
audio and text assets: models, textures, animation/tileset support, sounds and
required TLK strings. Rules definitions and authoritative object/derived state
come from the server. Module-owned assets retain the existing on-demand transfer
path; installed base-game/HAK assets are not redundantly downloaded.

This is not yet proven for the running application. The normal legacy workbench
route still uses local rule readers, and client startup/UI imports/profile-owned
startup-resource hooks must be audited for required rule initialization. Migrating
a widget is not evidence that startup can omit local rule execution. Complete the
remaining consumers, then verify a connected-client fixture with local rule-data
access disabled while required asset/string access remains available. Distinguish
an asset dependency from a file-format name; do not delete renderer support data
just because it uses a table format. Any substantial core initialization change
still needs its own completed design under this plan's existing boundary.

<a id="legacy-live-feats-request-lifecycle--implementation-contract-2026-11-03"></a>

### Live Feats request lifecycle — implementation contract (2026-11-03)

**Tier 1 within Tier 2 / frame:** connect the complete-data Feats adapter to the
existing prepared area selection and BrowserViews lifecycle. No normal dispatch
switch until the remaining workbench consumers are migrated. Failure displays a
contextual diagnostic and releases this consumer; no local-rule fallback.

**Patterns & Conventions Found:** `browser_inventory.cpp:17` correlates session,
selection and widget revision; `browser_catalogues.cpp:131` acquires shared pages
without retaining records; `browser_views.cpp:851` opens selected propset batches;
`workbench_catalogues.cpp:138` validates the complete join. Reuse those APIs and
existing contextual errors. Inventory/Sheet controllers cannot collect a paged
raw assignment array, so add one selected-widget controller, not another codec.

**Data / platform / cost:** Linux C++ owner-thread event loop, bounded GNS control
queues and one active propset slot. The measured profile has 1,072 catalogue rows
and one assignment page; there is no observed population distribution beyond
that fixture. Shared records stay stable per rules generation; selected object,
query and subscriptions change independently. Limits remain 65,536 assignments,
128 integers/page and 16 page selections/request. Request the first page to learn
the total, then batches of up to 16 remaining pages. At most 33 baseline receipts
cover the maximum list. Retain only this selected object's bounded assignments
and existing shared cache; no full native object graph or module download.
Installed frames check identities without copying rows. Filtering recomputes the
existing bounded projection only when the query changes, at its documented
O(N log N + A log A) cost. No measured latency/FPS improvement is claimed.

**Architecture Decision / Component Design:** add `browser_feats.hpp/.cpp` beside
the existing widget controllers. One selected widget is a true UI singleton;
records and field acquisition use batch APIs. Begin preflights both live manifests,
profile-declared binding and current external Creature selection, then cancels the
old demand and publishes a read-only loading placeholder. Advance acquires shared
catalogue pages, then contiguous assignment pages at the exact area source
sequence/schema/rules generation. Intermediate owned staging precedes applied;
close intermediate interests before reusing the sole slot. Publish the complete
widget before applying the last receipt and retain that final interest. A missing,
absent, stale, malformed, timed-out or rejected page fails without partial rows.
Consumers are cleared before close; queue failure requires connection reset.

Selection/session/manifest changes invalidate the whole demand. A widget revision
prevents old cleanup clearing newer rows even for the same ObjectHandle. Borrowed
viewer/manifest/DOM references last one synchronous call; persistent state uses
owned values, integer indices and full server identities required by the protocol.
Hot installed checks scan the fixed 20 view slots with predictable phase checks;
no pointer graph or local object lookup. The controller reads the current query
and republishes only on change, invalidating virtual rendering even at equal row
counts. Empty assignments still require the server's present zero-length page.

**Implementation Map / Build Sequence:** (1) add explicit widget publication and
revision tracking in creature_workbench_view; (2) implement begin/advance/cancel
using BrowserCatalogues, open/build/install/close BrowserViews and the existing
complete-data adapter; (3) register sources in client/test CMake and add encoded
receipt lifecycle tests, plus existing RmlUI publication regression coverage;
(4) build at -j2, then run focused and related tests and profile/history checks.

**Simplification / done:** cache catalogue records once per generation; reuse the
batch projection and existing wire/transfer machinery. No new schema or generic
join framework. Queries cause no network request, idle installed frames no rebuild.
Prove multi-page and present-empty completion, equal-count query publication,
read-only loading/results, switch/cancel/reconnect safety, stale generations,
interrupted/rejected/invalid replies, capacity leases and cleanup queue failure.
Normal application routing, real-network/graphical/GPU/Windows and assets-only
startup remain separate gates. This controller alone cannot establish them.

<a id="legacy-live-feats-request-lifecycle--linux-evidence-2026-11-03"></a>

### Live Feats request lifecycle — Linux evidence (2026-11-03)

The prepared-path controller now preflights the installed declarations and live
manifests, selects the server-owned Creature and publishes the existing read-only
loading placeholder. It acquires the selected shared catalogue through
BrowserCatalogues, then collects contiguous assignments through the existing
propset batch path at the exact area sequence/schema/rules generation. Intermediate
receipts live in owned staging before applied; the complete widget publishes
before the final applied message. Only the final assignment interest remains live.

The controller reuses complete catalogue pages across object selections, filters
only on query change, and performs no row rebuild or network request during
unchanged installed frames. Explicit widget revisions protect newer rows from
old cleanup and invalidate virtual-list rendering even when row count is equal.
Selection/tab, schema/rule invalidation, rejected/malformed data and leases release
owned staging/rows. Reconnect cleanup never closes reused request IDs in another
session. Cleanup queue failure reports reset_required after releasing consumers.
No local Creature lookup or rule execution is added to this path.

Verification is **147 passing checks** on Linux:

| Coverage | Result |
| --- | --- |
| New selected Feats lifecycle, encoded transfers and boundary cases | 17 passed |
| Existing Feats adapter/local parity, widget/RmlUI, Inventory and Sheet regressions | 50 passed |
| BrowserViews, shared catalogue receipt/cache and acquisition regressions | 80 passed |

The 260-row fixture acquires three shared catalogue pages and two assignment
batches, without exposing partial rows. Changing owners acquires only the two
new assignment batches; query changes acquire nothing. The maximum-size fixture
acquires **512 catalogue pages and 33 assignment batches**, publishing all
**65,536 assignments/rows**. Empty catalogues still acquire a present zero-length
assignment page. All these fixtures use unrelated profile identifiers. The existing
loaded-profile comparison still passes for all 1,072 Feats rows, and RmlUI replaces
same-count content after destroying the local Creature. These counts are observed
contract results, not latency/throughput claims.

Final client/server and test builds pass at -j2 with no new warnings. Tests ran
after builds. The initial test compile exposed a malformed nested initializer;
the first test run exposed fixtures attempting to replace immutable metadata
within a generation. Both fixture issues are corrected. Review also fixed repeated
cleanup retaining a request after its close was queued; replacement while that
close is pending is now covered. Evidence:
`tmp/server-client-verification/browser-feats-final-ui.{log,xml}`,
`browser-feats-browser.{log,xml}`, `browser-feats-final-build.log` and
`browser-feats-audit.log`. Initial build/test logs are retained alongside them.
Formatting, diff and profile-boundary checks pass; all 129 registered commands
remain in the reviewed audit ledger. The historical requirements suffix remains
byte-identical to the read-only checkpoint.

Simplification/final self-check: one widget lifecycle over the existing batch
APIs, no new wire kind or local replica, no extra catalogue record store and no
normal-frame projection. Limits derive from the existing page/array contracts;
unknown keys and stale data reject, never truncate or fall back. Query changes
reuse the existing complete-data projection and its memory limit. Owned baseline
batches contain at most 65,536 integers plus 512 field rows and batch metadata;
rendered rows remain subject to the existing 16-MiB row/text cap. This is not an
RSS bound. References remain scoped to synchronous calls and server handles retain
protocol identity. Error diagnostics capture context before stack unwinding.

**Next gate:** migrate the remaining dynamic workbench consumers, beginning with
the actual Spells/filter data requirements, and connect the prepared scene and
consumer lifecycles to normal application dispatch. No graphical/GPU/Windows or
real-GNS run was performed for this controller; encoded-receiver tests do not
replace those gates. Assets-only startup and the larger editing/history plan
remain incomplete. No editing is enabled by this checkpoint.

<a id="legacy-typed-object-information-records--design-and-producer-contract-2026-11-03"></a>

### Typed object information records — design and producer contract (2026-11-03)

**Tier 2 continuation / frame:** migrate the remaining Spells consumer without
moving rule execution back into the client. Unlike Feats, its current rows depend
on the selected creature's casting classes, metamagic eligibility, class spell
policy and native ability loadout. Static spell-name records alone cannot supply
known state, adjusted tier or memorized uses. Do not flatten this into display
strings, send the entire native loadout, or create mutable propsets for a temporary
query result. Plan B is a contextual unavailable-state diagnostic.

**Patterns & Conventions Found:** `nwn1/creature.smalls:2276,2295,2314` already
produces class choices, modifier choices and resolved selected spell rows;
`smalls_creature_spells.cpp:216` consumes all three and sorts/filters locally.
`profile_displays.cpp:200,525` provides selected-profile declarations, rooted batch
execution, live-owner checks and atomic outputs. `record_snapshot.cpp:143` copies
flat typed records with page, text and storage limits. Existing named information
and shared catalogue paths supply scope, admission, versioned paced transfer and
rules-generation barriers. Reuse these, not a spell-specific network contract.

**Architecture Decision:** named information may expose typed record results with
profile-declared integer selection parameters. Static spell IDs/name references
remain in the shared generation cache; object results carry IDs and derived
level/uses/known data. Small class/modifier choice lists carry their existing
name references and class memorization flag. These are object-dependent choices,
not complete shared catalogues. The existing client widget interprets its installed
binding; no GUI markup or executable profile code is downloaded.

**Data / actual source:** existing fixtures are wizard_pm, sorcrdd and pl_agent_001;
the current tests cover prepared/spontaneous casters and no caster. The resolved
catalogue's row counts and per-choice distribution will be measured in this step,
not guessed from raw 2DA row counts. Common use inspects one selected class/modifier
pair. Choices change with character state; resolved rows change with that state,
rules generation and selection. Local text/level filters need no server evaluation.
Linux owner-thread execution and synchronous VM calls remain the platform;
network transfer continues asynchronously after owned capture. No new threads.

**Component Design / batch contracts:** add optional `information_records()`
declarations returning `core.replication.Records`: name, source, selected fields,
audience and ordered parameter names. At most 16 declarations, 64 flat fields and
0..2 distinct integer parameters (the observed consumer needs zero or two).
Names are 1..256 UTF-8 bytes without NUL, declarations fit 1 MiB. Source functions
are declared functions in the selected profile, with exactly
`(array!(object), array!(array!(int))) -> array!(array!(Record))`.
No string-to-arbitrary-function request path is exposed to clients. The outer
arrays are aligned batches; each source returns one complete record array per
selected owner/argument tuple, at most 65,536 records each. Source functions are
read-only projections; derived-cache refresh is permitted, authored writes are not.

The native declaration reader validates all signatures and selected field shapes
without executing providers. Metadata owns its names/columns and native field
indices; those indices and compiled function pointers never cross the network.
The source reader accepts <=16 distinct (full ObjectHandle, declared view, single
audience, exact argument vector) selections. It validates all owners, names,
audiences and argument counts before any provider runs, partitions by provider,
and invokes each provider once per batch. Signed integer argument meanings and
valid values belong to the profile; NWN rejects unoffered class/modifier IDs.
No silent coercion or defaulting on the server. The client chooses initial values
from received choices, retaining the existing UI behavior.

Both source-reader outputs publish atomically: input-ordered owned declarations
and rooted source Values. Only the caller's active same-Runtime ScopedRoots keeps
VM sources alive through immediate capture. Array/provider borrows last one call;
results must be copied through the existing record page path before ending roots.
No borrowed native object, VM storage or provider pointer escapes. Batch partition
indices address contiguous arrays; reflected VM heap references are unavoidable
at this existing VM boundary and are not used as a persistent hot-path layout.
Missing hooks return empty declarations; nonempty requests against them reject.
Stale handles, unknown fields, malformed types/results, excess counts and profile
errors fail the entire batch with context captured before unwinding.

**Subsequent transport/UI contract:** advertise these named typed views and their
parameter shape through the information metadata, use existing scope/read grants
and interest/transfer lifecycle, and stamp the captured object source sequence and
rules generation. Freeze a selected result once per interest, then serve bounded
pages; do not recompute the full source for each page. Extend existing typed record
codecs/validation and budgets without a Feats/Spells capability or schema registry.
Close/invalidate results on owner, scope, selection, schema or rules changes. Client
joins complete selected rows with the current shared spell catalogue and publishes
the existing read-only widget before applied; search/level filtering stays local.
A changed class/modifier is an explicit replacement demand. The precise wire
layout, frozen-result budget and admission extension require their own completed
implementation contract before changing the protocol; no transport acceptance is
implied by this producer prerequisite.

**Implementation Map / Build Sequence:** (1) expose bounded batch record-schema
description from record_snapshot using its existing field validator; (2) add
profile_records.hpp types and Runtime declaration/source methods in
profile_displays, with optional-hook signature validation in runtime.cpp;
(3) add core declaration vocabulary and batch NWN providers wrapping existing
rule functions, omitting spell name references from per-object rows; (4) test
unrelated/absent profiles, malformed declarations, preflight before invocation,
multiple owners/selectors, roots/GC, output preservation and loaded-profile parity.
Run relevant native and client regressions after -j2 builds. No tests during builds.

**Cost / simplification / done:** metadata description is linear in selected
fields, without constructing dummy VM arrays. Request grouping uses <=16 indices;
provider work is bounded by the existing per-call instruction budget and <=16
groups. Profile code still pays its actual catalogue/loadout scan; no speedup is
claimed. The native result copy remains <=128 rows/page and <=1 MiB per batch;
VM output allocation is separately bounded by row count and execution budget,
not a claimed RSS cap. Shared labels are acquired once per generation. Do not add
arbitrary query expressions, executable downloads, stored VM references, new
threading, or speculative selector types. Success means exact typed parity for
representative creatures/choices, atomic rejection and owned capture surviving VM
teardown. Normal dispatch, transport, read-only widget integration and assets-only
startup remain open and must not be claimed from this producer test.

<a id="legacy-typed-object-information-records--linux-producer-evidence-2026-11-03"></a>

### Typed object information records — Linux producer evidence (2026-11-03)

Implemented the preceding declaration/source contract in the existing Runtime
profile boundary and record copier. Schema description uses the same flat-field
validator as page capture and allocates no VM records. The optional declarations
and selected sources own their metadata; only immediate capture borrows rooted VM
arrays. Complete request preflight precedes provider execution, shared providers
receive one aligned batch and results retain input order. NWN's three providers
reuse its existing class, modifier and selected spell-row functions. Their names
and selection policy stay in `scripts/nwn1`; the common boundary has no spell or
class policy. Missing/empty hooks export nothing.

**Verified:** `rollnw_workspace_targets_test`, `rollnw_test`,
`rollnw_browser_test`, `rollnw_workspace_transport_test`, `rollnw-client` and
`rollnw-server` build with `-j2`. The initial compile required an explicit
ObjectHandle reset in a test. The first native run also exposed an untyped nested
array literal in the alternate-profile fixture; an explicit `array!(Row)` fixed
its generic inference. Final results are **113 native, 43 client and 4 actual-host
startup checks passed (160 total)**. The native selection covers all ProfileDisplays,
ProfileCatalogueNwn, RecordSnapshots, Propset and RuleCatalogueStorage cases;
client checks cover the Spells, Feats, shared catalogue, workbench and selected
Feats lifecycle suites. Actual-host checks exercise startup, recovery ordering,
browsing without editor metadata and invalid-store refusal; they do not exercise
record delivery, which has not been added to the network path.

New checks cover declaration validation without executing providers, an unrelated
profile, absent/empty hooks, malformed signatures/declarations, all-request
preflight, shared-provider batching, stale owners and denied audiences, wrong
result counts/oversized sources, preservation of prior outputs, GC between source
production and capture, and copied records surviving Runtime shutdown. Loaded
NWN parity checks exercise every offered fixture class/modifier combination,
including class flags and localized choice labels, and reject unoffered IDs.

| Fixture | Classes | Modifier choices | Selected combinations | Copied spell rows across combinations | Primitive value bytes |
|---|---:|---:|---:|---:|---:|
| `wizard_pm.utc` | 1 | 5 | 5 | 780 | 10,140 |
| `sorcrdd.utc` | 1 | 2 | 2 | 298 | 3,874 |
| `pl_agent_001.utc.json` | 0 | 1 | 0 | 0 | 0 |

These are measured copied integer/bool bytes for all tested selections, excluding
choice rows, schema, framing, allocation capacity and compression. They are not
network-transfer sizes, runtime memory bounds or latency improvements. The result
fields are spell ID, level, uses and known state; spell labels remain shared data.
Logs/XML are under `tmp/server-client-verification/profile-records-{native,ui,host}`;
build logs use `profile-records-build*`. Formatting, `git diff --check`, the
common-profile boundary guard and the **129-command** coverage ledger pass.
The retained historical requirements remain byte-identical to `04f0ccdee`.

**Simplification / self-check:** no new schema registry, capability bit, worker,
UI, mutable propset or copied rule evaluator. Schema validation shares the existing
copier; grouping uses at most 16 indices and only the existing VM boundary borrows
heap references. Source evaluation has the existing instruction budget and row
limit; a strict VM allocation/RSS budget has not been proven. The source arrays
are temporary and must not be kept as live server interests.

**Next gate:** complete the concrete metadata/wire, frozen-result budget and
admission contract, then carry selected typed records through the existing
information interest/transfer lifecycle and bind the existing Spells view.
Normal application dispatch, independent real-network clients, graphical/GPU/
Windows acceptance and assets-only startup remain open. No editing is enabled,
and this producer checkpoint does not complete the broader server-client plan.

<a id="legacy-typed-information-delivery--wire-ownership-and-admission-contract-2026-11-03"></a>

### Typed information delivery — wire, ownership and admission contract (2026-11-03)

**Tier 2 continuation / frame:** carry the already verified selected-profile
record results through the existing information lifecycle. Input is <=16
owner/view/argument selections; output is complete typed data for the existing
consumer, with shared definitions acquired separately. The observed Spells
fixtures produce 780 rows across five choices and 298 across two; a selected
choice needs the complete list for local search/sort. Do not add feature enums,
GUI descriptions, downloaded code or a second transport. An unsupported or
oversized selection fails explicitly and preserves the prior usable view.

**Patterns & Conventions Found / architecture:** `PropsetManifest` already
advertises named information and audiences; its canonical digest fences grants.
`view_protocol.cpp` already encodes flat catalogue columns and bounded primitive
buffers, while `view_subscriptions.cpp` supplies scope, source sequence, parent
installation, revocation and transfer leases. `Runtime::profile_record_sources`
preflights batches and groups providers; `capture_record_pages` owns values.
Extend these contracts rather than duplicate their validation or routing.

**Metadata layout:** extend each `PropsetInformationView` with one optional
record description: audience u8 (0 absent, 1 game, 2 toolset, 3 shared), schema
name, ordered column descriptions, and ordered integer parameter names. Add RNPS
v4 only when records exist. Existing v1/v2/v3 encodings stay byte-identical. v4
uses the v3 layout, inserting record metadata after presentation_clients and
before field members: record_clients:u8; when nonzero, schema:string,
column_count:u32 plus existing catalogue columns (name/string, declared type/
string, element type/string, primitive:u8, fixed:u8, extent:u32), then parameter
count:u32 and parameter strings. Strings use existing length-prefixed UTF-8
without NUL. Field-free record views are valid; a view with neither fields nor
records rejects. <=16 record descriptions, <=64 columns each, <=2 distinct
parameters, 1..256-byte identifiers; existing 256-KiB wire/1-MiB owned manifest
limits remain. Columns need no integer key; ordering/uniqueness of data rows is
profile policy. No provider names, reflected field indices, VM pointers or local
TypeIDs cross this boundary. IDs remain sorted view position + 1 within the
manifest generation. Schema/parameter/audience changes participate in its digest.

**Selected data layout (following metadata integration):** use generic
`information_records` ViewKind 14 and RNVI v13, with the existing information and
propset permissions rather than another capability bit. Keep the common RNVI
prefix and scope convention, then source_sequence:u64, schema_generation:u64,
manifest_subscription:u64, catalogue_generation:u64, selection_count:u32. Each
selection is owner:u64, view_id:u32, client:u8, argument_count:u32 and signed i32
arguments. Opens have 1..16 distinct selections and exact generations; controls
carry no selections/source sequence and echo accepted identities. The first
version has integer parameters only; meanings and valid IDs belong to the profile.

RNWV kind 14 carries context, scope handle, schema generation, installed manifest
subscription, rules generation, and ordered complete results. Each result echoes
its selection, total:u32 and page_count:u32. Pages have four counted primitive
buffers using the existing record encodings (i32/f32/u8/string); schema comes from
the installed metadata. Page index is its position, with exactly 128 rows except
the final page; an empty result has one zero-row page. The receiver verifies
complete coverage, exact buffer lengths/types/finite values/boolean values,
resource-reference constraints, selection order and all correlation before
publication. <=65,536 rows/result and <=1 MiB wire/owned per response; batch codec
limits remain 16 responses/16 MiB. Exceeding either byte limit rejects; row bounds
are not a promise that every wide schema fits. No truncation or partial display.

**Ownership / simplification revision:** the earlier producer note proposed
serving frozen pages through separate page interests. The actual consumer needs
all rows of its selected result, and the existing paced transfer already chunks
payloads. Capture each source once, copy in <=128-row pages into one bounded
response and transfer it as one interest. This removes a retained per-peer query
store and a second page-request lifecycle. Server VM sources expire after capture;
only owned values/encoded transfer bytes survive. Existing transfer queues,
compression, install barriers, cancellation and leases pace/release the response.
Do not recompute providers for each chunk. The client publishes only the complete
validated response, before acknowledging application. Different arguments replace
that explicit demand; text/level filtering reads installed values locally.

**Admission / invalidation:** registration validates the optional native hook and
all record descriptors before replacing one information generation. Metadata
alone grants no data access. Before invoking any provider, require current
service/world, exact source/schema/rules generations, the live installed
same-peer manifest, declared audience plus the host's existing derived-information
audience grant, and every full ObjectHandle in explicit native scope. Preserve the
existing live inventory-parent requirement for nested Items; no descendant grants.
Match returned declarations against registered descriptors before accepting
values. Closing/revoking parent, owner/scope changes, generation replacement,
disconnect or expired transfer releases or invalidates the response. Record-only
profiles must not need a presentation-string hook. Unknown selections reject
without invoking providers or changing established interests.

**Implementation map / sequence:** (1) extend `propset_replication.hpp/.cpp`,
shared column encoding in `view_protocol.cpp`, information registration and the
standalone host startup to advertise record metadata; extend `propset_replica.cpp`
accounting for its nested storage; verify mixed and record-only profiles plus old versions.
(2) implement the stated request/result layouts, capture/admission and lifecycle
in the existing view protocol/subscriptions/transfer files; test two clients,
malformed/stale input, provider call counts and finite leases. (3) add BrowserViews
request/install support and join complete Spells results with shared definitions
in the existing workbench; compare local presentation and test normal activation.
Metadata integration alone does not claim record requests or delivery work.

**Costs / platform / done:** Linux owner-thread capture scans the selected sources
once per demand; metadata copying/validation is linear in declared fields and
strings, and immutable shared rules remain cached per generation. Only <=16
selection indices group providers; VM heap references are confined to immediate
capture. Owned response storage and network scale with selected rows/strings, with
existing per-transfer and aggregate limits. No new threads, persistent VM roots,
query cache or performance improvement claim. Producer VM allocation is still
bounded by its instruction/row checks, not a proven RSS cap. Done requires actual
network capture/install/revocation and widget parity without local rule execution;
metadata codecs, headless checks and startup alone do not prove that result.
ASSUMPTION: complete selected results fit the 1-MiB response budget for supported
workbench use — measured fixtures support it; wider profiles receive an explicit
error and require measured reconsideration, not silent truncation or local rules.
