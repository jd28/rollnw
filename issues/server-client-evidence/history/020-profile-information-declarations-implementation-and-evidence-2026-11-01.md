> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-profile-information-declarations--implementation-and-evidence-2026-11-01"></a>

### Profile information declarations — implementation and evidence (2026-11-01)

Implemented the optional profile `replication_views()` hook and the small
`core.replication` declaration vocabulary. Profiles mark fields `game`, `toolset`
or `shared`; a shared field is one declaration row. `field()` is just an immutable
row constructor, analogous to a literal; profile execution, validation, compilation
and selection operate on batches. No annotation/parser changes were made.

The server compiles named views into indices into its existing propset manifest,
deduplicating the union of exported fields. Names/indices are owned and stable for
that schema generation. Selecting owners/view/audience/pages generates an ordinary
capture request; existing exact host grants, live-handle checks, source sequence
and runtime generation still control reads. Selection does not grant access.
Invalid declarations and selections preserve previous outputs. Array maxima bound
source totals and fail explicitly; they never silently truncate state. Scalar
selection ignores array offsets and always requests one value.

The first NWN declaration is in `nwn1/replication.smalls`: current/temporary health
state is shared; authored HP/base-max settings are toolset-only. This is raw state,
not a replacement for the character sheet's rule-derived HP. The real consumer
trace found that `get_max_hitpoints` derives maximum HP from base state, ability,
level, modifiers and temporary HP. Consequently cached `hp_max` is deliberately
excluded; the existing server inspection projection remains responsible for that
display. Strings, resource/object references and nested records are not silently
added to the primitive snapshot path.

Nine new checks cover alternate-profile declarations, shared versus exclusive
fields, page expansion, denied toolset capture under a game grant, unchanged source
dirty state, missing/malformed hooks, duplicate/invalid/oversized declarations,
conflicting maxima, unsupported fields, failed-output preservation, expansion
limits and compiled/source teardown. The alternate-profile capture is encoded,
decoded and installed/read through the shared mirror after server services shut
down. It needs no receiver-side profile or local object allocation. The NWN case
loads the real `drorry` fixture and compares selected values with source propsets.
Its raw RNPB payload is **104 bytes for 2 game fields / 172 bytes for 4 toolset
fields**, before RNWV/RNWT framing or compression; these are fixture sizes, not a
production bandwidth or latency result.

**Verification:** client/server and all four relevant test targets build
at -j2. Focused checks: 35 passed. Full native/profile suite: 207 passed, 2 optional
CAF corpus tests skipped. Protocol: 113 passed. Browser: 135 passed. Two-client
GNS transport: 46 passed after local-socket approval. Total: **501 passed, 2
optional skips**, excluding the repeated focused run. Formatting, the expanded profile
boundary guard and whitespace checks pass; retained historical evidence remains
byte-identical. The first headless startup caught unsupported qualified-struct-
literal syntax in the new script; using the existing imported-name syntax fixed
it, and subsequent startup/capture checks pass. The broad rebuild reported six
GCC null-dereference warnings in unchanged external Taskflow instantiations from
`preview_scene.cpp`; the final incremental build has no warnings. No desktop/GPU
application was launched. Windows runtime remains unverified.

Evidence: `tmp/server-client-verification/profile-information-*.{log,xml}`.
The simplification pass retained existing schema, binding, capture, grants and
owned mirror machinery, with no new wire format or feature-specific message.
Metadata work is cold and generation-scoped; selected work uses contiguous member
rows and bounded overlap checks. No performance improvement is claimed.

**Remaining gate:** connect these declarations to host view discovery/admission,
BrowserViews negotiation, owned presentation and close/resync/reconnect cleanup.
The declaration records are not yet advertised on the wire or selected by the
ordinary application. Complete that consumer contract, including server-derived
presentation and migration of the Classes/local-rule dependency, before claiming
the new view path is usable. Audience-filtered discovery and view-ID/generation
correlation must be settled with that integration. Editing remains out of scope.

<a id="legacy-named-information-views-on-the-existing-transport--plan-2026-11-01"></a>

### Named information views on the existing transport — plan (2026-11-01)

**Tier 1 continuation within the Tier 2 consumer gate / frame:** carry the already
implemented profile declarations through the existing manifest subscription and
owned receiver. Clients select advertised view IDs/audiences/pages, rather than
maintaining a second field list. This finishes the metadata/selection transport
boundary; BrowserViews slots, normal UI dispatch and Classes presentation remain
explicit subsequent integration work. Plan B is a visible unsupported/invalid
manifest failure; no local profile inference.

**Patterns & Conventions Found:** `propset_replication.cpp:109` already compiles
view membership into canonical schema/field indices; `view_protocol.cpp:1170`
serializes bounded RNPS metadata; `view_subscriptions.cpp:248,374` registers and
captures the connection manifest. `propset_replica.cpp:80` validates and owns it,
rejecting changed metadata at the same generation. Reuse these records, codecs,
GNS pacing/compression, error_context, exact field grants and install barriers.

**Data / platform / cost:** current NWN input is one view of four integer scalars,
two shared and two toolset-only. Alternate-profile fixtures also include arrays
and game-only fields. Metadata is stable per world/schema generation; selected
values/owners change independently. Limits remain 256 views, 4096 total member
rows, 256-byte names, 256 KiB wire/1 MiB owned manifest and 128 selected pages.
Malformed names/IDs/order/masks/counts reject atomically. Common expected input is
one selected object/view; ASSUMPTION: production request frequency is not measured.
Linux owner-thread capture and receiver-owned storage are the platform constraints.
No project files, VM state or native client objects are written. Encoding/validation
is linear in bounded metadata; selection also validates the supplied manifest,
then walks selected members and at most 8128 overlap pairs. Metadata installation
is cold; registering compiled views copies the bounded binding once. No latency
or performance improvement is claimed.

