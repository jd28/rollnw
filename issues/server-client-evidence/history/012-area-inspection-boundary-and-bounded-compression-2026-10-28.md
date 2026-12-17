> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-areainspection-boundary-and-bounded-compression--2026-10-28"></a>

### Area/inspection boundary and bounded compression — 2026-10-28

Tier 2 continuation after `d6bd22164`. This checkpoint specifies the remaining
consumer boundary and implements only its bounded compression primitive. The
existing read-only route remains until complete projected views pass parity.

**Patterns & Conventions Found / real data:** `preview_scene.cpp:4316–4648`
reads area tiles/environment and directly placed object categories;
`scene_debug.cpp:965–1144,1690` reads spatial state, region geometry, spawn points
and sound ranges. `preview_object.cpp:694` resolves doors through `nwn1.doors`;
waypoint resolution at `preview_scene.cpp:3497` reads appearance/waypoint.2da.
These resolutions belong on the authority, beside existing creature visual
preparation. `area_lighting.cpp` also consumes rain/snow/wind, fog/color and cycle
fields. Details uses `ui.smalls` presentation rows; creature-sheet generation
refreshes native combat caches and therefore runs only on the authority.

Read-only census of all 609 Awakening CAFs: median/max tile counts **64/1,024**,
median/max directly placed objects **15/206**. Per-category maxima: creatures 15,
doors 67, encounters 51, items 4, placeables 193, sounds 48, stores 69, triggers 13,
waypoints 36. The two recorded examples remain four tiles each; Krooks has 26
placed objects and the loot area nine stores. Existing source hashes and census
are in `tmp/server-client-verification/workspace-projection-census.json`.
No count includes unrequested stock/inventory descendants in display interest.

**Consumer contract for the next projection implementation:**

| Batch | Owned values crossing the boundary | Omitted work |
| --- | --- | --- |
| Area header/cells | Server area handle; catalog/document revision; width/height; tileset resource identity; flags; existing `AreaWeather` scalar fields; dense row-major cells with ID, height, orientation, three animation flags and four light slots. Tileset tile height/model tables remain resolved resources. | Scripts, locals, rest/PVP settings, comments and contained objects. |
| Directly placed rows | Full server `ObjectHandle` via its explicit packing API, type, finite position/orientation/scale, component revision, ranges into model/light/geometry arrays. No raw C++ struct dump, intern-table pointer or client-native ID. | Inventory recursion, combat/progression/property records, resource bytes already installed locally. |
| Creature/item visuals | Resolved model/PLT/socket names, kind/slot/part/source/model-part metadata, known flags and palette masks/colors, appearance/body variant and hold animation; same prepared semantics as the new creature adapter. | Client equipment or gameplay policy; native item graph merely to display a weapon. |
| Door/placeable/waypoint visuals | Authority-resolved root model; placeable light offset/color rows; explicit waypoint fallback marker when no model resolves. | Propsets and table selectors used only to derive those rows. |
| Toolset overlays | Store marker kind + handle/transform; sound positional/random flags, min/max distance and elevation; trigger points/highlight height; encounter points/spawn positions/orientations; per-layer visibility. Empty/missing shape is explicit. | Store stock, sound playback lists, encounter creature blueprints unless the spawn-preview workbench is opened. |
| Selected Details/sheet | Ordered existing group/label/display-value rows, editor kind, read-only/admission state; names add fixed `WorkspaceTextField`, field version, StrRef and complete language/gender/presence/text entries. | Server TextRef indices or arbitrary client propset routes; client combat-cache calculation. |
| Selected inventory | Revisioned pages of membership handles, positions/slots, quantity/infinite state and requested display name/icon. A selected item opens its own Details interest. | Other inventories or a full item record for every collection row. |

Initial projection budgets are **design limits, not yet enabled in the client**:
65,536 cells, 4,096 directly placed objects, 16,384 visual model rows and 65,536
geometry points per area view; 16 MiB decoded view bytes including owned strings
and container storage. Checked additions/multiplications precede allocation.
The common corpus is well below these ceilings; these limits prevent a malformed
or unexpectedly large view from allocating without bound. Exceeding one reports
which limit was reached and leaves any installed view intact; never silently
truncate or fall back to a full native graph. ASSUMPTION: these ceilings give
adequate headroom for the current corpus — affects projection admission and must
be checked against the actual resolved model rows before enabling that route.
Renderer asset memory is separate and is not claimed to fit this view-data cap.
Inspection is paged (up to 128 collection or presentation rows), with the existing
16 KiB name-text limit; larger unrelated field families need their own completed
contract before authoring. No arbitrary full-workspace inspector dump.

**Interest/install contract:** an open area, inspector surface or inventory page
has its own server-issued subscription generation. Capture at committed sequence
S and register interest in the same owner-thread boundary; send subsequent
relevant changes after S. Opening an inspector adds interest without resending
unchanged area data. Closing it releases that interest. A page cursor includes
its collection revision; a changed revision restarts that page instead of
mixing membership snapshots. Transfer identity/offset/total/schema belong to the
outer view protocol, which must validate them before decompression. Do not treat
successful decompression as freshness, admission or complete-view validation.
The receiver stages loading data while the old complete view remains displayed;
only complete validated rows and available assets publish a replacement. Cancel,
disconnect, stale generations or failed frames discard staging. Pending changes
use bounded queues; overflow requires resnapshot rather than silently dropping
updates. The native object service never receives incomplete display replicas.

**Architecture Decision / simplification:** use the existing vendored Zstd 1.5.6
to encode each at-most-24-KiB byte span as one independent standard Zstd frame,
level 3, known content size, checksum, no dictionary and at most a 32-KiB window.
Zstd's raw blocks cover incompressible input. This removes a second raw-codec
branch, custom compression header and checksum implementation. Outer protocol
version/identity stays separate; the codec does not interpret or serialize native
documents. `util/compression.cpp` is an EE resource-container decoder and cannot
be reused for this contract: its header/layout and advertised-size allocation
policy are different. Do not modify that loader or add network code to resources.

**Component Design / batch transform:** `workspace_compression.hpp/.cpp` exports
encode/decode transforms over up to 16 borrowed byte-string views and matching
owned string outputs plus status rows. Inputs may contain zero bytes and alias
old output storage; all input reads precede publication. One codec context is
reused within the call and released on
return; no thread, global mutable codec, dictionary or persistent cache. Empty
batches succeed. Capacity/batch-limit rejection leaves outputs untouched;
per-row errors clear only that row and mark it invalid. Decoder checks wire
length, frame type, known content size, window, dictionary ID, checksum flag and
exact single-frame extent before allocating at most 24 KiB. Truncated, trailing,
concatenated, skippable, corrupt and oversized frames fail. No partial decoded
bytes are published. The caller paces frames through the existing bounded GNS
queue; this API does not queue a resource or decide transfer ordering.

**Cost/platform:** Linux C++ owner-thread work; Windows uses the same byte format.
Linear byte passes, with Zstd's data-dependent compression work. Per-call input
and result storage is bounded by 16 frames (384 KiB decoded); codec workspace is
separate and will be measured. Compression adds CPU latency in exchange for
fewer wire bytes; no frame-rate or transport latency improvement is presumed.
Cold byte spans borrow contiguous arrays, and C library context pointers have
RAII ownership; indices suffice for every row traversal.

