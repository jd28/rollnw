> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-workbench-surface-demand--plan-2026-11-03"></a>

### Workbench surface demand — plan (2026-11-03)

**Tier 1 within gate 2 / Frame / Patterns & Conventions Found:** the normal
application still uses native document objects. Directly wiring BrowserInventory
into it would mix identities and leave native-reading sections broken. Before
that switch, make the existing dispatcher demand only the opened section.
`object_workbench_view.cpp:2245` eagerly builds Feats, Spells and Inventory on
Creature activation; `rebuild_object_workbench_snapshots:1824` also reads Variables
and Classes. `refresh_object_workbench_snapshots:2359` repeats hidden collection
work on mutations. The existing surface-click handler already provides the
explicit navigation boundary. Plan B is the current native path, not removing
sections or inventing another UI; remote activation remains gated on the remaining
consumer contracts.

**Data / platform / cost:** one owner-thread workbench receives a full native
handle, tab identity, selected surface and existing query/filter/page state.
Its output is the existing owned row buffers and render invalidation flags.
The default surface is Details; collection sizes come from actual loaded object
state and installed profile catalogues, so hidden collection cost is unbounded by
the Details row count. ASSUMPTION: Details is the most frequent initial section —
affects expected savings, not correctness. Object selection and navigation are
cold events; frame rendering consumes retained rows. Mutations refresh the active
section; entry rebuilds a previously hidden section before using its rows.
Existing builders keep their validation/diagnostic policy. No new network/layout
or profile rule is introduced. CPU/memory work removed is hidden snapshot building;
no elapsed-time or frame-time claim is made without measurements.

**Architecture Decision / Component Design / Implementation Map:** retain the
single workbench and existing builders. In `object_workbench_view.cpp/.hpp`,
separate Details refresh from the selected child dispatch, clear child snapshots
on owner activation, populate the selected child on section entry, and retain
current selection/page/filter values during same-owner mutation refresh. Restore
an inventory parent's surface before rebuilding its rows so nested navigation
still restores its selected Item. Preserve the established query lifetime and
native/server inventory source barrier. Update tests in
`rollnw_client_browser_workspace.cpp` to enter sections through the same navigation
boundary rather than assuming activation preloaded hidden data.

**Data Flow / Simplification / done:** explicit owner activation → clear old
children → Details; section selection → existing selected batch builder → retained
rows; mutation → Details and current child only. One displayed workbench is the
documented singleton; all row builders keep their existing batch shape. Remove
eager work rather than add per-section validity flags, caches or a new scheduler.
Verify hidden collections remain empty at activation, each requested surface
populates, stale hidden values rebuild on entry, filters/page/selection survive
refresh, nested inventory navigation restores its page, and unsupported surfaces
remain rejected. Run relevant workbench/consumer tests, client build at `-j2`,
profile boundary and retained-ledger checks. Actual prepared-route activation,
remaining native consumers and graphical/platform/latency gates remain open.

**Implementation and verification (2026-11-03):** activation now clears the
previous owner's children and builds Details only. Surface entry calls the
existing selected builder; mutation refresh rebuilds Details plus that child.
Returning from an inventory Item restores the parent's surface before rebuilding
its page and selected Item. Existing Feats/Spells query lifetime, class/metamagic,
page/selection, unsupported-surface rejection and read-only source guards remain.
No wire fields, UI templates, schedulers or validity caches were added.