**Architecture Decision / Component Design:** make named membership part of the
existing PropsetManifest, with RNPS v2 when views are present and unchanged v1
for field-only manifests. A view row owns its name and sorted (schema, field,
audience-mask) members. RNPS v2 keeps the v1 header/schema layout with version=2,
then appends view_count:u32 and each (name_bytes:u32, UTF-8 name, member_count:u32,
(schema:u32, field:u32, clients:u8) members) row, all integers little endian.
An empty view table uses v1; empty v2 tables reject. Sorted view position + 1 is
its generation-scoped ID.
Remove the duplicate compiled membership table: PropsetViewBindings reads the
manifest's rows. Existing schema digests and receiver equality now include names
and membership, so membership changes require a greater generation. Baseline
RNVI/RNPB messages remain unchanged; the common selection helper expands advertised
views to their existing exact page requests, with no receiver Runtime.

Structural discovery remains one shared manifest, including audience masks and
schema names; this metadata is not private or an authorization grant. Audience
filtering selects member/value needs, not a second per-client schema namespace.
Actual values still require the host's exact object/field grants; requesting the
toolset audience cannot grant itself access. Confidential schema-name redaction
is not a requirement of this slice. Do not add per-peer ID remapping or caches.

**Batch contract / Data Flow:** profile declarations -> compiled manifest/bindings
-> explicit host registration -> existing admitted manifest transfer -> validated
owned replica -> <=16 owner/view/audience/page selections -> <=128 exact field
pages -> existing admitted baseline transfer/install/read. All transforms preserve
prior outputs on invalid input. Installed view IDs are borrowed only from the
current manifest; pending captures retain world/generation and server subscription.
Close/reset discards descriptors and values; schema changes invalidate grants and
subscriptions. Indices address contiguous rows; no new pointer-heavy hot path.

**Implementation Map / Build Sequence:** extend `propset_replication.hpp/.cpp`
and `view_protocol.cpp` for owned membership, common selection and RNPS v2; extend
`propset_replica.cpp` storage accounting; add a batch declaration registration
entry point in `view_subscriptions.hpp/.cpp`. Extend existing protocol, replica,
native registration/capture and two-client transport tests and profile docs.
First implement/verify codec and owned selection, then registration and GNS.

**Simplification / done / critical details:** reuse one manifest, existing grants,
wire page requests, subscription states and transfer queues. No new message family,
handshake, UI, annotation, VM feature, capability bit or automatic document opening.
Prove decoded selections work without a receiver profile; game selections omit
toolset values and forged toolset pages fail under a game grant. Cover invalid
membership, same-generation changes, close/reset, replacement generations and
independent two-client transfer/install. Run affected suites sequentially after
-j2 builds, formatting/profile-boundary/retained-ledger checks. Report GUI/GPU and
Windows checks as unverified. Do not label this full UI acceptance.

<a id="legacy-named-information-views--implementation-and-evidence-2026-11-01"></a>

### Named information views — implementation and evidence (2026-11-01)

Implemented named membership in the existing bounded PropsetManifest. RNPS v2
carries the name/field/audience tables; field-only v1 fixtures remain byte-identical.
There is one metadata namespace per world/schema generation. The compiled server
view wrapper now reads this same manifest table instead of maintaining a duplicate.
Manifest digests and owned-receiver equality include view names and membership;
local structural binding preserves those rows as well. A membership-only change
cannot reuse the old grants or install under the same generation.

`register_view_information` accepts the profile declaration batch with the same
atomic/monotonic generation rule as explicit exports. It publishes no object values
and issues no field grants. The received manifest feeds the existing plural
`select_propset_views` expansion without a Runtime or local profile. Resulting
requests use existing RNVI field pages, scoped admission, compression, paced
receipt, explicit installation and owned mirrors. No new transport family or
feature-specific command was introduced. Metadata storage remains bounded by the
existing limits; the replica accounts for retained view names/member capacities.

Ten new tests plus extended alternate-profile coverage verify canonical RNPS v2,
all truncation prefixes, invalid UTF-8/counts/IDs/masks/order, atomic batch failure,
combined metadata limits, receiver selection without profile code, changed
membership/generation, grant identity, actual selected-profile registration,
invalid registration preservation and old-subscription invalidation. The existing
alternate-profile test now expands the decoded receiver manifest after server
Runtime teardown. The real NWN declaration registers without creating objects or
opening a document. Primitive state still does not replace rule-derived display.

The new two-client GNS check receives and installs named metadata, selects game
and toolset pages, rejects toolset pages under the game's exact grant, and reads
only the requested values after explicit installation. Closing/resetting one
manifest releases its dependent pin/data; disconnect/reconnect reacquires metadata
without restoring old values or disturbing the other client. The fixture's
compressed baseline payloads were **73 bytes game / 88 bytes toolset**, excluding
RNWT framing; these are fixture byte counts, not production bandwidth or latency
claims. A 256-view/4096-member metadata fixture encoded to **40,716 bytes**.

**Verification:** all six requested client/server/test build targets succeeded at
-j2, with no compiler warnings in `named-information-build.log`. Sequential Linux
suites: native/profile **210 passed, 2 optional corpus skips**; protocol **119
passed**; browser **135 passed**; GNS transport **47 passed** after socket permission.
Total **511 passed, 2 optional skips**. Formatting, profile-boundary and whitespace
checks pass. Historical retained evidence is unchanged. Evidence files are
`tmp/server-client-verification/named-information-{build,native,protocol,browser}.log`
and `named-information-{native,protocol,browser,transport}.xml`. No desktop/GPU
application was launched and Windows runtime remains unverified.

**Simplification / final self-check:** reused the existing codec budgets, grants,
connection schema, transfer kinds and lifecycle; removed the duplicate compiled
membership table. No new cache, per-peer ID mapping or client rule execution.
Selection explicitly pays bounded manifest validation before indexing; no
unmeasured optimization claim. Public inputs have explicit bounds and atomic
failure, transforms consume batches, and metadata/values are owned. Remaining
cost is bounded cold registration copying and request metadata validation.

**Next gate:** wire these advertised declarations into BrowserViews discovery,
selection and owned read-only presentation, together with host catalog capability
and scoped-grant policy. Preserve the existing UI and server-derived results;
complete the Classes/local-rule migration before claiming the normal consumer
route is usable. Application startup does not yet register/advertise these views
automatically. The shared replica lifecycle is verified, not normal UI activation.
Editing, graphics acceptance and Windows remain gated work.

<a id="legacy-browserviews-named-information-integration--plan-2026-11-01"></a>

### BrowserViews named information integration — plan (2026-11-01)