**Implementation Map / build sequence:** add the two server codec files, reuse
the existing protocol test target for focused codec tests, and link the already
vendored Zstd target explicitly. First verify round trips, binary/empty/max and
incompressible input, mixed-batch isolation and all malformed-frame boundaries.
Then measure the actual codec against the existing 598-byte tile projections
and both native CAFs as stress/baseline data, including the >4-MiB file. Those
native files are measurement inputs only, not the selected view payload design.
Record compression/decompression CPU time, encoded sizes and codec workspace;
preserve source hashes. Build at `-j2`, no GUI required. Keep all unresolved
projection adapters and graphical/install acceptance gates in this plan.

**Define done:** bounded codec and failure tests pass, measured results are
recorded with their scope, existing workspace protocol tests pass, and command
ledger/historical evidence remain unchanged. Poor measured cost or a need for a
new renderer/UI/core rewrite would invalidate this approach and require revising
the plan before integration. This does not enable authoring or complete gate 2.

**Verification / completed compression checkpoint:** Linux Release build passed
for `rollnw_workspace_protocol_test`, `rollnw-server` and `rollnw-client` at `-j2`.
All **24 protocol/codec tests passed** (17 existing, 7 new; no skips), including
recovery after a corrupt middle frame in the same decoder batch, aliased input
storage, exact capacity checks, every truncation of a compressed fixture and
4,291,754 decoded bytes across independent batches. Changed C++ files match
clang-format. The command ledger retains all 129 static IDs and the historical
requirements suffix is byte-identical to `a64e57aa4`.

Actual codec measurements on Linux x86_64 / AMD Ryzen AI 9 HX 370, `-O3`, vendored
Zstd **1.5.6**. CPU values are means after warmup, include context setup per batch
and cover the entire named input; 1,000 repetitions except the large CAF (100).
Frame bytes include Zstd headers/checksums, exclude future view/GNS headers.

| Input | Raw bytes | Frames | Frame bytes | Encode CPU ms | Decode CPU ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Krooks existing tile projection | 598 | 1 | 151 | 0.003682 | 0.001465 |
| Loot existing tile projection | 598 | 1 | 139 | 0.003438 | 0.001425 |
| Krooks full CAF, baseline only | 53,525 | 3 | 5,745 | 0.043184 | 0.018462 |
| Loot full CAF, baseline/stress only | 4,291,754 | 175 | 152,635 | 2.110070 | 0.785820 |
| Incompressible 24-KiB fixture | 24,576 | 1 | 24,590 | 0.010160 | 0.001445 |

The unchanged hex baseline would carry 107,050 / 8,583,508 bytes for the two full
CAFs before its headers. These measurements isolate representation/compression;
they do **not** make whole native documents the default view payload or establish
network latency. The tile rows alone still cannot display the complete area.
No performance claim is made for the unimplemented full projection.

Zstd reports 510,976 bytes for an encoder context and 95,992 for a decoder context
with equivalent production parameters/max-frame input. The standalone probe's
peak RSS was 22,264 KiB, including input files and retained result buffers; this
is not a client memory budget. Caller/old-output storage and staged replacement
strings remain separate from codec workspace. The measurements do not justify
adding workers, persistent codec state or a dictionary at this stage.

Evidence under `tmp/server-client-verification/`: `workspace-compression-tests.*`,
`workspace-compression-{build,test-build}.log`,
`workspace-compression-measurements.{csv,json}`, `workspace-compression-memory.txt`
and reproducible `workspace-compression-probe.cpp`. The probe compiles the actual
codec source against the vendored static library. Census/size fixtures are in
`workspace-projection-census.json` and `{pl_krooks,z_loot_gen}-tiles.json`.
Both native source hashes remain unchanged.

Final self-check: common path is a bounded byte batch; malformed metadata is
rejected before output allocation, decoded bytes publish only after checksum
success, and unrelated rows remain usable after a failure. There is one codec
format and one batch path, including single frames. No resource loader, SQLite,
native object layout, project data or UI changes. Windows runtime, GNS pacing,
identity/offset/sequence validation, complete-view installation and graphical
parity remain unverified in this checkpoint. Next implement the owned projection
capture/adapters and outer transfer/install contract; validate resolved-row
budgets and asset acquisition before changing the application's browsing route.

<a id="legacy-owned-area-and-name-capture--2026-10-28"></a>

### Owned area and name capture — 2026-10-28

Tier 2 continuation after `d68a26d3e`. Implement the first actual server view
capture now; wire encoding/install remains a subsequent integration gate.

**Patterns & Conventions Found:** `ObjectManager::load_instance` and native
instantiate callbacks already prepare creature, item, door and placeable visual
components. `ObjectComponentSystem` supplies spatial/geometry/visual rows;
`nwn1::sound_toolset_visual_states` is the existing sound batch projection.
`preview_scene.cpp:3497` contains the waypoint resolver needed on both sides;
move that implementation into the existing profile toolset-visual module and
keep its renderer singleton as a size-one batch call. No server dependency on
renderer/GPU code. Existing workspace collectors use owned vectors, explicit
diagnostics and atomic publication. `object_locstring.cpp` demonstrates the fixed
TextRef-to-LocString read needed for creature names. ResRefs support up to 4,096
bytes here; do not assume the old game's 16/32-character limit.

**Architecture Decision / Component Design:** add `workspace_views.hpp/.cpp`.
`capture_workspace_areas` consumes trusted area handle/document/revision rows on
the native owner thread. It copies header/cells and directly placed objects into
owned arrays with index/count ranges for models, lights, points and spawn rows.
Resource/socket/animation names become owned strings, not interned references.
Capture never instantiates an object or traverses equipment/inventory. Missing
required prepared components fail visibly; empty prepared visuals and waypoint
fallback markers are explicit. Store stock is absent by construction. Item
ground rotation is also required by the existing area renderer and is captured
through its existing profile function; ground offsets remain derived from model
bounds. The current snapshot uses the trusted document revision; future component
change versions belong to the ordered update/install gate, not invented counters.

`capture_workspace_names` consumes explicitly requested fixed name fields and
the existing trusted binding/version table. It emits complete StrRef rows plus
present language/gender/text rows using existing workspace protocol value types.
Absent entries remain absent; empty present text remains present. It reads no
unselected field or inventory and exposes no server TextRef indices. This is the
name slice, not a completed adapter for every Details/sheet family.

**Batch contract / ranges:** at most 16 area roots, 65,536 cells, 4,096 directly
placed objects, 16,384 models/lights and 65,536 combined shape/spawn points per
area. The 16-MiB owned-storage budget also bounds the whole publication batch;
account for vector capacity and string storage conservatively before copying.
Old outputs coexist with staging until success. Root/member handles, category,
area membership, duplicate ownership, dimensions/cell count, tile IDs/orientation,
finite transforms/environment/geometry, visual flags/palette masks and string
bounds are checked. Coordinates must fit the renderer's int16 tile-coordinate
range. No silent clipping. Failure preserves the entire previous output.
Name batches use the existing 128-field, 4,096-change-row, 16-KiB-text and 1-MiB
aggregate limits, require live matching bindings, and reject malformed UTF-8.
Empty batches succeed with a valid world and publish empty outputs.

**Data / cost / platform:** the measured corpus above is the input baseline;
ordinary display rows are stable until area/appearance/spatial changes. Common
capture reads prepared rows linearly and copies only requested display state.
Sorting a bounded handle list detects duplicates. Native pointer borrows are
unavoidable in the existing area's nine owning category arrays, stay on the
owner thread for the call and never enter outputs; subsequent access uses array
indices. Scratch native-member lists are bounded by 4,096 entries per area.
Linux headless tests need no graphics; unchanged normal renderer calls will get
focused software-Vulkan regressions after the waypoint helper move. No latency
improvement is claimed before measurements. No source/project/cache writes.

