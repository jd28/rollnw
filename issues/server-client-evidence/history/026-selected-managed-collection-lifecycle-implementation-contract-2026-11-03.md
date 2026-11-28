> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-selected-managed-collection-lifecycle--implementation-contract-2026-11-03"></a>

### Selected managed collection lifecycle — implementation contract (2026-11-03)

**Tier 2 continuation / frame:** connect existing bounded ObjectList receipts to
the existing protected managed-list host. A selected collection needs all rows
required by its existing UI policy, not a permanently truncated first network
page. Reuse the existing two list request slots, batching and receipt/applied/
close lifecycle; do not add another protocol family, native replicas or editor UI.
Invalid replacement demand preserves the prior consumer. Receipt failure reports
an externally owned diagnostic, never native fallback. Normal root activation,
nested Item navigation and Appearance remain required after this controller.

**Patterns & Conventions Found:** `browser_feats.cpp` already accumulates bounded
pages at one exact Area sequence, acknowledges owned staging, closes intermediate
interests and publishes before final applied. `browser_views.cpp:580,1141` supplies
list batch opening and installation. `object_list_presentation.cpp` already copies
profile-produced cells into UI rows. `data_object_editor.smalls:25` caps the existing
Store/Encounter/Sound presentation at 1,024 rows and labels a truncated prefix;
`item_editor.cpp:346` presents all applied properties within the host's existing
65,535-row limit. Keep those policies supplied by the local UI caller rather than
hardcoding game/profile names in the controller. The list host's render revision
changes on selection, so cleanup needs a stable publication stamp in addition
to its existing host generation. A list-local revision can repeat after release,
destruction and recreation under the same ID. Use one host-wide publication
counter (eight bytes per host), advancing only on successful nonempty publication
batches; zero means native ownership. Host reset clears the counter and advances
its existing generation. Counter exhaustion rejects publication. No registry.