**Tier 2 continuation / Frame:** connect named metadata and selected primitive
state to the existing BrowserViews lifecycle and actual browsing host. The host
must turn profile information declarations into bounded scope policy, without
constructing object-count times field-count permission tables. This gate ends at
owned selected values and catalog/connection integration. Existing server-derived
Details remain unchanged; normal widget dispatch and Classes migration still need
their consumer-specific work. Plan B is an unavailable capability/explicit read
failure, never local object loading or receiver rule execution.

**Patterns & Conventions Found:** `browser_views.cpp:32,160,236,487` already provides
fixed slots, correlated acceptance/transfer, deferred applied acknowledgments and
parent cleanup. `view_subscriptions.cpp:120,302,376,424` enforces generation,
capability, exact fields and native scope, then issues exact capture grants.
`propset_replication.cpp:110` compiles named membership; `transport_gns.cpp:208`
handles explicit catalog discovery; `tools/server/main.cpp:400` registers the host
module after startup resources. Reuse all those paths and error_context. Browser
connection close already discards the complete BrowserViews state.

**Data / platform / common case:** current NWN declaration has one view/four scalar
health fields; alternate fixtures have selected primitive arrays and multiple
audiences. Requests select <=16 owners/views and expand to <=128 field pages of
<=128 values; source arrays stay <=65536. Metadata is stable per schema generation;
source sequences and selected owners/pages change independently. Linux owner-thread
native/VM access, bounded GNS queues and immutable client-owned snapshots constrain
the design. ASSUMPTION: one visible selection batch is the common UI demand; its
production request frequency is not measured. Read declarations/selected fields;
write only host grants, client-owned metadata/values and protocol controls. No
source project/cache-resource/database mutation or new native client objects.

**Architecture Decision / Component Design — host:** extend the existing trusted
ViewReadGrant with an optional audience mask (0=exact grants only, 1=game,
2=toolset, 3=both). This is host policy, never taken from client input. A field is
allowed by its exact grant or by declared audience membership *and* the already
required explicit native Area/Module scope. Inventory descendants and referenced
objects remain excluded. Compile each exported field's union audience mask once
into the existing binding's flattened field order (<=4096 bytes per authority).
Admission/reconciliation use that index; revoke audience, scope or generation and
existing subscriptions invalidate. The final capture still receives exact selected
owner/field grants, created only after all native scope checks.

The authenticated browsing host explicitly grants toolset audience on catalog
capability discovery when named views exist; discovery grants no native root.
Module/Area opens supply scopes through existing admission. Ordinary game hosts
may grant game audience through the trusted API; no new login/role design here.
Host startup reads the selected profile's optional hook and registers generation
1 after module resources, without opening documents or creating edit metadata.
Catalog capability bit 256 becomes available; unknown bits remain rejected.

**Component Design — client / batch contract:** retain the existing 12 view slots
and add one manifest and one baseline slot, reflecting the server's one-per-kind
limit (close before reopening). Entry points explicitly open connection metadata,
then expand <=16 named-view selections using a live manifest and live Area/Module
parent. Retain exact expanded pages/generation/source sequence and both parent
request IDs. Receipt -> ready -> explicit install -> applied/live remains unchanged.
Any wrong generation, manifest subscription, scope, field/page or source sequence
fails before values can be consumed. Closing/replacing/resyncing either parent
closes the baseline; closing a baseline retains unrelated roots/metadata.

Snapshots already own the received data; do not add a second PropsetReplica cache.
A cold singleton manifest accessor lends immutable metadata until the next view
mutation (nullptr for unavailable IDs/state). This borrow avoids copying up to
1 MiB to enumerate names; it is not a pointer-heavy hot path. The selected-values
builder validates both parents and copies the complete requested batch into an
owned PropsetBaseline, atomically; consumers use it at publication, not per frame.
No new UI or automatic opening. Disconnect/restart uses existing full-state reset.

**Cost / access pattern:** host compilation walks stable member rows once and
stores <=4096 audience bytes. Per-selected-field policy is an indexed read plus
existing binary exact-grant lookup; capture cost remains selected values, with
no object-count-sized grant materialization. Client control walks at most 14
contiguous slots with predictable kind/phase branches. New staging owns at most
the existing 1 MiB metadata and 1 MiB baseline limits; transient owned presentation
adds one baseline copy. Raw receive buffers and compression retain existing bounds.
No new worker, queue or performance claim. Native full handles cross the protocol
because they carry server identity/version; internal tables use indices.

**Implementation Map / Build Sequence:** extend propset bindings and
view_subscriptions policy; wire profile registration and catalog capability/grant
issuance in server main/transport/browser protocol; extend browser_views.hpp/.cpp
for explicit metadata/selected-state APIs and dual-parent cleanup. Extend existing
native admission, browser protocol/lifecycle, real-host and two-client GNS tests,
plus profile-package docs. No wire family/version additions.

**Simplification / done / verification:** reuse owned snapshot slots instead of
duplicating an installed cache; add two singleton slots rather than replacement
pairs that the server cannot admit; compile audience membership instead of scanning
all declarations or issuing per-area-object field tables. Prove exact-only grants
still deny by default; scoped game/toolset masks reject wrong audiences, foreign
owners and inventory descendants. Verify metadata alone opens nothing, ready data
is correlated and installation remains explicit, malformed replies fail, parent
close/cancel/resync clears dependent values, reconnect is independent, and an
actual host advertises selected-profile metadata. Build at -j2; run suites
sequentially, formatting/profile-boundary/retained-ledger checks. GUI/GPU and Windows
remain unverified; do not claim full normal UI acceptance or collaborative editing.

<a id="legacy-browserviews-named-information-integration--evidence-2026-11-01"></a>

### BrowserViews named information integration — evidence (2026-11-01)

Implemented the preceding contract. The actual browsing host registers the
selected profile's declarations after startup resources and advertises capability
256 during explicit discovery. Its trusted toolset policy uses the compiled field
audience table; direct native scope and exact source/schema checks remain required.
Exact-only grants still default to zero audience. No per-object permission table,
new wire family, database, authored-resource download or automatic object opening
was added.