ASSUMPTION: the host captures after native loading/preparation and holds those
objects/resources stable for the call — affects validation and prevents capture
from lazily expanding an inventory. Plan B is a visible missing-preparation
diagnostic and the existing read-only route until the producer is fixed.

**Implementation Map / verification:** add capture files and focused tests to
the existing workspace targets test executable; move the waypoint resolver to
the shared profile module. Verify all nine placed categories, native object-count
stability, inventory independence, owned-string lifetime, selective names,
malformed/oversized rows and atomic failures. Recheck the real Krooks/loot areas
with installed dependencies and source hashes. Test the normal waypoint path.
Build at `-j2`; retain ledger/evidence. Simplification removes native graph
serialization, recursive contents, fresh client objects and duplicate waypoint
policy. Done means these capture contracts pass; compressed transport, complete
scene/Details installation, interest barriers and editing remain gated.

**Implemented / verified on Linux:** `workspace_views.hpp/.cpp` now capture
owned area/cell/direct-member rows and requested name fields. No capture calls
native instantiate/load, recurses into inventory/equipment, allocates a native
object or writes a project file. Waypoint resolution is shared with the normal
renderer through `nwn1::waypoint_toolset_visual_states`; unresolved appearance
retains the existing explicit marker fallback. The other required visual rows
must already be prepared. Item and sound propsets are checked before calling
their existing profile readers, avoiding implicit propset creation during capture.

The area batch budget covers actual vector capacity plus conservative string
capacity accounting (inline string bytes may be counted twice). It bounds staged
owned output, not the already-loaded native world, old publication, allocator
metadata, runtime services or bounded handle/profile scratch. Name publication
uses the 1-MiB owned-capacity budget; the existing `Strings::to_locstring` API
additionally makes one temporary copy of the selected native creature field.
That trusted native input copy is not a bounded wire decoder. Supported language
IDs and gender combinations are validated; twenty entries per field is a safe
upper bound for the current ten-language table. No unselected name is read.
Integer environment fields preserve the existing renderer's interpretation;
non-finite fog/transform/geometry values reject publication.

- Workspace targets/graph/view contracts: **35 passed**, two optional corpus
  checks skipped in the default run. This includes twelve new capture tests:
  nine placed categories; untouched unresolved store stock; owned strings after
  native/service destruction; selected names and StrRefs; present empty versus
  absent translations; unread oversized unselected fields; invalid/stale rows;
  single-view and whole-batch storage limits; atomic rejection; waypoint fallback.
- Real-area capture test: **passed separately** with The Awakening's installed
  40 HAK/custom-TLK dependency setup. Native object count stayed unchanged during
  each capture and both source SHA-256 values still match the earlier census.
  These measurements are owned C++ storage, **not encoded or compressed wire
  bytes**, and do not claim an application FPS or connection improvement:

  | Area | Cells | Placed objects | Model rows | Owned capacity | One observed capture |
  |---|---:|---:|---:|---:|---:|
  | Krooks | 4 | 26 | 25 | 11,112 B | 0.032701 ms |
  | Loot | 4 | 9 stores | 0 | 1,984 B | 0.009338 ms |

  Timings are single Linux Release observations, not percentile benchmarks.
  The loot output contains no stock, including none of its 628 contained items.
- Normal software-Vulkan renderer: **6 passed, no skips**. Waypoint blueprint
  model and mixed area path, sound/store markers, and both prepared-creature
  visual batch regressions passed with installed desktop assets and lavapipe
  (`LP_NUM_THREADS=2`). No hardware-GPU/desktop stress run was performed.
- `rollnw_workspace_targets_test`, `rollnw_test`, `rollnw-client` and
  `rollnw-server` built at `-j2`. The renderer build still reports GCC warnings
  in vendored Taskflow/std::function instantiations; no new capture build warnings.
  The 129-command audit passes and the retained requirements/coverage suffix is
  byte-identical to the read-only checkpoint. Windows/macOS runtime unverified.

Evidence: `tmp/server-client-verification/workspace-views-{contracts,corpus,renderer}.json`
and matching `.log` files; build logs are `workspace-views-build.log` and
`workspace-views-app-build.log`. Source tests are in
`tests/server_workspace_views.cpp`. Simplification/final self-check: native
capture is a batch with indexed owned ranges, no new identity allocator, no
inventory serialization, no duplicate renderer waypoint policy, and no new
persistent cache/storage machinery. Pointer borrows are confined to the pinned
native-owner call; published strings survive service destruction. Limits reject
without partial publication. Cost and unverified boundaries are stated above.

**Next gate:** define and implement explicit versioned area/name wire rows,
bounded compressed snapshot delivery, and client validation/installation into
the existing views, with asset readiness and subscription sequence barriers.
The running client still uses its prior read-only resource route; this commit
does not switch it to projected views, transfer less data on that route, enable
editing, or implement paged stock inspection. Other Details/sheet families and
compact/compressed inventory inspection remain separately gated work.

<a id="legacy-shared-view-wire-contract--2026-10-28"></a>

### Shared view wire contract — 2026-10-28

Tier 2 continuation of `96a2d92bb`, incorporating the user's shared game-client
and console-operation requirement before freezing the projection wire format.

**Frame / platform / data:** Linux C++/GNS, existing native owner thread,
64-KiB messages and synchronous resource consumers. Capture currently produces
owned arrays keyed by server ObjectHandle: Krooks 26 objects/25 models/11,112 B
owned, loot 9 stores/0 models/1,984 B. Common snapshots are small relative to the
16-MiB limit; published state changes only at the authority's capture boundary.
Game interest can be narrower than toolset interest. These are complete snapshots
of authorized interest, not a permission to send every area member to a player.
This step supplies common value types and strict complete-payload codecs; paced
subscription transport and client scene installation follow after this gate.

**Patterns & Conventions Found:** `protocol.hpp`/`world.hpp` still contain the
older equipment-specific gameplay messages and EntityId mapping, not a general
scene schema. Retain ordinary gameplay behavior; do not build new replication on
that identity allocator. `workspace_views.hpp` supplies the actual capture data;
`workspace_protocol.hpp` already defines fixed localized-name field codes and
version semantics. `workspace_compression.cpp` is role-independent Zstd framing
with no store dependency; reuse it unchanged. `protocol_json.cpp` is appropriate
for existing cold control messages, but JSON plus hex is the measured larger
bulk representation. `ByteArray` offers raw byte storage/copy, not checked typed
endian/schema decoding. No suitable network binary row codec exists in the repo.
Use small private checked byte readers/writers for this one explicit format,
not a serialization framework or raw struct copies.

**Architecture Decision / component design:** new `view_data.hpp` holds shared
area/cell/environment, ObjectHandle/spatial/model/light rows. Move region/spawn,
sound-marker and waypoint-error rows to a separate sparse toolset extension,
indexed into the shared object array. `WorkspaceAreaView` wraps these common
values with workspace document/revision/capture accounting; those workspace
fields do not become mandatory gameplay wire fields. New `object_properties.hpp`
holds the existing fixed name field codes and localized-text/StrRef values.
Workspace request/effect rows use those same types and validator (compatibility
aliases preserve the existing API/wire values). Future game-console character
operations with the same semantics use that contract and the same authoritative
operation handler, with capability/ownership/rules checks at admission. Distinct
semantics must remain explicit; a console label never grants authority or implies
workspace autosave/undo. Do not implement new character-edit families now.

`view_protocol.hpp/.cpp` defines complete area and requested-name snapshots. A
shared context carries incarnation, subscription and captured sequence; it has
no client role, actor requirement, SQLite identity or document/history fields.
The capture-to-workspace adapter remains the owner of document revision binding.
No client-native object allocation or resource lookup occurs in decoding.