**Data / cost / platform:** Linux owner-thread C++/RmlUi with asynchronous bounded
transport. One selected owner/surface/language and one configured UI list produce
contiguous 128-row pages, at most 16 pages per request. The first response discovers
the source total; acquire only min(total, the caller's existing UI row limit).
The row limit must be 1..65,535. Individual responses retain the existing 1 MiB
limit; accumulated UI row/text capacity is limited to 16 MiB, with explicit failure
rather than silent extra truncation. The common one-page case requires no second
request. Exact collection-size distributions are unmeasured. Network and retained
text scale with acquired rows; staging is bounded separately from the list host's
owned row copy/key index and one receiver batch. Publication/validation scan the
selected rows. Unchanged installed frames do not copy rows; they reuse the existing
Area selection validation (a bounded member scan) and fixed-capacity request/host
identity checks. No latency or throughput improvement is claimed.

**Architecture Decision / batch contract:** add `BrowserLists` alongside existing
selected widget controllers. Its input is captured Area selection, existing list
surface/language, configured list ID, empty-state text and local row limit. The
controller owns only selection/provenance, pending batch metadata and bounded
staged UI rows. It never evaluates rules or retains native/VM/DOM pointers. All
page requests use the existing batch API. It validates exact owner/surface/language,
contiguous ranges, unchanged totals and source sequence; the receiver already
checks complete wire/schema relationships. Intermediate rows become owned before
applied, then their interests close before the next batch. Final publication uses
the existing host batch API before final applied and drops staging afterwards.

Preflight checks selection, capability, list configuration, policy/text and whether
the target list belongs to this consumer before replacing anything. Success selects
the owner and publishes an externally owned loading message. Empty external lists
use their owned title as the existing empty-row message, preventing a loading or
failure state from claiming that the authoritative collection is empty. Selection
does not change the publication stamp. Host/session/resource/scene/sequence changes,
timeout, malformed replies and rejection fail explicitly. Cleanup clears only
the exact host-generation/publication pair and closes only this session's matching
request; it preserves a newer UI owner even when IDs are reused. Failure keeps a
read-only diagnostic while cancellation releases ownership. Close failure requires
connection reset; no automatic retry or document opening.

**Implementation Map / Data Flow / Build Sequence:** extend `ui_v1.hpp/.cpp` with
the publication stamp and expose its source in the existing window; adjust only
the empty-message choice in `rml_managed_list.cpp`. Add `browser_lists.hpp/.cpp`,
register it in client/test CMake and the profile-boundary guard, and add encoded
receiver/controller tests. Validate one/zero/multiple-page sources, exact local
prefix limits, duplicates/changing totals, leases, control pressure, source changes,
reconnect/request reuse, publication replacement and cancellation. Reuse actual
compressed transfer/receiver/control codecs; include native-host/render regressions.
Build at `-j2` before running tests. Native objects remain identity data only;
all receiver/host borrows end within each owner-thread call.

**Simplification / done:** one existing list store, one pending network request,
one staged prefix and one publication stamp; no partial-list renderer, second
ownership registry, eager full document load, new source family or per-frame
reconstruction. Done evidence must show complete required rows displayed with
the existing prefix/empty semantics, no native lookup or mutation, no repeated
publication on unchanged frames, and exact cleanup under invalidation. Full root
composition and platform/graphical acceptance are not established by these tests.

<a id="legacy-selected-managed-collection-lifecycle--implemented-and-verified-2026-11-03"></a>

### Selected managed collection lifecycle — implemented and verified (2026-11-03)

`browser_lists.hpp/.cpp` now joins captured Area selection, the existing bounded
ObjectList protocol and the existing managed-list host. The caller supplies the
installed widget ID, surface, language, empty text and row limit. Requests discover
the total with one page, then acquire contiguous batches of at most 16 pages.
Intermediate rows are owned before applied; their interests close before the next
batch. The complete permitted prefix publishes atomically before final applied,
and staging releases immediately. Installed frames preserve local selection and
do not republish rows or create local game objects.

Loading, empty and failed lists use their external title as escaped empty-state
text. Cancellation restores the existing native callbacks/configuration. Failure
keeps an externally owned diagnostic; failed close requires connection reset.
Source/path/selection changes, disconnect, host reset, newer publications and
reconnected request-ID reuse cannot erase another consumer's rows or close its
request. Review also found an unbounded intermediate-close capacity wait; loading
now enforces the lease even after an intermediate interest becomes live.
The existing Feats accumulator uses the same intermediate-close sequence and has
the same gap. The identical loading-phase lease condition now covers that path;
its regression acknowledges a partial assignment, blocks the outgoing queue and
verifies expiration/cleanup. Installed live views do not expire.

The proposed list-local revision token was insufficient: release/destroy/create
can repeat the revision without resetting the host. Publication now advances one
host-wide counter per successful nonempty batch, paired with host generation.
It stays unchanged on selection/scroll and cannot be reused by recreating a list.
Counter exhaustion explicitly rejects publication. This adds eight bytes per host
and no ownership registry or network field. The regression recreates and republishes
the same ID to exercise the collision that the earlier proposal would allow.

Focused Linux verification passes **49 tests**: 23 encoded controller/invalidation
cases plus the 26 existing managed-list host, external workbench and RmlUi checks.
Real compressed receiver/control messages exercise single-page Store data,
zero-row Sound data, Encounter cells/callback restoration, multi-page applied item
properties, the 1,024-row visible-prefix policy, changed totals, cross-page duplicate
members, invalid replacement demand, receipt/applied/capacity leases, rejection,
resync and control-queue exhaustion. Repeated valid batches also exhaust the
16-MiB conservative row/string-capacity budget, fail explicitly and release staging
without showing partial rows. This bound counts string capacity conservatively,
including inline storage; it is not a measurement of process RSS.

Related Linux regression verification passes **218 tests** covering native list,
combo, Item/workbench/input paths; the Sheet, Inventory, Feats and Spells controllers;
Area presentation; and list codecs. The final Feats lease correction separately
passes all **18 Feats controller tests**, including the new regression. The browser
binary passes **69** receiver/list-presentation tests. Across these runs, **337
distinct tests pass with no failures or skips**. The previously documented
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` synchronous-open/save
fixture remains explicitly excluded and unresolved; this is not a whole-suite
pass or evidence that its startup/save lifecycle works.

Evidence: `tmp/server-client-verification/browser-lists-{focused,regression,
feats-lease,browser}.log` and corresponding XML. The client and both test targets
build at `-j2`; successful builds are recorded in `browser-lists-verified-build.log`
and `browser-lists-lease-build.log`, without compiler warnings/errors. Earlier build
logs retain the corrected diagnostic-member and test-fixture array-declaration
errors. Formatting, diff, common-profile boundary and all 129 command-ledger checks
pass. The retained historical suffix remains byte-identical to `04f0ccdee`.

**Self-check / remaining work:** reuse supplies the list store, row/key validation,
renderer, profile-produced values and transport controls. No new profile feature,
wire family, native replica, partial-list renderer or automatic opening was added.
Storage and work scale with acquired rows, with explicit byte/row limits; no latency
or throughput improvement is claimed. These checks establish the controller and
shared host behavior, not normal application activation. Installed policy binding,
parent-owner/application teardown composition, Appearance and nested Item
navigation/preview remain required. Graphical/GPU/Windows parity and the remaining
profile-boundary audit are still open under the full plan.

<a id="legacy-installed-collection-bindings-and-workbench-lifecycle--design-2026-11-03"></a>

### Installed collection bindings and workbench lifecycle — design (2026-11-03)

**Tier 2 continuation / frame:** connect the tested selected-list controller to
the existing workbench owner/section facts. Installed UI policy supplies the list
ID, existing collection source, empty text and prefix limit. Explicit entry starts
the request; the owner-thread frame boundary cancels it on section/owner/tab/source
replacement. No new editor, server GUI, protocol family or automatic request loop.
Normal application composition still waits for the other required consumers.

**Patterns & Conventions Found:** `workbench_information.cpp:31` and
`workbench_catalogues.cpp:40` load bounded owned local declarations from Smalls;
neither schema expresses managed-list IDs or prefix/empty policy. Reuse their
Runtime/reflection/ScopedRoots pattern, not another reflection framework.
`object_workbench_target` already returns copied owner/section/tab facts without
native lookup, and `publish_object_workbench_inspections` fences external Details
to the exact Area tab resource. `BrowserLists` already owns paging, publication,
failure and teardown. Extend it with thin workbench entry/advance adapters.

**Data / cost / platform:** the shipped UI has four affected sections: Store
inventory, Encounter spawns, Sound resources (1,024 rows each), and applied Item
properties (65,535 host rows subject to the existing byte budget). Their list IDs
and empty labels are observed in `data_object_editor.smalls`, `item_editor.cpp`
and existing templates. UI declarations are stable for one installed Runtime/UI
generation; current section, owner and tab change interactively. ASSUMPTION: the
application reloads bindings on UI/service replacement, as with existing bindings.
Linux owner-thread C++/Smalls/RmlUi and finite transport queues remain the platform.
Loading copies at most four small metadata records once per UI generation; entry
validation scans those four records, and unchanged frames compare existing owned
metadata before the controller's existing Area membership/request checks. No
measured latency/throughput claim or extra per-frame VM execution.

**Architecture Decision / batch contract:** local hook
`__toolset_list_bindings_v1` returns zero to four records with string `surface`,
integer `source` (existing ObjectListSurface tag), string `list_id`, string
`empty_text`, integer `row_limit`. Only the four existing collection sections are
supported; surface and list IDs must be unique. Identifier strings are 1..256 UTF-8
bytes, empty text 1..16 KiB; no NUL, source must have a supported structural width,
row limit 1..65,535. Unknown/malformed/duplicate declarations reject atomically and
preserve prior output. The loader owns every string; no Runtime pointers escape.
The profile/UI still supplies cell meaning; source tags do not acquire new policy.

One displayed workbench is a true singleton over the controller's existing batch
path. Entry requires read-only external ready Details matching the active Area
tab, a declared section, and a current captured server member selection. Preflight
failure preserves the prior consumer. Frame advance never starts requests from an
idle controller; mismatched section/owner/tab/native source or changed declaration
cancels only the old controller's publication/session interest. Current matching
intent uses the existing advance path, including stable failures without retries.
The binding span is an immutable, previously validated owner-thread borrow for the
call; reload/replacement is a caller lifecycle boundary, not a network update.

**Implementation Map / Data Flow / Build Sequence:** add
`workbench_lists.hpp/.cpp` for declarations and validation; declare thin entry and
advance adapters in `browser_lists.hpp/.cpp`. Add local declarations to
`toolset/ui.smalls`, source registration in client/test CMake and boundary guard.
Extend the encoded controller fixture with real WorkspaceState/external Details,
installed and unrelated declarations, actual section navigation, source replacement,
late responses and preserved native/newer publishers. Build at `-j2`, then run
focused and affected native/script/browser regressions. No test/build overlap.

**Simplification / done:** reuse one current controller instead of another desired
state cache, frame-driven auto-open loop or subscription registry. Loading is a
batch; entry/advance are documented singleton UI boundaries. Call-scoped pointers
only borrow one of four stable declaration rows, never a hot object graph. Done
means an actual existing section selects its installed declaration and encoded
request, rows reach the existing host, and leaving/replacing that section releases
them safely without invoking native rules. Root application dispatch, Appearance,
nested Items and platform/graphical acceptance remain separate required gates.

<a id="legacy-installed-collection-bindings-and-workbench-lifecycle--verified-2026-11-03"></a>

### Installed collection bindings and workbench lifecycle — verified (2026-11-03)

The installed `toolset.ui` package now declares all four existing collection list
IDs, structural sources, empty text and limits. `workbench_lists.hpp/.cpp` validates
and copies those declarations through the existing Runtime/reflection path. Empty
declarations are supported; malformed hook/result/field shapes, unsupported sections
or source tags, duplicate sections/list IDs, invalid UTF-8/NUL and excessive text or
row limits fail atomically. UTF-8 exceptions capture row context before unwinding.
The C++ loader contains no profile rule names, widget IDs or NWN field interpretation.

`begin_browser_workbench_lists` uses the existing active workbench target and owned
external Details to select the installed declaration and capture the current Area
member. The workbench supplies its selected language. Explicit entry alone starts
the existing controller; idle frame calls never open anything. Before drawing,
`advance_browser_workbench_lists` cancels on changed section, owner, active tab,
resource, language, native/read-only source or installed policy. A matching section
uses the existing controller's bounded acquisition and stable failure behavior.
There is no second subscription state, desired-state cache or per-frame VM call.

Linux verification passes **214 distinct tests**: the 63-case focused run covers
the new declaration/workbench adapters plus the existing controller, managed-list
host and external widgets; 148 related tests cover installed catalogue/Spells
declarations, Area presentation, native Item/workbench and script refresh paths;
three browser list-presentation checks pass. After the contextual UTF-8 correction,
all 14 declaration/workbench cases were rerun successfully. There are no test
failures/skips in these runs. The known synchronous-open/save
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` fixture remains
excluded and unresolved; no whole-suite pass is claimed.

The new fixture uses actual `WorkspaceState`, external inspection publication and
the shared section-change handler. It verifies every shipped section, unchanged
installed frames, a custom list ID/three-row policy, changed declarations, leaving
before acceptance followed by a late reply, native row preservation, invalid entry,
failure without retry, owner/tab/source/language changes and zero local object/undo
creation. These are headless lifecycle checks; the existing focused RmlUi tests
remain evidence for widget rendering, not prepared-route graphical acceptance.

Evidence: `tmp/server-client-verification/workbench-lists-{focused,regression,
final,browser}.log` and corresponding XML. The client and both test targets build
at `-j2` in `workbench-lists-build.log` and `workbench-lists-final-build.log`, without
compiler warnings/errors. Formatting, diff, common-profile boundary and all 129
command-ledger checks pass; the retained historical suffix is unchanged.

**Self-check / next composition obligation:** the batch declaration contract has
bounded owned text and explicit rejection, and entry/advance are true singleton
UI boundaries over the existing network batches. Reuse avoided another UI model
or request loop. Native policy/callbacks remain in the installed UI package;
unrelated rule/transport code is unchanged. No performance improvement is claimed.

Root application wiring is still required. It must fence external Details to the
current Area/world/sequence lifetime, clear or rebind them on reconnect/replacement,
and report rejected section entry before drawing that section; a preflight failure
intentionally preserves the prior controller. Child entry can close the preceding
inspection interest, so an owned Details copy needs its Area lifetime checked
independently of that replaced interest. The new adapters do not themselves supply
that root ownership policy. Appearance, nested Item navigation/preview, the older
profile-boundary audit and graphical/GPU/Windows checks remain required. Normal
application activation has not been enabled by this checkpoint.

<a id="legacy-authoritative-selected-object-titles--implementation-contract-2026-11-03"></a>

### Authoritative selected-object titles — implementation contract (2026-11-03)

**Tier 2 continuation / frame:** root workbench composition needs an owned title
alongside Details. The current local title reader resolves creature first/last
TextRefs (including runtime overrides), then the object's localized name, tag,
resref and finally its type label. Inspection rows contain translated display
labels, not a typed title. Parsing a row labelled "Name" or extending the legacy
Area/Creature name-field enum would put profile policy back into the consumer.
Reuse typed information records and installed UI bindings instead. Failure is
explicit; there is no native-object fallback for a received title.

**Patterns & Conventions Found:** `object_document.cpp:326` is the local parity
baseline; `core_object.cpp:51` exposes authored names, whose strref-first/any-locale
semantics differ from the resolved title baseline. `Strings.cpp:37,73` defines
localized and TextRef override precedence. `core.object.find_propsets` permits
non-materializing descriptor reads. `nwn1/information_records.smalls` and
`profile_record_sources` already batch server computations and copy owned rows.
`workbench_spells.cpp` loads installed role/column bindings and validates received
records; `publish_object_workbench_inspections` already owns title/Details and
fences them to the selected Area resource. Keep those boundaries and error idioms.

**Data / platform / cost:** Linux owner-thread C++/Smalls and bounded GNS queues;
no workers or network waits in synchronous resource/UI readers. One selected
object is the common workbench case; the provider and title adapter accept the
existing 1..16-owner record batches. Inputs are full live ObjectHandles plus one
supported language ID per owner; output is one scalar string record per owner.
Naming policy is stable within a profile generation; owner text and selection can
change with the Area source sequence. Strings are bounded by the existing 16 KiB
record-cell limit. The native name reader accepts up to 4,096 objects, matching
existing core presence batches, rejects bad shapes/languages/stale owners, and
returns owned strings. It does not create propsets. Server work scans selected
owners and copies selected text; wire/client storage scales with those text bytes,
plus existing manifest metadata. No measured performance improvement is claimed.

**Architecture Decision / Component Design:** add a plural localized-name native
reader in `core.object`; it reads only the generic native name (Area/Module storage
included), with requested-locale then TLK precedence. Keep creature composition,
tag/resref/type fallbacks in `nwn1.information_records`. Declare `object_titles`
as a shared typed record with `title` and the integer `language` parameter.
The existing metadata/record codecs and admission remain unchanged. The installed
UI supplies a zero/one title binding (source, column, language parameter); its
singleton nature is the one workbench title role, not a per-object data path.
A generic client batch adapter validates the binding against the manifest and
exact received request, requires exactly one string row per requested owner,
and owns output text. No native lookup, local rules or label interpretation.

**Implementation Map / Data Flow / Build Sequence:** extend
`core/object.smalls`, `native/core_object.cpp`, `nwn1/information_records.smalls`
and `nwn1/profile.smalls`; add `workbench_titles.hpp/.cpp` and the installed
`toolset.ui` binding. Register source/test/boundary guard entries. Server profile
-> declared typed records -> existing encoded receipt -> bound owned titles ->
existing external Details publication. Exercise the full producer/encoded/client
path, alternate names/columns and local title parity before root orchestration.
Malformed declarations, cardinality, types, generation, language or selections
reject atomically and preserve prior output. Native/VM borrows end at the call;
network identity remains ObjectHandle, never a native pointer. Pointer access is
limited to selected native objects/VM arrays during capture, as their owning APIs
require; output buffers and protocol references use indices.

**Simplification / done / verification:** reuse record transport rather than add
a title packet, raw name propsets, GUI payload or shared-definition catalogue.
No rule catalogue pages are needed for titles. Resolve once per selected request,
not per frame. Tests must cover resolved overrides, locale/strref precedence,
missing descriptors without creation, fallback order, owner types, invalid input,
owned strings after runtime shutdown, alternate bindings, malformed/stale replies
and publication into the existing workbench. Build at `-j2`, then test (never
concurrently), format, boundary/ledger and historical-suffix checks. Root controller
lifetime/section composition, Appearance and nested Item work remain required;
this prerequisite does not enable normal application dispatch by itself.

The older display/inventory profile audit also remains open: existing PLT fields
and the fixed 18-slot equipment array must not be mistaken for a finished generic
RPG protocol. This title path adds neither constraint nor another feature packet.

<a id="legacy-authoritative-selected-object-titles--verified-2026-11-04"></a>

### Authoritative selected-object titles — verified (2026-11-04)

The NWN server profile now declares shared `object_titles` records, with one
requested language and one resolved title per selected owner. Creature first/last
TextRef overrides, requested-locale/TLK precedence, native Area/Module name storage,
and name/tag/resref/type fallbacks follow the local workbench baseline. Missing
CreatureDescriptor state remains absent; title capture does not create it. The
new `core.object.get_names` batch reader supplies only native localized names;
NWN naming policy remains in `nwn1.information_records`.

`toolset.ui` now declares the title record source, string column and language
parameter. `workbench_titles` loads owned zero/one role declarations, selects
1..16 owners through the existing record protocol, and builds owned title batches
from complete matching responses. Column names and order may differ, including
preceding string/ResRef arrays. Invalid binding/type/cardinality/language, owner,
world, scope, sequence, schema/rules generations, strings and response order reject
atomically. The adapter performs no object, local profile or TLK lookup and adds
no wire family. Its output reaches the existing external Details publisher without
parsing translated labels; the existing read-only workbench ownership remains intact.

Linux verification passes **132 distinct tests** (133 executions): 27 focused
checks, 70 affected widget/declaration/native-workbench regressions, 25 selected
record/profile/admission/lifetime checks, nine codec/manifest checks and two live
GNS tests. One existing producer parity test appears in both focused and regression
runs. No final run has failures/skips. The GNS test now includes titles in the same
record batch as other selected data for independent game/toolset audiences, checks
local-title parity and retains the existing per-peer release behavior. The separate
browser reconnect/replacement test still passes. Local socket creation was denied
in the sandbox; the authorized rerun passed outside that restriction.

The focused fixtures cover all ten Area/member owner types, Module's distinct
native name storage, fallback precedence, requested locales versus the global
locale, runtime Creature overrides, absent descriptors, malformed responses and
owned values after VM shutdown. The native API covers empty/single/4,096-owner
batches and rejects 4,097 owners, mismatched lengths, stale owners and unsupported
languages. Alternate client bindings and an unrelated server profile exercise the
generic record boundary. The existing workbench receives remote text without
creating client objects or undo entries. This is headless evidence, not graphical
acceptance of normal prepared-route dispatch.

Evidence: `tmp/server-client-verification/workbench-titles-{focused,regression,
server,protocol,transport}.log` and XML. Client, browser test, main test, server
protocol/targets/transport targets build at `-j2`;
`workbench-titles-{build,server-build,transport-build}.log` records no compiler
warnings/errors. The profile-boundary guard,
formatting, diff and all 129 command-ledger checks pass. Retained historical text
is byte-identical. The known synchronous-open/save fixture
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` remains excluded and
unresolved; these results do not claim a whole-suite pass. Windows/GPU/graphical
runtime checks were not performed for this change.

**Self-check / remaining composition:** this uses existing batch metadata and
record ownership rather than another title message or a raw name-field replica.
The selected title adapter is event-driven work, not a per-frame VM query. Explicit
bounds/errors and atomic output preservation hold; all native borrows end during
capture. No performance improvement is asserted. Root composition must still acquire
and correlate titles with Details, publish only a matching Area/owner/language/source
sequence, retain owned Details when child requests replace the inspection interest,
and clear both on Area/connection/service replacement. Normal application dispatch,
Appearance, nested Item navigation/preview and the broader profile-boundary audit
remain required. The full plan remains active.

<a id="legacy-selected-details-acquisition-and-lifetime--design-2026-11-04"></a>

### Selected Details acquisition and lifetime — design (2026-11-04)

**Tier 2 continuation / frame:** compose the tested title-record adapter and
existing Details publisher for one selected object in an installed server Area.
The normal root still lacks this lifecycle. A child section may close an inspection
interest; it must not thereby erase the separately owned root title/Details. The
source Area/world/sequence and selected owner, not that temporary interest, bound
the displayed copy. This is a required application-integration component, not
activation of the unfinished normal prepared route.

**Patterns & Conventions Found:** `browser_sheet.cpp` and `browser_spells.cpp`
already implement explicit begin/advance/cancel transitions and scoped cleanup.
`browser_area_selection_current` validates exact session/catalog/scene/member
identity without native lookup. `browser_views.cpp:164` serializes transfers but
allows a ready record response to coexist with a different kind; its batch installer
can acknowledge both kinds atomically. `publish_object_workbench_inspections`
already owns display rows and protects native edit paths. Reuse these functions.
No new wire schema, render-facing object or generic controller framework is needed.

**Input/output/cost:** one explicit selected Area/member, current read-only Area
tab/language, installed title binding and two live metadata parents. Output is the
existing workbench's owned title/Details. The title and inspection use existing
batch paths with count one. On Linux owner-thread UI/GNS, there are at most 22
fixed request rows to scan; the reused selection validator also scans the Area's
contiguous member list (up to 4,096 entries for a selected member). This per-frame
cost remains part of the large-area measurement gate. Wire/storage use one bounded
inspection and one bounded title response, no authored document or rule catalogue
pages. UI policy and metadata
are stable per generation; selection/area/session/language change interactively.
Unchanged installed frames validate identity and do not repeat VM work, copy rows
or open requests. No latency improvement is claimed. ASSUMPTION: root coordination
cancels child controllers before starting another root selection; each child still
must reject a replaced source before drawing.

**Architecture Decision / contract:** add `BrowserDetails` and explicit
begin/advance/cancel functions in `browser_details.hpp/.cpp`. Begin fully validates
before replacement, applies the existing selection and publishes a read-only loading
placeholder. Advance requests titles then Details, keeps both receipts private until
both match the same owner/language/Area sequence, publishes the pair, then installs
both interests together. Once acknowledged, close temporary interests while keeping
the owned display values; shared metadata and the Area stay live. Installed identity
checks remain independent of replaced child inspection/record interests.

An external-publication counter on the existing workbench distinguishes another
publisher even for the same handle/tab/resource. It never wraps; exhaustion rejects
a publication before mutation. Cleanup releases only this controller's revision and
matching requests in the same session. Metadata/source replacement, disconnect,
changed language/tab or owner clears the owned display. Transfer/reply failures show
an owned diagnostic placeholder while its source remains current. Failed frames do
not retry; source replacement still clears that placeholder. Queue/cleanup failure
requires connection reset. Root caller must report that state and reset before reuse.
All string/native/DOM borrows end at each call; the controller owns only cold identity,
small metadata and request IDs, not a duplicate row store or pointer graph.

**Implementation Map / Data Flow:** extend the existing publisher's revision field;
add controller, client/test CMake and boundary-guard entries. Add encoded lifecycle
fixtures using the real prepared-selection, BrowserViews, title adapter and workbench
publisher, including actual child inspection replacement. Verify no partial publish
or early applied, bounded waits, late/cancelled replies, stale generation/session/
scene/tab/language, newer same-owner publishers, stable errors and no native objects
or undo. Then run affected workbench/Sheet/Spells/list regressions, format and guards.
Build at `-j2`, never concurrently with tests. Root dispatch/Appearance/nested Items
and graphical/platform gates remain required.

**Simplification / done:** one controller and the existing publication store; no
second desired-state cache, polling retry loop, per-object subscription registry or
specialized title packet. Retire temporary requests after publication instead of
keeping them as false lifetime dependencies. The counter solves the observed same-
owner replacement hazard without comparing whole row buffers each frame. Done means
encoded request/receipt and actual workbench publication/cleanup satisfy this contract;
normal root dispatch remains a distinct uncompleted integration gate.

**Profile boundary correction:** inspection confirms that `CreatureClassState` and
`ViewKind::classes` still encode a dedicated class/positive-level shape. Their
retirement remains required; profile-owned IDs alone do not make that wire generic.
The new root controller must use shared information/record paths and add no dependency
on that legacy route. Existing NWN UI presentation names are not proof that its rules
belong in the shared engine/protocol.

<a id="legacy-selected-details-acquisition-and-lifetime--verified-2026-11-04"></a>

### Selected Details acquisition and lifetime — verified (2026-11-04)

`BrowserDetails` now composes explicit selection, title records and Details
inspection into the existing workbench. Begin validates the read-only Area tab,
current full server member, installed binding, metadata, language and publication
capacity before replacement. It publishes an external loading placeholder, then
advance requests title and Details through the existing bounded paths. Neither
receipt alone publishes rows or sends applied. The complete matching pair installs
into the workbench before the two-interest applied batch. No local object or rule
lookup, authored resource acquisition or new protocol family is involved.

After acknowledgement, temporary requests close; the owned root display remains
bound to the Area/session/scene/sequence, metadata and selected owner/language/tab.
An actual child inspection close/replacement preserves that root display. Failed
acquisition shows the existing diagnostic placeholder while its source is current,
does not retry and clears when the source changes. Cleanup failure releases the
owned display and requires reset. The existing external publisher now advances a
counter that survives ordinary clear and rejects exhaustion without wrapping;
old cleanup cannot clear a newer same-owner publication. Root callers must cancel
this controller before replacing the whole workbench instance, and cancel the
prior selection's child controllers before beginning a new root selection.

Linux verification passes **160 distinct tests**, including all **33 new controller
cases**. The final run covers title declaration/producer/adapter parity, existing
Object/External workbench behavior and real templates/input, Sheet, Spells and
managed-list controllers. New encoded lifecycle checks cover no partial publish or
early applied; Area/member selection; retirement without repeated frame work;
actual child replacement; cancellation before acceptance and late identity; language
replacement; reconnect/session/catalog/Area/metadata/scene/capability/tab changes;
service replacement; malformed title/inspection pairs; stable failure display;
initial capacity, transfer and installation timeouts; full cleanup queues; counter
exhaustion; and newer same-owner publishers within one connection or after reconnect.
They assert no client native object creation, authored download or undo entries.
The earlier 27-case focused run also passed; it is a subset, not additional coverage.

Evidence: `tmp/server-client-verification/browser-details-{focused,final}.log`
and XML; `browser-details-{build,final-build}.log`. Client, browser and main test
targets build at `-j2` without compiler warnings/errors. All final tests pass without
skips. Formatting, diff, profile-boundary and all 129 command-ledger checks pass;
the historical suffix is unchanged. The known synchronous-open/save
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` remains excluded and
unresolved. No whole-suite, normal prepared-route graphical/GPU or Windows acceptance
is claimed. This controller uses encoded in-process transport tests; the preceding
title checkpoint contains the separate actual GNS evidence.

**Final self-check / remaining gate:** input/output and lifetime are explicit;
this is one displayed root over existing network batches. Simplicity came from
retiring temporary requests and retaining only the existing workbench copy, without
another row cache or per-frame query/retry loop. Bounded output and owned publication
identity protect all failure/replacement paths. The existing Area membership scan
remains an unmeasured per-frame cost; no performance improvement is claimed.

The controller is built into the client, but normal application orchestration has
not yet been connected. Root composition still must own its shared metadata demands,
use server-handle selection, call this lifecycle before drawing, cancel old child
controllers in order and report section-entry failures. Appearance, nested Item
navigation/preview, specialized Classes-wire retirement, the wider profile-boundary
audit, and graphical/platform gates remain required. The full plan remains active.

<a id="legacy-retire-the-dedicated-classes-transport--design-2026-11-04"></a>

## Retire the dedicated Classes transport — design (2026-11-04)

**Tier 2 continuation / Frame:** remove the class/level-specific shared wire
family. This corrects the boundary raised by the user: profile-defined IDs do
not make a class/level-shaped protocol profile independent. Preserve ordinary
local class editing and the existing read-only widget. The wider native/profile
audit and normal prepared-route application integration remain separate gates.

**Patterns & Conventions Found / observed data:** `view_protocol.hpp:64` carries
`CreatureClassState`; `view_transfer.hpp:21` assigns kind 7 and
`view_interest.hpp:12` assigns interest version 6/capability 128. Requests hold
1..16 Creature owners, snapshots up to 128 class/level rows per owner and 32 KiB.
Repository call-site inspection finds only tests calling `open_browser_classes`
and `build_browser_class_presentations`. Normal application code does not consume
that route. `browser_area_presentation.cpp:262` already uses owned named rows and
the existing read-only Classes adapter; prior native, alternate-profile, browser,
headless widget and two-client GNS gates cover that replacement.

**Architecture Decision:** retire this unused wire route now. This explicitly
revises the earlier ordering that retained it until normal application UI
acceptance: retaining a test-only route does not protect that UI. Keep native
`CreatureClasses` and the local UI adapter until their actual local consumers are
migrated. No protocol aliases, compatibility translator or new generic framework.
Plan B for an old peer is explicit protocol rejection, never interpreting its
payload as another kind. Stable wire numbers remain unchanged and retired IDs
are reserved permanently. External deployment frequency is unobserved; no mixed
old/new peer compatibility is claimed.

**User clarification, 2026-11-04:** clients request named profile information for
server ObjectHandles, conceptually `classes(objects: [handle])`. The server
declares the supported names/data shapes, checks the selected owners and host
permissions, then returns owned data or rejects the request. This is the existing
named-inspection/typed-record model, not a new feature-specific protocol family.
The common transport owns request identity, bounds and correlation; the profile
owns what a Classes view means. A malformed or unsupported selection rejects its
batch; partial success is not silently substituted. Normal application binding
and remaining dedicated native consumers still require migration.

**Component Design / batch contract:** existing <=16-message codecs continue
owning staged output and publish only after whole-batch validation. Reject kind 7,
interest version 6 and capability bit 128, preserving prior outputs on failure.
Remove the snapshot, request-owner vector, capture/admission branches and host
advertisement. BrowserViews remains owner-thread contiguous staging; move its
existing information-record pair from slots [20,22) into vacated [10,12), reducing
the array/control bound to 20 without shifting other consumers. Slot indices are
internal and never serialized. All remaining batch/lifetime contracts stay intact.
No new pointer-heavy path or singleton is introduced; full ObjectHandles retain
their existing server-incarnation/native ownership role.

**Implementation Map / Data Flow:** modify server view protocol/transfer/interest,
subscriptions and GNS advertisement; remove Classes APIs from client BrowserViews.
Delete only tests/fixtures exclusive to the removed wire family, retain local
Classes and generic named/record tests, update internal record-slot assertions,
and add retired-ID rejection and shared-profile-boundary regression checks.
Requests now use the already implemented named inspection or typed-record batch
path: declared metadata -> scoped selections -> server profile projection ->
validated owned rows -> existing client presentation. No source project writes.

**Cost / real platform:** Linux owner-thread C++ client/server with bounded GNS
queues; verification builds use two compiler jobs and never overlap tests.
This removes one codec/admission/browser family and two BrowserView storage rows.
Existing metadata and named-row transfer costs are unchanged by this removal;
no measured latency/throughput improvement is claimed. Common supported traffic
keeps the existing bounded linear batch transforms; retired IDs fail validation.
Schema numbers are stable, source values remain sequence-scoped and volatile.

**Simplification pass:** eliminate the redundant family entirely; reuse existing
generic transports and released staging slots. No new cache, registry, lookup
table, retry or compatibility states. Native editing stays untouched because
removing its types would require a separate consumer migration.

**Build Sequence / Define done:** remove the family, then build relevant native,
protocol, browser, client and transport targets at `-j2`. Run codec/admission,
named/record browser and local/read-only widget regressions plus actual two-client
GNS replacement coverage. Prove rejected retired messages preserve prior values
and supported wire IDs remain unchanged. Run formatting, boundary, command-ledger
and historical-suffix checks. Any application dependency on the removed route,
replacement rendering/admission regression or acceptance of the retired IDs
disproves completion. Record Linux evidence and retain graphical/platform and
wider native/profile audit limitations; this is not full-plan acceptance.

<a id="legacy-classes-transport-retirement--implementation-and-evidence-2026-11-04"></a>

### Classes transport retirement — implementation and evidence (2026-11-04)

Removed the dedicated snapshot, interest selection, codecs, transfer variant,
admission/capture branches, GNS capability advertisement and BrowserViews APIs.
Wire kind 7, interest version 6 and capability bit 128 are reserved/rejected;
later wire identities are unchanged. BrowserViews now has 20 rows, reusing the
released pair for existing typed records. No `CreatureClass*` reference remains
in server transport or BrowserViews. Native state/rule hooks and ordinary local
editing remain; this does not complete the wider core/profile separation.

**Verification:** 546 distinct selected tests pass on Linux after the corrections
and environment reruns below. No skipped cases are counted:

- 156 protocol/transfer/compression/replica/catalogue tests, including atomic
  rejection of retired kinds/versions and unchanged later wire IDs.
- 96 browser, catalogue/record lifecycle and local/named Classes presentation
  tests; the queue-capacity test retains 14 active interests using inventory
  views in place of the removed Classes family.
- 79 admission/selected-profile tests and three NWN class/named-row parity tests.
- 44 prepared-scene/presentation lifecycle tests.
- 163 UI/controller cases, including actual headless Rml Classes controls,
  read-only server rows, ordinary local class edits, root Details and child views.
- Five actual-host/two-client GNS cases covering named selection permissions,
  owned Classes presentation, typed records, reconnect/independent cleanup and
  host startup metadata/capabilities. The host advertises no retired capability.

The first UI run passed 161 cases; two owned-server workspace cases could not
write the application cache in the sandbox and passed outside it. Initial GNS
execution was denied local sockets and was rerun outside the sandbox. Four GNS
cases passed immediately there; the host assertion still expected seven views
from before the title checkpoint. It now verifies all eight, including the
`object_titles` language parameter/title column, and passes. These are reruns,
not additional distinct passing tests. An obsolete queue-test helper and a new
transfer-test fixture missing the mandatory total were corrected during build/test
verification; no production workaround or disabled test was added.

Evidence: `tmp/server-client-verification/retire-classes-` logs/XML for
`protocol-final`, `browser`, `native`, `profile`, `scene`, `ui`, `ui-host`,
`transport-final`, and `host-final`; build logs `final-build`, `protocol-build`
and `host-build`. Initial failure logs remain beside them. Client, server and all
selected test targets build at `-j2`; final builds have no compiler warnings or
errors. Formatting, diff, profile-boundary and all 129 command-ledger checks pass;
the retained historical suffix remains byte-identical. The added boundary guard
rejects reintroducing class-specific types/providers into the shared transport.

**Final self-check / next gate:** the simplification removes a redundant protocol
family and staging pair without introducing a compatibility or registry layer.
Batch ownership, exact request/source correlation and atomic publication are
preserved and tested. No performance improvement is claimed. Normal application
prepared-route orchestration, remaining native/profile consumers, Appearance and
nested Item presentation, graphical/GPU and Windows runtime acceptance remain
open under their existing gates. This is a completed transport cleanup, not
completion of the full plan or proof that all native types are profile neutral.

<a id="legacy-application-owned-server-metadata--design-2026-11-04"></a>

## Application-owned server metadata — design (2026-11-04)

**Tier 2 continuation / Frame:** the normal application still never enables
BrowserViews, while every prepared-object controller requires installed shared
metadata. Integrate discovery and the two advertised metadata manifests into the
existing backend connection lifecycle. This is required application plumbing,
not acceptance of the still-unmigrated Appearance/nested-item consumers. Keep the
existing UI and document route until those consumers can preserve inspectability.

**Patterns & Conventions Found / data:** `browser_commands.cpp:155` finalizes
startup resources and owns connection readiness; `:250` already pumps bounded
network work and reports errors through the shell. `browser_views.cpp:439,727,761`
already discovers capabilities and requests information/rule manifests. The latter
contain bounded schemas/view declarations and catalogue descriptions, not object
values or catalogue pages. `BrowserCatalogues` acquires selected pages only after
a live manifest, so it is not a substitute for connection-level discovery. Host
advertisement is capability-dependent; a profile may expose neither manifest.
No observed traffic distribution is available; normal configured NWN startup
advertises both, and tests must cover zero/one/two advertised manifests.

**Architecture Decision / Component Design:** add one `BrowserMetadata` connection
singleton in client core, owned by ToolsetBackend beside its BrowserSession. It
stores only connection identity, two request IDs/capture generations, phase and
diagnostic; BrowserViews remains the sole owner of received data. Explicit begin
after resource finalization enables discovery once. Advance requests only advertised
manifests, installs complete snapshots before applied, and becomes ready only after
both requested interests are live. No native object, authored-document request,
catalogue page, rule execution, new protocol or duplicate metadata cache.

**Batch transform / lifetime / errors:** the existing <=16-message codecs and
bounded pull transfer remain the batch path. This is a true singleton because
there is one connection-wide metadata lifetime, not per-object acquisition.
Sequentially acquire at most two manifests; every borrow uses the existing live
BrowserViews accessors. Zero advertised manifests is valid readiness, not an
implicit permission grant. Session identity changes, rejected/invalidated metadata,
wrong generations, clock reversal, exhausted control capacity or stalled progress
produce owned errors. No retries. The caller ends this connection on failure and
resets metadata on disconnect/reconnect; there is no independently cancellable
metadata lifetime or second cleanup queue. Existing connection closure releases
all interests. Startup cancellation uses the existing Disconnect/Cancel path.

**Implementation Map / Data Flow:** add `browser_metadata.hpp/.cpp` to client core
and encoded-controller tests to the browser target. ToolsetBackend starts it after
mounting/rebinding startup resources, advances it from normal polling, includes
its loading phase in the existing popup, exposes its read-only request state for
subsequent consumers, and records recents/connected status only at final readiness.
Failure goes through the existing failed-session diagnostic and socket close.
Disconnect resets the singleton. Extend actual backend/owned-server UI tests to
verify discovery occurs through this normal API without opening an area.

**Cost / platform:** Linux SDL/RmlUi owner thread, bounded GNS queues, two-job
builds. At startup, one capability exchange and up to two existing bounded manifest
transfers are paid per client. Each advancing frame examines at most two interests
in the fixed 20-row table; steady readiness validates their live identities without
copying metadata. Path/diagnostic storage is owned. No latency improvement
is claimed or benchmark required; measure later normal-route frame costs under the
existing large-area gate. No pointer-heavy hot path is added; borrowed snapshots
last one call and are never retained by the controller.

**Simplification pass:** reuse BrowserViews installation and connection teardown;
omit independent cancellation, page acquisition, binding caches and automatic
recovery. Metadata declarations are acquired once per connection, not per selected
object. Absent capabilities omit their requests instead of creating error states
for profiles without those features.

**Define done / Build Sequence:** verify encoded discovery/receipt/applied ordering,
zero/one/two manifests, busy capacity, rejection, timeout, stale identity/generation,
resync, disconnect and reconnect without borrowed values or implicit object/page
requests. Build client/browser/main tests at `-j2`, then run focused and existing
controller regressions. Actual normal-backend startup must reach ready metadata,
retain its ordinary UI/input contracts and clear metadata on disconnect. Failure
or cancellation must end the existing popup and report a diagnostic. Any new UI,
eager authored-resource/page transfer or native object opening disproves this gate.
Record graphical/platform limits and leave the broader integration gates active.

<a id="legacy-implementation-and-verification"></a>

### Implementation and verification

`BrowserMetadata` now drives the existing discovery/request/install path from
`ToolsetBackend::finalize_server_resources` and `poll_server_workspace`. The normal
loading state includes metadata acquisition; recent-project notification follows
live installation. Failure reports through the existing shell and closes the
connection. Disconnect/cancel resets the controller and releases interests through
the existing connection owner. The controller owns identity/progress only; received
schemas remain in BrowserViews. Missing optional capabilities issue no requests.

The simplification pass kept one connection lifetime and the existing bounded
message/transfer machinery. There is no metadata cache copy, new protocol family,
automatic object/page request, independent cleanup queue or new user interface.
Steady validation scans the fixed 20-row table for at most two interests; no
performance improvement is claimed. The profile-boundary guard covers the new
controller and its header.

The actual-backend regression exposed two stale test assumptions in
`FailedResourceRefreshWaitsForExplicitRetry`: any shell output was treated as
download failure, and the expected message belonged to the older registry guard.
The test now waits for the resource-open error, checks the current publication
diagnostic, verifies it is emitted once and still requires explicit retry. Optional
model-loading warnings do not satisfy that completion condition. Production retry
behavior was not changed.

Linux verification passes **158 distinct selected tests**: 30 metadata lifecycle
cases, 96 existing browser/protocol/presentation cases and 32 normal-backend,
browser-workspace and loading-presentation cases. Metadata coverage includes all
four capability combinations, separate manifest generations, receipt/install/live
ordering, busy control capacity, request exhaustion, rejection, timeouts, identity
replacement and invalidation. Actual owned/attached servers verify ready metadata,
cancel/reconnect/server-loss cleanup, ordinary resource opening and explicit retry,
preserved browser/input contracts, and no authored-area download at connection.

The client, browser tests and main tests build at `-j2`; final build logs contain
no compiler warnings or errors. Formatting, `git diff --check`, the profile display
boundary guard and the 129-command audit ledger pass. The retained historical
suffix remains byte-identical to `04f0ccdee`. Evidence is under
`tmp/server-client-verification/browser-metadata-{focused,regression,application-verified}.{log,xml}`;
initial failing application runs are retained separately. The final self-check
confirms explicit input/error/lifetime contracts, the connection singleton
exception, bounded table access and reuse of existing batch codecs.

Normal prepared-area selection/controller composition, Appearance/nested-item
consumers, graphical prepared-route parity and GPU/Windows runtime checks remain
open. Headless RmlUi and loading-state checks do not establish fresh graphical
acceptance. The client remains read-only; this checkpoint does not complete gate 2
or the full plan.

<a id="legacy-selected-appearance-information--design-2026-11-04"></a>

## Selected Appearance information — design (2026-11-04)

**Tier 2 continuation / Frame:** normal prepared-object activation still depends
on Appearance values currently read from native objects/rules. Deliver the exact
selected state through the existing profile record contract before changing its
UI consumer. This preserves the existing Appearance layout; no document replica,
full selector catalogue or additional wire family. Unsupported data must remain an
explicit unavailable value/error, never silently resolve against client rules.

**Patterns & Conventions Found / actual data:** `appearance_view.cpp:1145,1193,1260,1277`
reads current Creature/Placeable/Door names, model/source, accessory values and four
palette/value rows. `creature_body_part_editor.cpp:159` joins the selected assembly's
visible part labels with current values. `nwn1.creature.get_color_editor_rows` and
`get_body_part_editor_snapshot` already supply validated selected native state;
`core.creature` exposes part IDs/flags/labels. Native appearance info exposes names
and models. Accessory profile initialization currently discards the labels after
publishing; retain only their indexed labels for the profile's selected-name read.
`information_records.smalls` and `capture_workspace_information_records` already
provide declared scalar records, owner batches, owned copies and atomic rejection.
These are the reuse points; no new native server provider is needed.

**Architecture Decision / Component Design:** declare three profile-owned record
sources: current appearance fields (Creature/Placeable/Door), Creature colors and
Creature body parts. Appearance rows own field key, numeric value, resolved name,
model/source and availability. Colors reuse the existing color/value/palette/label
shape; body parts own part ID, label and current value. Profile names and columns
remain declarations; common C++ captures/transfers ordinary typed records. The UI
will bind these columns to existing widgets, not receive markup. Game/toolset share
these declarations and the same record service; explicit per-peer audience/scope
admission still gates every selection. Ordinary gameplay visuals remain unchanged.

**Batch transform contract / ranges / lifetime:** equal-length arrays of explicit
server objects and parameter arrays -> one ordered record array per owner. The
appearance source takes one language argument; colors/parts take none. Only
supported full object handles enter after existing host admission. Wrong owner,
argument count or invalid required propset rejects the whole batch. Unknown
appearance IDs retain their numeric value and explicit unavailability; fixed-model
Creatures have empty color/part arrays. Valid color/value checks and visible-part
policy reuse the profile functions/catalog. Output is copied by the existing
<=1 MiB selected-record boundary; strings and integers outlive VM/native borrows.
No object creation, visual mutation, inventory traversal, source write or unselected
catalogue export. Declarations are stable per profile generation; selected values
change with the object/source sequence. ASSUMPTION: the existing native rules
remain frozen between resource/service generations — affects cached accessory
labels and is the same lifecycle used by their published model rows.

**Cost / platform:** Linux owner-thread SmallS capture and bounded GNS transfer.
Work scales with requested owners plus their visible part counts; up to 16 selected
record demands follow the existing protocol bound. Accessory labels are retained
once per profile initialization in indexed arrays, with no per-request table scan.
UI palette assets remain installed assets. Native registry lookups are the existing
service boundary; all retained output is contiguous owned record buffers. No
performance improvement is claimed. Measure encoded bytes and selected fixture
row counts; no latency target is established for this cold explicit selection.

**Implementation Map / Data Flow / Build Sequence:** add the profile appearance
record producer; extend profile exports/declarations and accessory label access.
Verify current-value/name parity against native UI helpers, mixed-owner atomic
rejection, output ownership and unchanged object counts. Extend actual-host
manifest checks and two-client generic record delivery to cover the new sources.
Build at `-j2`, then run profile/native/transport regressions. Next, bind received
records into existing Appearance widgets and its selection lifecycle before normal
prepared-area activation; Item appearance/preview remains a separate recorded gap.

**Simplification / done:** reuse typed record/schema admission, compression,
paging and existing appearance/body/color policy. Do not acquire option catalogues
for read-only controls; do not introduce another rendering path or duplicate full
objects. Producer acceptance requires local-fixture parity, explicit invalid data,
batched two-client delivery and no native mutation. UI activation and graphical
parity remain required and are not proved by producer/transport tests alone.