BrowserViews now owns one connection manifest and one selected baseline in its
existing receive/install lifecycle. Named requests expand through received metadata;
both the installed manifest and Area/Module parent are required. Complete selected
values remain caller-owned at publication. Generation/selection mismatches reject,
either parent's closure/resync clears the baseline, and connection reset drops all
metadata and selected state. The bounded control queue covers all 14 slots; the
capacity regression now verifies atomic rejection and drainage in 4/4/4/2 messages.

**Linux verification:** 523 tests passed, two optional corpus tests skipped:

- Browser: 143 passed, including eight new information lifecycle tests.
- Native/profile: 213 passed, two skipped; audience isolation/revocation, exact-only
  behavior and nested-inventory rejection covered by three new admission tests.
- Protocol: 119 passed.
- GNS/actual host: 48 passed. Two real BrowserConnections independently discover,
  install and select game/toolset pages without downloading their authored CAF.
  Manifest close and disconnect/reconnect preserve the other client's live view.
  The actual host supplies the selected profile's named manifest, preserves source
  bytes and creates no workspace database during browsing.

Built `rollnw-client`, `rollnw-server` and all four test targets at -j2; tests ran
sequentially after builds. Two test-fixture indexing warnings were fixed before
the final runs. The initial browser run exposed the old 12-slot capacity fixture;
the corrected test now fills all 14 slots. Formatting, `git diff --check`, the
profile display boundary guard and a byte comparison of the retained ledger against
`04f0ccdee` pass. Evidence: `tmp/server-client-verification/browser-information-*`
build logs, suite logs and XML results (local artifacts).

**Self-check / remaining gate:** contracts, bounded batches, singleton exceptions,
ownership, errors and costs are documented above. The simplification pass avoided
a second replica cache and per-object grant expansion. No throughput/frame-time
improvement is claimed. Normal widget dispatch, Classes migration and live value
updates still need their consumer-specific work; this gate does not prove graphical
parity or authoring. No GUI/GPU or Windows runtime check was performed for this change.

<a id="legacy-named-information-presentation--plan-2026-11-01"></a>

### Named information presentation — plan (2026-11-01)

**Tier 1 prerequisite within the Tier 2 consumer migration / Frame:** the next
consumer cannot infer rule labels from primitive propset values. Implement the
server-side named projection boundary and an owned read-only adapter for the
existing Classes widget before designing its wire activation. Preserve the old
route until replacement acceptance. Plan B is an explicit unavailable/invalid
presentation, never client rule evaluation or omitted text.

**Patterns & Conventions Found:** `ObjectInspection.hpp:29` already owns bounded
UTF-8 group/label/value rows; `profile_displays.cpp:325` roots batched script calls
and validates before publishing. `nwn1/creature.smalls:386` already separates
assigned slots from profile class labels/bounds. `creature_class_presentation.cpp:19`
and `creature_workbench_view.cpp:727` are the existing snapshot and markup consumers.
Reuse these formats, validators, script policy and controls; no feature wire tags,
new schema registry or annotation syntax. Use ERRARE before failures unwind.

**Data/platform/common case:** Linux owner-thread C++/Smalls and existing RmlUI.
Observed NWN progression is two fixed arrays of eight class IDs/levels, with
inactive slots (-1,0); current UI renders assigned rows, labels and level text.
Read-only controls need no edit bounds or native slot identities. Declare both
arrays once as shared information; profile-owned presentation resolves labels on
the authority. Selection names/audiences/languages change on demand; declarations
are stable per generation. ASSUMPTION: one selected creature is the common demand;
production frequency is not measured. Test batches and an alternate profile without
NWN schema/rule concepts. Input is <=16 full handles + named view + game/toolset
selector + language. Output owns <=128 presentation rows per selection, <=16 KiB
per UTF-8 string and <=1 MiB aggregate capacity; reject malformed names, handles,
audiences, duplicates, over-budget output and unsupported hooks atomically.

**Architecture Decision / Component Design:** extend ObjectInspection with named
selection/view rows, keeping fixed inspection selections unchanged. Reuse one
row validator for both. Add optional `project_information(objects, names, clients,
languages) -> array!(core.inspection.View)` on the selected profile and one Runtime
batch boundary. Host admission must separately validate declared membership,
generation and native scope before invoking it; this hook is not a read grant.
No networking enters Runtime or propset storage. The NWN producer handles its
explicit health/progression view names; all game names and rules stay in that
profile. Rule-dependent maximum HP is recomputed through the existing rule path.

**Consumer / ownership:** a batch adapter copies the generic owned rows into the
existing Classes snapshot with a read-only flag and verbatim text values. It takes
no Runtime/native owner lookup. It rejects multiple groups instead of dropping
headings the Classes widget cannot represent. Read-only rows have no edit slot;
markup disables mutation controls and both command-capture/execute paths reject.
Existing local numeric/editable presentation remains available until migration.
Caller selects the appropriate declared view and correlates world/sequence before
installation; this in-process prerequisite alone does not activate network UI.

**Cost / simplification:** linear bounded row/text copying, at most 16*128 rows;
existing VM budget and GC rooting. Temporary output retains the previous batch
until validation succeeds. One row representation and validator serve both paths;
no text parsing back into numbers, client rules, cache, per-frame projection or
new thread. Borrowed Runtime/VM values live only within the owner-thread call;
consumer output is owned and survives source/Runtime teardown. No performance
improvement is claimed; CPU/frame latency is not measured in this gate.

**Implementation Map / Build Sequence:** extend ObjectInspection validators,
Runtime hook loading/projection and NWN replication/profile scripts; extend the
existing Classes snapshot, adapter and widget guards. Add native/profile and
browser regressions, update declaration-count expectations and profile docs.
Build affected client/server/test targets at -j2 and run suites sequentially.

**Done / Verify:** shared raw progression fields survive ordinary manifests;
server-produced labels/health match local fixtures; alternate profiles need no NWN
concepts; invalid late rows preserve output and diagnostics identify owner/view;
read-only Classes presentation owns text after source destruction and carries no
mutation targets. Check formatting, profile boundary and retained ledger. Wire
selection/correlation, actual remote widget dispatch, old Classes retirement and
GUI/GPU/Windows validation remain explicit subsequent consumer work.