**Batch/layout contract:** at most 16 payloads per call; at most 16 MiB total
encoded input/output and owned decoded row capacity per batch. Existing area
row ceilings apply; requested names use 128 fields, 4,096 translations, 16-KiB
text and 1-MiB owned/wire ceilings. Inputs borrow caller storage for the call;
outputs own all arrays/strings. Stage the whole batch and publish only on complete
success; mismatched spans, malformed rows or exceeded budgets preserve all old
outputs. Empty batches succeed. Old output and input storage coexist with staged
results; no retained thread/context or persistent cache.

Wire v1 uses explicit little-endian integers and IEEE-754 binary32 values:
`RNWV` magic, u16 version, u8 kind (area=1, names=2), u8 flags (toolset extension=1
for area only), then u64 world/subscription/sequence. World is any nonzero u64;
subscription is nonzero and <= INT64_MAX, sequence is 0..INT64_MAX. The host uses
all 64 random incarnation bits (`tools/server/main.cpp:93`); this corrects the
unintended signed-world ceiling in the previous capture checkpoint. ObjectHandle
uses to_ull/from_ull.
Arrays have u32 counts, strings have u32 byte lengths, booleans are u8 0/1;
no padding, native enums, addresses or intern indices. Field order is documented
beside the codec. Reject unsupported versions/kinds/flags, truncation/trailing
bytes, invalid handles/types, non-finite scalars, illegal ranges/palettes,
overlapping/gapped/unreferenced row ranges, duplicate object/field/language keys,
unknown languages, mismatched name versions and malformed UTF-8. Require complete
name field declarations; present-empty translations differ from absent ones.
Resource existence, visibility grants and current sequence are checked by the
host/install boundary, not guessed by this stateless codec. Counts/lengths and
owned allocation budgets are checked before allocation; no unbounded JSON DOM.

**Cost / simplification:** linear byte/row passes plus bounded sorting to reject
duplicate object handles; contiguous indices, no pointer-heavy hot path. Codec
validation runs without kernel/services/GPU. Owned range reuse removes duplicate
game/toolset spatial and visual schemas; sparse overlays cost only requested
helper rows. No compression dictionary, worker, new operation dispatcher or
rewrite of existing gameplay transport. Measure real captured raw and compressed
payload sizes and CPU time, reporting them separately from native file sizes,
owned storage and application FPS. Binary floats preserve values without numeric
text parsing. No performance improvement claimed until measured.

**Implementation map / done:** add shared data/property headers and common view
codec; adapt capture/tests to composition and add no-kernel codec tests to the
existing protocol target. Existing workspace wire requests must remain unchanged.
Verify role-neutral core round trips, optional overlays, name semantics, malformed
headers/counts/ranges/texts and atomic failure; codec outputs can be passed through
the existing bounded compression path. Re-run native capture/corpus checks and
build client/server at -j2. Preserve source hashes, audit ledger and historical
suffix. Shared snapshot codecs passing is this checkpoint; subscription barriers,
asset acquisition, gameplay visibility admission, client installation/graphical
parity and Windows runtime remain explicit subsequent verification. A need to
change the agreed UI or core resource loader invalidates this approach.

**Implemented / verified on Linux:** common `ViewArea`/`ViewObject`/`ViewModel`
rows are now independent of workspace document, store and history metadata.
Toolset geometry, spawn points, sound markers and waypoint diagnostics occupy a
separate sparse extension. The native workspace capture produces these common
values directly; no second game-specific copy/translation schema was introduced.
`ObjectTextField`, `ObjectTextRow` and `ObjectStrrefRow` are shared definitions;
workspace v1 aliases and its validator use them without changing existing JSON
commands, canonical request hashes or numeric field codes. This prepares reuse
for character/console operations; it does not implement new mutation handlers.

The complete-payload codecs use the same binary area/name schema for either
consumer, including full unsigned host incarnations. Encoding checks both wire
bytes and projected decoded storage; decoding checks actual owned capacity.
Limits exclude caller input/old outputs, allocator metadata, bounded duplicate
key scratch and bounded per-string UTF-8 validation temporaries. Inline strings
are conservatively counted twice. Reader/writer budget pointers borrow two stack
counters for the call; there are no pointer-linked row structures or retained
service references. No kernel, resource lookup or GPU initialization is needed
to encode/decode these packets.

- **33 protocol/codec tests passed**, including 9 new common-view cases. An
  independently authored minimal packet fixes version/endian/width behavior;
  tests cover optional overlays, every truncation of populated area/name packets,
  malformed lengths/headers/ranges/values/UTF-8, duplicate targets, complete name
  declarations, full unsigned incarnations, atomic batch failure and >4-MiB
  synthetic display data through the existing independent compression frames.
  All 24 earlier workspace protocol/compression cases still pass.
- **36 native binding/graph/capture tests passed**; two optional corpus tests
  skipped in the ordinary run. Native capture tests now also encode/decode all
  nine placed categories and requested names using the common schema. The new
  full-width incarnation regression covers both native capture families.
- The optional real-area capture/codec test passed separately with installed
  Awakening dependencies. Both source hashes and native object counts remained
  unchanged. The following Linux Release measurements include the RNWV header
  and complete captured view, including requested toolset rows; compressed sizes
  include the Zstd frame, but exclude future transfer/GNS headers and asset files.

  | Area | Owned capture capacity | Encoded view | Zstd bytes | Frames |
  |---|---:|---:|---:|---:|
  | Krooks | 9,744 B | 4,308 B | 986 B | 1 |
  | Loot | 1,504 B | 1,014 B | 275 B | 1 |

  Splitting sparse overlays reduced owned capture storage from the prior
  11,112 / 1,984 B. Loot still has nine stores and no stock in the payload.
  Mean CPU observations over 100 repetitions (milliseconds, same Linux Release
  host, vendored Zstd 1.5.6 level 3, context setup included):

  | Area | View encode | View decode | Zstd encode | Zstd decode |
  |---|---:|---:|---:|---:|
  | Krooks | 0.011403 | 0.009160 | 0.007373 | 0.001929 |
  | Loot | 0.001952 | 0.001304 | 0.003979 | 0.000591 |

  These are payload/codec measurements, not live connection latency or FPS.
- Client, server and both focused test executables built at `-j2` with no new
  warnings. Formatting/diff checks and the 129-command audit passed. The retained
  requirements/coverage suffix is byte-identical to `a64e57aa4`. No GPU run was
  needed for this codec change; installed-view graphical parity and Windows/
  macOS runtime remain unverified.

Evidence: `tmp/server-client-verification/shared-views-{protocol,capture,corpus}.json`
and corresponding logs; `shared-views-final-build.log`. The optional corpus test
in `tests/server_workspace_views.cpp` reproduces the measurements. Final
self-check: shared batch/value contracts, explicit error/limit behavior, owned
lifetimes, existing utility reuse, measured costs and scope boundaries are
recorded. Simplification kept workspace wrappers outside common payloads and
reused the already verified compression primitive without renaming/reimplementing
it or adding a codec/operation registry.

**Still gated:** paced subscription delivery and capture/sequence barriers,
asset acquisition and installation into the existing client, admission based on
game visibility/toolset capabilities, typed live updates and character-edit
handlers. Shared v1 currently covers the nine observed placed categories and
the three fixed name fields; additional gameplay object/component families need
their actual input/consumer audit before extension. The application still uses
its existing read-only resource transfer route. These codecs neither enable
console edits nor make that route send fewer bytes yet.

<a id="legacy-paced-shared-snapshot-delivery--2026-10-28"></a>