The real `wizard_pm.utc` fixture records one Details call and zero Variables,
Classes, Feats, Spells and Inventory calls on activation. Its headless navigation
then populates each section and observes changed Variables on reentry without
refreshing hidden rows. The trace uses a synthetic epoch transition to emit the
existing counters; it is not a frame-latency measurement. Evidence:
`tmp/server-client-verification/workbench-demand-activation.jsonl`.
Linux client/test builds pass at `-j2`. The relevant six-suite run passed 116/118;
the two failed fixtures assumed eager hidden rows and now select their sections
through normal navigation. Both pass on recheck. Added read-only Variables/Classes
navigation and refresh assertions pass; the Classes fixture also now reloads the
installed UI module after kernel replacement. Across the broad run and focused
rechecks, all 118 selected tests have passing evidence. Logs:
`workbench-demand-{tests,recheck,classes-final}.log` and
`workbench-demand-{build-final,fixture-build}.log` under the same evidence directory.
The previously recorded synchronous Home/project-save test
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` remains excluded
from this selection, not disabled or claimed fixed.

**Final self-check / remaining gate:** profile boundary and diff checks pass;
the retained historical suffix is unchanged. The singleton dispatch reuses the
existing row transforms and validation, performs no extra hidden collection
reads, and adds no profile interpretation. Review confirmed explicit owner
clearing, parent-page restoration, stale-owner rejection and read-only row
preservation. Existing renderer/pointer borrows retain their lifetimes; no new
pointer-owned data or hot-frame traversal was introduced. No FPS or elapsed-time
improvement is claimed. Normal application server-handle activation still needs
remaining native consumers (including Feats/Spells, Appearance and nested Item
inspection) migrated, followed by graphical parity and real-area budget checks.
Prepared-route GPU/Windows validation and the later editing gates remain open.

<a id="legacy-shared-server-rule-catalogues--design-direction-2026-11-03"></a>

### Shared server rule catalogues — design direction (2026-11-03)

**User question:** should resolved rules be supplied over the network rather
than requiring rule tables on both server and client? **Recommendation:** yes,
for the client-required data. Keep the server's existing profile/config import
path and project files. Publish selected, resolved catalogue records and separate
selected-object state. Do not assume approval for downloaded executable scripts,
a new source format, or a client-side authority. This revises the earlier design
assumption that shared rule catalogues must remain local; that assumption must
not force local rule execution back into the remote UI.

**Frame / actual readers:** `nwn1/feats.smalls:80` builds catalogue rows from the
already loaded `FeatEntry` array. The current native widget joins those IDs with
`CreatureStats.feats` and resolves names locally.
`nwn1/creature.smalls:2276` builds spell class/metamagic choices from the selected
Creature; `get_spell_editor_rows` joins spell definitions, class policy and native
ability-loadout rows. Consequently, transmitting a static catalogue alone cannot
replace all of that evaluation. `nwn1/spells.smalls:19` also resolves imported
school letters into IDs: the wire must expose the loaded result, not reread and
send the original 2DA. The source fixtures currently contain 1,116 numbered feat
rows and 840 numbered spell rows; these are source counts, not loaded HAK maxima
or a wire-byte measurement. The existing 128-row inspection cap is insufficient
for complete catalogues and must not cause truncation or loss of the normal UI.

**Ownership / chosen direction:** follow
`lib/nw/smalls/docs/propset-architecture.md:39,79`: immutable shared rules/config
are ordinary profile values; object-local state belongs in propsets and protected
engine facts remain native. Do not fabricate a Creature/Module propset or an
ObjectHandle for a shared catalogue. Reuse Smalls record/type reflection and the
existing versioned, bounded transfer machinery. Profile declarations select the
records/fields for shared, game or toolset consumers; names, source formats and
rules interpretation stay outside the transport. No separate Feats/Spells schema
registry, payload family or capability bit.

**Data flow / cost / simplification:** server imports and resolves configuration
once -> generation-scoped catalogue declaration -> explicit bounded page/record
requests -> validated owned client rows -> existing widget. Selected object
values reference those catalogue IDs within the same rules generation. Names,
descriptions or resource references are shared catalogue data only where the
actual consumer needs them; asset bytes continue through the existing game/HAK
and module-asset precedence path. Request and cache used records for the session;
do not send every catalogue on connect or repeat it for every Creature. On the
owner-thread Linux/GNS platform, server extraction and client validation are
linear in selected records/string bytes; disk/network/client memory scale with
acquired catalogue pages. Compression uses the existing paced Zstd path. No
latency, compression-ratio or total-memory improvement is measured yet.
ASSUMPTION: catalogues are immutable within a rules generation — affects cache
lifetime. A change/restart invalidates dependent rows; do not join old catalogue
records with new object values. Character-dependent eligibility, allowed choices,
slot/usage counts and command validation remain server results.

**Contract work required before implementation:** finish the bounded flat-record
and owned-string representation using existing Smalls schemas; exact catalogue
identity/record-key semantics; language-sensitive text lifetime; audience/field
admission; page completeness and unknown-key rejection; generation replacement;
and preserving whole-list search/sort without eagerly fetching unrelated data.
Current propset capture supports primitive values and arrays but not strings or
flat record arrays, and is tied to object owners. Reuse its validation/codec
building blocks without conflating those lifetimes. Do not parse display prose
back into typed IDs or booleans. Unresolved choices stay in this section until
representative data and the existing reflection APIs settle them.

**Verification gate:** compare published rows with actual loaded profile output,
including overridden/custom strings and an alternate profile with no feats or
spells. Prove cache reuse across two inspected objects, independent clients,
large catalogue paging, malformed/incomplete pages, stale generations, reconnect
and unknown IDs. Preserve existing search, sort, filters and read-only controls.
Measure decoded/encoded bytes, retained memory and first-page latency separately
from per-object state. No implementation or graphical acceptance is claimed by
this design direction. The nested Item inspector work considered immediately
before this question has not been started; catalogue design is the next task.

<a id="legacy-catalogue-record-capture--first-implementation-contract-2026-11-03"></a>

### Catalogue record capture — first implementation contract (2026-11-03)

**Tier 1 prerequisite within the Tier 2 catalogue design / Frame:** copy requested
fields/pages from already resolved ordinary Smalls record arrays, without changing
the VM, authoring format or object-state protocol. This is the in-process value
boundary, not catalogue admission or a completed network feature. Its output
must survive VM destruction and retain typed values; JSON's null placeholders
cannot silently stand in for unsupported fields. Plan B is explicit rejection.

**Patterns & Conventions Found / reuse:** `smalls/data_spec.hpp:26` already defines
integer/float/bool/string/resref tags; reuse `DataValueType` rather than add another
primitive enum. `MaterializedDataBatch` records importer ownership/source columns
and allows omitted inputs; it is not a strict snapshot of loaded values.
`propset_snapshot.cpp` provides bounded staged-batch and ERRARE conventions, but
its object-bound primitive capture cannot represent shared record strings.
`StructDef`, `IArray::element_data`, heap-reference arrays and `ScriptString`
already expose reflected storage. `JsonSerializer` deliberately emits null for
unsupported data and is not the transfer validation boundary. Reuse these layouts
and reads; do not add another schema registration or call the config loader.

**Actual data / ranges:** Feat editor rows are `(id:int,name_strref:int)`; spell
editor rows add level/uses integers and known:boolean. Resolved shared definitions
also contain floats, strings, native ResRefs and fixed primitive arrays (the loaded
SpellEntry has six class-level cells). Their type names/layout come from compiled
Smalls, not a C++ feature list. Common capture is one page of one ordinary record
array with a few selected fields. ASSUMPTION: catalogues remain immutable while
the owner-thread call runs — affects source borrowing, not output lifetime.
No source distribution beyond the recorded fixture counts is assumed.

**Architecture Decision / batch contract:** a free batch transform borrows one
Runtime and <=16 array Values, plus <=16 selections. Each selection names its
source by index, 1..64 unique reflected field indices, first 0..65536 and count
1..128. Array total is <=65536; first==total yields a complete empty page; larger
first rejects. Output count is min(requested,total-first). Sources must be ordinary
record arrays, not object propsets. Selected fields support scalar/fixed arrays of
int/newtype, finite float, bool, UTF-8 string and native ResRef; fixed extent is
1..128. Dynamic/nested fields, objects, maps, closures and unresolved native types
reject if selected, without reading unrelated fields. All schema/type/field names
are owned <=256-byte text; cell strings are <=16 KiB with no NUL or invalid UTF-8.
A malformed source, layout, value, range or aggregate budget preserves every old
output. These are engineering limits, not game rules or measured maxima.

**Component Design / Data Flow / cost:** add `smalls/record_snapshot.hpp/.cpp`.
Each owned page carries record/type/field descriptions, total/first/count and
column offsets into contiguous int/float/byte/string buffers. Names and scalar
tags describe the copied projection only; local TypeIDs, offsets and pointers do
not leave the call. Aggregate retained staging is <=1 MiB, charged including
vector/string capacities before publication; existing caller outputs remain alive
until all pages succeed. Owner-thread capture resolves schema fields per page,
then copies each selected column across indexed source rows. Inline record arrays
use existing element storage; heap-record arrays borrow rooted existing elements.
The temporary pointer access is required by the existing VM layout and ends
before return. No VM allocation, config reload, rules execution or propset dirtying
is needed. Cost is O(selected cells + text bytes), plus <=64 field descriptions per
page; no performance claim. UTF-8 checking reuses the existing strict JSON check.

**Implementation Map / Build Sequence:** add the snapshot header/source to `nw`,
add `tests/smalls_record_snapshot.cpp` to the existing native workspace test target,
and keep all open catalogue wire/identity/cache choices in the preceding section.
First implement strict staged capture, then verify real Feat rows and synthetic
profile-neutral flat records before any transport/producer declaration is added.

**Simplification / done:** no persistent binding cache, record registry, fake
object owner, mutable replica, recursive serializer or new primitive vocabulary.
The only API is plural; one page is a batch of one. Test heap and inline arrays,
selected-field isolation, fixed arrays/newtypes, empty/final pages, value ownership
after shutdown, UTF-8/NUL/nonfinite/unsupported rejection, exact limits and atomic
multi-page failure. Confirm capture does not increase VM allocations. Build at
`-j2`, run relevant capture/propset suites and profile boundary, preserve historical
evidence. Network byte/latency, catalogue generation/admission and UI acceptance
remain separate gates; passing this copy boundary does not enable remote widgets.

**Implementation / verification (2026-11-03):** `capture_record_pages` now
copies selected fields from live ordinary Smalls record arrays into owned typed
column buffers. It reuses `DataValueType`, existing array/reflection storage and
contextual errors, preserves fixed extents/newtype names, and resolves string and
native ResRef values to owned text. Inline sources use `element_data`; heap-record
sources borrow existing rooted allocations. No object identity or profile name
is part of this generic copier. Unknown storage, mismatched array/record types,
unsupported fields, noncanonical bools, nonfinite floats, malformed UTF-8/NUL and
all declared limits reject before replacing any output page. JSON validation
exceptions now capture their field/row breadcrumbs before unwinding; the first
focused run exposed and verified that correction.

Linux `rollnw-client` and native workspace targets build at `-j2`. Eight new
record-capture checks and 33 existing propset checks pass together (41/41).
The final changed limit test also passes after adding exact 16-source/16-page
acceptance and empty-batch coverage. Tests cover heap and inline rows, selected
field/row isolation, fixed arrays at 128/129 cells, 64/65 field selections,
128-row pages, 65,536/65,537 source rows, 16 KiB text boundaries, aggregate storage,
VM-destruction ownership, malformed batches and real loaded Feat catalogue parity
across every page. VM heap allocation counters do not increase during the checked
inline/heap/real-catalogue captures. This measures VM allocations only, not C++
allocation count, network bytes, throughput or frame latency.
Evidence: `tmp/server-client-verification/record-snapshot-{build-recheck,build-final,recheck,limits-final}.log`.

**Final self-check / next gate:** batch contracts, limits, staged ownership and
VM-pointer borrowing are documented at the API and above. Simplification reused
the existing scalar vocabulary and reflection, without a binding cache or schema
registry. Profile-boundary and diff checks pass; retained historical content is
identical. This copy gate does not register or transmit a catalogue. Complete the
shared catalogue identity, profile export/consumer declarations, language/generation
lifetime, bounded wire/admission and receiver-cache contract next, then connect
the normal workbench consumers. Search/sort completeness, independent-client/GNS
catalogue delivery, real traffic/retained-memory measurements, graphical parity,
GPU/Windows and the full editing foundation remain open.

<a id="legacy-shared-catalogue-ownership-and-paging--implementation-contract-2026-11-03"></a>

### Shared catalogue ownership and paging — implementation contract (2026-11-03)

**Tier 1 within the Tier 2 catalogue work / Frame:** freeze explicitly selected,
resolved profile record batches once per server rules generation and read bounded
pages without running profile code again. This implements the server ownership
boundary; wire delivery and receiver installation remain gated. Plan B for an
invalid export or excessive storage is a contextual error preserving the previous
generation. No 2DA, project-file or object storage changes.

**Patterns & Conventions Found:** `smalls/record_snapshot.hpp:15,43` supplies
validated owned column pages and the existing 16-source/128-row/1-MiB limits;
`smalls/propset_views.hpp:10` already defines shared/game/toolset audiences;
`server/propset_replication.hpp` separates declaration from host admission and
uses world/generation identity. Reuse these data and contextual-error conventions.
Object-bound PropsetBindings/Replica cannot own shared records without fictitious
ObjectHandles. No catalogue owner exists; add one small server component rather
than modifying object ownership or creating another scalar/schema vocabulary.

**Actual data / platform / cost:** observed Feat editor rows are two integer
columns, with more than one 128-row page in the loaded fixture; imported source
fixtures contain 1,116 feat and 840 spell rows. Signed IDs can be sparse and row
position is not the ID. The dominant case is a small number of scalar columns,
frozen rarely and read repeatedly by different object inspections. Linux/GNS
owner-thread execution, finite desktop memory and the existing paced transfer
queue constrain the design. ASSUMPTION: exported definitions are immutable within
a rules generation; replacement must advance generation and invalidate joins.
No measured workload distribution or latency target is assumed. Freeze costs
O(exported cells/text + N log N key validation per catalogue); subsequent page
reads copy only selected owned pages, O(selected cells/text), with no VM access.

**Architecture Decision / identity and lifetime:** one RuleCatalogues value owns
one server incarnation and rules generation (both nonzero u64). Registration is
an atomic batch of <=16 named exports over <=16 borrowed array Values. Each
export selects 1..64 reflected fields; the first selected field is its explicit
record key, a scalar signed int/newtype, unique across that catalogue. Keys keep
their profile meaning; catalogue IDs and record keys are never ObjectHandles or
physical row positions. Export names are 1..256 UTF-8 bytes without NUL. Sort
(name,language) for stable IDs (position+1) within a generation. Language is either
an existing valid LanguageID or invalid meaning language-independent. Text is
owned as supplied, never translated by the store. Changing locale chooses a
separately declared export, never relabels cached text. Same-name different-language
exports are distinct catalogues. Audience uses the existing enum, 1/2/3 only.
Different field needs can be separate named projections of the same source; no
per-feature native policy or capability bits. Current consumers use integer keys;
text keys are not added without a real reader.

Freeze copies every exported row through capture_record_pages into canonical
128-row pages (one empty page for an empty source). Metadata copies the reflected
column/type descriptions with zero offsets; page offsets remain page-local.
The server owns <=16 MiB retained capacity including page/metadata/vector/string
storage. This engineering bound does not limit the source project and is not a
measured maximum. Staging temporarily coexists with the previous <=16-MiB store,
one <=1-MiB capture page and a <=256-KiB temporary key array. No source Value,
Runtime pointer, allocation address or mutable reference survives publication.
Source changes and VM shutdown cannot alter an installed generation. Replacement
requires the same world and a strictly greater generation; a new world requires
explicit reset. Empty export batches are valid new generations.

**Component Design / batch contract:** add server/rule_catalogues.hpp/.cpp.
freeze_rule_catalogues borrows Runtime, Values and export descriptors for one
owner-thread call and atomically replaces the common store. Singleton exception:
there is one shared server generation; its input transform remains a batch.
read_rule_catalogue_pages takes <=16 requests containing world/generation,
catalogue ID and page index, plus the trusted host's admitted catalogue IDs and
one game/toolset audience. Declarations are not permission: unadmitted IDs and
wrong audiences reject before copying. Unknown/repeated grants or requests,
unknown IDs, stale generations and page indices outside the canonical page count
reject with requested values and catalogue context. <=1 MiB aggregate output
capacity; all previous outputs survive any batch failure. The read path accesses
contiguous catalogue/page tables by index. Only freeze borrows pointers required
by existing VM storage, inside the reused copier. Reset is a plural lifecycle
release; host must first release dependent views and disconnect/re-admit peers.

**Implementation Map / Data Flow / Build Sequence:** register the new server
source in CMakeLists.txt and tests/server_rule_catalogues.cpp in the existing
workspace native test target. Implement frozen metadata/pages and strict generation
replacement, then admission/range-checked page copying and lifecycle reset. Test
profile-neutral records, sparse/negative IDs, language variants, malformed keys,
atomic failures, ownership after mutation/shutdown, limits and loaded Feat parity.
Profile export hooks, manifest/page wire schema, receiver caches and invalidation
integration follow; do not advertise this in the normal host until those gates pass.

**Simplification / done:** reuse the existing copier and scalar/audience vocabulary;
no persistent VM binding cache, object ownership, arbitrary row ranges, per-record
lookup index, on-disk catalogue cache, new worker, callback or executable download.
Canonical page indices remove overlapping server cache states. Whole-list search
will acquire a selected compact catalogue completely before claiming complete
results; it must not fetch unrelated catalogues or silently sort only a partial
list. Verify reads after source mutation/VM shutdown, exact generation/admission
failure, independent readers and >128-row real-data equality. Record actual retained
bytes as a storage measurement, not a throughput claim. Build at -j2, then tests
sequentially; run profile-boundary/diff checks and preserve retained historical
content. Wire, receiver-cache, GNS, graphical and Windows acceptance remain open.

**Implementation / verification (2026-11-03):** RuleCatalogues now freezes trusted
profile exports through the existing record copier, owns canonical pages and
reflected metadata, and serves only generation-matched, admitted requests for the
correct audience. Sorted name/language IDs and scalar signed record keys are
separate from ObjectHandles. Duplicate keys across pages, invalid declarations,
stale worlds/generations, unknown or repeated grants/requests, page overflow and
aggregate storage overflow reject without replacing prior state. New generations
are explicit; source mutation and VM destruction cannot change frozen data.
All returned pages are independent copies. No host advertisement or wire/UI
activation was added in this checkpoint.

Linux client/server and workspace native targets build at -j2. Seven catalogue
checks plus eight record-capture and 33 existing propset checks pass together
(48/48). Coverage includes profile-neutral records, negative/sparse keys, shared
and audience-specific projections, language variants, empty sources, full/final
pages, source mutation/shutdown, independent reader copies, 16/17 export/request
bounds, cross-page duplicate keys, malformed names/fields/languages, stale requests,
atomic generation replacement/reset, 1-MiB aggregate-read rejection and 16-MiB
retained-store rejection. The original generation remains readable after both
budget failures. The first build found a test-only use of a nonexistent Runtime
string factory; corrected to the existing Value::make_string/alloc_string API
before the passing rebuild.

The loaded Feat projection contains **1,072 exported rows** (distinct from the
1,116 numbered source-file rows); every exported ID/name reference matches the
loaded profile output across all pages. Its frozen store accounts for **13,716
bytes** of retained vector/string capacity, including conservative small-string
charges. This is not process RSS, encoded/compressed network size or throughput.
VM heap allocation counters remain unchanged during freeze and page reads in that
check. Build/test evidence: `tmp/server-client-verification/rule-catalogues-build-recheck.log`
and `rule-catalogues-tests.{log,xml}` in the same directory. The initial compile
failure is retained in `rule-catalogues-build.log`.

**Final self-check / next gate:** the transform inputs/ownership/bounds and rare
failure behavior are explicit above and in the API; page access uses indices and
source pointer borrowing stays inside the existing copier. Simplification removed
live VM bindings, object lookups, per-record cache states and repeated profile
execution from reads. No measured latency/throughput claim is made. Profile-boundary,
format/diff and retained historical-evidence checks pass. Next implement profile
export/consumer declarations and the bounded manifest/page wire plus receiver cache,
including generation invalidation and exact response correlation. Actual-host/two-
client delivery, complete-list search/sort, normal workbench integration, graphical
parity, Windows and the rest of the editing foundation remain unverified/open.

<a id="legacy-catalogue-wire-and-owned-receiver-cache--implementation-contract-2026-11-03"></a>

### Catalogue wire and owned receiver cache — implementation contract (2026-11-03)

**Tier 2 continuation / Frame:** deliver the frozen shared records through the
existing paced view transfer and keep acquired pages in an owned client cache.
This removes local rule evaluation as a receiver prerequisite. Host/profile
export hooks and normal UI demand remain subsequent integration gates. Plan B
for invalid/incomplete/stale input is rejection with the previous cache intact.

**Patterns & Conventions Found / reuse:** view_protocol.cpp's Reader/Writer and
batch codec already provide bounded little-endian primitives, strict text checks,
contextual errors and atomic output. view_transfer.cpp supplies Zstd frames,
correlated pull pacing and complete-only publication. PropsetReplica establishes
expected-key checks and generation/reset behavior, but stores object baselines,
not shared record pages. Reuse those mechanisms; no new transport or feature
capability bits. RecordColumn/DataValueType are the existing reflected schema.
RuleCatalogues already freezes selected ordinary arrays and validates host grants.

**Actual data / cost:** the checked loaded Feat projection has 1,072 rows, nine
128-row pages and two integer columns; source IDs differ from physical row
positions. The prior storage measurement is 13,716 bytes, not network size.
Common data is a small integer record catalogue acquired once and reused across
object selections; full schema/data distributions are not measured. Linux/GNS
owner-thread execution, bounded 24-KiB frames and finite client memory are fixed
constraints. ASSUMPTION: values and metadata stay immutable within a rules
generation. Encode/decode/copy cost is linear in transferred cells/text. A cache
reserves O(declared pages) empty slots once, then copies only newly acquired page
values, O(incoming cells/text); no whole-cache copy on each response. Metadata is
sent once, not repeated for every page. No latency/throughput claim until measured.

**Architecture Decision / wire contract:** add generic RNWV v1 kinds 12 (catalogue
manifest) and 13 (catalogue pages), carried by the existing RNWT v1 transport.
Manifest payload: normal 32-byte context, generation:u64, catalogue count:u32,
then <=16 sorted (name,language) descriptors. Each descriptor contains u32-length
name/schema, audience:u8, language:u32, total:u32, column count:u32, then <=64
columns (u32-length name/declared-type/element-type, scalar tag:u8, fixed-array:u8,
extent:u32). Tags use DataValueType 0..4; scalar extent=1, fixed extent=1..128;
metadata offsets are zero and not transmitted. First column is a scalar integer
record key; names are unique within a projection. Total <=65536, UTF-8 identifiers
1..256 bytes without NUL; audiences 1/2/3 and known or independent language only.
Empty catalogue lists are valid. All schemas are server descriptions, not code.

Page payload: context, generation:u64, installed manifest subscription:u64,
page count:u32 (1..16), then (catalogue:u32,page:u32) and four u32-counted value
buffers in integer/f32/bool/string order. Integers and floats are explicit 32-bit;
bools are bytes 0/1. String/ResRef cells share owned UTF-8 text, <=16 KiB, no NUL.
Manifest validation additionally limits ResRef cells to the existing native
Resref::maximum_size (4096), avoiding silent empty references in later consumers.
No TypeIDs, pointers, field offsets, repeated schema, object handle or 2DA data
appears. Exact element counts, page range and unique signed record keys are checked
against the installed manifest and the pending request order before use. Floats
must be finite. Duplicate pages, trailing/truncated bytes, oversized counts,
unknown tags/IDs, invalid text and stale context reject. Each manifest or page
group is <=1 MiB wire and owned decode storage; codec batches <=16 and aggregate
<=16 MiB. Byte limits are engineering bounds with contextual diagnostics.

**Component Design / receiver ownership:** add RuleCatalogueCache per connection.
A manifest owns all descriptors plus prefix offsets and one empty value slot /
presence byte per declared canonical page (<=8192 slots), and acquired-page counts
per catalogue. Values occupy only acquired slots. <=16 MiB retained capacity per
connection; no disk or VM references. Cache reads return owned RecordPages with
column offsets reconstructed from the manifest. A complete(id) accessor reports
all pages present, including the one empty page for an empty catalogue. Whole-list
search/sort must wait for that state. Integer-key duplicate checks use <=256 KiB
scratch per affected catalogue; all previously acquired keys participate. This
validation sorts K acquired keys per affected catalogue, O(K log K), and scans
its <=512 presence slots; the O(incoming cells) claim above concerns copying,
not total installation cost. Latency remains unmeasured. Ordinary access uses
direct slot indices and linear primitive buffers; cold metadata and presence
checks do not enter a renderer loop.

Manifest installs are <=16 independent connections, atomic, with <=16 MiB aggregate
new staging. Expected transfer keys must match exactly. Same-generation metadata
cannot change; an exact repeat is a no-op, and a newer manifest subscription with
identical generation preserves acquired values. A newer generation clears values;
world changes require explicit reset. Page installs are a batch of <=16 pages
for one pending connection response (true singleton session context), bound to the
live manifest subscription and generation and the host-admitted expected key.
Subscriptions advance monotonically; source sequences do not move backwards.
Repeated replies must have identical request order and bit-identical values.
Different bytes for an acquired page in one generation reject. Values stage only
for empty slots; after all validation/budget checks, noexcept moves publish them.
Cache reads also batch <=16 exact requests and <=1 MiB owned output, preserving
outputs on any missing/stale page. Reset is plural and releases all consumers.

**Implementation Map / Build Sequence:** extend view_protocol.hpp/.cpp and
view_transfer.hpp/.cpp; add rule_catalogue_cache.hpp/.cpp and build registration.
Add a server adapter that moves admitted RecordPage buffers into the page envelope
and describes the frozen manifest. Add focused protocol/cache tests to the existing
workspace protocol target, transfer tests to its existing fixture, and loaded
profile-to-wire-to-cache parity in the native workspace target. First codec and
structural validation, then paced transfer, cache install/read, then real-data
integration. RNVI interest admission remains closed to kinds 12/13 until the host
lifecycle is implemented; do not advertise these kinds prematurely.

**Simplification / verification / done:** no second serializer, persistent disk
cache, per-record lookup index, executable transfer, overlapping page ranges,
mutable record update protocol, or whole-cache copying on page arrival. Direct
slot indices replace a tree/hash map; no pointer-heavy hot path. Verify exact
binary layout, malformed/count/text/value cases, atomic batches, incomplete and
cancelled transfers, two independent caches, stale/restart/generation behavior,
changed-page/duplicate-key rejection, complete-only acquisition and owned reads
after source destruction. Measure real loaded fixture wire bytes separately from
retained capacity; preserve profile neutrality and historical evidence. Build at
-j2 then run tests, never concurrently. Host/GNS admission, UI parity, graphics
and Windows remain separate gates rather than inferred from a codec test.

**Implementation / verification (2026-11-03):** RNWV v1 catalogue manifest/page
kinds 12/13 now reuse the existing Reader/Writer, batch publication and paced
RNWT/Zstd path. Metadata travels once; page values carry IDs and primitive buffers
without repeated column descriptions. The server adapter moves values from the
frozen, admitted page reader. The receiver checks the live manifest, pending
request order, generation/parent subscription, exact buffer dimensions and record
keys before installing. Text/finite/canonical-bool/size bounds are enforced; the
manifest-aware check additionally rejects oversized ResRef cells before a native
consumer could silently turn them into empty references. RNVI admission still
rejects these kinds; no host advertisement or automatic catalogue demand is added.

RuleCatalogueCache now allocates direct-index empty page slots from the declared
manifest and fills only acquired slots. Manifest refresh within one generation
preserves values; a new generation clears them, and changed worlds require reset.
Exact repeated pages are no-ops. Changed bytes (including floating signed zero),
stale replies, wrong requests and keys duplicated across already acquired pages
reject without publishing staged data. Cache reads reconstruct existing RecordPage
metadata/offsets and return owned values. A complete(id) check requires every
canonical page, including the empty source's one empty page. No VM services,
object replicas, per-record hash/tree index or disk cache are involved.

Linux client/server and both workspace test targets build at -j2. The complete
protocol suite passes **143/143**, including five new catalogue codec checks, six
receiver-cache checks and two transfer checks. The focused native suite passes
**48/48** (seven catalogue, eight record and 33 propset checks); its loaded-profile
case now goes through the server adapter, codec, existing compressed frames,
receiver install/read and post-VM-shutdown ownership, comparing every ID/name
reference with the original loaded source.

Verified cases include exact byte layout and tag/version bounds; every truncation
of small manifest/page fixtures; malformed counts/text, nonfinite floats,
noncanonical bools, unsupported shapes/offsets and mismatched manifest lengths;
empty/final pages; independent caches/read copies; cross-page duplicate keys;
changed/stale/unrequested replies and atomic batch failure; refresh versus new
generation/restart; 1-MiB reply/read and 16-MiB cache/staging failures; maximum
16-catalogue/64-column/65,536-row metadata and 8,192 declared page slots; interrupted
and wrong-context transfers preserving the previous snapshot; complete-only paced
publication and sender release after receipt. These tests validate actual output,
not merely successful handshakes. The existing profile-boundary check passes.

For the **1,072-row loaded Feat projection**, measured values are: **165 bytes**
manifest payload; **9,260 bytes** for nine uncompressed page payloads; **5,201
bytes** total for those pages in the existing compressed-frame encoding; and
**10,578 bytes** accounted receiver retained capacity. These figures exclude GNS
transport/request/receipt overhead, allocator bookkeeping/RSS and any HAK-expanded
workload. The earlier frozen server capacity is 13,716 bytes. VM allocation
counters do not change during the checked freeze, delivery and read operations.
No latency, throughput, real-network or rendering performance result is claimed.
Evidence: `tmp/server-client-verification/rule-catalogue-wire-build-verified.log`,
`rule-catalogue-wire-protocol-final.{log,xml}` and
`rule-catalogue-wire-native-final.{log,xml}` in the same directory; initial passing
build/test logs are retained alongside them.

**Final self-check / next gate:** source/receiver ownership, versioned layouts,
batch limits, error behavior, direct indexing and bounded scratch costs are
explicit above and in the APIs. Simplification reused the existing codec/transfer,
sent schema once, and removed repeated copies of the entire acquired cache.
Format/diff checks pass and historical evidence is unchanged. Profile export and
consumer declarations, live host/RNVI admission and invalidation, independent-client
GNS delivery, BrowserViews demand/cache reuse across objects, complete search/sort
and normal workbench integration remain open. Actual GPU/Windows/UI parity and the
remaining authoritative editing foundation are not proved by this checkpoint.

<a id="legacy-selected-profile-catalogue-exports-and-host-startup--contract-2026-11-03"></a>

### Selected-profile catalogue exports and host startup — contract (2026-11-03)

**Tier 1 within the Tier 2 catalogue work / Frame:** connect resolved catalogue
production to the selected profile and freeze it before standalone host readiness.
Native code must not enumerate Feats/Spells or infer exports from type names.
Absent declarations publish an empty generation. Invalid declarations/providers
fail visibly and preserve the prior generation; no fallback to NWN. Network
interest/admission and client widget binding remain separate integration work.

**Patterns & Conventions Found:** Runtime::load_profile_display_hooks validates
optional selected-profile entry points; profile_replication_views reads bounded
ordinary declaration rows through reflection. core.replication already owns the
shared/game/toolset vocabulary. Runtime::ScopedRoots supplies caller-owned
LIFO VM rooting, and record_snapshot plus RuleCatalogues supply strict copying,
identity and storage checks. Reuse these; no new VM storage, callback framework,
network type in Smalls, second record-schema registry or native game-feature list.

**Actual inputs / outputs / platform:** live profile arrays contain typed records;
loaded Feat output has 1,072 valid ID/name-reference rows. Spells already resolves
imported school names in its existing loader. This slice exports only shared
IDs/names required by the current selectors, not character-dependent levels,
known/eligible/uses or the entire raw import. The first NWN declarations select
`id,name_strref` from two typed providers. Synthetic alternate-profile data has
unrelated keys, strings and floats. Common case is two providers evaluated once
at server generation construction, then no profile execution during page reads.
ASSUMPTION: providers are trusted owner-thread metadata/config code and do not
mutate authored objects. Existing module/dependency startup precedes invocation.
On Linux, extraction costs O(declarations/fields + provider work); freeze costs
are already recorded above. Providers may allocate VM values at this cold boundary.
No latency improvement is asserted; startup time/VM allocation volume is unmeasured.

**Architecture Decision / batch contract:** optional selected-profile
rule_catalogues(): array!(core.replication.Catalogue). Each row names a projection,
a zero-argument function in that same compiled profile module, a list of reflected
field names (key first), audience and language (-1 means independent). The core
helper only constructs this declaration; existing ordinary record definitions are
the schema. <=16 declarations/distinct providers, <=64 fields/export, <=256-byte
UTF-8 identifiers without NUL, valid audiences/languages and <=1 MiB owned metadata.
Duplicate name/language pairs or fields, missing providers/fields, wrong function
signatures or non-record array results reject. All declaration names, signatures
and field indices resolve before any provider runs. Each distinct provider runs
once per invocation with the existing 10-million-instruction budget; declarations
also have that budget. This is bounded per call, not a wall-clock guarantee.
Selected unsupported field/value types or duplicate record keys fail the existing
capture/freeze boundary. Never silently skip or truncate a declaration.

**Component Design / ownership:** add smalls/profile_catalogues.hpp with
ProfileCatalogueExport (owned name, source index, field indices, audience,
language). Runtime::profile_rule_catalogues publishes declaration/source batches
atomically. The caller supplies a ScopedRoots for the same Runtime; declaration,
boxed row and provider Values use that scope without nested roots that could pop
returned values. Sources are borrowed VM values valid only while that scope lives;
all frozen outputs remain independently owned. The Runtime validates root ownership
through a private friendship, adding no public rooting abstraction. Provider
function pointers borrow the existing compiled-module cache only during invocation.
Indices address sources/fields and the common source-dedup table has <=16 entries.

**Implementation Map / Data Flow / Build Sequence:** reuse profile_displays.cpp's private field/element
readers for the method and register the optional hook; extend core.replication with Catalogue and a constructor.
NWN replication declarations name typed profile wrapper functions; Feats reuses
editor_rows, Spells gains the equivalent ID/name projection from its resolved
array. Add freeze_profile_rule_catalogues as the server adapter and one owned
RuleCatalogues field in ViewAuthority; register_view_rule_catalogues checks the
current service/world and greater generation before executing profile code.
Standalone main freezes after resources/information registration and before its
readiness file or request polling. Its startup log reports catalogue count only.
Add --profile ROOT to the existing server CLI using ConfigOptions validation;
keep NWN as the application default but remove the unconditional nwn1 directory
requirement. Runtime bootstrap validates the selected package. This permits an
actual alternate-profile host check; it does not claim alternate-profile normal
client UI support or replace the pending connection/profile negotiation work.

**Simplification / verification / done:** providers are deduplicated within the
batch, no persistent VM handles escape, no client-triggered execution is exposed,
and unsupported arbitrary function signatures are rejected rather than adapted.
Test missing/empty/bad hooks, malformed metadata/provider signatures/field names,
one execution for shared providers, rooted values across GC, atomic generation
failure, stale service rejection, NWN export parity and an unrelated profile with
no NWN types/resources. Exercise actual host readiness with selected profiles and
bad exports, without opening objects. Build at -j2 and test sequentially. The
next gate remains host/RNVI catalogue admission and invalidation plus independent
GNS clients, then BrowserViews and normal workbench acquisition/search/sort.

<a id="legacy-selected-profile-catalogue-startup--verification-2026-11-03"></a>

### Selected-profile catalogue startup — verification (2026-11-03)

Implemented the contract above. The standalone host freezes selected profile
exports after its module/dependency resources and before readiness/request polling.
`--profile ROOT` uses the existing profile-name validation and package bootstrap;
native catalogue code contains no Feats/Spells feature list. A missing hook
publishes an empty generation. Invalid declarations or provider output preserve
the previous generation and report declaration/provider/field context; count
failures include actual and allowed values. Tests also verify one provider
execution for two projections and borrowed arrays surviving collection while
the caller's root scope remains alive. Frozen rows have no retained VM borrow.

Linux verification, sequential after the two-job build:

- Client, server, native target and protocol target built successfully. The final
  build has no new source warnings. Evidence:
  `tmp/server-client-verification/profile-catalogues-build-verified.log`.
- **40 profile tests + 86 native regressions, zero failures**: missing/empty/invalid
  hooks, metadata/signature validation before provider execution, failed capture
  and generation replacement, stale service identity, record copying, catalogue
  storage and existing propset/subscription paths. **143 protocol tests passed**.
  Evidence: `profile-catalogues-native.{log,xml}`,
  `profile-catalogues-regression.{log,xml}` and
  `profile-catalogues-protocol.{log,xml}` under the same evidence directory.
  The six new focused cases also passed in `profile-catalogues-focused.{log,xml}`.
- The loaded NWN fixture produces **1,072 feat and 834 spell records**; every
  published ID/name-reference cell matches its resolved provider output. Frozen
  retained storage for both catalogues is **24,495 bytes**. This is fixture data,
  not a maximum, process-memory measurement or startup-latency claim.
- Actual executable checks passed: NWN readiness reports two catalogues; a
  private alternate package with no NWN declarations reports one `mood`
  catalogue; malformed export and invalid profile name exit nonzero without a
  readiness file. The malformed export diagnostic identifies `choices` and
  `missing`. Both successful hosts exit zero on SIGTERM. The harness uses only
  private copies of module metadata/faction fixtures, verifies source hashes,
  and opens no Areas or client documents. Evidence and exact runner:
  `tmp/server-client-verification/profile-catalogue-hosts-gnnsb6_e/` and
  `tmp/server-client-verification/check_profile_catalogue_hosts.py`.
  The first attempt omitted the required faction fixture; after correcting the
  harness, sandbox socket denial required the approved loopback-capable rerun.
- Profile boundary guard and `git diff --check` pass. The retained historical
  suffix remains byte-identical. Authority call sites use references; ordinary
  root registration does not copy the new frozen catalogue store.

Simplification/final self-check: reuse the existing reflection readers, root
scope, record copier and generation store; evaluate each provider once per
generation construction. No per-object copy, worker, executable download,
network-selected provider function or fabricated ObjectHandle was introduced.
Normal client request admission, cache lifecycle and UI integration are still
open. Alternate-profile startup does not prove full native-engine isolation:
the existing item-property service still logs its missing NWN catalogue in that
fixture; its migration remains in `nwn-profile-core-isolation.md`. Windows,
GPU/graphical acceptance, custom-HAK catalogue parity and startup timing were not
verified by this checkpoint. The complete server-owned client plan remains open.

<a id="legacy-live-catalogue-admission-and-lifetime--implementation-contract-2026-11-03"></a>

### Live catalogue admission and lifetime — implementation contract (2026-11-03)

**Tier 1 within the Tier 2 work / Frame:** allow authenticated, dependency-ready
clients to acquire the existing frozen shared records without loading an object.
Reuse RNVI subscriptions and RNWT paced compressed transfer. A declaration is
not permission to read values. Reject missing grants, wrong generations and
uninstalled metadata; preserve previously installed values on failed requests.

**Patterns / actual data / cost:** ViewAuthority already owns the frozen store;
ViewSubscriptions owns <=32 interests per connection and one transfer receives
at a time. Existing manifest subscriptions have no native pins and distinguish
receipt from installation. Each catalogue has <=65,536 rows, canonical 128-row
pages, <=16 catalogue descriptors, and page batches <=16 / <=1 MiB. Common case
is one connection manifest followed by selected pages reused across objects.
Linux/GNS owner-thread capture copies O(selected values); reconciliation compares
<=16 granted IDs per interest. No VM execution, object graph traversal, disk
access or per-frame rule lookup. Server-owned memory is shared, while transfer
bytes and installed pages are per client. No latency improvement is asserted.
ASSUMPTION: profile catalogue generations remain immutable, independent of object
edit sequence — affects subscription invalidation and cache reuse.

**Batch contract / architecture:** RNVI v11 for catalogue manifest/pages only;
existing kinds retain their versions. The existing 50-byte prefix has an empty
native scope, then catalogue_generation:u64, manifest_subscription:u64,
count:u32 and <=16 ordered (catalogue:u32,page:u32) pairs. Manifest opens have
zero generation/parent/count; accepted/control messages carry the generation.
Page opens require the generation and same-peer live installed manifest; their
request rows inherit world/generation from the header. Controls carry no rows.
Reject duplicate/out-of-bound pages, other kind selections, native scopes,
source sequences, malformed counts, stale identity and mismatched control data.

Host policy supplies one game/toolset audience, a sorted unique list of exact
catalogue IDs and their generation, under one generic catalogue read capability.
Manifest schema metadata describes the generation; it contains no values and
does not grant access to any catalogue. Each requested page must also satisfy
its declaration's audience. Native registration and metadata receipt grant no
object or descendant access. Keep one manifest and one page batch per peer;
close a completed page interest before requesting the next batch. Copy the
<=16-ID grant into the interest for exact revocation checks. Capability/audience/
grant/generation/world/service changes and parent close invalidate these interests;
ordinary object sequence advancement does not. Receiving/installing interests
retain the existing progress lease. All catalogue interests have connection
scope and never increment native pins.

**Implementation map / simplification:** extend view_interest, its existing codec
in view_protocol, and view_subscriptions; reuse the existing comparable request
row instead of inventing another page type. Reuse manifest parent lookup with
an explicit kind and existing capture/cache validation. The authenticated browser
capability route grants the selected profile's toolset-eligible catalogue IDs;
game hosts use the existing explicit grant API. No new transport, speculative
subscription scheduler, per-feature capability or special Feats/Spells branch.

**Done / verification:** protocol round trips and malformed bounds; native
two-peer installation/admission/revocation and sequence independence; actual GNS
two-peer acquisition through completed transfer, isolation on close/reconnect,
and denied/stale requests. Build with two jobs and run tests sequentially. Cache
integration into BrowserViews and normal UI acquisition remains required next;
this gate alone does not prove graphical acceptance or full plan completion.

<a id="legacy-live-catalogue-admission--linux-evidence-2026-11-03"></a>

### Live catalogue admission — Linux evidence (2026-11-03)

RNVI v11 and host admission are implemented. Authenticated dependency-ready
browsing clients discover toolset-eligible catalogue grants without opening a
Module/Area. Explicit host grants also support the game audience on the same
protocol. A manifest must be received and installed before pages are admitted.
Each peer has its own transfer, grant snapshot and installed cache. Catalogue
requests capture only frozen owned records, never invoke profile providers or
load native objects. Closing metadata invalidates its dependent page interest;
ordinary object sequence advancement leaves the shared generation usable.

Verification ran sequentially after two-job builds:

| Coverage | Result |
| --- | --- |
| Full view/workspace protocol target, including v11 exact layout, truncation, bounds and atomic rejection | 144 passed |
| Catalogue subscriptions plus existing profile/catalogue/native subscription suites | 88 passed |
| New actual GNS catalogue tests | 3 passed |
| Existing GNS view/native/catalog browsing plus actual-host startup regressions | 31 passed |
| Browser discovery protocol and existing BrowserViews controller regressions | 3 + 65 passed |

The new native cases exercise separate game/toolset grants, denied IDs and foreign
parents, receipt/application barriers, immutable rules across object edits,
failed-request preservation, generation/service/world/grant replacement, exact
controls and every receiving/installing/live phase including lease expiry. No
native objects or pins are added. Bad trusted grant metadata reports its actual
generation, audience and count; invalid page captures identify the catalogue,
page and declared bounds through error_context.

Actual GNS tests discover grants, transfer/validate/install both clients' caches,
deny toolset-only pages to a game grant, preserve another client's pages on
manifest close, cancel a pending transfer on generation replacement and require
fresh admission after reconnect. A pre-dependency request closes that peer.
The synthetic three-page selection (128 + 44 + 128 records across independent
requests) used **1,228 compressed payload bytes**, excluding GNS headers; the
game client's partial cache retained **9,616 bytes**. Neither is a real-module
traffic distribution, RSS measurement or latency claim. Protocol assertions
verify a 70-byte manifest interest and 198-byte maximum 16-page interest.

Evidence under `tmp/server-client-verification/`:
`catalogue-admission-{protocol,native,gns,gns-regression,browser,browser-views}.{log,xml}`;
build logs `catalogue-admission-build.log`,
`catalogue-admission-browser-build.log` and
`catalogue-admission-transport-build.log`. GNS tests used the approved
loopback-capable execution because the sandbox denies listen sockets. Client,
server, protocol/native/browser/transport targets build; final builds contain no
new warnings. Formatting, diff checks and the profile boundary guard pass; the
retained historical suffix is unchanged.

Simplification/final self-check: the same versioned data messages, existing
subscription phases, frozen store and paced Zstd transfer serve both audiences.
One bounded grant copy per catalogue interest replaces per-object permissions;
no scheduler, extra transport, generic callback layer or game-feature messages
were added. The new helper reuses the existing comparable request row and one
explicit-kind parent lookup. Old payload kinds keep their wire versions; this
is not a claim that older binaries accept the newly advertised capability.

Next required work: integrate catalogue acquisition/cache invalidation into
BrowserViews, then bind normal workbench consumers to server-supplied catalogue
data while preserving complete search/sort and referenced assets. UI dispatch,
real-module/custom-HAK traffic and timing, graphical parity and Windows checks
remain open. No new authoring capability or full-plan completion is claimed.

<a id="legacy-browser-catalogue-acquisition-and-cache-lifetime--contract-2026-11-03"></a>

### Browser catalogue acquisition and cache lifetime — contract (2026-11-03)

**Tier 1 within the Tier 2 client work / Frame:** expose the completed catalogue
protocol through the existing BrowserViews/BrowserConnection controller. Discovery
must remain passive. Consumers explicitly open metadata and selected page batches;
receipt alone never installs records or acknowledges application. Preserve acquired
pages across page-interest close and reuse them across inspected objects.

**Patterns / actual inputs / cost:** browser_views.cpp owns bounded request slots,
parent checks, receipt/application phases and a small staged control queue; only
the controls are copied during atomic transitions. BrowserConnection swaps the
whole owner out on disconnect. RuleCatalogueCache already validates metadata,
ordered page identity, immutable values, duplicate keys and <=16 MiB retained
storage without copying the whole existing cache. Reuse those paths. Inputs are
one manifest plus explicit <=16-page batches of <=1 MiB, commonly ID/name rows;
there is no resource-manager/VM/native-object access. Add two fixed connection
slots to the existing 18 and one cache. UI-thread validation/copy costs scale with
newly received records; reads return owned requested pages. Retain the current
bounded complete snapshot until its interest closes, avoiding a special duplicate
reply state. Its <=1 MiB plus manifest staging is additional to the cache bound.
ASSUMPTION: consumers use copied record pages or end metadata borrows before the
next controller mutation — affects invalidation, not network ownership.

**Transform / ownership / error contract:** connection metadata has no native
parent. A page request names its live manifest request plus exact world/generation/
catalogue/page selections, keeping the ordered batch for response correlation.
Use the existing RNVI/RNWT decoder and single pending transfer policy. An Area or
Module close has no effect on this connection metadata. Metadata close/resync
invalidates its dependent page interest and resets acquired records; disconnect
destroys them with BrowserViews. A failed or cancelled page request preserves
previously installed records while the manifest remains live. Cache access is
gated by the live manifest's exact accepted identity, never partial receipt.

Installation preflights every requested row, parent, outgoing control and dependent
close before calling the existing atomic cache installer. At most one catalogue
payload can install in a transition; metadata must already be live to install
pages. After successful cache publication, only noexcept moves/phase changes may
follow. No whole-cache backup, second installation protocol or implicit request
retry. Invalid/malformed replies follow the existing connection-failure contract;
invalid local requests preserve counters, rows, controls and cache.

**Implementation map / simplification / done:** extend browser_views.hpp/.cpp;
reuse the connection reset without another lifetime owner. Expose explicit
manifest/page open functions and a cold live-cache borrow for complete/owned-page
queries. Reuse existing install/close commands and test transfer helpers. Verify
headless discovery, bounds, correlation, receipt/install barriers, reuse after
page close, metadata cancellation/resync, malformed replies and atomic failure;
then run two real BrowserConnections through acquisition, independent cancellation
and disconnect. No UI redesign, catalogue-specific worker, per-object rule cache
or local profile execution. Workbench acquisition/search/sort and graphical parity
remain required next; this controller gate alone does not finish the plan.

**Observed lifecycle correction:** the server's catalogue generation replacement
invalidates exact grants; reconnect is not required, but the browsing endpoint
must refresh its capabilities/grants before a new manifest open. The controller
previously supported discovery only once. Add an explicit refresh using its
existing discovery request/time/discovered fields, a fresh session request ID
and the same small message. It does not close views or request records. New
opens wait for its reply; stale older discovery replies are ignored, future
uncorrelated replies reject. This avoids another state flag or an implicit retry
and permits an actual BrowserConnection generation-replacement test. Binding
object-state results to the appropriate rules generation remains required when
workbench consumers join those two data sources.

**Resolved rules boundary (user clarification, 2026-11-03):** clients consume
selected, resolved records exported by the server's active profile. The server
may obtain them from 2DAs or another profile-owned source; the network contract
must not require clients to reconstruct authoritative rules from matching raw
2DAs. Static catalogues are acquired and reused per connection/generation;
object-dependent results remain server computations. Executable rule scripts are
not part of catalogue delivery. Models, textures and installed language assets
remain ordinary resources, with explicit resource acquisition where required.

Item model and icon descriptions are separate presentation outputs from the same
server-owned item inputs. The current NWN profile's visual update also refreshes
its icon descriptions. That profile-specific resolution stays outside common
transport code. Existing local workbench paths still call the local profile and
must migrate before claiming this boundary is complete. Costs remain the bounded
server frozen records, acquired client cache and paced/compressed transfer already
measured above; no reduction in end-to-end latency is claimed here.