**Next wire design questions:** advertise which declared views provide presentation
and for which audiences; bind a named projection to the installed manifest,
native parent and exact source sequence; define atomic installation with any raw
pages consumed alongside it. Admission must authorize the derived presentation
explicitly, not infer permission from a matching name or hook. Reuse existing
inspection rows and paced transfer, but do not reinterpret legacy Classes IDs or
silently add names to an unversioned packet. These decisions must be settled before
the named hook is reachable through the network or normal remote widget dispatch.

<a id="legacy-named-information-presentation--evidence-2026-11-01"></a>

### Named information presentation — evidence (2026-11-01)

Implemented the bounded in-process projection and consumer prerequisite. Profiles
can supply `project_information` with existing inspection rows; the Runtime checks
the batch and copies owned output without native/VM borrows escaping. Fixed and
named inspections share row/text validation, with context captured before unwind.
The hook is not yet a network operation or a permission grant.

NWN declares its two progression arrays once as shared fields. Captured game and
toolset baselines match all eight slots, including empty slots. Named progression
resolves the existing rule labels on the authority. Health presentation uses the
current rule calculation rather than the cached maximum; toolset-only authored
rows stay out of the game selection. Unsupported names and invalid levels fail
through the VM error boundary with view/slot/value diagnostics. An alternate
profile supplies non-NWN energy rows and audience-specific text without loading
NWN propsets. Owned results remain valid after native and Runtime destruction.

The Classes adapter preserves verbatim value text, duplicate labels and empty
values, with no Runtime lookup or edit slots. It rejects multiple groups that the
widget cannot represent. Existing markup escapes text, disables mutation controls
and rejects captured commands/combobox actions after read-only replacement. Native
authored values, mutation epoch and undo count remain unchanged in that regression.
This checks the existing widget headlessly; normal remote dispatch is not enabled.

**Linux verification:** 538 passed, two optional corpus tests skipped:

- Native/profile: 216 passed, two skipped, including three new named projection
  cases and extended raw progression parity coverage.
- Browser: 145 passed, including two new owned presentation/rejection cases.
- Creature workbench: all 10 RmlUI tests passed, including the new server-produced
  read-only display/stale-command case and existing mouse/keyboard/editing checks.
- Protocol: 119 passed; GNS/actual-host: 48 passed. These regress the existing
  protocols and expanded declaration batch, not named presentation wire delivery.

Client, server, all four server/browser targets and the main test target build at
-j2. Initial compilation caught two test-only handle resets needing explicit
`ObjectHandle{}`; fixed before testing. The broader rebuild emitted six warnings
from unchanged vendored Taskflow/std::function instantiations in preview_scene;
the final incremental build has no warnings/errors. Tests ran sequentially after
all builds. Formatting, profile-boundary guard, `git diff --check` and the
byte-identical retained-ledger comparison against `04f0ccdee` pass. Evidence is in
local `tmp/server-client-verification/named-presentation-*` build logs and test
logs/XML. No authored module files or installed binaries were modified.

**Simplification / self-check:** reused inspection rows, validation, VM budget,
GC rooting, class policy and original markup; no numeric text parsing, second
schema registry, wire tag, client rule call or automatic subscription was added.
Batch ownership, limits, failure behavior and costs are explicit above. No
performance improvement, graphical/GPU parity or Windows runtime validation is
claimed. The named wire questions above and old Classes-route retirement remain
the next bounded migration work; live updates and editing are still later gates.

<a id="legacy-named-presentation-delivery--plan-2026-11-01"></a>

### Named presentation delivery — plan (2026-11-01)

**Tier 2 / Frame:** deliver the existing named projection through the existing
inspection subscription and BrowserViews lifecycle. A consumer must obtain owned,
server-resolved display rows without loading matching local rules. This gate ends
at a tested BrowserViews-to-existing-Classes-adapter path; normal widget dispatch
and retirement of the numeric Classes route require subsequent UI acceptance.
Plan B is explicit rejection/unavailability; never infer display permission from
raw field access or silently evaluate rules on the client.

**Patterns & Conventions Found:** `view_protocol.cpp:595` encodes bounded inspection
rows; `view_subscriptions.cpp:125` reconciles generation, scope and install leases;
`browser_views.cpp:570` binds selected raw pages to two live parents. Reuse these
codecs, subscription slots, pacing, installation barrier and ERRARE/error context.
`profile_displays.cpp:211` extracts profile declarations; `propset_replication.cpp:118`
compiles their canonical metadata. No new transport family, replica or UI.

**Data / platform / common case:** Linux owner-thread C++/Smalls and GNS; bounded
single active transfer per peer, pull-paced frames and explicit applied receipts.
Observed NWN declarations contain health and progression; projection already uses
full ObjectHandle, name, one audience (1 game or 2 toolset), language and owned
UTF-8 rows. ASSUMPTION: one selected creature is the common request; demand rates
are unmeasured. Metadata is stable per generation; selection/sequence changes on
navigation or publication. Use existing batches of 1..16 selections, <=128
presented rows, <=16 KiB per cell and <=1 MiB owned rows. Malformed, duplicate,
undeclared, ungranted, stale and oversized input rejects before publication.

**Architecture Decision / contracts:** add presentation_clients (0 none, 1 game,
2 toolset, 3 both) to each profile information declaration. RNPS v3 inserts that
u8 after each view name; v1/v2 retain their bytes/meaning. Missing projection hook
rejects registration of an advertised presentation. Metadata remains descriptive;
a separate trusted host presentation audience mask (default zero) and capability
512 authorize requests within explicit native scopes. The browsing endpoint may
grant toolset presentations only. Raw field grants never imply this permission.

Named requests reuse inspection kind 3 and slots, with RNVI v8: common prefix,
source_sequence:u64, generation:u64, manifest_subscription:u64, count:u32,
then full handle:u64, u32-length name (1..256 UTF-8 bytes), client:u8, language:u32.
Controls retain generation/manifest identity and carry no selections. Fixed
inspection v2 and Classes v6 remain unchanged. Names deliberately reuse the
existing NamedInspectionSelection boundary; at most 4 KiB per batch avoids a
second numeric selection/conversion representation. Metadata lookup uses binary
search in the existing sorted view vector, not a new map or per-object table.

RNWV v2 kind 3 carries context, scope:u64 (Module or Area), generation:u64,
manifest_subscription:u64, count:u32, then the same named selections and existing
row counts/cells. RNWV v1 fixed inspections remain unchanged. Decode validates
structure and owned bounds; BrowserViews also requires exact ordered selections,
world/sequence/generation/manifest identity and both live parents before ready.
Module selection permits only that Module; Area permits direct native bindings.
Server capture runs only after host admission and exact source-sequence checks.