### Paced shared snapshot delivery — 2026-10-28

Tier 2 continuation of `a21cba4a2`, using cpp-expert-architect. This gate connects
validated shared snapshots to bounded GNS delivery and a common receiver. The
existing graphical route stays enabled until its projected scene/asset adapter
passes parity; no automatic document open or new editing command is introduced.

**Frame / real inputs / platform:** Linux C++ owner thread and existing GNS
reliable messages, 64-KiB message and 256-KiB per-peer queue limits. Observed
Krooks/loot view bytes are 4,308/1,014 (986/275 compressed), normally one frame.
The complete-payload ceiling remains 16 MiB (names 1 MiB); synthetic >4-MiB
views exercise many frames. Snapshot rows are immutable at captured sequence S;
transfer progress is volatile per connection. Sender reads already-authorized
owned view rows, receiver writes staging/complete view values, never project
files, native objects, rendering resources or databases.

**Patterns & Conventions Found:** `browser_connection.cpp:135` asks for bounded
resource replies, `network_gns.cpp:70` enforces queue capacity before a send,
`transport_gns.cpp:588` fences replaced services and authentication/dependencies
before operations. Reuse those paths and the current compression/view codecs.
Browser v1 hex chunks lack subscription/sequence and decoded-frame checks;
workspace change assembly has commit semantics and no bounded compression.
Neither is a complete snapshot transfer contract. Extend the existing binary
codec's private checked primitives; do not add another binary reader framework.

**Architecture Decision / Component Design:** use one active bootstrap per peer
and client-pulled chunks. Server announces the already-admitted context/kind/total;
client requests offset zero, then requests only after accepting the previous
chunk. Each response contains one independent <=24-KiB decoded Zstd frame.
This bounds bulk queue contribution and lets another peer/control request run
between chunks. An acknowledgment requesting offset==total releases sender bytes
only after complete payload validation; it means receipt, not rendered/applied
state. Final scene/asset installation and live-update barriers remain separate.

New `view_transfer.hpp/.cpp` supplies owned sender/receiver state and batch
transforms, using `AreaViewSnapshot`/`NameViewSnapshot` directly. An expectation
(kind + exact world/subscription/captured sequence) is registered before receiving
an announcement; future subscription admission supplies it. Outer identities,
totals, offsets and decoded lengths are checked before decompression/allocation.
The complete inner RNWV context/kind must match the outer envelope. One current
request and one cached last reply per stream support exact duplicate handling;
changed/reordered data fails visibly. Old/stale contexts cannot replace the
current view. No worker, disk staging, persistent cache or full native graph.

**Wire/batch contract:** RNWT v1 has magic:u32, version:u16, operation:u8
(begin/request/part/cancel), view kind:u8, world/subscription/sequence:u64,
total/offset/decoded:u32 and a u32-length binary payload. Header is 48 bytes;
only parts have payloads, bounded by the existing compressed frame limit.
Offsets are multiples of 24 KiB except the terminal receipt at total. Each part
has exactly min(24 KiB,total-offset) decoded bytes. Reject unknown tags, trailing
bytes, invalid sizes/alignment and malformed frames. World uses all 64 bits.
Batch APIs handle <=16 parallel peer rows; capacity mismatch preserves inputs
and outputs, per-peer failure never disturbs another peer. Initialization stages
all rows before publishing, with the existing aggregate 16-MiB capture bound.
One receiver stages <=16 MiB raw plus a complete decoded view during validation;
old installed views remain caller-owned. Sender retains one raw payload and one
<=25-KiB last compressed reply. A 120-second no-progress lease releases abandoned
state; duplicates do not extend it. Disconnect/cancel/replaced services release
buffers. Explicit failure preserves the caller's last complete view.

**GNS integration:** add one sender state to each existing Connection and a
trusted batch `offer_transport_views` entry point. Only authenticated,
dependency-ready, current-generation peers can receive a prepared snapshot;
the provider must already have admitted the subscription/interest and captured
at S on the owner thread. Subscription generations increase per connection.
Incoming request/cancel messages are confined to that connection's active
snapshot. Retained encoded buffer capacities across a transport are capped at 64 MiB;
capacity rejection preserves existing transfers. Start/part messages use existing
send/queue controls. No client-supplied permissions, actor requirement, equipment
session or SQLite record is needed. Existing applications do not call this offer
API until subscription negotiation and the scene adapter are integrated.

ASSUMPTION: a reliable GNS connection preserves message order and reports failed
connections — affects the one-outstanding-request strategy. Lost connections
restart with a new admitted subscription; there is no cross-connection byte
resume. This imposes one round trip per chunk; measure its cost on the real
loopback test before considering a window. The common measured views fit one
chunk. The 64-MiB host cap counts allocated encoded buffer capacities plus terminators,
not native world memory, codec workspaces, one cached frame per peer, GNS buffers
or existing installed/rendered assets. Each raw staging buffer is separately
limited to 16 MiB capacity (plus its terminator); construction may temporarily
use the complete-payload encoder's growable scratch buffer. Batch initialization
bounds encoded lengths to 16 MiB; temporary allocator capacity may exceed that
logical byte count while encoding. Excess final capacity is rejected.

**Cost / simplification:** linear bounded copying/compression per requested
chunk, O(1) sequence/offset checks; complete-payload validation runs once. Index
rows represent peers; GNS retains its necessary opaque connection handles.
Immutable source bytes eliminate a queued list of every fragment. Cache one
compressed reply rather than recompress duplicates. Receiver publication is an
owned value move after validation. Plan B is a diagnostic/resnapshot while the
old complete display remains usable. No latency/FPS improvement is asserted.

**Implementation map / done:** extend shared codec for RNWT messages, add transfer
state transforms, integrate offer/request/cancel/expiry with existing transport,
and add focused state and real GNS tests. Verify exact framing, stale/changed/
reordered/interrupted transfers, inner/outer mismatch, duplicate receipt,
expiration, cancellation, two independent clients and >4-MiB delivery without
filling the bounded queue. Run existing protocol/transport regressions, build
client/server at -j2, preserve audit/evidence. Linux loopback needs socket access;
no GUI or hardware GPU runs. Windows runtime, actual subscription admission,
asset-ready installation and graphical parity remain the next gated work.

**Implementation / simplification review:** `view_transfer.hpp/.cpp` now owns the
common sender/receiver lifecycle. RNWT extends the checked primitives in
`view_protocol.cpp`; compression still uses the existing Zstd frame codec.
`offer_transport_views` admits only prepared snapshots from trusted host code;
it is not a client subscription endpoint. There is one active transfer per peer,
one cached last part, and one pending request. Complete receipt releases sender
bytes; cancelled/expired/corrupt transfers release staging and preserve the last
complete caller-owned view. Exact duplicates do no codec work and do not extend
the lease. Replaced worlds/services and changed grants fence active transfers.
Connection-table compaction now moves the last row, avoiding a copy of its
retained snapshot. No queue of all chunks, disk cache, worker, new native object
identity, equipment session or database was added. Single-row calls use the same
batch transforms. Cold GNS handles remain the only opaque transport references;
peer lookup/compaction uses existing indices. Buffer iteration is linear; normal
ordered chunks follow the same predictable checks, with stale/failure paths
exiting before decoding.

**Verification — Linux, 2026-10-28:**

- `rollnw_workspace_protocol_test`: 45 passed, including 12 new transfer tests.
  Covers >4-MiB assembly, publish-once completion, exact/changed duplicates,
  stale world/subscription/sequence/kind, wrong inner context/kind, corruption,
  decoded length mismatch, premature receipts, skipped/unsolicited parts,
  cancellation, no-progress expiry, clock reversal, full unsigned world values,
  maximum frame length, malformed headers/extents, batch isolation and atomic
  initialization. Invalid input retains the prior complete view.