**Ownership / transform:** immutable profile declarations -> canonical manifest ->
explicit trusted grant -> admitted named batch -> Runtime owned rows -> existing
paced inspection transfer -> correlated BrowserViews staging -> owned UI rows ->
explicit install/applied. Client stores requested selections and a manifest parent
in existing inspection slots, without local native or Runtime lookups. Revocation,
manifest close/replacement, scope invalidation, sequence change and disconnect
invalidate dependent rows. When raw pages and display rows form one presentation,
consumer builds both at one source sequence, publishes together, then passes both
request IDs to existing atomic install; receipt alone does not acknowledge either.

**Cost / simplification:** bounded linear row/text copying and <=16 binary searches
in <=256 sorted declarations per open; retain old output until the new batch is
valid. Existing VM budget and transfer/storage limits still apply. Selection
strings are cold request metadata; hot transfer accesses contiguous bytes, existing
native ObjectHandles are required authoritative identities, not pointer graphs.
No per-frame projection, extra mirror, new kind, download, annotation syntax or
permission inference. No performance improvement is claimed.

**Implementation Map / Build Sequence:** extend propset definition/manifest,
profile extraction, NWN declarations and Runtime hook availability; extend existing
inspection codecs, host admission/reconciliation and discovery capabilities;
extend BrowserViews open/correlation/build/cleanup. Add protocol, native/profile,
BrowserViews and GNS regressions; update profile docs and this evidence. Build
client/server/test targets at -j2; run suites sequentially after the build.

**Done / Verify:** old protocol fixtures still pass; v3 metadata and v8/v2 named
messages round-trip and reject invalid bounds/version/identity; no hook, undeclared
view/audience, missing grant, stale scope/manifest/sequence reject without capture;
two peers receive owned rows independently through GNS; client output survives
source teardown and feeds existing read-only Classes adapter without local rules.
Exercise revocation/close/replacement and receipt-before-install. Formatting,
profile boundary and retained ledger must pass. No graphical/GPU/Windows runtime
acceptance, normal remote dispatch, live deltas or editing is claimed here.

<a id="legacy-named-presentation-delivery--evidence-2026-11-01"></a>

### Named presentation delivery — evidence (2026-11-01)

Completed the delivery gate above. Profiles explicitly advertise presentation
audiences; zero remains unavailable. RNPS v3 carries that metadata while v1/v2
retain their formats. Registration rejects an advertised projection without its
hook. Host capability and presentation audience grants remain distinct from raw
propset grants. The catalog endpoint grants toolset presentations within explicit
native scopes; discovery itself opens no object.

Named requests reuse inspection kind 3 with RNVI v8 and RNWV v2, the existing
compression/pacing and receipt/install barrier. Old fixed inspections and Classes
messages retain their formats. Unsupported or mismatched versions reject; this
is not an automatic downgrade or a claim that older clients understand v3/v8.
Names reuse the existing bounded selection representation (maximum interest
4,446 bytes). Both native Module-only scope and direct Area bindings are enforced,
with exact generation/source sequence and a live installed manifest. Denied
requests in the alternate-profile test invoke the projection zero times.

BrowserViews reuses the existing inspection replacement slots and stores both
parents. Replies must match the exact ordered handles, names, audiences, languages,
generation, manifest subscription and sequence before becoming ready. The builder
returns owned text without a Runtime. Closing a manifest while acceptance is
pending still sends a correctly correlated close; revocation, sequence/generation
changes and parent cleanup release pins/staging while preserving caller-owned data.

The two-client GNS test receives NWN progression through the new path and feeds
both outputs to the existing read-only Classes adapter. It waits for the server's
receipt state, verifies that receipt is not installation, and installs raw pages
and text together at one sequence. One client's close/reconnect leaves the other
client independent; owned text survives cleanup. The alternate profile defines
Energy rather than any NWN classes/feats and exercises the same host admission,
Module/Area capture and invalidation without NWN propsets.

**Linux verification:** 545 passed, two optional corpus checks skipped:

- Protocol: 122 passed, including old-format regression, maximum named requests,
  versioned presentation metadata, truncation, malformed names/audiences, mixed
  variants and atomic output preservation.
- Native/profile: 217 passed, two optional real-CAF corpus checks skipped. Missing
  hook, absent host grant, wrong audience/name, stale identity/sequence/generation,
  Module descendant rejection, independent revocation and no-NWN capture pass.
- Browser: 148 passed, including owned adapter output, invalid demand, mismatched
  acceptance/snapshot, and manifest-close-before-acceptance checks.
- GNS/actual host: 48 passed, including the extended two-client delivery case.
- Headless RmlUI creature workbench: all 10 tests passed; mutation controls and
  previously captured commands remain rejected by read-only presentation.

Client, server, four server/browser test targets and the main test target build
at -j2. Builds caught two test-only aggregate initializers and a shadowed local;
these were fixed before the final clean build. The initial broad rebuild emitted
six existing Taskflow/std::function warnings from unchanged preview_scene code;
the final incremental build has no warnings/errors. Suites ran sequentially after
all builds. Formatting, profile-boundary guard, `git diff --check` and the
byte-identical retained-ledger comparison against `04f0ccdee` pass. Local evidence:
`tmp/server-client-verification/named-delivery-*` logs/XML. No installed binaries
or authored project files were changed.

**Simplification / self-check:** one inspection row codec now serves fixed and
named rows; existing subscription slots, parent cleanup, transfer pacing and
batch installation serve both. No second mirror, wire kind, numeric name mapping,
local rule resolution or per-object grant table was added. Input/output ownership,
limits, common demand assumption, cost and failure behavior are documented above.
No performance improvement or graphical/GPU/Windows runtime acceptance is claimed.

**Proposed next gate (corrected by the application audit below):** connect the normal remote Classes consumer to the declared
named presentation using this tested lifecycle, verify original widget behavior
and graphical parity, then retire the dedicated numeric Classes route only after
replacement acceptance. No automatic subscriptions, live deltas or editing were
introduced in this gate. The prior wire-design questions are resolved by the
contract above; consumer activation and route retirement remain unfinished.

<a id="legacy-prepared-classes-consumer-handoff--corrected-gate-and-plan-2026-11-01"></a>

### Prepared Classes consumer handoff — corrected gate and plan (2026-11-01)

**Tier 1 within Tier 2 / Frame:** the preceding next-step wording understated an
application dependency. `browser_commands.cpp:193` still downloads documents and
opens ordinary local tabs. No normal application caller invokes `open_browser_area`
or installs `BrowserAreaPresentation`; `object_workbench_view.cpp:1825` builds
snapshots through the local Runtime. A local handle must never be used as a server
handle, even when its bits happen to match. Do not activate just Classes by guessing
object correspondence or by adding another editor. Complete the prepared consumer
handoff now; keep application activation and numeric-route retirement gated.

**Patterns & Conventions Found:** `browser_area_presentation.cpp:83` already
installs owned Details before applied and clears them on invalidation;
`browser_views.cpp:674` validates named rows against both live parents;
`creature_class_presentation.cpp:85` produces owned read-only widget snapshots.
`creature_workbench_view.cpp:727` renders those values without interpreting them.
Reuse these, their limits, staged handoff and ERRARE diagnostics. No wire changes,
Runtime changes, new subscription family, copy of the project or new UI layout.

**Data/platform/common case:** Linux C++ owner-thread viewport plus RmlUI. Input is
an installed external-identity area scene and a complete named inspection batch
(1..16 selections, 128 displayed rows/selection, 16 KiB/cell, 1 MiB aggregate).
Output is owned Classes snapshots in selection order, held by the existing area
consumer. The current widget accepts Creature owners and one group per selection;
reject unsupported shapes without dropping text. ASSUMPTION: one selected creature
is the common demand; production rates are unmeasured. Identity and declared names
are stable for one manifest generation; selection, connection and source sequence
change on navigation/republication. No native lookup, rule evaluation or authored
writes are needed. Service/catalog/session changes invalidate the whole consumer.

**Architecture Decision / Component Design:** extend `BrowserAreaPresentation` with
an owned Classes batch alongside Details. Both use the existing inspection request
slot and are mutually exclusive: a successful handoff clears the previous variant.
The area scene and unrelated lists stay installed. A named Classes handoff checks
ready lease, installed area identity/sequence, current session, external scene and
live manifest, builds the whole adapter batch, then publishes and acknowledges.
Before handoff, failures preserve the previous consumer; after handoff, failure
clears the consumer and requires connection reset, matching existing transitions.
Selection close releases both inspection variants and cancels current/pending
inspection interests for that area. Parent invalidation clears rows before use.

The widget gets a direct snapshot overload, with the existing state overload
forwarding to it. The same markup renders local snapshots and server-owned text;
no fabricated local ObjectDetails/native object is necessary for this rendering
boundary. Caller must correlate the target to the installed consumer before render.
Existing read-only mutation guards remain in place. The viewport is a genuine
singleton; its transition operates on the existing batch adapters, not separate
single-object capture logic. Native ObjectHandles remain authority identities;
all row traversal is bounded and linear, with call-scoped renderer references.

**Cost / simplification:** publication copies validated named rows through the
existing BrowserViews builder, then adapts their labels/values to owned widget
storage. The temporary named batch and new widget batch coexist with the old
consumer until validation; each uses the existing bounded APIs. Reuse existing
owned batches and invalidation state;
no per-frame projection, name-to-native mapping, second replica, queue or thread.
The new render overload borrows the existing snapshot for one synchronous call.
No performance improvement is claimed. Explicit full metadata/profile/scene work
is deferred to its actual consumer rather than inferred from a view name.

**Implementation Map / Build Sequence:** modify
`tools/client/browser_area_presentation.hpp/.cpp` for Classes install/inspection
close/cleanup; `tools/client/creature_workbench_view.hpp/.cpp` for direct snapshot
rendering; extend `tests/server_nwn_area_scene.cpp` for lease, correlation,
replacement, close-before-acceptance and disconnect cases; extend
`tests/rollnw_client_browser_workspace.cpp` for the real RmlUI widget using a remote
handle absent from the local object manager. Update this plan. Build client,
server, browser-scene/browser/main test targets at -j2; run tests sequentially.

**Done / Verify:** prepared area receives complete Classes rows before applied;
malformed/unavailable batches preserve old consumers; replacement and manifest or
selection close clear the correct rows without replacing the area; late replies
cannot reinstall a cancelled selection; owned snapshots render through the existing
widget with disabled controls and no local owner. Verify unchanged original
editable widget behavior, formatting, profile boundary and historical ledger.
Headless rendering is not graphical/GPU/Windows acceptance.

**Correct application dependency order / unresolved design:** (1) bind normal
area-tab and viewport selection to the prepared scene's server world/full handles,
without publishing those into local Smalls/native edit consumers; (2) specify
profile-owned binding of named information to existing workbench surfaces, so C++
does not guess `creature_progression` or require matching local rule code; (3)
activate the named Classes consumer through that binding and verify original UI
parity; (4) retire the unused numeric Classes route after replacement acceptance.
Standalone blueprint inspection also needs an explicit server root/lifetime
contract; an Area grant is not a blueprint grant. These are local design questions
in this authoritative plan, not authorization for ad hoc identity mappings. No
normal application activation, automatic opening or route retirement is claimed
by this handoff gate.

<a id="legacy-prepared-classes-consumer-handoff--verification-2026-11-01"></a>

### Prepared Classes consumer handoff — verification (2026-11-01)

**Result:** the prepared-area consumer installs the complete named Classes batch
before sending applied. Fixed Details and named Classes replace one another in
the existing inspection slots. Selection close cancels the installed and pending
replacement requests and releases their rows; the area scene, manifest and
unrelated list pages remain. Manifest invalidation clears Classes, and disconnect
clears the area. Pre-handoff validation failures preserve the previous consumer;
an acknowledgment failure after publication clears all consumers for reset.
Diagnostics include request, scope, sequence and manifest context captured before
unwinding. No wire formats or profile declaration contracts changed.