- `rollnw_workspace_transport_test`: 26 passed, including 4 new real GNS tests.
  No actor or workspace database is needed. Two peers and a catalog request
  progress independently; cancel/re-offer requires a new subscription; malformed
  current requests close only their peer; disconnect, changed grants and changed
  worlds release pending data. Existing browsing, admission, workspace recovery
  and stream reconciliation regressions pass.
- Synthetic large area: 5,660,886 encoded bytes, 3,487,596 compressed payload
  bytes in 231 independent frames. First measured loopback run: 13,914.710 ms
  from announcement processing through receipt, with sampled peak pending plus
  unacknowledged server queue of 19,498 bytes (limit 262,144). The small name view
  and catalog reply both finish while the large transfer is active. This fixture
  contains deterministic random model strings and is not a claim about typical
  module latency. Per-frame RNWT overhead is another 48 bytes; transport overhead
  is not included in compressed payload totals.
- Client/server and focused test targets build at `-j2`. No GUI or hardware GPU
  run. The first sandboxed socket attempt could not open a listener; rerunning
  with loopback access passes. Logs/JSON remain in
  `tmp/server-client-verification/paced-views-{protocol,gns,transport}.*` and
  `paced-views-final-build.log` (ignored artifacts).
- Static command ledger: 129 IDs retained. The retained-requirements/history
  suffix remains byte-for-byte equal to read-only checkpoint `a64e57aa4`.

**Remaining gate / explicit limits:** common delivery and receipt validation are
complete for prepared snapshots. Production subscription admission/capture at S,
resource dependency acquisition, scene installation/applied acknowledgment and
live deltas remain unimplemented. The normal app therefore still uses the
committed read-only resource path. Windows runtime and graphical parity for the
projected path remain unverified. Bulk-transfer latency is an open measurement
gate: this stop-and-wait policy incurs one round trip per frame. Before switching
the app route, measure real projected areas and isolate GNS send rate versus
round-trip cost; a bounded window is a possible later change only if those
measurements justify it. No FPS or WAN throughput improvement is claimed.
The 64-MiB aggregate host capacity rejection is implemented and reviewed; the
real GNS fixture exercises two peers, not a saturated many-peer memory limit.

<a id="legacy-handle-scoped-subscription-admission--2026-10-28"></a>

### Handle-scoped subscription admission — 2026-10-28

Tier 2 continuation of `a640e47c7`, using cpp-expert-architect.

**Frame / data / platform:** accept explicit area-display or selected-name
interest in already loaded server `ObjectHandle`s; capture and register that
interest on the native owner thread at sequence S. Linux C++/GNS, the existing
64-KiB message/256-KiB queue bounds and single native owner constrain this step.
The common case is one area and then selected name fields; measured corpus
median/max placed counts are 15/206, not inventory descendants. Stable inputs
are registered area membership and host-issued read scopes; volatile inputs are
peer requests, transfer receipts, applied acknowledgments and close/disconnect.
Catalog-triggered native loading and graphical installation are subsequent work;
this gate must not invent a second loader or enable mutation to demonstrate it.

**Patterns & Conventions Found:** `workspace_views.cpp:285` captures owned area
rows; `workspace_views.cpp:320` captures requested names through native bindings;
`workspace_targets.cpp:18` validates/sorts full native handles. `view_protocol.cpp`
has checked versioned binary primitives; `view_transfer.cpp` separates receipt
from installation. `transport_gns.cpp` already fences admission/dependencies,
world/service replacement and grant generations. Reuse these operations and
existing flat structs/span batches. No virtual provider, new identity allocator,
client path lookup, UUID, or equipment session.

**Architecture Decision:** add a common RNVI control schema for open/accepted,
applied/close/closed, rejected and resync messages. An open carries world,
monotonic peer request ID, root area handle, view kind, optional toolset-display
flag and <=128 explicit name selections. Only the server assigns subscription ID
and captured sequence. Accepted control precedes the existing RNWT announcement.
Receipt means bytes validated; applied means the client has installed resources
and view data. They are distinct state transitions. Duplicate opens reject as
stale; callers use a new request ID to retry a read. Exact applied acknowledgments
are harmless. Close is scoped to the peer's exact subscription identity.

**Component Design / batch contract:** `view_subscriptions.hpp/.cpp` owns an
owner-thread authority table of <=64 registered area roots and <=100,000 direct
handle bindings, and <=32 interests per peer. Registration accepts batches of
existing `WorkspaceAreaSource` rows, uses capture to validate prepared membership,
and retains only area/direct-object bindings, not captured models or inventories.
Slots are stable indices; unregister rejects pinned roots. Native objects remain
owned by the existing host/runtime and must outlive registrations; this registry
never creates or destroys them. Only native area pointer arrays are borrowed
inside capture; stored identities are handles and root indices.

Trusted per-peer grants explicitly list registered areas and area/name/toolset
capabilities. No role or scope comes from the client. Permissions precede native
lookup. Admission validates root/membership, captures immutable output, registers
interest at S, then offers bytes through the existing paced sender. Invalid scope,
stale handles, wrong direction, exhausted counters and capacity failures reject
without adding pins or changing an installed view. One bootstrap per peer is
retained; other installed interests may remain live. A failed send releases the
new interest. Receipt and applied identity must match exactly; premature applied
acks reject. Pending install expires after 120 seconds. Disconnect, grant/world/
service replacement, explicit close and failed transfers release interest pins.

The present host is read-only: when its published sequence changes, outstanding
interests receive resync and release, rather than acknowledging an old snapshot
as current. This supplies a fail-closed capture/install barrier, not the later
bounded delta journal. The caller must advance the sequence for native changes
before processing further requests, and refresh registered bindings before new
interest; live editing remains gated on the real publication pipeline.

ASSUMPTION: registered native areas are immutable until the owner advances its
published sequence — affects capture freshness and is appropriate to this
read-only stage. Mutation without publication is outside the trusted-owner
contract; no network layer can detect arbitrary direct memory writes.

**Implementation Map / Data Flow:** move the existing name-selection shape into
common object properties (keep the workspace alias), add control records and
codec using the existing reader/writer, add native authority/peer lifecycle,
attach it optionally to GNS with explicit trusted grants, and dispatch open ->
accepted -> RNWT receipt -> applied. Applications without an attached authority
reject these requests; no new client UI path is activated. Tests attach real
native roots, so acceptance exercises capture, not prebuilt synthetic snapshots.

**Cost / simplification:** registration performs one bounded capture then discards
its display rows; retained binding storage scales with direct membership.
Opening captures/encodes only requested view data, with existing 16-MiB view and
64-MiB retained-send ceilings. Parallel admission produces at most 16 such views
(256 MiB plus preexisting caller outputs); GNS calls it for one peer at a time.
Initial registered name field versions are 1 while read-only; actual component
version publication remains a prerequisite for authoring. Name interest adds no area resend. Root lookup
scans <=64 slots, peer lookup <=32 interests; contiguous predictable scans avoid
another hash table. No changes are queued before their family is implemented;
sequence mismatch requests resnapshot. No retention after last interest is
required by this registry, though the native owner decides when to unload.

**Review adjustment:** area capture must honor the requested toolset extension
before reading geometry/sound overlays. Capturing every overlay then dropping it
can reject a base display because unrequested overlay data exceeds its bounds.
Add the selection to each existing capture source row (default true for current
callers); registration uses base display, and subscription capture uses the
admitted flag. Shared waypoint model rows remain shared. This removes work and
an avoidable failure dependency without changing the native loader or renderer.

**Build Sequence / define done:** first test wire framing and malformed requests;
then native grant/membership/pin/sequence/receipt/install/lease transitions; then
real GNS clients sharing an area and requesting independent name interest.
Check unauthorized peer/foreign member, early applied, close/disconnect, snapshot
failure and sequence advance. Run protocol/native/transport regressions and
client/server builds at -j2, preserve the static ledger and retained evidence.
No GPU/GUI work in this gate. Windows runtime and production catalog-to-native
loading remain unverified. Plan B is explicit denial/resync with the previous
complete client display retained; never fall back to a full document transfer.

**Implementation / final self-check:** RNVI control rows and the common name
selection type are independent of editor storage. Native registration uses stable
root slots and full server handles; the workspace capture helper is reused, not
a second loader. Host grants are explicit and default to none. Every published
subscription pins one root; receipt changes receiving -> installing, applied
changes installing -> live. Duplicate receipts/applied acknowledgments do not
renew leases. The bridge copies actual chunk progress while receiving. Failed
encoding/offers close the new interest; cancellation, disconnect and grant/world/
service replacement release pins. Current sequence mismatch emits resync and
never acknowledges the old snapshot as live. Publication moves are asserted
non-throwing after allocations/pin checks. No authored mutation, persistence,
UUID, new native object allocation or source write was introduced.

The simplification pass retained only full-area read scopes, existing fixed name
fields, one bootstrap per peer, and the three actual receipt/install/live phases.
There is no speculative visibility filter, event journal, scheduler or UI route.
Name selections are consumed during capture rather than retained unused; targeted
delta routing can retain them when that pipeline is implemented. Pending/fenced
workspace storage blocks new opens before native capture; closing remains available.
Game producers that require per-object visibility must not grant this full-area
scope; their visibility policy remains a separate admission input to design.
A capture-source flag now skips unrequested toolset geometry/sound data while
preserving shared waypoint model rows. Original callers retain the existing
full-toolset capture default. The common-case arrays remain contiguous; only
native capture borrows the existing area pointer arrays and kernel service.

**Verified Linux evidence — 2026-10-28:**

- Protocol suite: **48 passed**, including three new RNVI tests for every control
  direction, complete unsigned world identity, explicit header, malformed tags/
  extents, maximum field count, duplicate/wrong-type fields and atomic rejection.
- Native suite: **46 passed, two optional corpus tests skipped** in the default
  run. Nine new admission tests cover independent peers/pins, area and direct
  creature name scope, default denial/toolset capability, duplicate requests,
  failure preservation, stale handles/generations, 32-interest capacity, exact
  receipt/apply/close correlation and installation expiry. A new capture test
  proves invalid/unprepared unrequested overlays cannot block a base display.
- Full transport suite: **29 passed**, including three new two-peer native tests.
  They open actual registered objects, receive captured snapshots through RNWT,
  distinguish receipt from applied state, add name interest without an area
  resend, resync after sequence advance, reject premature applied, and release
  pins on cancel/disconnect/revocation. Existing browsing, recovery, command
  admission, >4-MiB paced transfer and independent-client checks still pass.
- The optional real-area capture test was then run explicitly: **one passed**
  with The Awakening and its required installed HAK/TLK dependencies. New
  registration/admission checks retain 27/10 bindings (area + 26 Krooks objects /
  area + 9 loot stores), create no native objects and send no store stock.
  Single observed registration/capture-admission samples were 0.020779/0.010079 ms
  for Krooks and 0.003176/0.003888 ms for loot. These are diagnostic samples, not
  a benchmark or latency guarantee. Existing source SHA-256 values remain
  `26ce492be309e730f5c492dc277d4e6feaafb2c97bd8e78a78cc82a6d9cecc56`
  and `ecac9e36ca00a60ebe089145fe072ea20eecfbc6ee73c5f27ffcc53fa0dd2fa2`.
- Client/server and all focused targets build with `-j2`; no new compiler warnings.
  Loopback tests used socket permission outside the sandbox. No GUI/GPU run.
  Evidence: ignored `tmp/server-client-verification/view-interest-{protocol,
  native,transport,corpus}.{json,log}` and `view-interest-final-build.log`.
  All **129** static command IDs remain in the audit ledger; the retained
  requirements/history suffix is unchanged from `a64e57aa4`.

**Next / limitations:** this completes admission and receipt/install barriers for
already registered read-only native areas. `rollnw-server` does not yet attach
this optional authority during normal startup, and the application does not yet
send RNVI requests. Next connect catalog selections to bounded server-owned
native loading, negotiate capabilities and map catalog entries to handles, then
implement the asset-ready projected scene adapter in the existing views and
perform graphical parity checks before switching that route. Names still carry
initial read-only versions; real component version updates and buffered typed
deltas remain prerequisites for editing. Windows runtime and projected graphical
installation remain unverified. The previous measured large-transfer latency
limitation is unchanged. No collaborative editing is enabled by this checkpoint.

<a id="legacy-catalog-owned-native-area-loading--2026-10-28"></a>

### Catalog-owned native area loading — 2026-10-28

Tier 2 continuation. This gate connects an explicit catalog selection to the
existing native loader, authority and shared view subscriptions. It does not
switch the application renderer before its projected scene adapter is ready.

**Frame / data / platform:** Linux C++, one kernel owner thread, immutable module
catalog, native CAF JSON and installed module/HAK/base resources. Observed CAFs
include 53,525-byte Krooks (26 placed objects) and 4,291,754-byte loot (9 stores,
628 stock items). Common opens select one area; repeated opens share one native
root. Source documents are stable within a catalog generation, requests and pins
are volatile. No source writes, client project copy, database creation or UUID.
ASSUMPTION: external project edits require a server restart; catalog size/mtime
checks detect ordinary changes but are not a transactional filesystem snapshot.

**Patterns & Conventions Found:** `browser_catalog.cpp` preserves exact container
keys/paths for duplicate ResRefs; `ObjectManager::make_area` resolves by ResRef
and therefore cannot select an exact duplicate catalog entry. Reuse its native
`deserialize`/`instantiate` path, not another serializer. `workspace_graphs.cpp`
already validates complete ownership and detects dropped children; factor its
JSON child walk for bounded preflight. `view_subscriptions.cpp` owns registration
and pins; `transport_gns.cpp` already gates authentication/dependencies and sends
RNVI/RNWT. Existing flat rows, span batches, explicit errors and clang-format
remain the style baseline.

**Architecture Decision / Component Design:** add a server-only catalog-area
owner with <=64 stable authority slots. Load batches of <=4 catalog IDs (single
opens use this path), verify world/generation, exact CAF type/format/source,
parse <=16 MiB per source/batch, bound JSON nesting/events, preflight <=100,000
owned objects/depth 64 and <=4,096 directly placed objects/65,536 tiles. Native
allocation starts only after preflight; compare the complete resulting graph
against the parsed source before registration. Reject malformed, changed,
unsupported, oversized or partially loaded areas without publishing a handle.
Legacy ARE/GIT/GIC projection admission stays explicitly unsupported in this
checkpoint; the existing browser continues to serve those formats normally.
A later gate must preflight legacy ownership before enabling that route.

The owner retains only catalog IDs, full handles and accounting beside the
existing authority. Native arrays/pointers are borrowed solely through existing
loader/capture APIs; no new pointer-based hot path. <=64 MiB admitted source bytes
and <=100,000 native graph nodes across resident roots are policy bounds, not an
exact native RAM bound. Unpinned roots are destroyed after request processing;
pinned roots survive another client's close. Failed batch loads roll back only
new roots. Destroy consumers/subscriptions before native areas and before kernel
shutdown. Root/descendant cleanup must also hold when instantiation throws.