The existing Classes renderer now accepts an owned snapshot directly; the original
state entry point delegates to it. The headless RmlUI check decodes named wire rows,
adapts them, destroys the source buffers, then renders an owner absent from the
local object manager. Escaping, verbatim nonnumeric values and disabled mutation
controls pass without fabricating native objects or ObjectDetails state. A stale
handle does not render the previous selection. Original editable Classes tests
continue to pass.

**Linux evidence:** all 185 tests passed with no skips: 26 prepared-scene/consumer
checks, 148 browser checks and 11 headless creature-workbench checks. Seven new
tests cover batch ownership, variant replacement, an unsupported late row,
close-before-acceptance, parent invalidation, staged failure and direct rendering.
Client, server, browser-scene, browser and main test targets build at -j2 without
warnings or errors. Suites ran sequentially after the build. Formatting,
profile-boundary guard, `git diff --check` and byte-identical retained-ledger
comparison against `04f0ccdee` pass. Logs/XML are retained locally under
`tmp/server-client-verification/classes-consumer-*`. Headless fixtures log missing
optional resource containers and toolset scripting modules; these results do not
establish normal application script integration or graphical acceptance.

**Final self-check / remaining gate:** framing, observed call sites, bounded batch
ownership, rejection policy, cost and common-demand assumption are recorded above.
The simplification pass reused one inspection lifecycle and one widget renderer;
it added no automatic subscriptions, second replica, native identity mapping or
per-frame projection. No performance claim, graphical/GPU check, Windows runtime
check, normal application activation or numeric-route retirement is made. The
next work is the application server-handle selection contract and profile-owned
binding described above, followed by their implementation and UI acceptance.

<a id="legacy-application-selection-ownership--plan-2026-11-01"></a>

### Application selection ownership — plan (2026-11-01)

**Tier 1 within Tier 2 / Frame:** normal frame publication currently passes
`renderer.active_viewer_object()` into Smalls and local workbench builders
(`client_application_frame.cpp:380–413`). A prepared scene's full handle can
collide with a local object's handle. Establish the identity boundary before
enabling that scene in the normal tab. Keep the working document route until the
prepared route has complete dispatch and widget acceptance.

**Patterns & Conventions Found:** `ViewerSession` already distinguishes external
identities and rejects native visual refreshes for them; its current `active_object`
accessor intentionally serves both sources. `ClientViewerViewport::active_object`
and `area_object` are the application/native accessors. `BrowserAreaPresentation`
owns installed context and cleanup; `ViewerSession::set_area_object_selection`
already checks prepared membership, including objects without geometry.
Existing UI captures copied identities and rechecks them before dispatch. Reuse
these boundaries, not a new object registry or protocol family.

**Data / platform / cost:** Linux C++ owner-thread event processing, one pinned
Area tab and one viewport selection. Input is one full handle from a pick/list,
the active tab's exact catalog path, and installed world/subscription/sequence,
catalog/service/session and scene generations. Output is a copied selection
intent, then a validated viewport selection and cancellation of prior inspection
and list interests. ASSUMPTION: one click is the common event; event rates are
unmeasured. Context is stable until replacement/reconnect; selection changes on
input. Validate membership against the existing area-object table (a strided
handle-field scan of at most 4,096 rows, O(N) at capture and dispatch); copy one
session path per captured event. Each viewer and prepared consumer adds one
uint64 scene-generation field; the event record is cold, owned data.
No per-frame table scan, native lookup, authored write or network wait. The local
accessor guard is a constant source check. No performance improvement is claimed.

**Architecture Decision / Component Design / Data Flow:** expose explicitly local
ViewerSession accessors and route the existing application getters through them;
external scenes return empty handles even when a matching native object exists.
The generic scene replacement generation belongs to ViewerSession, advances on
replacement/clear, and is recorded by the prepared consumer. Consumer installation
and reconciliation reject a replaced scene even if its filename is unchanged.
A cold `BrowserAreaSelection` captures context, request, catalog/service/scene
generations, session directory, resource ID and selected full handle. Capture
requires a live installed area and matching active resource. Dispatch consumes
the capture once and rechecks every field and membership. Stale/invalid input
fails before mutation. An accepted selection closes both old/current inspection
and list batches; cleanup failure clears the viewport/consumer for reset. Area
root selection clears the placed-object selection. No automatic subscriptions.
This event is a true singleton (one viewport/click); existing close operations
remain batch transforms. The scene has one RAII owner; accessors borrow it only
for the call, with no new pointer-heavy traversal.

**Simplification:** use the existing scene member table and cancellation paths;
no local/server ID translation, duplicate selection registry, worker, lookup
cache or generic dispatcher. The one scene-generation stamp removes filename-only
identity assumptions. Text and widget layout remain the existing client renderer.

**Implementation Map / Build Sequence:** modify `lib/nw/render/viewer/session.hpp`
and `.cpp` for local accessors and scene generation; `tools/client/viewer_viewport.cpp`
for the normal application's accessors; `tools/client/browser_area_presentation.hpp`
and `.cpp` for the selection contract and generation checks; extend
`tests/server_nwn_area_scene.cpp` for native collisions, stale captures, membership,
one-shot dispatch and dependent-interest cleanup. Build client/server and scene,
browser/main tests at -j2, then run the affected suites sequentially.

**Done / Verify:** external handles never leave the application/native getters;
native selection remains unchanged. Full server handles (including geometryless
members and native collisions) select only within the installed area. Wrong tab,
world, generation, session, source sequence or reused handle version is rejected
without losing existing consumers. Replacement under the same path invalidates
captures; valid selection closes old inspections/lists and preserves the area.
Check formatting, profile boundary and retained ledger. GPU/Windows and normal
prepared-route activation remain separate acceptance work.

**Application dispatch contract still to implement:** explicit area click records
the catalog target on the existing pinned tab, opens its area interest and advances
existing asset preparation without acquiring the authored CAF. Once ready, the
normal viewport installs the prepared consumer and draws it; pending/error states
remain in the existing shell. Tab/connection changes cancel interests before
releasing consumers/cache. Source identity selects the server inspection path
before any local Smalls/native publication. Server handles stay in the prepared
consumer, outside ObjectDocument and local workbench mutation state. Profile-owned
bindings select existing widget inputs; their metadata must carry data-selection
meaning, not executable UI or markup. Activation remains gated on that dispatch,
binding design and original UI parity. No identity inference from filenames or
matching handle bits is permitted.