**Implementation Map / Data Flow:** shared exact catalog byte reads -> bounded
JSON/preflight -> existing native deserialize/instantiate -> graph fidelity check
-> authority registration -> normal handle-based RNVI admission -> RNWT. Add an
explicit browser capability query and catalog-area open request; old ready/catalog
messages stay unchanged. Only admitted standalone browsing peers get the host's
full-area read policy. Successful opens return the existing correlated RNVI
accepted/announcement; failures return a correlated catalog error. A catalog
selection grants only the selected handle and must not retain stale grants when
its root is released. Common gameplay RNVI remains catalog-independent.

**Cost / simplification:** O(source bytes + owned nodes) synchronous cold loading
on the server; subsequent clients share that root, while network display capture
still excludes inventories/stock. The parse DOM and graph checks are temporary;
no document cache, worker scheduler, second native loader or idle retention.
Measure real-area loading before claiming latency; a slow owner-thread load is
an explicit remaining responsiveness risk. JSON pointer borrows avoid copying
subtrees and stay confined to validation. Discovery is a true singleton
capability record; all load/control transforms use batch APIs.

**Build Sequence / define done:** implement and test preflight/cleanup first,
then owner sharing/bounds/stale source/rollback, then real standalone transport
admission and no-autoload compatibility. Run native/protocol/transport regressions,
real CAF samples, client/server -j2 builds, audit and retained-history comparison.
Evidence that a partial graph is accepted, allocations survive failure/close,
or old clients require the extension fails this gate. Graphical parity and
Windows runtime remain later checks. Plan B is a visible correlated refusal,
never silently loading a different resource or reverting to full graph delivery.

**Profile-boundary review (user direction during this gate):** follow
[nwn-profile-core-isolation.md](../../closed/nwn-profile-core-isolation.md), as added on main
at `5f2f8f66e`. Source loading/ownership budgets belong to the server adapter;
wire framing and admission remain profile-independent. The new preflight walks
native archive ownership only; propset contents remain opaque to it. It reads
the existing native equipment storage extent and area format constants rather
than adding another slot limit or format identity. Current categories, tiled
areas and equipment storage are retained engine constraints under that issue,
not permission to embed game rules in consumers.

The existing `workspace_views.cpp` NWN schema/ground-rotation/marker/name reads
and `view_data.hpp` profile-owned sound type remain real boundary violations.
This gate reuses that existing capture path and does not claim isolation or
extend its profile interpretation. Their destination is the issue's selected
profile projection producers; common consumers must receive prepared owned rows.
Do not add further rule/appearance/eligibility/propset interpretation to this
loader, transport or codecs. Before extending those projections, complete that
producer boundary with the issue's minimal alternate-profile verification;
renaming profile types or adding schema-name switches is not an acceptable fix.

**Implementation / simplification / final self-check:** `catalog_areas.*` owns
native CAF roots beside the existing authority, using exact catalog reads and
the same deserializer and shared graph child walk. Registration is published only
after preflight and complete ownership comparison. Batch failure removes newly
loaded roots; installed roots survive. The transport adds explicit capability
discovery and catalog-open messages without changing old readiness messages;
success returns the existing correlated RNVI/RNWT exchange. It grants only the
selected full handle, sweeps unpinned roots after requests, and removes stale
read scopes. Grant-generation fencing now also covers granted peers between
interests. Standalone startup attaches this owner without loading an area or
creating a database. Shutdown releases subscriptions before owned native graphs.

Review removed a second child-schema walk by sharing preflight/fidelity traversal;
no idle cache, scheduler, UUID, rules switch or alternate loader was added. Native
child instantiation now releases its allocation/descendants before propagating
exceptions. Tests also exposed an existing uninitialized `Area::flags`: reused
pool memory made native view fixtures fail their environment check. The native
constructor now initializes it to the existing `AreaFlags::none`. This is storage
initialization, not profile policy. Source bytes/nodes and temporary DOM work
remain bounded; those limits do not claim an exact native heap ceiling.

**Verified Linux evidence — 2026-10-28:**

- Native suite: **52 passed, two optional tests skipped**. Six new loader tests
  cover exact duplicate-ResRef sources, shared handles, pin-aware release and
  fresh handles on reopen, batch rollback, preserved old roots, silently dropped
  children, failed tileset preparation, changed sources, malformed JSON, wrong
  types/generations, byte/tile/placed-object/depth/event limits, reference items,
  invalid inventory coordinates and complete descendant cleanup.
- Protocol suite: **48 passed**. Browser suite: **18 passed**, including strict
  opt-in discovery/open/error records, unknown fields and invalid capability,
  resource and request ranges. Existing browser behavior remains unchanged.
- Transport suite: **33 passed**. Three new two-peer tests exercise no-load
  discovery, negotiated catalog opens, shared native identity, receipt/applied
  barriers, last-close/cancel/disconnect cleanup, fresh reopen identity, removed
  stale grants, prerequisite dependencies and stale/unknown/changed sources.
  The new actual-executable test starts a module containing an invalid unopened
  area, browses normally, opens a valid area through RNVI/RNWT, installs/closes
  it, and verifies unchanged source bytes, no new database and clean shutdown.
  Existing admission, recovery and paced-transfer regressions still pass.
- Optional real CAF check: **one passed** with The Awakening's installed HAK/TLK
  dependencies. Catalog loading/reuse/unload restores the native object count
  for both areas. Final first-catalog-load samples in an initialized process with warm filesystem
  caches: Krooks **0.904825 ms**,
  **27** native objects; loot **83.937764 ms**, **638** native objects (root,
  9 stores and 628 stock items). These are diagnostic samples, not percentiles
  or throughput guarantees. Display encoding remains **4,308 / 1,014 bytes**,
  respectively; stock stays server-side. Both source SHA-256 values remain the
  previously recorded `26ce492b...ecc56` / `ecac9e36...fa0dd2fa2` values.
- Client/server and focused test builds pass at **-j2**. The full rebuild emitted
  GCC 16 Taskflow/std::function null-dereference warnings from unchanged
  `preview_scene.cpp`; the final incremental build has no warnings. No GUI/GPU
  run. Loopback execution required sandbox socket permission.
- Evidence: ignored `tmp/server-client-verification/catalog-areas-{native,
  protocol,browser,transport,corpus}.{json,log}`, `catalog-areas-build.log` and
  `catalog-areas-final-build.log`. **152 passing test executions** across the
  five final suite runs; the two optional default-run skips are separate.
  All **129** command IDs remain in the ledger; retained historical requirements
  are byte-for-byte unchanged from read-only checkpoint `04f0ccdee` (rebased
  identity of the earlier referenced checkpoint).

**Remaining / next gates:** no application route switch, projected graphical
acceptance, Windows runtime validation, mutation, typed deltas or profile
isolation claim. The new route admits native CAF JSON only; legacy source
preflight/admission remains explicit work. Root/source budgets are enforced but
64-root / 64-MiB simultaneous residency has not been stress-tested, and child
instantiation exception cleanup was reviewed rather than fault-injected. Native
loading is synchronous on the owner thread: the observed 84-ms loot load is a
responsiveness cost to address/measure before graphical cutover. Other clients
share a resident root, but reopening after the last close pays loading again.
Before adding further projected UI/profile interpretation, implement the selected
profile producer boundary from `nwn-profile-core-isolation.md`, then complete
asset acquisition and scene installation in the existing UI and verify parity.
