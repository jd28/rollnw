# Server-owned terrain authoring

> **Closed 2026-12-16.** Tile painting, grouped erase, history, retained updates and real-host crash recovery passed. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Status: Server tile capture, granted writes, history and crash recovery are
implemented. Received editor metadata, normal painting controls and sparse tile
presentation remain unfinished. Graphical acceptance is still open.
Part of [the server-client plan](../server-client-plan.md), not a replacement for
its remaining editing coverage or acceptance gates.

## Frame and source evidence

Terrain painting, rotation, height and lighting must use the existing toolset
controls with server admission, compact durable operations and personal undo.
Do not copy the client validator into the common server or expose arbitrary native
memory writes. The next implementation must preserve the profile boundary.

Observed on 2026-11-15:

- `objects/Area.hpp` stores a dense row-major `Vector<AreaTile>` under one Area
  handle. Each row has three int32 fields (id, height, orientation) and seven
  uint8 fields (animation/light values). Rows have no ObjectHandle or UUID.
- `objects/Area.cpp` reads and writes native JSON tile rows. `workspace_views.cpp`
  already captures the grid and its tileset for the received Area view. The
  authored tile values are therefore available without downloading a second
  document merely to begin a gesture.
- `tools/client/area_tile_edits.cpp` accepts sorted unique row indices and
  complete before/after rows. It validates shape, source equality, finite world
  height, tile availability, orientation and canonical void rows before writing.
  Its complete-row comparison is local editor behavior, not approval to impose
  whole-row conflicts on independent server field edits.
- The same file embeds NWN light palette limits (31 and 15) and orientation
  assumptions. `validate_occupied_hooks` builds current and candidate hook
  snapshots; candidate construction copies the complete tile grid. These rules
  cannot become an unconditional common-server policy.
- `area_door_hooks.cpp/.hpp` combines parsed SET slots, placed doors and a
  profile-owned door-hook projection. Spatial tile changes may invalidate a
  placed door or the inverse operation. Lighting-only changes skip hook work.
- Local publication (`publish_area_tile_changes`) and undo use client mutation
  epochs and command history. These are not server durability or replication.
- `PropsetAssignmentBatch` already provides typed primitive columns, sparse
  element indices, slot versions and inverse effects. Area tiles currently are
  native rows, not propset storage; they cannot be passed to it by fabricating a
  propset type or borrowing a live handle from the client.
- `tests/rollnw_client_area_tile_edits.cpp` covers complete-row painting/inverse,
  light domains and failure behavior. Reuse these cases as semantic fixtures;
  passing them alone will not prove server terrain editing.

ASSUMPTION: ordinary strokes affect a small subset of an area, while selection
commands can affect the whole grid. Actual stroke distributions and latency have
not been measured; operation budgets and gesture batching need explicit evidence.
Grid dimensions, tileset and row identity are stable within a stroke; resizing
or replacing the tileset is a topology operation and must invalidate stale intent.

## Required ownership boundary

| Data / work | Owner |
| --- | --- |
| Grid shape, row coordinates, native lifetime | Engine Area storage |
| Tile availability, orientation/light domains, door-hook compatibility | Selected profile and its terrain adapter |
| Authenticated scope, compare-and-set, slot versions, journal/history | Common server authoring |
| Brush selection and tentative display | Existing client controls |
| Resolved tile models and lights | Existing received scene/resource path |

No NWN schema names, SET interpretation, palette sizes or fixed orientation
counts enter common admission or codecs. No network lookup occurs inside native
validation. The server must have required tileset/profile resources before
admitting a terrain operation; missing resources reject with area/tile context.

## Batch contract to finish before implementation

1. A capture request identifies an authorized Area, current grid identity and a
   bounded unique set of row/field targets. Coordinates identify cells only while
   shape/tileset identity matches; document paths identify durable Area roots.
   No UUID per cell and no reuse of object IDs as tile indices.
2. The server returns typed expected values and field versions. The client adds
   desired values from the gesture. Source comparisons are per target field;
   different cells and independent fields must not conflict solely because they
   share an Area file or tile row.
3. Preparation checks all targets and stages affected complete native rows for
   cross-field/profile validation. Coupled geometry changes form one atomic
   batch. An occupied door hook must reject unless a separately designed atomic
   door/topology operation handles it; silently deleting or relocating doors is
   forbidden. A failed row leaves the entire batch unchanged.
4. Existing compact commit records the operation and inverse before native
   publication. Publication must allocate nothing and execute no fallible profile
   work. No acknowledged terrain edits may depend on a subsequent full CAF save.
5. Checkpoint/replay resolves the Area root, verifies grid identity and patches
   only the named tile fields in source JSON, preserving unrelated rows, objects,
   UUIDs and unknown source properties. External source conflict uses the existing
   checkpoint fence. Resize/tileset changes cannot reinterpret old indices.
6. View refresh publishes the committed result through the existing received
   Area lifecycle. Initially an explicit root resync can be correct, but is not
   acceptance of responsive terrain painting. Sparse tile visual replacement and
   minimap invalidation require their own measured integration before that claim.

Explicit rejects: stale Area/grid/field versions; duplicate or out-of-range
targets; missing profile descriptors; invalid tile/field values; incompatible
door hooks; unauthorized scope; exceeded row/byte budgets. No silent clamping,
partial stroke acceptance or automatic split into independently committed chunks.

## Implementation decisions still required

- Native indexed-field binding, declaration bootstrap and shared native/profile
  validation are implemented and verified below. Do not migrate the Area into
  propsets merely to fit existing assignment storage.
- The selected-profile dispatcher and explicit NWN native forwarding are now
  verified below. Connect that boundary to common admission; missing validation
  support must deny terrain authoring, not skip validation.
- Implement the capture/commit/recovery contract below, preserving existing
  wire and journal encodings for requests that do not contain tile operations.
- Define the received tile-edit metadata and brush inputs needed by the normal
  client; local access to the source Area cannot be a hidden requirement.

These are unresolved local design work, not permission to add speculative generic
component registries or an alternative editor. No wire/native interface is final
until these decisions and their costs are recorded here.

## Cost and simplification

On the current Linux/Windows x86-64 owner thread, ordinary field capture and
staging should touch selected contiguous targets and the referenced native rows.
Full-grid hook analysis/copy is existing work that must be measured for structural
strokes; lighting changes must continue to avoid it. Object handles are required
at the Area/door identity boundary; inner tile loops use row indices. Native
borrows end before yielding or crossing threads.

Reuse typed values, compact journal/history, source-preserving checkpoints and
received resource rendering. Do not add a second transaction store, per-cell
identity allocator, whole-project copy or client-native authoritative Area.
No latency claim is made. Record selection size, area dimensions, door count,
prepare/commit/refresh time and bytes for real strokes before tuning the path.

## Acceptance and implementation order

1. Complete the native indexed-field binding design and budgets above.
2. Native/profile preparation: reuse local fixtures for paint, rotate, height,
   lights, canonical void rows, occupied hooks, inverse safety and atomic failure.
3. Integrate capture/grants, compact commit, field versions, undo/redo, UUID-free
   cell replay and exact source-preserving checkpoints. Prove crash recovery
   before enabling controls.
4. Route normal brush/light controls through received data and BrowserAuthoring;
   no local Area lookup, mutation epoch or local undo entry may authorize edits.
5. Actual-host/two-client checks: disjoint fields/cells, overlap rejection, atomic
   stale strokes, personal undo, retry, disconnect and restart. Compare entire
   CAF JSON and prove unrelated placed objects and unknown fields survive.
6. Graphical checks: selection, brush preview/cancellation, committed tile visuals,
   door placement, minimaps and camera continuity. Measure gesture-to-display
   latency; retain Windows checks as unverified until actually run there.

Do not mark terrain complete on native tests, packet round trips or a design
document. The final gate is ordinary controls making durable server edits with
correct visible results and independent-client behavior.

## First extraction — profile-owned door hooks

Tier 1 prerequisite within this Tier 2 work: relocate the existing door-hook
snapshot, occupancy, nearest-hook and profile door-type projection from
`tools/client/area_door_hooks.*` to `profiles/nwn1/area_door_hooks.*`. It already
depends solely on native objects, SET data and the NWN script bridge; it has no
UI, command/history or renderer dependencies. Preserve its behavior and error
policy. The client header imports the profile API to avoid unrelated call-site
churn; the implementation is compiled exactly once in `nw`.

Input is one Area's dense tile grid plus current door positions and optional
excluded doors. Output is an owned flat hook array and tile offsets. Shape errors
reject; existing malformed individual SET hook rows are skipped. Borrowed native
objects remain owner-thread scoped; output handles do not extend their lifetimes.
The snapshot operation is a documented singleton over one Area's batched grid;
nearest-hook queries are individual pointer events over that existing snapshot.
No new native pointer-heavy hot path or allocator is introduced.

Cost is unchanged: linear tile/slot traversal plus the current door scan per
hook, and owned output arrays. No performance improvement is claimed. Reuse the
existing hook and tile edit/erase/inverse fixtures; build the client and test
binary. This removes the UI dependency needed for subsequent profile admission,
but does not authorize common server code to directly call NWN policy, finalize
the indexed-field wire binding or enable terrain writes.

Extraction result (2026-11-15): the implementation and flat snapshot types now
live in `lib/nw/profiles/nwn1/area_door_hooks.*`. The client compatibility header
contains only imports; its old implementation is removed from the client target.
All relocated function bodies compare exactly with the prior implementation.
The client/server/test build passes at `-j2`; 43 hook and tile editing regressions
pass with zero skips in `tmp/server-client-verification/terrain-profile-hooks/`.
These include paint/inverse, lighting, occupied hooks, erasing, rotated groups
and native save/reload. Formatting, diff and the 129-command ledger checks pass;
the client is installed. This verifies the extraction only. Native indexed-field
binding, server terrain writes, graphical and Windows acceptance remain open.

## Native selected-field staging — 2026-11-16

Tier 1 native prerequisite: `objects/AreaTileFields.*` captures sorted unique
`(Area handle, tile index, native field)` targets and prepares int32 expected /
desired values. Native field tags are trusted storage selectors, never wire IDs;
profile declarations must resolve opaque public field identities before calling
this API. Reuse `FieldEditFailure`, service generations and the prepared-token
pattern from `ObjectSpatialEdits`/`InventoryPlacements`.

Contract: at most 16 Areas and 16,384 selected fields, matching capture output
capacity. These are explicit initial safety budgets (matching the existing
primitive element budget), not measured optimal stroke limits. Rows must already
be sorted and unique; reject duplicates/order errors rather than sort caller data.
Resolve each contiguous owner once, validate positive dimensions and exact grid
size, then access selected indices. Native int32 fields accept their full domain;
byte storage rejects values outside 0..255. Profile rules such as valid tile IDs,
four-way rotation, palette domains, finite derived heights and hook compatibility
are intentionally absent from this storage API and required before server commit.

Preparation produces one owned before/after complete tile per touched cell for
profile validation, while comparing only requested fields against live values.
Unselected fields are copied from the current tile, so a separately committed
field edit does not conflict merely because the tile is shared. Publication
checks service generation, live owner, dimensions, tileset identity and complete
touched rows against preparation before any write, then copies prepared rows
without allocation. This final check protects the exclusive prepare/commit/publish
interval and profile dependencies; it is not a durable whole-tile conflict key.
Successful publication consumes the movable token. Failures preserve live tiles
and caller outputs. No token stores native pointers.

Cost: O(selected fields + owners) preparation/capture, bounded owned staging
proportional to touched cells, and O(touched cells + owners) publication. No full
grid copy or NWN resource lookup. Native owner borrows are confined to each
contiguous owner's pass. No timing claim. Verify multiple fields per tile, byte
boundaries, independent unselected fields, stale source/grid/lifetime, atomic
failure, sortedness/budgets and moved-token consumption. This does not finalize
the public field schema, authorization, journal encoding or enable controls.

Native staging result: `AreaTileFields.hpp/.cpp` now implements capture,
preparation, owned candidate-row inspection and atomic publication. Storage tags
remain native-only; no codec or client route was added. Preparation resolves each
owner once and stages only touched cells. The final publication guard checks
every owner/row before writing any of them. Moving or successfully consuming a
token prevents subsequent publication from that token.

Evidence: `tmp/server-client-verification/terrain-native-fields/` contains seven
new native tests and 43 local terrain regressions passing with zero skips. Tests
cover byte storage boundaries, full int32 storage (without pretending profile
policy passed), independent fields and inverse edits, stale selected values,
unchanged outputs/prior tokens on failure, grid/tileset/lifetime fences, exact
16-owner and 16,384-field limits, and rejection in the last owner before any
earlier owner is written. Client/server/test builds, formatting, diff and the
129-command ledger checks pass. This is native CPU evidence only: profile batch
validation, opaque public bindings, field versions/grants, compact recovery,
received controls and graphical/Windows terrain acceptance remain open.

## Shared profile geometry validation — 2026-11-16

Tier 1 extraction: add `profiles/nwn1/area_tile_validation.*`, accepting one
borrowed Area and a batch of native `AreaTileFieldRow` before/after candidates.
One Area is the grid context, not a singular tile API. Validate exact owner,
sorted unique indices, shape, source values, tile IDs/transforms/void rows, then
current and candidate occupied door hooks using the extracted profile helper.
Return valid/invalid/stale/failed with context; mutate no tiles or doors. The
optional removed-door span serves the existing atomic local erase coordinator;
server terrain admission must pass empty until coupled deletion is designed.

Replace the client geometry validator with this shared path. Local before/after
rows are copied once into native candidates in the requested undo direction;
server-native prepared rows can be passed directly. Cost is a new bounded-by-input
local candidate copy; structural hook validation retains the existing full-grid
candidate copy and hook scans. Lighting-only changes still skip hooks. No timing
claim or performance optimization is made. Native storage ranges are separate
from profile geometry rules; palette-specific control domains remain in their
existing profile/control policy until compiled assignment descriptors are wired.

Preserve all local statuses and erase/inverse semantics. Verify direct native
staging -> profile rejection, canonical void/finite-height checks and occupied
hook behavior, plus the existing 43 local regression cases. No common-server
dependency on NWN and no new protocol or live write route is introduced.

Shared geometry validation result: the client now adapts its directed undo/redo
rows into `AreaTileFieldRow` and calls `nwn1::validate_area_tile_rows`; the former
client-only geometry/hook validator is removed. The profile validator reports
area, cell and source/target context and performs no mutation. Selected-field
native candidates can use the same validator without a client dependency.

All 52 CPU checks pass, zero skips, in
`tmp/server-client-verification/terrain-profile-validation/`: two direct profile
boundary cases, seven native field tests and 43 local terrain regressions.
The direct cases prove that representable native values can still fail profile
geometry policy, canonical void and finite-height checks remain enforced, and
occupied hooks reject geometry changes while allowing lighting and explicitly
coordinated door exclusions. Existing local paint/erase/inverse behavior passes.
Client/server/test builds, formatting, diff and command ledger checks pass;
the client is installed. This completes shared geometry-policy extraction only,
not public binding, profile-selected admission, durable replay or GUI terrain
authoring. Palette domains remain separate from this geometry validator.

## Cold public field binding — 2026-11-16

Tier 1: implement `server/tile_bindings.*` following TextBindings' cold declaration
and batch resolution pattern. Profile-provided `(schema, field)` names compile
to lexically sorted one-based IDs scoped by world, declaration generation,
service generation and Runtime propset generation. Native storage selectors stay
private in the compiled table; the public description contains names and resolved
integer domains only. This describes the existing native tile component, not an
arbitrary component registry or new terrain representation.

At most ten unique declarations/native destinations (the actual AreaTile fields),
1..256 UTF-8 bytes per name without NUL, <=16 KiB owned metadata. Default domains
are the native int32 or uint8 range; optional declared ranges must be nonempty
subsets. Reject duplicate names, duplicate native destinations, invalid selectors
and metadata/context errors atomically. Empty declarations explicitly expose no
fields. No NWN names, palette values or orientation counts enter this compiler.

Batch resolution preserves input order over <=16,384 `(Area handle, cell, field
ID)` requests, returning native targets only after all metadata checks pass.
It deliberately grants no scope and does not read live grids. Admission must
validate live ownership/grid identity and canonicalize resolved assignment rows
by native target before invoking native capture/preparation; public ID order is
not native storage order. Runtime/service replacement invalidates the table.

Cost: <=10-row startup sort plus copied bounded strings; each resolution performs
one table lookup per request and atomic temporary output staging. No VM hook runs
on resolution, no object lookup/hash table or profile callback. Tests use arbitrary
non-NWN schema names, reordered declarations, native defaults, invalid domains,
duplicate aliases, atomic failures and service-generation expiry. Public schema
transport, profile bootstrap declarations/validation dispatch, grants/versions and
durable operation layout remain separate integration work before edits are enabled.

Cold binding result: `tile_bindings.hpp/.cpp` now compiles bounded profile names
and native-domain restrictions into a private storage map and public descriptions.
Resolution preserves request order and publishes output only after all metadata
checks pass. It performs no object or grid lookup and grants no edit permission.
No NWN-specific names/domains are embedded in the compiler. Native storage tags
are not public IDs, and declarations default to the underlying storage range.

Evidence: `tmp/server-client-verification/terrain-bindings/` has four binding,
two profile and seven native tests passing (13 total, zero skips). The binding
cases cover non-NWN names, declaration reordering, int32/uint8 defaults, narrowed
domains, duplicate public/native destinations, invalid UTF-8/NUL/oversized names,
bad ranges, atomic output, missing live owners, explicit empty tables, field and
request budgets, and service replacement. The initial build exposed a nontrivial
string argument to ErrorContext; it now passes string views. Final client/server/
test builds, formatting, diff and the 129-command ledger pass. This verifies cold
metadata compilation/resolution, not schema transport, profile bootstrap dispatch
or a durable terrain edit. Those remain the next integration work.

## Selected-profile declaration bootstrap — 2026-11-16

Use the existing optional profile-hook mechanism: `tile_assignments()` returns
at most ten `core.replication.TileAssignment` value rows. Core defines native
storage selectors only; NWN names and static orientation/animation/light domains
are declared in `nwn1.terrain`. Default range means underlying storage, not a
second hardcoded int32 range on byte fields. No hook means an empty declaration.
Move the cold C++ declaration types to Smalls metadata so Runtime never depends
on server types. Preserve `TileBindings` as the server compiler/lookup table.

Runtime validates signature, row/string budgets and value types before publishing
owned declarations. Host startup feeds them into `register_view_information`;
compile propset/text/tile metadata together and replace none if any fails. All
three generations advance together. Existing direct registration callers default
to empty tile declarations. Malformed profile names/domains/native aliases fail
compilation before readiness. No permissions or geometry callbacks are inferred.

Cost: one bounded startup VM call and <=16 KiB copied declarations; no per-frame
hook execution. Verify default NWN domains, an alternate core-only profile, absent
hook, bad hook signature/results and atomic authority registration. Reuse existing
profile-fixture infrastructure. This stage adds no wire layout or write admission;
profile geometry dispatch and durable operations remain explicit next gates.

Bootstrap result: Runtime now reads the optional selected-profile hook into owned,
bounded declarations. NWN domains live in `nwn1.terrain`; an absent hook produces
an empty table. Host startup compiles propset, text and tile bindings together and
publishes none on failure. Core contains no NWN terrain domains. This does not
grant edits or connect the geometry validator to server admission.

Evidence: `tmp/server-client-verification/terrain-bootstrap/` contains 76 passing
headless tests with zero skips: three alternate/missing/malformed profile-hook
checks, five binding checks (including atomic authority registration), two NWN
geometry checks, seven native field checks, 58 subscription checks, and the
connected workbench move/undo/redo regression. Client/server and both test targets
built successfully with `-j2`. Graphical and Windows runtime behavior were not
tested in this slice. Schema transport, geometry dispatch, grants, field versions
and durable edit integration remain open; terrain writes remain disabled.

## Capture, commit and recovery integration contract — 2026-11-16

Tier 2 continuation, design only in this section. The preceding native and
bootstrap tests do not prove this integration exists.

### Patterns and constraints verified in source

- `workspace_intents.hpp` currently caps RNWQ/RNWC/RNWI frames at 64 KiB and
  eight messages per transform. RNWQ's newest version is 7; RNWI/RNWC use 6.
  Native `AreaTileFields.hpp` permits 16,384 fields and 16 owners. Those are
  different boundaries: the native limit is not a valid network stroke limit.
- `workspace_operations.hpp` has RNOP versions 1..6, a 4 MiB record cap and
  stable owner/descriptor tables. Durable rows contain no live handles, public
  binding IDs or slot versions. Reuse this journal and receipt/history machinery.
- `ViewArea` already supplies dimensions, tileset and authored tile values.
  It does not supply editing permission, slot versions or field declarations.
- `AreaTile::to_json/from_json` uses ten named scalar members. Checkpoints must
  patch those selected members in the original tile JSON, not call `to_json()`
  to replace a tile and discard unknown properties.

### Chosen assignment representation and budgets

Extend `ObjectAssignmentBatch` with a tile-family payload; do not introduce a
second authoring service, journal or per-widget command. Initially tile-family
requests contain no other assignment families. This is an explicit restriction:
painting cannot implicitly move/delete an obstructing door. Later coupled
operations need a separate atomicity design before this restriction changes.

The payload contains at most 16 grid descriptors and 2,048 selected field rows.
Each grid descriptor contains the live Area handle, positive width/height and
tileset resref. All descriptors must be used, unique by owner, and within the
existing view cell cap of 65,536. Each field row contains grid-table index u32,
cell index u32, public field ID u32, version u64 and expected/desired i32 values.
Rows are strictly ordered and unique by (grid index, cell, public field ID).
Public field order is not native selector order: resolve and sort native targets
once before native preparation. No native selector goes on the peer wire.

Cost on the Linux/Windows x86-64 owner thread: the fixed assignment row encoding
is 28 bytes, so 2,048 rows occupy 57,344 bytes before grid/header metadata. The
existing total 65,536-byte limit still applies, including receipt strings and
other headers; the row limit does not promise that every maximum-size combination
fits. Check encoded bytes before sending and before allocation when receiving.
An oversized gesture rejects visibly as one unit. No automatic splitting or
partial history entry. Native staging retains its separate 16,384-field budget.
This is a conservative initial transport bound, not a measured stroke-size claim.

Capture uses the same grid/field selections without versions/values and returns
equal expected/desired values plus current versions. Capture does not reserve a
slot. Admission separately checks authenticated root ownership, current binding
generation, descriptor equality, field domain, selected values and versions.
An absent counter means version 1; materialize counters only for changed fields,
bounded by the existing object-field ledger budget. Key counters by full Area
handle, cell and resolved native field within the bound metadata epoch. No-ops
neither advance versions nor add durable operations.

Grid shape/tileset are immutable for the first terrain slice. No resize, grid
replacement or tileset change command may be admitted in that slice. A service/
world replacement invalidates all live intents. Before topology authoring is
enabled, add a monotonic grid epoch to prevent a shape A -> B -> A transition
from making old cell indices appear current; comparing dimensions alone is not
an acceptable topology-version scheme. No speculative per-cell UUIDs are needed.

### Commit, inverse and replay

Prepare selected native fields -> validate all staged owner rows through the
selected profile -> build exact changed effects and inverses -> capture stable
operations -> commit the existing receipt/history/operation transaction ->
publish native rows and reserved version updates -> notify subscribed roots.
All fallible work, including profile hooks and allocation, precedes the durable
commit. Preserve the existing exclusive owner-thread prepare/commit/publish
interval; no yielding, callbacks or asynchronous native mutation in that interval.
Unexpected publication failure after durable commit fences further authoring
and requires recovery, never a successful acknowledgement of divergent state.

RNOP tile operations use the existing durable Area root target (catalog path,
no cell UUID), a grid descriptor, a record-local descriptor for each used field
(canonical schema/name plus resolved native storage meaning/domain), and
cell/before/after rows. Verify descriptors against the selected profile on replay;
never reinterpret old public IDs under a new declaration order. Journal the exact
selected field effects, not complete tile rows. Replay and checkpoint validate
dimensions/tileset and patch only those fields; unrelated cells, placed objects,
UUIDs and unknown JSON properties must survive byte-equivalent parsed values.

Compensation swaps selected expected/desired values and uses the current guarded
slot versions through the existing personal history coordinator. An unrelated
field edit in the same tile must not invalidate undo. Re-run geometry policy on
the inverse: a subsequently placed door can make old terrain undo inadmissible
even when the selected field has not changed. Report that policy conflict without
modifying either the grid or history position.

Reserve RNWI/RNWC v7, RNWQ v8 and RNOP v7 for this extension, subject to confirming
they are still unused immediately before implementation. Append counted tile
tables after the previous sections; require those sections to be empty for this
initial tile-only path. Frames/records with no tile payload keep their existing
version and exact encoding, including receipt identity. Reject unknown versions,
duplicate/unused tables, invalid domains, overflow and trailing bytes atomically.

### Implementation map and remaining boundary decisions

1. `object_assignments.*` and `object_history.*`: selected tile capture, bounded
   versions, prepared token integration, changed effects and compensation.
   Reuse `PreparedAreaTileFields`; do not duplicate native reads/writes.
2. `workspace_intents.*` and wire helpers: the bounded append-only layouts above,
   malformed-input tests and unchanged legacy encoding/receipt fixtures.
3. `workspace_operations.*` / `workspace_checkpoints.*`: descriptor binding,
   exact source-preserving tile patches, crash recovery and inverse tests.
4. `workspace_authoring.*`: actual peer grants, profile validation, compact commit
   and root notifications. Tests must traverse the production host path.
5. Existing client terrain controls and BrowserAuthoring: capture/submit/preview
   reconciliation using received grids; no authoritative local Area or local undo.

Two boundaries remain to design before enabling this path: selected-profile
geometry dispatch, and toolset-only publication of the compiled tile descriptors
and brush inputs. Neither may be implemented by guessing policy from names.
Gameplay area views must not acquire mandatory editor metadata. Missing support
keeps terrain controls unavailable with an explanation.

### Done criteria and simplification check

Prove two peers can edit independent fields of one tile and undo independently;
overlap, invalid geometry, missing policy and stale grids reject atomically.
Kill/restart between journal commit and checkpoint, then compare the entire CAF
with expected selected-field patches. Check exactly-at/over row and byte caps,
late-row rejection, occupied-hook inverse rejection, retries and disconnects.
Rendered brush/selection/camera continuity and measured gesture-to-display cost
remain separate acceptance requirements; CPU codecs alone cannot prove them.

Simplification: one existing transaction/history path, bounded field rows instead
of per-widget protocols, no full-grid serialization on commit, no per-cell IDs,
no automatic stroke splitting, no topology editing in this first slice. Native
handles are necessary at Area ownership/lifetime boundaries; inner loops use
indices and sorted contiguous rows. Profile hook cost and geometry full-grid
copy cost remain unmeasured and must be recorded on real strokes before claiming
interactive latency. No runtime behavior is changed by this design section.

## Selected-profile validation dispatch implementation — 2026-11-16

Tier 1 prerequisite to admission. Reuse Runtime's compiled optional profile hooks
(`runtime.cpp` display-hook binding) and rooted typed arrays (`profile_displays.cpp`).
Add `validate_tile_rows(owners: array!(object), cells: array!(int),
before: array!(int), after: array!(int)): string`. Empty string accepts; a bounded
UTF-8 diagnostic rejects. Missing hook rejects, unlike absent declaration hooks.
Before/after contain ten native integer storage values per row in AreaTileField
order. These are a trusted in-process profile ABI, never public binding IDs or a
wire message. No native pointers or mutable native references escape.

Input: sorted unique (Area handle, cell) rows, <=16,384 rows / <=16 owners, from
prepared native staging. Validate live native grid shape/source equality before
calling policy; reject malformed/stale input without invoking the hook. Profile
code is trusted and must not mutate authored state; the admission coordinator's
exclusive interval and publication recheck remain required. An empty batch is a
no-op. Hook failure, incorrect signature, invalid result or >16 KiB diagnostic
rejects. Never treat a thrown/failed hook as acceptance.

Modify `runtime.hpp/.cpp` for the cached hook/signature and public batch entry,
`profile_displays.cpp` for bounded packing/execution, and
`tests/server_profile_displays.cpp` for alternate-profile acceptance/rejection,
missing/incorrect hooks, stale/duplicate rows and zero writes. One call and four
rooted contiguous arrays per batch; packed input is 92 bytes/row before VM
container overhead (8-byte owner, 4-byte cell, twenty i32 values). No hot-path
schema lookup tables or new callback registry. This is a correctness contract,
not a latency claim. NWN forwarding to the extracted native validator and server
admission are subsequent integration; tests of this dispatcher do not enable
terrain editing. Simplification removes policy-name dispatch and per-row VM calls.

Dispatcher result: the cached selected-profile hook and rooted bounded value
columns are implemented. Native source/grid checks precede policy execution;
missing policy and VM failures reject with context. No NWN policy is selected by
this entry point, and no authoring route calls it yet.

Evidence: `tmp/server-client-verification/terrain-dispatch/` records eight terrain
profile tests and 58 subscription tests passing, zero skips. Cases include custom
profile rejection, all ten before/after columns across cells, source staleness,
duplicate/out-of-range cells, 16-owner acceptance/17-owner rejection, row-budget
rejection, missing hooks, bootstrap signature failure and a runtime bounds fault
inside the hook. Native tiles remain unchanged. The workspace-targets binary
and its runtime/server dependencies build with `-j2`; the installed client was
not replaced for this incomplete integration. NWN forwarding, actual admission,
durable replay and graphical behavior remain unverified and unimplemented here.

## NWN validation adapter — 2026-11-16

Tier 1: expose `nwn1.terrain_native.validate_rows` as an explicitly imported native
module, registered alongside the runtime's built-in modules. Registration makes
one compiled function available; it does not select policy based on Config,
schema strings or Area names. `nwn1.terrain` imports and forwards to it, and
`nwn1.profile.validate_tile_rows` forwards to terrain. Other profiles keep their
own hooks or reject through the missing-hook path.

Reuse `profiles/nwn1/area_tile_validation.*`, Runtime native module bindings and
typed arrays. Add `profiles/nwn1/terrain_native.hpp/.cpp` for bounded unpacking:
four typed arrays, <=16,384 rows / <=16 owners, ten before/after integers per row;
sorted unique owner/cell keys, byte values 0..255, nonnegative cell indices.
Reject before narrowing or indexing, with row/owner/cell context. Partition sorted
rows by owner and call the existing validator once per Area, with no door-removal
exclusions. An empty result accepts; nonempty diagnostic rejects. No writes.

Modify runtime registration, library CMake, NWN terrain/profile scripts and direct
profile tests. Cost: one bounded contiguous candidate-row copy in the adapter,
plus existing geometry/hook validation; no new owner lookup per cell, no second
validation algorithm, no full-grid copy for lighting-only edits. Native pointers
are borrowed only during the synchronous owner partition call. Verify selected
NWN acceptance/rejection, occupied hooks, multiple Areas and malformed direct
script calls; rerun alternate-profile tests to prove registration does not force
NWN policy onto them. No latency claim or editing acceptance follows from this.

Adapter result: `nwn1.terrain_native` is explicitly imported by `nwn1.terrain`,
and the NWN profile forwards its validation hook to that module. The adapter
checks column shapes, indices, native byte ranges and sorted unique owner/cell
keys before invoking the shared validator once per Area. Direct calls cannot
pass door-removal exclusions. Diagnostics retain owner/cell and field/value
context. Other selected profiles continue to use their own policy hooks.

Evidence: `tmp/server-client-verification/terrain-nwn-dispatch/` records 127 tests
passing with zero skips: five NWN geometry/adapter tests, eight profile-hook
tests, seven native field tests, five binding tests, 43 existing local terrain
tests, 58 subscription tests and the connected workbench move/undo/redo test.
The selected NWN hook rejects invalid orientation and occupied-hook geometry,
accepts lighting without publishing it, and validates multiple Areas atomically
as a read-only check. Direct script calls reject negative/overflowing bytes,
negative cells, bad column lengths and unavailable owners. Alternate-profile
column tests still accept their own non-NWN domains. Client/server/test builds,
format checks, diff checks and the 129-command ledger pass. No GUI or Windows
runtime check was performed. Terrain authoring admission, operations/recovery,
metadata publication and client controls remain open.

Installation check: installed both `build/tools/client` and `build/tools/server`
with the repository prefix. Installing only the client subdirectory does not
install its server dependency; that had left an older `bin/rollnw-server` beside
new scripts. Both installed executables now have the same ELF build IDs as their
verified build outputs. Use both subdirectory installs (or the complete root
install) when updating this coupled client/server/script build.

## Server capture and shared counter partition — 2026-11-16

Tier 1 implementation step in the admission design. First add authorized capture
to the existing native-field counter table, before allowing any tile writes.
`TileSlotVersion` keys are native (Area handle, cell, field); the private tile
partition shares `ObjectFieldVersions`' 100,000-slot limit, rebind and dead-owner
pruning. No second version service or journal. Existing object preparation must
include tile slots in its capacity calculation even before tile publication is
connected.

Input: current TileBindings and ObjectFieldVersions, <=4096 sorted unique exact
host grants, <=16 sorted unique grid descriptors (Area, dimensions, tileset),
and <=2048 sorted unique public field targets. Every grid is used, each request
has an explicit grant, all cells fit the stated grid, and the grid matches live
storage. Grants precede native reads. Output owns grids and equal before/after
assignment values with the current slot version (1 for unretained slots).
Failure preserves the entire output; capture changes no counters/native data.

Reuse `resolve_tile_fields` and `capture_area_tile_fields`: resolve metadata in
public order, sort bounded indices into native order once, capture native values,
then restore public order. This is necessary because lexical public IDs and native
storage selectors have different orders. Binary-search sorted grants/counters;
no hash map, per-cell identity or complete-grid copy. Cost is bounded O(n log n)
index sorting plus selected-cell reads and owned batch copies on the owner thread.
No measured latency claim. Handles are retained only as lifetime-checked IDs;
native pointers are borrowed during grid checks.

Modify `tile_bindings.hpp`, `object_assignments.hpp/.cpp`, add
`tile_assignments.hpp/.cpp` and focused tests. Verify non-native public order,
missing grants before live reads, stale grid identity, atomic output, duplicate
and unused selectors, limits and no-op counter behavior. These helpers will be
called by the existing WorkspaceCaptureQuery path after wire integration; no
new endpoint or UI is enabled by this step.

Admission follow-up discovered while inspecting failure handling: the current
profile validator returns a boolean/diagnostic, while durable rejection receipts
must distinguish policy rejection from VM/resource/allocation unavailability.
Before commit integration, add a typed outcome at that boundary; never classify
it by diagnostic text or persist an internal execution failure as a user reject.

Capture result: `tile_assignments.*` now validates exact grants and grid identity,
resolves/sorts native targets and restores public request order with equal values
and retained versions. `ObjectFieldVersions` has a tile partition with atomic
trusted seeding, generation rebind and dead-owner pruning. Existing mixed object
preparation counts that partition against the same total slot budget. Capture
does not materialize counters or mutate native data. No wire route calls it yet.

Error propagation review also found calls that passed both a mutating helper and
its error string to `require_with_context` in one expression. Those calls now
sequence helper completion before constructing the diagnostic view in tile
resolution/capture and NWN hook snapshot validation. This avoids unspecified
argument evaluation order dropping or invalidating failure context.

Evidence: `tmp/server-client-verification/terrain-capture/` records 202 passing
headless tests, zero skips: four capture/counter tests, five binding tests, five
NWN validation tests, 43 local terrain tests, 48 existing object-assignment tests,
38 history tests, 58 subscription tests and one connected workbench regression.
The new tests exercise reversed public/native ordering, retained/default versions,
grant checks before reads of destroyed owners, stale dimensions/tileset, duplicate
and unused selectors, exact 2,048-field capacity and overflow, empty capture,
invalid/duplicate/out-of-grid/oversized cold counter seeds, atomic output and
dead-owner pruning. A missing-binding test checks preserved diagnostic context.
Client/server and both test binaries build with `-j2`; formatting, diff and the
129-command ledger pass. No GUI or Windows check was run. Typed policy failures,
write preparation/publication, wire integration, compact operations and UI remain
open. This is capture infrastructure, not completed terrain authoring.

## Typed profile validation outcomes — 2026-11-16

Tier 1: replace the provisional string-only result before exposing writes.
Reuse native Smalls struct registration (`core.item.EquipmentChange`) and Runtime
field reflection. `core.replication.Validation` has status int and diagnostic
string. Statuses are accepted=0, rejected=1, conflict=2, unavailable=3. Accepted
requires an empty diagnostic; other statuses require a nonempty UTF-8 diagnostic
<=16 KiB without NUL. Unknown statuses/malformed results, missing hooks and VM
faults are unavailable, never durable policy rejection. Native source/lifetime
changes are conflict. No diagnostic-text classification.

Runtime retains the bool/error entry point with an optional typed outcome output;
every return initializes it. The NWN adapter maps its existing enum explicitly:
valid -> accepted, invalid -> rejected, stale -> conflict, failed -> unavailable.
Malformed adapter columns and exceptions are internal unavailability. No stale
or failed adapter call can accidentally return accepted. Nonempty batches use
the same four rooted arrays and one VM call; one small result object replaces
the old result string. Its diagnostic uses the existing managed string. No
latency claim or new network/journal version is involved.

Modify Runtime/stdlib registration, core.replication and NWN forwarding scripts,
the native adapter and hook tests. Add core native registration for this flat
result type; it carries no profile policy. The old string-returning signature
fails bootstrap rather than adding a legacy fallback. Install executables and
scripts together after verification. Verify each status, malformed outcomes,
legacy signature rejection, missing hooks, native stale sources and VM faults;
rerun capture/history/connected regressions. This resolves the receipt-classification
design issue above but does not itself add a durable commit route.

Validation result construction now roots the diagnostic across native struct
allocation. The shared NWN validator classifies missing/invalid tilesets and
hook-snapshot construction failures as unavailable; occupied hooks and invalid
desired geometry remain policy rejections. This reuses the existing batch and
root-scope machinery without adding a network message or new resource owner.

Evidence: `tmp/server-client-verification/terrain-validation-outcomes/` records
240 passing headless checks with zero skips: 9 profile bootstrap/outcome tests,
6 NWN adapter tests, 43 local terrain tests, 4 tile capture tests, 5 tile binding
tests, 48 object assignment tests, 38 history tests, 28 compact operation tests,
58 subscription tests and one actual-host connected workbench test. Coverage
includes all four outcomes, identical diagnostics across distinct statuses,
malformed status/diagnostic pairs, oversized diagnostics, VM faults, legacy
signature rejection, missing resources and retained diagnostics after forced GC.
The GC check verifies tracing/retention, not an injected emergency collection
between the two native allocations. Build passed with `-j2`. No graphical or
Windows acceptance is claimed. Terrain write preparation, durable commit/recovery,
wire admission and normal controls remain open.

## Prepared tile assignment partition — 2026-11-16

Tier 1 implementation step within the existing Tier 2 authoring design. Reuse
`capture_tile_assignments`, `PreparedAreaTileFields`, typed profile validation and
the shared `ObjectFieldVersions` partition. Input is sorted exact granted field
assignments (<=2048) across <=16 immutable grid descriptors; output owns changed
public effects, candidate native rows and reserved counter changes. Values are
int32 with compiled profile bounds; bad shape/domain/grants reject, stale source
or versions conflict, exhausted counters report capacity, internal/resource
failures report unavailable. Failed preparation preserves the previous token and
logical counter contents. No-op fields retain their versions and emit no effects.

The Linux/Windows CPU owner thread performs bounded index sorting and binary
counter lookups; prepared arrays scale with the request, not the 100000-slot
ledger. Inserting counters requires an in-place backward merge of the sorted
ledger at publication. No latency claim is made. Native object handles are
required generation-checked engine identities; no native pointers are retained.
The token borrows only Runtime/ledger identities during the existing exclusive
prepare/commit/publish interval, with no scripts, GC, configuration changes or
other writers permitted after preparation. Native source/counter guards are
rechecked before writes. Allocation and policy stay before commit; publication
uses reserved capacity and noexcept effect moves.

Implement in `tile_assignments.*` with friend access to the existing counter
partition. This is a preparation component for `PreparedObjectAssignments`, not
a new network endpoint or independent durable coordinator. Simplification:
reuse capture and native publication rather than another storage mutator, retain
only changed effects, and do not copy the full version ledger. Verify atomic
multi-field publication, no-op counters, stale values/versions, grant and profile
failures, invalid output replacement, move/discard and native publication guards.
Durable integration and controls remain gated on subsequent work.

Implemented `PreparedTileAssignments` with selected-field value/version guards,
compiled domain checks, native staging, typed profile policy and reserved shared
counter publication. Effects include only changed fields and their used grids.
No-op fields do not materialize or increment counters. Counter updates use stored
indices and inserted rows merge backwards into reserved storage; the entire
ledger is not copied. Capture now exposes typed admission failures, keeping bad
host metadata/internal failures separate from malformed requests and stale grids.
Native staging explicitly reports allocation failure as unavailable.

Evidence: `tmp/server-client-verification/terrain-prepared/` contains 255 passing
headless checks, zero skips: 12 tile assignment tests, 7 native tile tests, 5 tile
binding tests, 6 NWN policy tests, 9 selected-profile tests, 43 local terrain
tests, 48 existing object assignment tests, 38 history tests, 28 operation tests,
58 subscription tests and one actual-host connected workbench regression. New
coverage includes atomic publication, failed replacement retaining a prior token,
move/consumption, no-ops, typed policy/resource failures, native publication
guards, version exhaustion, disjoint same-tile fields, changed-and-reverted stale
versions, exact 2048-field bounds, and the full 100000 shared-counter budget.
The allocation-failure catch was reviewed, not fault-injected. Build passes with
`-j2`; graphical and Windows checks were not run.

This token is not yet called by production workspace admission. Next integrate
it into the existing object assignment/effect/history coordinator, followed by
stable compact operations, recovery/checkpoint handling and wire/normal controls.
No standalone terrain commit route or client-side authority was introduced.

## Shared coordinator and personal history integration — 2026-11-16

Tier 2 continuation: integrate the bounded tile partition into existing
ObjectAssignmentBatch/Effects and PreparedObjectAssignments/ObjectHistory. Tile
payloads are exclusive of all other mutation families initially. Empty primitive
metadata still carries the common world/schema epoch. Tile bindings and exact
host grants are explicit inputs; absence rejects terrain writes. Preparation
runs the profile before the exclusive durable interval; publication moves owned
effects and updates reserved counters without another native writer.

History retains one version guard and sorted index per changed tile field,
accounts grid/effect/guard storage against existing byte budgets, and includes
Area owners in expiry. Compensation reverses selected values and reuses normal
admission/profile checks. Existing same-stream guard rebasing applies by exact
(owner, cell, field); other streams cannot inherit that rebase. This adds bounded
contiguous partitions, not full-grid snapshots or another history implementation.
No latency claim is made; Linux/Windows CPU work scales with selected fields and
retained history rows. Runtime/ledger borrows retain the established exclusive
owner-thread contract; metadata accesses use indices.

Remove the header dependency cycle by forward-declaring ObjectFieldVersions in
tile_assignments.hpp and including tile_assignments.hpp from object_assignments.
Add metadata-only checked forward/inverse packing for tile effects. Wire intent,
capture reply and durable history/operation paths must fail closed on tile data
until their formats are implemented: never silently omit the new partition.
Verify two-stream disjoint edits and personal undo/redo, same-stream rebasing,
overlap/revocation/policy failure with unchanged history, no-op receipts, mixed
batch rejection and legacy encoder rejection. This still does not enable client
terrain controls or claim durable recovery acceptance.

Implemented the tile-only partition in `PreparedObjectAssignments` and
`ObjectHistory`, including changed effects, retained per-field guards, history
byte accounting, Area lifetime dependencies, same-stream rebasing and normal
profile-validated compensation. Tile effects move into the shared coordinator;
publication does not copy them or introduce a second counter writer. Primitive
validation rejects stray values even when its field list is empty. Existing
wire intent/capture and durable history encoders explicitly reject tile payloads
until their formats are added. Durable operation capture likewise rejects tile
effects without explicit tile bindings. Existing non-tile formats are unchanged.

Evidence: `tmp/server-client-verification/terrain-history/` records 310 passing
headless tests; `terrain-history-packing/` records 19 passing terrain tests after
test-only additions. Together these cover 312 distinct tests, zero skips. The
new shared-history checks demonstrate disjoint streams editing one tile and
undoing/redoing independently, same-stream field guard rebasing, no cross-stream
rebasing after change-and-revert, revoked-grant and occupied-door-hook inverse
rejection without history changes, no-op receipts, mixed-family rejection,
metadata-only inverse guards, malformed effect packing, encoder rejection without
output loss, and final native publication failure preserving history/receipts.
Existing assignments, history, wire/history adapters, operations, subscriptions,
local terrain and an actual-host connected inventory edit regression pass.
Builds use `-j2`; no graphical or Windows acceptance is claimed.

Next: add RNOP stable tile descriptors/selected before-after rows and native JSON
recovery/checkpoint patches, then durable history state/inverse envelopes. RNHS
and RNHI currently end at v6; reserve v7 for appended tile guard columns, while
retaining exact non-tile encodings. Production terrain admission remains gated
until those records can be captured, committed and recovered, and the bounded
wire route and normal controls are implemented.

## Durable terrain operations — 2026-11-16

Tier 2 continuation. RNOP currently ends at v6. Add v7 with the prior counted
sections (empty for tiles), then <=10 field descriptors, <=16 grids and <=2048
selected field rows. Descriptor = canonical schema/name, native storage selector
and inclusive int32 domain. Grid = durable owner-table index, dimensions and
logical tileset resref. Row = grid/cell/descriptor u32 indices plus expected and
desired i32. Rows are sorted/unique by record-local indices; every table row must
be used. Owners must be Area roots with nil UUIDs. Reject unsupported selectors,
domains, duplicate names/storage, unused tables, out-of-grid cells, unchanged
values, mixed families, malformed/trailing bytes and existing budget overflows.
Existing RNOP 1..6 bytes remain unchanged. Native handles/public field IDs and
per-cell UUIDs never enter this record.

Capture resolves selected native descriptors and existing path identities before
publication. Trusted recovery resolves roots under the exact journal path set,
compares recorded descriptors with current profile declarations (including native
storage/domain), sorts current public targets and supplies current counter guards
without replacing recorded before-values. It then uses PreparedObjectAssignments
and normal profile validation. No new persistence backend or recovery mutator.
On Linux/Windows CPUs the record has 20 bytes per selected field plus bounded
metadata, under existing 4 MiB per-record/32 MiB batch limits; sorting and lookup
scale with selected rows and at most ten descriptors. No latency claim is made.
All transformed outputs are staged and published only on success.

Implement workspace_operations data/capture/recovery and view_protocol_operations
codec. Until source-preserving CAF tile patches are implemented, checkpoint
staging must explicitly reject tile records, never mark an omitted tile edit
flushed. RNHS/RNHI and production authoring remain gated. Verify byte roundtrips,
malformed/cap boundaries, metadata reordering, mismatched native storage/domain,
stale grids/values, changed ObjectHandles after root replacement and preservation
of unrelated native fields. GUI and actual crash/disk acceptance follow complete
checkpoint/host integration, not this codec step.

RNOP v7 tile-only encoding, capture and trusted native replay are implemented.
The codec retains native selector meaning alongside canonical profile names and
domains, validates fully used tables and ordered rows, and preserves older
encodings. Capture uses existing root/path identity; replay resolves current
handles and public IDs, keeps recorded expected values and reuses the shared
assignment/profile validator. Checkpoint staging explicitly refuses terrain
until source-preserving tile patches are supported, so it cannot silently omit
a recorded edit. The format's fixed ten native selectors have a compile-time
change guard; owner/grid index checks use their respective declared limits.

Evidence: `tmp/server-client-verification/terrain-durable/` records 343 passing
headless checks, zero skips. The final bounds adjustment was followed by 51
passing terrain/operation checks in `terrain-durable-final/`. Coverage includes
v7 roundtrip, every truncated prefix, trailing bytes, unsupported versions/flags,
invalid/unused/duplicate tables, domain/native destination validation, exact
2048-row encoding and over-limit decode counts, root ObjectHandle replacement,
public field-ID shifts under a new schema generation, mismatched descriptor
names/storage/domains, changed grid/value rejection and preservation of an
unrelated native animation field. The existing operation/history/wire adapters,
assignments, subscriptions, local terrain, 41 checkpoint checks and an actual-host
connected editing regression also pass. Build uses `-j2`; formatting/diff and
command-ledger checks are required before installation. No graphical, Windows,
actual terrain crash recovery or on-disk tile checkpoint acceptance is claimed.

Next implement source-preserving CAF tile patches and RNHS/RNHI tile guards,
then pass tile bindings through the production durable coordinator/recovery path.
Current host calls still omit those explicit bindings and terrain writes remain
unavailable until durable and network/client gates pass.

## Source-preserving CAF tile checkpoints — 2026-11-16

Tier 1 step in the Tier 2 terrain pipeline. Native CAF samples use a root `tiles`
array plus `width`, `height`, `tileset`; AreaTile::to_json writes ten integer
members. Reuse WorkspaceCheckpointSources and its staged leaf replacements.
Input is validated RNOP v7 (<=2048 unique native targets / <=16 grids), clean
source DOMs and current native roots. Output owns scalar replacements and exact
resulting document reservations; no source/native/file writes occur in prepare.
Check source and native grid identity and each selected source expected value.
Native values must equal expected for precommit staging or desired for recovery
overlay. Reject missing/noninteger/overflowing source members and grid changes.
No default tile reconstruction and no loss of unknown properties are allowed.

Use a fixed mapping from native AreaTileField to the existing CAF storage member,
not profile field names or policy. Existing protocol JSON number helpers accept
unsigned values only, so a local checked int32 reader rejects narrowing/wrapping.
The current State::field searches prior replacements; validated tile-only targets
are already unique. Factor its append operation and use it directly for tiles,
removing that quadratic lookup. Cost on Linux/Windows CPUs: bounded index sort
for native capture, per-leaf map lookup/copy and linear staging; document encoding
stays on the existing cold checkpoint path. No latency claim. Existing stable DOM
map-node borrows are required by allocation-free publication; generation checks
and the exclusive owner-thread interval retain their current lifetime contract.

Verify prepare/discard, native-then-source publication and post-native recovery
overlay; compare complete parsed CAFs with unknown tile/root data and unrelated
objects preserved. Exercise all native tile members, multiple selected fields,
late malformed/stale rows, integer overflow, grid changes and final token guards.
Keep production admission gated on durable history/host integration.

Implementation/evidence: selected CAF tile members now stage through the existing
checkpoint leaf-swap machinery. Native and source grid/value checks run before
publication; checked int32 conversion rejects malformed and overflowing JSON.
Unknown source members and unselected cells survive. No whole-tile reconstruction,
new persistence layer or profile-name policy was introduced.

`tmp/server-client-verification/terrain-checkpoint-patches/` records 94 passing
headless checks (25 terrain, 40 checkpoint, one module checkpoint, 28 operation
checks), zero skips. `terrain-checkpoint-members/` adds a passing all-ten-member
mapping/unselected-cell comparison (26 terrain checks rerun). The complete CAF
comparison covers normal shared native publication followed by source publication
and post-native recovery overlay; malformed/stale source cases include missing
members, noninteger/boolean values, signed/unsigned overflow, grid dimensions,
tileset and tile-count changes. Builds use `-j2`; formatting, diff and the 129-command
ledger pass. No graphical, Windows or actual-host terrain crash acceptance is
claimed. Multi-area tile checkpoint batches, retained-token failure and final
publication guards still need terrain-specific regression coverage before this
step's verification gate is complete. RNHS/RNHI and production host/wire/UI tile
admission remain the next integration work; do not enable terrain writes yet.

Checkpoint verification completion: `terrain-checkpoint-guards-fixed/` passes
28 terrain tests, including two-document atomic staging/publication, a late native
conflict, retained prepared output after a rejected batch, wrong-source and stale
publication rejection, consumed-token rejection, and failed recovery overlay
fencing. The first multi-area fixture run correctly rejected duplicate catalog
IDs; the corrected fixture gives each document its own ID. Combined with the
previous checkpoint suites, 97 distinct checks pass. Graphical/host acceptance
remains separate.

## Tile history envelopes — 2026-11-16

Tier 1 bounded extension within terrain's Tier 2 pipeline. Existing RNHS/RNHI
encoders store live-lifetime history metadata plus a self-contained RNOP inverse;
there is no decoder that authorizes restartable undo. Add v7 only for tile entries:
RNHS appends tile count at offset 96 (100-byte header); RNHI at offset 44 (48-byte
header). Tile guards/before versions follow placement columns in original effect
order, matching existing nonprimitive history columns. RNOP remains self-contained
and independently ordered. Retain v1..v6 bytes exactly. Input: prepared tile-only
history, <=2048 changed fields, <=16 grids and explicit compiled TileBindings;
output: owned existing WorkspaceHistoryChanges, bounded by current row/aggregate
quotas. Reject absent/stale bindings, mismatched columns or invalid versions;
preserve caller output on failure. Native counters and personal undo stay owned
by ObjectHistory, not these stored envelopes.

Reuse existing metadata/inverse encoders and rebase offsets; extend the tile
partition rather than add another history service. Cost: linear version-column
encoding and existing bounded RNOP capture on the CPU; no new retained state or
latency claim. Metadata retirement needs no live tile binding. Verify header
counts, before/after columns, inverse RNOP, same-stream rebase, retirement and old
format regression tests. Production host/wire admission stays gated separately.

RNHS/RNHI v7 implementation is complete for explicit tile-bound preparation.
Tile guards and before versions extend the existing bounded columns; tile
compensation rebases patch the corresponding stored guard offset. Retirement
encodes the current tile metadata without needing a live binding. Absent tile
bindings still reject tile preparation; all existing non-tile calls keep their
old behavior. This does not restore undo stacks after restart.

`tmp/server-client-verification/terrain-history-envelopes/` records 145 passing
headless checks, zero skips: 29 terrain, 50 history/wire adapters, 38 shared
history and 28 operations. The new test verifies v7 headers/counts, exact version
columns, embedded RNOP roundtrip, two sequential tile commits, compensation,
same-stream prior-entry rebase and exact retirement metadata. Old envelope
fixtures pass unchanged. `-j2` build, clang-format, diff and 129-command ledger
checks pass. Production coordinator/recovery binding integration, network/client
controls and actual-host terrain recovery remain open; no graphical/Windows
acceptance is inferred.

## Production tile replay binding — 2026-11-16

Tier 1 integration. tools/server/main.cpp already compiles profile tile declarations
into ViewAuthority before recovery. The startup replay loop calls the common
operation preparer without those bindings, so v7 tile records currently reject.
Pass the existing authority binding; no allocation, new service, wire permission
or new storage state is introduced. Input remains bounded committed RNOP records
and native source baselines; output is recovered native rows and the existing
source-preserving checkpoint before readiness. Profile rejection/stale expected
values fail startup and retain the accepted tail and original source. Replay is
cold, serial startup work; no performance claim. Test a synthetic non-NWN profile
with two durable tile records, real child-server startup and clean second restart,
and late stale-value/profile-policy failure. This is replay acceptance, not proof
that network tile authoring or crash-during-edit is wired.

Production recovery now passes ViewAuthority's already-compiled tile binding to
prepare_workspace_operations. `terrain-startup-replay-fixed/` records nine passing
actual-child-server headless checks, zero skips (three tile and six existing typed
startup cases). The synthetic profile declares `startup_replay_test.Terrain.elevation`
and its own validation hook; no NWN schema names are needed. Two accepted tile
operations replay and checkpoint before readiness, the complete parsed CAF equals
the expected file including unknown area/item fields, the module source remains
unchanged, and a second clean boot preserves the same bytes and receipts. A late
source conflict and profile rejection both retain the original source, committed
tail, dirty reservations and receipts without advertising readiness. The first
conflict assertion used the wrong diagnostic substring; the corrected run passes.

This test seeds an accepted journal directly. It proves real startup recovery,
not network tile admission or a crash during an interactive terrain edit. Next:
RNWI/RNWC tile batches and RNWQ tile captures, explicit peer grants, production
history preparation and change notifications, then client controls and sparse
render/minimap updates. Build `-j2`, clang-format, diff and 129-command ledger
checks pass; no GUI/GPU process was launched. Existing unrelated transport-test
compiler warnings remain. The rebuilt server is installed under bin.

## Tile assignment wire batches — 2026-11-16

Tier 1 codec step within terrain Tier 2. Extend existing RNWI/RNWC to v7 only
for tile batches; preserve v1..v6 and compensation bytes. Input is <=2048 sorted
unique public (owner, cell, field) rows with expected/desired int32 and u64 field
version, <=16 sorted fully-used immutable grid identities. Tile-only family,
matching propset world/schema epoch; no native storage selector or profile-name
policy on wire. Common case is a bounded brush gesture. Empty tile payloads must
have no tile epochs/grids. Reject malformed handles, grids >65536 cells, duplicate
or unused grids, invalid indices/versions, mixed families and changed capture
baselines, preserving batch outputs. Current type/native domain policy remains
in admission, not the codec.

Encoding: existing preceding family counts (zero), then grid count u32, rows
(owner u64,width i32,height i32,sized canonical tileset), then field count u32 and
(grid index u32,cell u32,field u32,version u64,expected i32,desired i32). Epochs are
in the existing message header, not duplicated. 28 bytes/field allows 2048 rows
within 64 KiB including headers and grids; repeated owner u64 per field would not.
Use existing bounded reader/writer and receipt hashing. Cost: linear row pass plus
bounded grid lookup (<=16), flat staging buffers; no new retained state or latency
claim. RNWQ selectors and production grant plumbing follow. Verify exact cap,
roundtrip, malformed/truncated frames, unchanged outputs, denied capture values,
and existing adapters. No network write permission follows from codec support.

RNWI/RNWC v7 tile batch encoding/decoding is implemented. Tile epochs inherit
existing message headers, grid references reduce each field row to 28 bytes,
and old formats/compensation encoding remain unchanged. Validation rejects mixed
families, unused/duplicate/out-of-order grids/fields, invalid versions/cells,
malformed names, metadata-only empty tile batches and changed/denied capture
baselines. Names retain the engine Resref maximum (4096), not an NWN length cap;
long names can reduce how many rows fit the unchanged 64 KiB peer frame budget.
Canonical receipt identity keeps its existing separate 4 MiB cap.

Evidence: `terrain-wire-batches/` records 147 passing headless checks, zero skips
(31 terrain, 50 adapters, 28 operations, 38 history). `terrain-wire-final/` reruns
31 terrain checks after adding explicit bad grid index, over-limit decoded row
count, unsupported version and trailing-byte tests. Roundtrips cover changed
negative int32 values and ready baselines; every truncated intent prefix rejects
without changing output. An exact 2048-field batch fits the frame with the fixture's
short tileset name. Invalid encode input and denied capture payloads preserve
output. Build `-j2`, formatting/diff and 129-command audit pass. No performance,
graphical, Windows or connected terrain-edit acceptance is claimed.

Next add RNWQ v8 tile selectors/grid identities and production capture/admission
grants, forwarding explicit tile bindings to shared history and collecting tile
owners for durable source adoption/notifications. Client controls and sparse tile
render/minimap updates follow. Wire support alone does not enable host tile writes.

## Tile capture selectors — 2026-11-16

Tier 1 codec extension. RNWQ v8 contains <=16 immutable grid identities and
1..2048 sorted public TileFieldTargets, tile-only, no values or versions. Reuse
RNWI's grid layout and encode selectors as (grid index u32,cell u32,field u32).
Prior family counts are zero; v1..v7 query bytes remain unchanged. Shared metadata
validation checks owner shape, fully-used sorted grids/targets, cell bounds and
canonical bounded resource names. Bad frames reject atomically before native
reads; parsing grants nothing. Keep transport tile captures explicitly unavailable
until exact host grants/native capture are wired. Output is owned query metadata
under the existing <=64 KiB message cap. Cost is linear rows plus bounded lookup
among <=16 grids; reuse grid reader/writer and target validator, with no new
runtime storage or performance claim. Test exact cap, roundtrip, duplicate/unused
metadata, every truncated prefix and bad indices/counts/version/trailing bytes,
plus existing wire/history regressions. Client editing remains gated.

RNWQ v8 grid/selector codec is implemented. Grid read/write and target validation
are shared with RNWI/RNWC; no temporary assignment/value arrays are constructed
for query validation. Tile queries presently receive an explicit unavailable
transport response pending exact host capture grants, rather than dropping their
selectors into an empty legacy capture. That temporary gate is not connected
terrain acceptance.

`terrain-query-codec/` records 148 passing headless checks, zero skips: 32 terrain,
50 adapters, 28 operations, 38 history. New coverage includes query roundtrip,
every truncated prefix, bad grid index, over-limit count, unsupported version,
trailing bytes, duplicate/unused grids and fields, incomplete metadata, mixed
selectors, out-of-range cells and exact 2048-selector encoding. Failed batch
transforms preserve their prior outputs. Existing v1..v7 query and v1..v7
assignment/reply tests remain green. Build `-j2`, formatting/diff and the
129-command audit pass. No GUI/GPU process was launched. Rebuilt client/server
are installed. Next complete host capture/admission/grant plumbing and remove
the temporary unavailable gate with connected acceptance tests; controls and
sparse tile/minimap presentation remain afterward.

## Production tile coordinator — 2026-11-16

Tier 1 integration within terrain Tier 2. Reuse WorkspaceAuthoring's existing
exclusive prepare/SQLite-accept/publish interval and coalesced checkpoints.
Input: explicit sorted TileFieldTarget grants, <=2048 field requests/edits and
<=16 grid identities, current authority/profile bindings and stream. Output:
granted baselines or durable receipt/history/native rows/source leaf updates;
changed area roots participate in source adoption/retention/revision publication.
No new transaction service or callbacks. Capture rejects mixed families; shared
tile preparation checks grants before native reads and validates grid/version/
value/profile policy. Failure before acceptance leaves native/files unchanged;
postacceptance publication failure retains the existing recovery fence.

Cost: existing bounded tile transform plus linear changed-owner collection,
existing compact journal and leaf staging. No whole-file serialization in the
edit path. Current area invalidation uses normal root revisions/resync; sparse
tile/render/minimap updates remain a separate required gate. Add optional trailing
capture spans and grant field to preserve existing call sites. No peer authorization
is implied: transport tile routing remains unavailable until its grant integration.
Verify composed coordinator commit, unchanged file before checkpoint, retry,
undo/redo, profile rejection/no grant, snapshot revision and source-preserving
checkpoint. Use synthetic profile fields; no NWN-name policy in common code.

Peer integration continuation: append owned exact tile grants to WorkspacePeerFields.
Capture checks authenticated stream/dependencies/epoch and each tile owner scope
before native lookup; local toolset capture installs only its requested fields.
Explicit host grant registration validates <=2048 sorted targets against derived
current grids through the same native capture. Admission rechecks scope, passes
tile grants, and rebuilds compensation grants from the selected same-stream entry
under current scope. Revocation clears tile grants with the other families.
No public field ID is a capability. Test two connected peers: ungranted capture
denial, granted baseline, commit/retry, inverse, revocation, and source checkpoint.
This enables the existing local toolset scope policy for tiles, but UI controls
remain unwired. No remote-role or trust-policy redesign is included.

Production coordinator and peer routing are implemented. Explicit tile grants
flow through capture, commit and compensation; changed area owners use existing
source adoption, compact durability, leaf staging and revision publication. Tile
queries no longer hit the temporary unavailable gate. Peer grants are owned,
bounded and validated through native capture; local toolset scope is rechecked
for capture/assignment and same-stream compensation. Transport denies ungranted
capture and revocation prevents subsequent compensation. Sparse presentation and
client editing controls remain open.

Evidence: `terrain-coordinator/` initially passed the composed tile transaction
and checkpoint scheduler suites. `terrain-peer-admission/` records 58 passing
headless checks, zero skips: 28 authoring, 13 peer, two connected checkpoint,
four spawn, two inventory and nine actual-host startup tests. New coordinator
coverage checks unchanged native file before checkpoint, commit/retry, native
root revision, undo/redo, source-preserving final checkpoint, missing capture
grant and profile rejection. The two-peer transport test checks exact tile grant,
ungranted peer denial, captured values/versions, commit/retry, revocation blocking
capture and undo, restored grant allowing undo, and exact checkpoint restoration.
Build `-j2`, formatting/diff and 129-command audit pass. No graphical or Windows
acceptance is claimed. The peer test uses explicit host grants; end-to-end local
area-subscription scope/refresh and actual-host crash-during-tile-edit still need
acceptance alongside metadata/UI integration.

## Real client tile correlation and crash acceptance — 2026-11-16

Tier 1 acceptance/integration step. BrowserAuthoring currently correlates all
other capture families but omits tile grid/target rows; its changed-assignment
predicate also omits tiles, losing client undo metadata. Add exact grid/target
batch comparisons and tile before/after comparison using existing failure/history
paths. Input is the requested immutable grid and <=2048 public targets; mismatched
ready replies fail the authoring session without exposing captured values. Cost
is linear comparisons over received rows, no new state or native reads.

Before enabling controls, drive BrowserConnection/BrowserViews/BrowserAuthoring
against a test-owned real server using the synthetic tile profile: install area,
capture and commit under actual local toolset scope, verify client history, kill
the server while CAF is still unchanged, restart and compare the entire recovered
file/view, then edit and clean shutdown. Reuse existing child lifecycle/cache/test
fixtures. This pays the crash gate already required above and can expose missing
real-client plumbing; it is not graphical brush acceptance. Metadata/brush inputs
still need a completed design before controls are enabled.

Verification: `terrain-client-recovery/` passes 55 headless tests (10 actual-host
startup/recovery, 45 client authoring), zero skips. The initial run exposed an
incomplete synthetic profile display contract; completing its missing hooks
allows the ordinary area capability check to pass without changing production
admission. Unexpected marker/sound/creature rows fail the fixture explicitly.
The real client installs an area subscription, captures and commits a tile under
local toolset scope, retains a client history entry, and survives forced server
termination while the original CAF is still unchanged. Restart recovers the exact
expected CAF and received tile; a second commit survives clean shutdown and a
third boot. Full JSON comparisons preserve unrelated fields and Module bytes.
Malformed capture grid/target replies fail without exposing captured values.
This proves the crash gate for the exercised height field, not brush controls,
sparse refresh, graphical acceptance or Windows behavior.

Client build and both client/server installs completed. Changed C++ files pass
clang-format, `git diff --check` passes, and the audit retains all 129 static
command IDs. No GUI/GPU process was launched for this verification.

## Received tile field metadata — 2026-11-16

Tier 1 extension of the existing area snapshot. The production TileBindings
already owns sorted canonical schema/field names and integer domains; the client
currently receives only tile values. Publish those descriptions on toolset area
snapshots with the binding generation. Array position + 1 is the public field ID;
snapshot context supplies world. No native selector, NWN name policy, grant or
authoritative local Area crosses this boundary. Local explicit profile declarations
will map canonical identities to existing controls in the next integration step.

Input: current compiled bindings (0..10 fields, each name 1..256 UTF-8 bytes without
NUL, inclusive int32 domain), and an admitted toolset area subscription. Output:
owned immutable metadata on that subscription, discarded with its snapshot. The
common gameplay path and profiles with no tile declarations retain RNWV area v1
exactly. Nonempty metadata uses area v2 and flag 2, appending generation u64,
field count u32, then schema/field sized strings and min/max i32 per row. Existing
overlay flag 1 remains independent. Reject empty flagged metadata, zero generation,
duplicate/unsorted names, invalid domains, unknown flags/versions and oversized
names/counts before publication. Metadata is not authority; capture/commit retain
their current peer-scope and version checks.

Cost on Linux/Windows CPU: one <=10-row copy per toolset area baseline; at most
5,292 wire bytes (12 + 10 * (16 + 512)). Linear validation, no per-frame VM call,
no new registry or request state. Reuse the existing snapshot transfer budget and
atomic batch codec. This removes a separate discovery protocol and keeps optional
editor data out of ordinary gameplay snapshots. No measured latency claim.

Done: malformed/boundary codec tests preserve outputs, v1 bytes remain unchanged,
and the actual-host client receives the declared field and generation before
capturing/committing using its public ID. This is metadata delivery, not completed
brush mapping or graphical terrain acceptance.

Implemented: toolset area capture copies current compiled descriptors into the
optional v2 snapshot section; gameplay capture and empty declarations omit it.
The codec validates count/order/domain/name bounds and retains atomic output
publication. `terrain-received-metadata/` passes 31 headless checks (21 area/view
protocol and 10 actual-host startup/recovery), zero skips. New coverage includes
exactly ten 256-byte schema/field names (5,292 appended bytes), every truncated
prefix, invalid generation/count/order/domain/NUL/length, wrong version/flags,
trailing bytes, and unchanged v1 bytes after removing metadata. The real-client
recovery test verifies the received declaration/domain and uses its generation
for authoring. No per-frame performance or graphical acceptance claim is made.
Client executable rebuild and client/server installs completed; formatting,
diff checks and the 129-command audit pass. No GUI/GPU launch was performed.

## Queued received tile gestures — 2026-11-16

Tier 1. Existing light/brush input still requires local Area liveness and mutation
epochs. Before replacing that input boundary, reuse BrowserAuthoring's queued
capture/compare/submit transform for tile gestures. Input is owned grid identity
plus <=2048 sorted public targets with displayed expected and requested desired
int32 values, and the existing local publication lease. Output is an ordinary
tile WorkspaceIntent using fresh server versions, only if every captured target,
grid and expected value matches. A changed server value or denied capture rejects
the entire gesture with a diagnostic. Stale UI/disconnect drops unsent gestures;
ambiguous submitted intents retain existing reconnect handling. Undo waits while
a gesture is queued. No new journal, transport or local-authority path.

Common case is a selection within one received area; retain the wire's <=16-grid
batch contract instead of special-casing it. Work is linear in selected fields
and owns only those rows/grids during capture; no full Area clone, per-tile object,
VM execution or disk write. Existing query validation rejects invalid shape/order
and bounds. The caller must validate the publication lease on each advance, as
other gesture families do. Done: outgoing capture/intent inspection, changed
baseline/denial/stale UI/disconnect tests, and actual-host recovery through the
queued gesture. Control mapping and graphical input remain subsequent work.

Implemented queued tile gestures in BrowserAuthoring, including preparing notice,
undo/redo exclusion and disconnect cancellation. `terrain-queued-gestures/`
passes 57 headless checks (47 client authoring, 10 actual-host startup/recovery),
zero skips. Coverage checks fresh versions, multi-cell submission, a late changed
baseline rejecting the whole gesture, denied capture, stale UI, disconnect,
malformed grid/duplicate/out-of-range/empty targets and retaining the identity of
an ambiguously submitted intent. The real-host recovery case now commits through
this queue rather than constructing the intent directly. Formatting/diff and
129-command audit pass. The installed GUI is not changed by this step; native
control gates remain intact. Before wiring controls, integrate their mutual
exclusion checks and advance the queue against the actual displayed-area lease.

## Displayed-area gesture lifetime — 2026-11-16

Tier 1. Reuse BrowserAreaSelection for the single active terrain control surface.
Its session directory, world/catalog/service generation, scene generation,
subscription cut and resource path must still match the installed viewer. The
queued gesture must name that Area and its received grid; its publication is the
scene generation. Begin the authoring session from received tile metadata, never
a literal generation. A stale lease/grid/epoch drops only the unsent gesture;
submitted intents retain reconciliation. Release the lease on cancellation or
submission. Existing other-widget admission checks must also exclude tile drafts.
This singleton lifecycle does not change the batch-shaped tile capture/commit
contract. Cost is existing lease checks plus <=2048 target/domain checks per
advance; no native object lookup, allocation of replicas or new identity system.
Verify against the CPU installed-scene fixture with independent lifetime changes,
and build the real client frame integration. Actual click/palette input remains
unwired until received-row builders and preview reconciliation are implemented.

Implemented in the ordinary client frame: the queued tile path advances against
the installed Area lease, starts authoring from received world/schema generation,
and drops stale grid/field/domain/epoch selections without native object access.
Failed authoring also drops the draft. Area release clears unsent tile rows and
their lease; already submitted intents are retained. Property/inventory/spatial
input guards now exclude tile drafts, and automatic text capture does not overtake
them. Metadata bounds are checked before traversing the selected rows.

`terrain-displayed-lease/` passes 103 CPU checks (56 area presentation/lifecycle,
47 client authoring), zero skips. The new installed-scene case checks valid
capture, metadata-driven session startup, and independent stale lease/context,
catalog/service/scene/session-directory/resource/path/grid/field/domain/authoring
epoch/failure cases while native object count is unchanged. Client build and both
installs pass, as do formatting/diff and the 129-command audit. These are CPU
lifecycle checks, not a claim that actual palette/viewport tile input is enabled.
Next: map profile declarations to the existing controls, replace their native
selection/row-builder dependencies with received-grid inputs, then preserve
previews through commit and implement sparse tile/minimap refresh.

## Received-row assignment adapter — 2026-11-16

Tier 1. Reuse AreaTileEditBatch (sorted indexed before/after rows), the received
AreaViewSnapshot and explicit selected-profile TileFieldDefinition declarations.
Match canonical schema/field identity to server public IDs; native storage
selectors come only from the local profile declaration, never name heuristics or
wire data. Produce BrowserTileEdit for the existing queued capture path. Missing
or incompatible mappings reject changed fields, not silently discard them.

Inputs borrow validated received metadata/grid (<=65536 cells, <=10 fields),
<=10 profile declarations and 1..2048 sorted unique edited rows. Check each before
row against its received cell; check changed scalar values against received and
local declared domains. Output owns one grid identity and <=2048 changed fields
in public-target order, with the displayed scene publication. Reject duplicates,
bad selectors/grids/rows/bounds and oversized gestures atomically; all-no-op rows
produce an empty owned draft for the caller to discard. No native lookup/mutation,
local undo, full-grid copy or VM call. On Linux/Windows CPU the transform costs
at most 100 declaration comparisons plus ten scalar comparisons per selected row;
memory scales with changed fields. No performance claim without measurements.

Keep this in the client core next to BrowserAuthoring; it is a concrete adapter
for existing controls, not a new editor or protocol. Verify shuffled public IDs,
partial/foreign declarations, mixed supported/unsupported changes, bounds,
late-row failure, exact field cap and unchanged source/output on failure.

Implemented `browser_tile_edits.*` in client core. Explicit declarations map to
received IDs independently of native storage order; only changed fields enter the
queued batch. The existing controls' before/after rows are compared against the
received cells, with no native object lookup. Failures preserve the previous
output; no-op success yields empty rows and does not manufacture a mutation.

Evidence: `terrain-row-adapter/` passes 49 client-authoring checks;
`terrain-row-adapter-host/` passes 10 actual-host startup/recovery checks. The
real-client recovery case now builds the draft from the received row through this
adapter before capture/commit. Its initial failed run exposed misuse of server
sequence zero as a client presentation generation; the transport fixture now
supplies its own explicit presentation counter. The rendered-scene lease remains
covered separately by `terrain-displayed-lease/`. No claim of actual palette input
or graphical preview acceptance. Formatting/diff checks and the 129-command audit
pass. Next is received-grid palette/selection/brush input integration; this adapter
does not make the remaining native-object control paths safe to enable.

## Borrowed grid palette and selection — 2026-11-16

Tier 1. Existing palette construction reads Area only for its handle, tileset
pointer and resref. Placed-group selection reads only dimensions, immutable tile
rows and SET groups; it does not require an ObjectManager identity. Introduce a
flat borrowed grid input for that existing algorithm, and a direct tileset/name
palette overload. Native handle entry points become wrappers. One palette and one
pointer selection are genuine singleton UI state; their outputs remain indexed
arrays. No per-cell object or duplicate fitting algorithm.

The borrowed span and SET pointer live only for the call. The single SET resource
pointer avoids copying immutable topology; cell access remains indexed. Accept
positive dimensions whose product fits the indexed grid and equals the span;
reject missing SET, invalid source index and incomplete/ambiguous groups with
empty output. Palette loading retains existing resource precedence and visible
thumbnail behavior, no authored-document fetch. Work/allocation are the existing
palette traversal and group search; borrowing adds no full-grid copy. No speed
claim. Verify equal outputs against native fixtures and successful use after
destroying the native Area, plus bad borrowed grids and group failures. These
overloads prepare received data consumption; they do not authorize edits.

Implemented borrowed palette and grid-selection overloads; native entry points
delegate to them. Shared group helpers now consume the flat grid source, including
native eraser/group-fitting callers. Dimensions use the same positive int16 bounds
as received area snapshots, keeping signed cell arithmetic in range.
`terrain-borrowed-grid/` passes all 45 local terrain/hook checks, zero skips.
New tests compare native/borrowed palettes and placed-group selections, destroy
the native Area, then repeat successfully with unchanged object count. Invalid
borrowed shape/index/missing SET and incomplete groups clear selection; empty
palette names reject. Existing brush, eraser, light, palette and thumbnail checks
remain green. Client/test build, client/server installs, formatting/diff and the
129-command audit pass. No GUI/GPU check was run. Visible palette/pointer wiring,
borrowed brush builders and committed preview/sparse refresh remain outstanding.

## Received Tiles panel wiring — 2026-11-16

Tier 1. Existing palette rendering/filtering and selection/light markup read only
grid rows and SET metadata. Share those functions using AreaTileGridSource, with
native entry wrappers resolving their own Area once. Add borrowed tileset name
to the source so palette regeneration uses the same resource identity. Server
composition must provide only a current installed area snapshot matching active
tab, session, catalog, service and displayed source cut; missing/stale data gives
an unavailable panel, never a native lookup of a remote handle. Resource generation
continues to invalidate thumbnails/palette state. Palette clicks are presentation
only and take explicit current-source proof on the received path. Existing native
callers retain their liveness check. Paint/light mutation gates remain closed.

Cost: current-context checks plus existing visible-row rendering/filtering; SET
lookup uses the installed registry, no full-grid copy or network-backed lookup.
The borrowed source lives for one UI call. Verify native widget regressions and
borrowed panel rendering/navigation with no native Area; build actual application
entry points. Graphical acceptance and pointer painting are separate gates.

Implemented server Tiles-tab composition and the shared borrowed-grid panel
path. Palette search, folder navigation, selection labels and light markup reuse
the original rendering functions. Native palette-click callers retain liveness
checks; received callers supply current installed-source proof. Paint/light writes
remain gated. The application checks active tab and session/catalog/service/source
cut before borrowing the view. Missing data displays a waiting panel and cannot
fall back to resolving a remote handle in ObjectManager.

Inspection found TilesetRegistry caches solely by name, so the received panel owns
one decoded SET instead of reusing potentially stale registry entries across
connections. It decodes only when Tiles is requested, keys the cache by name and
resource generation, and releases it with the area. This adds one SET's cold
metadata per open tile editor; ordinary browsing does not pay the decode. The
existing decoder and mounted-resource precedence are reused; no network wait or
automatic download is introduced by synchronous lookup.

`terrain-received-panel/` passes 48 headless checks: three rendered widget/query
tests and 45 terrain/hook regressions. The new widget test renders selection/light
information and navigates the palette after destroying the native Area; stale
source proof and the native-only call reject that remote handle. Application and
test builds, client/server installs, formatting/diff and the 129-command audit pass.
Actual-host graphical Tiles-tab acceptance is not yet verified. Next work is
received viewport tile selection and a real painting gesture with preview,
commit, undo and refresh; borrowed brush fitting and sparse tile updates remain.

## Received viewport selection — 2026-11-16

Tier 1. Patterns: area_tile_interaction.cpp already supplies the batch logical
height-plane picker; area_tile_brush.cpp supplies borrowed group selection;
client_application_editor.cpp validates the current received grid. Reuse those
paths rather than construct native Areas. Input is one pointer ray over a flat
received tile grid and immutable decoded SET; output is owned selected indices
for the existing panel. Rays vary per click; grid/SET remain stable until a
publication/resource change. Actual pointer distributions are unmeasured; the
ordinary case is one ray. Reject malformed grids, nonfinite rays and stale source
context, without changing authority. The existing picker costs O(cells * rays)
on the client CPU with linear cell reads and a size-one event wrapper; no new
grid copy, native allocation or network request. Borrowed spans last one call.

Implementation: add borrowed batch/single-ray overloads in area_tile_interaction,
delegate the native picker, and route server selection from the browser camera
through that picker and borrowed group expansion into the normal Tiles panel.
The event wrapper is singular because one viewport has one pointer event.
Selection is presentation, not edit admission. Keep paint gates unchanged.
Verify native/borrowed equality, use after native destruction, invalid shape/rays,
and actual application compilation. Graphical selection outlines and complete
paint/commit/undo remain subsequent integration work, not claimed by this check.
Plan B on missing/stale source is a visible unavailable selection diagnostic.

Implemented the borrowed batch picker and routed server Shift-click through the
browser viewer camera and current received grid. Native picking delegates to the
same transform. Selected tile/group indices populate the existing panel; clearing
server selection no longer calls native preview teardown. Paint admission remains
unchanged. No native Area is created or looked up by this server selection path.

Verification: actual client/test build passes; `terrain-received-selection/`
passes 46 terrain/hook plus three panel tests (49 total, zero skips). The new
test compares native/batch picks, destroys the native Area and repeats, then
checks malformed grid shape and missing SET rejection. Zero-length rays and
out-of-grid misses are included. Format, diff and 129-command ledger checks pass.
Client installed. No graphical/GPU/Windows test was run. Application routing is
compiled but not yet exercised by an automated pointer-to-panel integration test;
selection outlines and paint/preview/commit/undo integration remain open.

## Received selection outlines — 2026-11-16

Tier 1. The existing viewport overlay already emits joined cell borders, anchor
highlight and height-plane fill from tile rows/SET; only its initial native lookup
prevents received use. Add a borrowed-grid overload through renderer forwarding
layers and share the original overlay generation. Native callers resolve once.
Received calls use only outline mode; model replacement still requires the native
preview lease and is explicitly rejected for external scenes. Common input is
one selected cell/group, stable between clicks; rows are bounded by the grid and
invalid indices/heights reject before publication. Cost stays linear in selected
rows with reused viewport vertex/index buffers on the client CPU, no full-grid
copy. Reuse removes a second overlay implementation. These event APIs operate on
row batches with one singleton viewport. Clear on selection cancellation; use
existing scene teardown on release. Verify compilation and existing headless
terrain/scene checks; GPU appearance remains unverified. This does not complete
brush gestures or sparse tile refresh.

Implemented borrowed-grid preview forwarding and shared viewport overlay
generation. Server Shift-click now submits selected cell/group rows to the same
joined-border/anchor renderer; clearing or missing a new selection clears the
overlay. External scenes reject model replacement through this native preview
path. Native callers retain their object lookup wrapper and original overlay
algorithm. Client/test build and install pass. `terrain-received-outlines/` passes
49 existing terrain/panel regressions, zero skips; format/diff and command ledger
checks pass. These tests cover the picker/panel and native terrain transforms,
not GPU outline appearance or automated full-shell pointer routing. Both remain
unverified. Next work remains borrowed brush builders and actual server painting,
preview/commit/undo and sparse refresh.

## Borrowed brush fitting — 2026-11-16

Tier 1. Existing brush fitting reads dimensions, tile rows and decoded SET only;
structural erasure separately reads doors. Move the fitting helpers to the existing
borrowed grid contract and add batch overloads for paint, variation and height.
Native APIs resolve their Area once and delegate. No native Area construction,
separate fitting algorithm or server policy is introduced. Inputs are unique
visited cell/corner indices plus brush/seed, output is an owned sorted before/after
row batch. Missing source/SET, bad topology, duplicates, invalid indices or brushes
reject with empty output; allocation failures retain existing diagnostics. Common
case is a valid gesture; its actual size distribution is unmeasured. Existing
linear grid/topology scratch allocation and SET matching costs remain on client
CPU; no claimed speed improvement. Borrowed data lives for the call, and native
door lifecycle remains outside this transform. Verify identical seeded native and
borrowed output after native destruction, failures and existing brush regressions.
This is required to construct real received-grid gestures, not edit authority;
the subsequent public-field adapter and server admission still validate commits.

Implemented shared borrowed fitting helpers and native forwarding entry points
for paint (terrain/crosser/group/eraser), variation and height. Door removal and
structural void edits remain on their existing explicit native paths. The
borrowed path never accesses ObjectManager. `terrain-borrowed-brushes/` passes
47 terrain/hook and three panel regressions (50 total, zero skips). Added seeded
native/borrowed equality after native destruction for paint/height/variation,
plus duplicate-cell, malformed-grid and missing-SET rejection. Actual client/test
build and client install, format/diff and command audit pass. No speed or GPU
acceptance claim: shell gesture collection, queued submission and committed
preview/sparse refresh are still outstanding.

## Received tile variation gesture — 2026-11-16

Tier 1. Connect existing Shift-right-click to borrowed variation fitting and the
existing queued tile edits. Input is one logical picked cell from a current
displayed scene; output is one bounded public-field batch plus its scene lease.
Reuse current snapshot validation, selected-profile tile declarations, the row
adapter and frame capture/compare/submit path. Declarations are read only on the
gesture (at most ten); no per-frame VM work or protocol addition. Reject stale
views, concurrent edits, missing profile metadata and unsupported fields visibly.
The server remains admission authority; no optimistic native object writes.
Cost is existing grid/SET fitting plus a bounded declaration scan and owned edit
rows on the client CPU. Gesture frequency is user-driven and unmeasured. One
pointer event is a singleton feeding the batch path. Verify actual client build,
borrowed fitting/adapter/queued-edit regressions; graphical gesture acceptance and
smooth sparse refresh remain open. Native path remains unchanged.

Implemented the server Shift-right-click variation route. It borrows the current
grid, captures a displayed-area lease, computes compatible variation rows, reads
the selected profile's explicit declarations and queues the mapped public-field
batch. The existing frame path performs fresh capture/comparison and submission.
Concurrent pending/draft operations reject visibly; stale/unsupported input never
falls back to local authoring. Build and install pass. `terrain-variation-gesture/`
passes 99 regressions (47 terrain, three panel, 49 adapter/authoring), zero skips.
Format/diff and audit pass. These are component regressions and compiled shell
wiring, not graphical pointer-to-server acceptance. Tile commits still use the
existing resync behavior; sparse tile refresh and retained commit previews remain
open. Freehand brush collection/submission is not enabled by this variation route.

## Received freehand strokes — 2026-11-16

Tier 1 within the terrain milestone. Reuse AreaTileStrokeState, indexed line
collection, corner/crosser targeting, borrowed fitting, public-field adaptation
and the existing queued commit path. One pointer stream owns one stroke; it stores
visited indices and a displayed-source lease, never native objects. Begin captures
the lease; movement validates it and adds unique targets; release builds and
queues one bounded edit; cancellation drops unsent rows. Reject source/resource
replacement, viewport changes and overlapping edits. Void/deleting door gestures
remain unavailable until their coupled lifecycle operation exists. Cost is the
existing per-grid visited mask and fitting scratch on the client CPU; preview
updates occur only when targets change. No performance claim. Initially show
existing cell outlines during the stroke; full model replacement and retained
commit previews are still required before terrain graphical acceptance. Verify
shared target/brush tests and queue regressions plus actual composition build.

Implemented server stroke begin/move/release and cancellation using the existing
stroke buffers, line collection and borrowed fitting. Terrain/group/crosser/height
and non-destructive eraser requests queue through the public-field adapter on
release; void remains rejected. Occupied-door policy remains server validation,
never implicit client deletion. Corner/crosser batch pickers now share borrowed
grid overloads; native wrappers delegate. Stroke movement checks the original
displayed scene lease and resource generation; viewport replacement cancels.
The frame retains the lease while collecting, then advances the queued edit after
release. Escape/right-click and area release cancel mouse capture and drop the
draft. Submission rejects competing pending edits. Allocation/fitting exceptions
cancel with a visible diagnostic.

Actual application/test builds and install pass. `terrain-freehand-wiring/`
passes 99 component regressions (47 terrain, three panel, 49 authoring), zero
skips. The borrowed picker test now compares corner/crosser targets after native
Area destruction. Formatting/diff and ledger checks pass. Pointer-to-commit shell
behavior has compiled integration only, not an automated graphical test. Current
stroke preview is selected-cell outlines, not replacement tile models; commit
still resyncs rather than applying sparse tile changes. Those preview/refresh and
graphical acceptance gates remain required, along with light/void/door lifecycle
coverage. No throughput/latency improvement is claimed.

## Received tile model previews — 2026-11-16

Tier 1 extension of the existing preview transform. Its only native reads are
area dimensions, tile count and decoded SET; model suppression/replacement and
restoration already operate on scene rows. Add an explicit borrowed preview
source (area identity, dimensions, SET pointer), with native wrappers resolving
once. Count comes from installed scene tile rows. External scenes must match
source identity and shape, and use an explicit source; the native entry retains
its external-scene rejection. Keep scene-owned preview lease and existing asset
cache; no native objects or protocol change. Cold per-stroke model loads use
mounted resources, never synchronous network lookups. Cost is existing selected
model preparation and scene-row updates; no speed claim. Validate sorted indices,
SET IDs/rotations and shape before publication. Cancel restores original rows.
Verify CPU scene replacement/restore without native Area ownership and existing
terrain/queue regressions. GPU appearance and retention through authoritative
commit remain separate acceptance gates.

Implemented explicit borrowed preview source and shared model preparation,
suppression and restore. Native entry rejects external identities; explicit
source checks owner, exact dimensions, installed row count and SET validity.
Received strokes now request replacement-model ghosts and retain the original
authored rows. Cancel restores them before clearing overlays. Viewport leases
are guarded by scene generation so a replacement scene cannot receive stale
model indices. Missing preview assets produce a panel diagnostic, not a network
lookup inside the renderer.

`terrain-model-previews/` passes 51 CPU checks: the new received-scene model test,
47 terrain/hook and three panel regressions, zero skips. The test verifies model
addition/restoration, unchanged authored tiles and native object count, rejection
of native entry for external identities, and rejection of an equal-count but
different grid shape. Client/test builds, install, format/diff and audit pass.
No GPU/Windows appearance acceptance. Retaining previews through accepted commit,
sparse committed refresh, and async acquisition for module-owned preview models
not already mounted remain open. Current synchronous preview only uses available
local/mounted assets; it does not download the whole module.

## Released tile preview retention — 2026-11-16

Tier 1. Existing object drags retain previews until authoritative presentation,
while tile release restores immediately. Retain the existing viewport lease after
successful queueing, with one cold UI record for scene/resource generations and
capture/request correlation. The frame keeps it while its own draft/capture is
pending or its exact submitted request is committed but not displayed; reject,
failed capture, disconnect, resource change or scene replacement clears it.
Do not infer success from an older unrelated committed outcome. No protocol or
server persistence change. Cost is constant per-frame comparisons plus one copy
of the bounded request identity at submission; no grid/model copy or new network
request. Preview state is presentation only; clearing it never retracts submitted
edits. Test queued/captured/submitted/committed/rejected and unrelated-outcome
cases, compile shell handoff, and retain graphical acceptance as unverified.

Implemented released preview retention. Successful queueing ends mouse capture
without restoring models. A bounded preview record follows the gesture's capture
ID and exact submitted request (store/stream/sequence/digest); older committed
outcomes cannot keep a failed capture visible. The frame clears on terminal
failure/disconnect, resource/scene replacement, or unrelated request. Same-area
resync retains the released preview on the old scene while replacement loads;
active strokes still cancel. Pointer departure no longer clears released models.
Escape/closing clears only presentation after submission, not durable authority.

`terrain-preview-retention/` passes 102 component checks (51 authoring, one CPU
model preview/restore, 47 terrain/hook, three panel), zero skips. New tests cover
capture-to-pending-to-committed correlation, rejection, disconnect, wrong request,
and stale committed outcomes after capture failure. Application/test builds,
install, formatting/diff and audit pass. Full-shell graphical handoff remains
unverified; sparse committed tile refresh is still required rather than counting
the retained full-scene replacement as completion of that requirement.

## Sparse committed tile updates — design, 2026-11-16

Tier 2. Observed: RNWV kind 16 spatial deltas use exact baseline/publication cuts;
ViewRoot retains eight spatial cuts, RNVI v17 opts in and client area_updates
stages before applied acknowledgment. Tile assignments permit at most 2048 changed
fields, hence at most 2048 changed cells. Current tile edits force root resync.
The original installed grid is row-major, <=65536 cells, with 19-byte tile rows.
Ordinary gesture sizes/rates are not measured; do not claim latency gains.

Chosen transform and implementation sequence:
1. RNWV v1 kind 17 carries ViewContext (32 bytes), baseline:u64, area:u64,
   count:u32 and sorted unique {index:u32, tile:19 bytes} rows, 1..2048 rows,
   <=47156 bytes. Use the existing tile encoding. No paths, native selectors,
   authored object graphs or new identity allocator. Decoder rejects bad framing,
   IDs/orientations, count/index limits, duplicate/order violations and trailing
   bytes. Preflight validates all batches against installed exact world,
   subscription, baseline, owner and grid shape before any mutation; apply changes
   only indexed tile rows and context. SET interpretation stays with the renderer.
2. Extend explicit interest-version negotiation for combined area update support;
   older spatial-only consumers never receive tile payloads. Reuse the ordered
   root cut history and one pending transfer per interest. Do not create independent
   spatial/tile sequence chains that can skip each other's cuts. Mixed unsupported
   edits and grid topology changes break continuity and request full resync.
3. Prepare sorted complete changed-cell rows from admitted effects before durable
   acceptance; reserve all retained storage then. Publication after WAL acceptance
   moves prepared cuts without allocation. Retain <=8 cuts/root; overflow forces
   resync. Data cost <=8 * 2048 tile rows/root plus vector/header storage when full,
   proportional to changed cells rather than complete object graphs. Cold metadata
   remains off per-frame traversal. Fixed-grid edits only; no resize/tileset change.
4. Route tile payloads through bounded transfer queues and the existing area update
   staging. Consumer obtains needed mounted/async acquired assets before scene
   publication; reject stale cuts, unavailable assets or failed scene preparation
   without partially installing a snapshot. Update models, tile lights, picking,
   bounds and dependent rendering caches for affected cells; restore local preview
   immediately before installing the authoritative rows. Acknowledge only after
   scene + snapshot agree. Preserve camera and object selection.
5. Invalidate derived area thumbnail data for the committed source generation.
   Verify server commit/undo/redo and two peers on the same subscription, bounded
   interleaved spatial/tile cuts, lag/overflow/resync, malformed packets, client
   atomic application, scene model/light/picking updates and actual-host durability.
   Graphical Linux and Windows checks stay distinct from CPU acceptance.

Contracts: producer owns prepared row vectors until committed root history takes
ownership; transfer owns encoded bytes; client staging owns decoded rows until
scene/snapshot publication. Borrowed spans last only each batch call. Handles
identify root scope, cells use dense indices. Dominant work is O(changed cells)
serialization/application plus renderer asset preparation, on server/client CPUs;
model upload costs are hardware-dependent and unmeasured. Reuse removes parallel
transport, identity and full-snapshot publication machinery; fallback is existing
explicit resync, not silent dropped updates. Completion requires all five stages;
a standalone codec is only the first prerequisite.

## Sparse tile codec and bounded transfer evidence — 2026-11-16

Stages 1 and the transfer primitive from stage 4 are implemented. RNWV kind 17
encodes sorted complete changed-cell rows, with a 2048-row / 47156-byte cap.
Batch application preflights scope, exact baseline and installed grid shape for
all rows before changing any snapshot; unrelated assets and grid storage remain
unchanged. RNWT uses the existing compressed, pull-paced transfer state machine.
Its receiver publishes only a complete decoded payload with matching inner/outer
context. Tile deltas cannot open interests, and production does not emit them yet.
No parallel queues, identity mapping or resource lookup mechanism was introduced.

`terrain-tile-delta-transfer-final/` passes 60 codec/transfer/interest checks
(23 ViewProtocol and 37 transfer/interest tests), zero skips. Coverage includes
all truncated prefixes of a representative tile packet, invalid versions/flags,
counts/orientations, maximum-size round trips, multi-chunk receipt, duplicate
final parts, cancellation, expiry, stale transfer keys, mismatched inner context,
size caps and preservation of installed output on failure. The protocol target
build, touched-file formatting, diff check and 129-command ledger check pass.

This is not end-to-end terrain acceptance: versioned opt-in, interleaved retained
spatial/tile cuts, authoritative publication, scene/asset installation and derived
minimap invalidation remain open. No application installation or graphical check
was performed for this protocol increment. No latency improvement is claimed.

## Explicit tile-update negotiation — 2026-11-16

The stage-2 wire contract now uses RNVI v18 for tile-update controls and v19 for
Area subscriptions opting into both spatial and tile updates. Existing v1 Area
and v17 spatial-only messages keep their exact layout and meaning. Both new forms
retain the 54-byte common message: no new payload bytes or independent queues.
The in-memory Area declaration adds one boolean; tile opt-in requires spatial
opt-in. Tile controls require an existing subscription and Area scope, cannot
open subscriptions, and carry no opt-in flags themselves. Wrong versions, kinds,
scopes or flag combinations reject atomically. Server Area replies preserve both
negotiated capabilities; Area controls must match them. Spatial-update controls
clear both flags while the parent subscription retains its capability declaration.

This reuses the existing syntax/admission split and per-subscription state rather
than introducing bit masks or a parallel capability registry. Stable input is the
wire version; volatile input is each peer's interest lifecycle. Cost is constant
validation and two capability comparisons on Area controls, paid on the CPU owner
thread; no performance result is claimed. Discovery and production browser opens
still do not advertise/request v19 until retained mixed cuts and client scene
publication are implemented.

`terrain-tile-interest/` passes 120 Linux headless checks: 23 view codec, 39
transfer/interest and 58 subscription tests, zero skips. New tests exercise every
control operation, truncated packets, wrong versions, standalone-scope rejection,
legacy decoding without tile capability, and a spatial-only peer alongside a
combined-capability peer through existing spatial receipt/application. Protocol
and subscription targets build with two jobs. Formatting, diff check and the
129-command ledger check pass. Tile commit distribution, scene installation,
minimap invalidation, actual-host tile delta acceptance and graphical checks
remain outstanding; this step does not claim those gates.

## Retained tile publication — implementation contract, 2026-11-16

Stage 3 reuses `PreparedAreaTileFields::rows()` through borrowed const spans on
prepared tile assignments, object assignments and history. These already contain
sorted complete before/after tiles, so no second field resolution, native lookup,
profile execution or reconstruction is needed. Borrows end on publication or
discard and never enter retained history. The owner thread excludes intervening
mutations during preparation and WAL acceptance.

`ViewAreaCut` / `ViewRoot::area_changes` replace spatial-only names for the same
ordered eight-entry history. A cut contains either <=16 spatial rows or <=2048
complete changed tile rows. For each changed root (<=16), count and copy matching
changed candidates into owned storage before acceptance; unchanged candidates are
omitted. Reserve history capacity before acceptance. Publish moves the prepared
vector, stamps the commit sequence and evicts the oldest entry without new
allocation. Unsupported edits clear continuity as before. No independent terrain
sequence is introduced. Existing spatial selection rejects any retained tile cut
until the combined delivery consumer is connected, preserving explicit resync.

Cost on the server CPU: at most two scans of <=2048 candidate rows for each of
<=16 changed roots, plus copying changed cells. The common single-root gesture
scans twice and allocates one bounded row vector; there is no full-grid scan.
Persistent memory is bounded by eight retained cuts per root. This is a cost
model, not a latency measurement. Done for this step requires commit/retry,
undo/redo, rejection and retention checks; full tile delta acceptance still
requires the subsequent delivery and scene-publication stages.

Retained tile publication is implemented. `terrain-retained-cuts-final/` passes
89 checks (two terrain coordinator, 29 authoring and 58 subscription executions;
the tile coordinator case is also included in the authoring group), zero skips.
The composed-owner test verifies exact complete tile rows on commit, retry with
no duplicate cut, undo/redo sequence continuity, rejection with no added cut, and
ten further edits exercising eight-entry eviction. An injected SQLite acceptance
failure preserves native tiles, project files and empty retained/history state.
Existing spatial retention, other-edit invalidation and subscription tests pass.
Server/client-core dependencies and transport/subscription targets build at -j2;
touched-file formatting, diff and the 129-command ledger checks pass. No install
or graphical run was performed. Combined selection/receipt and scene publication
remain required before production tile delivery is enabled.

## Mixed Area update delivery — 2026-11-16

The common batch selector now emits the next retained spatial or tile payload
using `ViewSnapshot`. It validates the full <=8-cut chain against each peer's
capability before selecting: a spatial-only client resyncs across any tile cut.
The existing spatial-typed adapter delegates to the same selector. Transport
scheduling and offers consume the common selector and compare offered rows with
the exact retained payload, preserving the existing float-bit comparison for
spatial data. Tile offers use exact complete-row comparison.

One `pending_area_sequence` and `update_kind` track the pending/last applied
transfer per subscription. Begin requires the exact next sequence and kind;
receipt does not advance the installed Area key. Applied acknowledgment advances
it only after complete receipt. Duplicate controls require the exact last kind,
so a tile acknowledgment cannot masquerade as a spatial acknowledgment. Delta
controls clear both Area opt-in flags; the parent retains them. Cancellation and
resync use the same pending transfer key and bounded queues. No parallel stream,
new identity or new durable storage is introduced. Cost is scanning <=8 retained
cuts and copying only the next payload, plus one kind tag per subscription; no
latency result is claimed.

`mixed-area-transport/` passes 62 Linux headless checks: 59 subscription and three
actual transport scenarios. New coverage verifies spatial -> tile -> spatial on
one installed subscription, rejected wrong-kind controls, no early advancement,
idempotent applied acknowledgments, exact tile installation and legacy-peer
resync. Existing independent-client spatial installation and cancellation checks
pass. Transport/subscription builds, touched-file formatting, diff check and the
129-command ledger check pass. Production browser discovery/opt-in remains at
spatial-only support pending client scene preparation/publication and minimap
invalidation. This test installs decoded data, not a graphical scene; graphical
and full-shell acceptance remain unverified. No binaries were installed.

## Received tile scene refresh — implementation contract, 2026-11-16

Reuse found: `refresh_live_area_tiles` already prepares selected models, preserves
stable instance/model indices, updates tile lights, bounds, render records and
picking data. The received-data entry point `refresh_area_tiles` takes an explicit
Area identity/dimensions/SET and sorted `{index, AreaTile}` rows. It uses that same
implementation without resolving any server ObjectHandle through ObjectManager.
The native entry point copies selected native tiles into the same batch path;
external identities must use the explicit-source entry point. ViewerSession
checks its root before calling it. This is one scene mutation algorithm, with no
network protocol in the renderer and no native Area clone.

Borrowed source/rows live only through the call; scene model references retain
loaded assets. Shapes must match the installed fixed grid, rows must be sorted,
unique and in range, and SET height/IDs/orientations must be valid. Missing models
fail during preparation before tile/model publication. Resources must already be
mounted: asynchronous acquisition belongs to the browser before this call.
Existing publication can still fail after scene mutation (e.g. light-debug
geometry refresh); the eventual browser handoff must clear/reacquire on such a
failure and must not acknowledge or partially advance its received snapshot.
Do not claim general exception-atomic renderer publication from preflight tests.

Cost: one copy of changed rows on the native adapter, preparation proportional to
selected rows plus existing scene-summary/render-cache refresh work. Received
input borrows the caller's rows. Existing global scene summaries remain; this is
not a claim that every renderer phase scales only with changed cells. No measured
latency improvement is claimed. CPU verification must prove no native root is
required, unchanged cells/models survive, and invalid/missing-model batches leave
published tile rows unchanged. GPU, live shell handoff and minimap invalidation
remain separate acceptance gates.

`received-tile-refresh/` passes two focused CPU tests, zero skips, using the
existing `rollnw_browser_scene_test` target: received committed rows refresh and
received preview/restore. The new case proves height/orientation publication on
an externally identified scene with no native Area, stable model indices and
model references, untouched neighboring transform/tile, restoration through the
same entry point, shape rejection and missing-model batch rejection before tile
publication. Native object count is unchanged. The focused target builds with
-j2; formatting, diff check and the 129-command audit pass. The broader
`rollnw_test` build was deliberately stopped before completion once the existing
focused target was identified; it is not claimed as completed verification.
No GUI/GPU run or installation occurred. Browser asset acquisition, preview
handoff, snapshot/applied publication and thumbnail invalidation remain open.

## Browser tile receive/install lifecycle — 2026-11-16

BrowserViews now routes both delta kinds through the existing two Area staging
slots, receiver, lease and applied lifecycle. Tile acceptance/transfer requires
the installed parent's explicit tile opt-in; parent replies must preserve both
capabilities. Completed payloads are checked against the admitted kind, owner,
context and exact installed baseline. Receipt stages data only. The common
installation function stages dependent closes and the delta-kind applied control
before atomically applying either spatial or tile rows; it preserves the parent
capabilities and waits for the server acknowledgment before returning to live.
No added queues or scene copies. Cost remains the existing control staging plus
the bounded changed-row transform; no latency claim is made.

`browser-tile-updates/` passes 85 headless browser lifecycle tests, zero skips.
New cases seed an explicitly capable installed subscription (production open
negotiation is still gated), then exercise complete tile receipt, premature
acknowledgment rejection, exact applied wire control, preservation of objects,
parent capability retention, unsolicited tile rejection and out-of-grid atomic
installation failure. Existing spatial cancellation/expiry/baseline and all other
browser interest tests pass. The focused browser target builds at -j2; touched
formatting, diff check and the 129-command ledger check pass. Asset acquisition,
scene publication, preview restoration and minimap invalidation remain required
before normal browser opens request tile updates. No install or graphical run.

## Changed-cell assets and scene handoff — implementation contract, 2026-11-16

`begin_nwn_area_tile_assets` validates world and exact installed baseline, copies
only changed tile rows into the existing tile asset job, and leaves output
unchanged on failure. Existing SET/model/texture acquisition retains local/HAK
precedence and bounded asynchronous graph processing; it never acquires authored
Area documents or object graphs. Cost includes <=2048 temporary tile rows and the
existing asset-index/graph work; it is not claimed to scale solely with changed
cells because catalog index construction still depends on resource count.

The active-Area handoff takes that ready job and a borrowed resolved SET. It
checks current world/catalog/service/session/scene identity, baseline and retained
tiles, and exact acquired model bindings against the pending changed rows. After
control queue space is available, it publishes acquired resources, updates the
existing scene, then applies the received snapshot and queues applied. It updates
the retained scene source/generation and retires obsolete inspector data. Failure
before handoff preserves the scene; failure after mutation clears it for caller
reacquisition. The caller must restore transient previews before this handoff.

The integrated test exposed an incorrect earlier assumption: installed received
scenes deliberately have an empty native root handle. Explicit-source tile
refresh/previews now accept that external-scene contract; native scenes still
require matching native roots. Browser world/subscription/generation checks bind
the external source. Renderer tests now preserve the real empty-root scene state
instead of injecting a server handle into its native-root slot. No native identity
alias or cloned Area is introduced.

`tile-scene-handoff-fixed/` passes 59 CPU checks: 57 Area presentation cases and
two received tile refresh/preview cases, zero skips. The new handoff test acquires
one changed cell from a two-cell grid, rejects a stale baseline and mismatched SET
model binding, preserves scene pointer/publication generation/camera/model indices,
updates both installed and retained tile snapshots, queues the exact applied
control, and returns live after acknowledgment without native object allocation.
The focused scene target builds at -j2; touched formatting, diff and 129-command
ledger checks pass. Shell job orchestration, production opt-in, transient preview
handoff and minimap invalidation are still required. No install or GUI/GPU run.

## Shell negotiation and asynchronous tile handoff — 2026-11-16

Browser protocol v7 requires an explicit boolean tile-update opt-in alongside
spatial updates; tile-only admission is rejected. The server advertises RNVI v19,
and normal Area opens request combined updates when discovery supports them.
The shell retains one generation/key-bound changed-cell asset job, advances it
between frames, restores transient previews before authoritative publication,
and uses the existing scene/snapshot handoff and selection restoration. Closing
the Area releases the job. No new native Area or network-backed synchronous
resource lookup is introduced.

The client, server, browser, scene and workspace transport targets build at -j2.
`tmp/server-client-verification/tile-shell-integration/` records 155 passing
headless checks, zero skips: 93 browser protocol/lifecycle checks, 58 Area
presentation checks, one catalog two-client check, one mixed-update transport
check and two spatial-update transport checks. These cover explicit v7 fields,
normal-open capability negotiation and actual transport admission/delivery.
They do not prove shell pointer routing or graphical preview handoff. No install
or GUI/GPU run occurred.

### Remaining thumbnail correctness gate

Inspection confirms `browser_catalog.cpp::tiles` constructs synthetic tile data
at catalog creation. `workspace_authoring.cpp::patches` currently publishes only
a label change for that synthetic row, leaving its bytes unchanged even after
checkpointing. Simply requesting that catalog resource again cannot produce an
up-to-date minimap. The client also skips image replacement when the path is
unchanged (`browser_view.cpp::update_home_area_maps`).

The next change must supply current authoritative compact tile data and invalidate
the corresponding thumbnail without downloading authored object graphs. Keep
composition deferred to visible rows, coalesce edits before composition, and
publish a completed generation-specific image path so cached textures cannot
mask updates. Preserve the existing image while replacement is pending and
release image consumers before deleting session files. This gate includes peers
that have no open Area subscription; refreshing only the editing client's active
scene would be insufficient. Storage/transfer failure must preserve the prior
complete thumbnail and report a diagnostic. No new minimap implementation or
performance result is claimed yet.

## Prepared synthetic catalog publication — 2026-11-16

Tier 1 prerequisite for current minimaps. Reuse `PreparedCatalogUpdates` rather
than creating another queue or revision mechanism. Input is the existing batch
of 1..32 metadata patches plus complete borrowed replacements for selected
synthetic tile IDs. Most patches remain ordinary path-backed or label-only rows;
only explicit synthetic replacements take the new path. Source dimensions and
tile serialization belong to the producing layer, not this byte publication
transform. The catalog namespace is stable; bytes change after authored edits.

Preparation rejects unused/duplicate IDs, empty or mismatched byte counts,
path-backed targets, non-tile targets and total replacements above 16 MiB before
copying replacement bytes. Each replacement must match one content-changed patch.
The prepared token owns the copied bytes until publish/discard. Publication first
checks the entire receiver/epoch and external-file batch, then swaps the prepared
strings and metadata without allocating; any validation failure preserves both
catalog and token. Existing owner-thread/no-interleaved-writer contracts apply.

Cost on the server CPU is bounded scanning of <=32 rows and one copy of <=16 MiB
of changed summaries during preparation, retained until publication. No network
layout change, file write, native graph lookup or per-edit serialization is added
by this step. This removes the need for a separate synthetic-resource publication
mechanism. No measured latency improvement is claimed.

The focused browser target builds at -j2. Evidence directory
`tmp/server-client-verification/catalog-derived-publication/` contains 119 passing
headless checks, zero skips: 13 catalog protocol/publication, 13 browser revision
and 93 browser protocol/lifecycle checks. New tests prove copied-byte ownership,
atomic mixed file/synthetic publication on late file failure, serving replacement
bytes after publication, and invalid-batch rejection preserving prior prepared
output. A stale catalog test expectation was corrected from v4 to the current
browser contract; explicit version rejection remains separately tested.

The producer still must connect authoritative tile changes to this API, and the
client still needs visible-only recomposition with generation-specific images.
This prerequisite alone does not refresh thumbnails. No installation or GUI run.

## Checkpointed authoritative tile summaries — 2026-11-16

Tier 1 producer integration. `WorkspaceAuthoring::prepare_publication` now
builds compact summaries from resident authoritative Areas for the document batch
being checkpointed. Inputs are adopted document/catalog identities and native
width/height/tileset plus row-major tile cells; outputs are existing metadata
patches and owned replacement bytes. It uses `AreaTile::to_json`, not a second
parse of the complete CAF and not a traversal of placed objects. Catalog-relative
paths resolve through catalog IDs because storage-relative document paths may
include a different project root prefix.

Validate positive dimensions, exact grid size and the existing 65,536-cell cap.
Compare complete summaries against catalog bytes; unchanged summaries retain
label-only publication. Changed summaries share the 16 MiB aggregate replacement
cap and prepared atomic publication path. Preparation failure precedes checkpoint
staging. All native reads happen on the owner thread at the checkpoint cut; the
prepared token owns bytes before file drains. No additional per-edit states or
queues are introduced. Cost is a grid scan, temporary JSON and serialized bytes
per checkpointed Area, plus the existing staged replacement copy when changed.
This cost is paid on the server at checkpoints; latency is not benchmarked here.

The server and workspace transport test target build at -j2. Evidence in
`tmp/server-client-verification/checkpoint-tile-summaries/` passes 45 test
executions (29 authoring, two terrain coordinator, 14 revision transport), zero
skips. The extended composed-owner test verifies commit/retry/undo/redo,
unchanged catalog bytes before checkpoint, updated summary matching checkpointed
tiles, exactly four summary properties with no object graph, correct catalog
size and a resource request serving the replacement. Existing SQL-failure,
bootstrap, checkpoint and revision transport checks also pass.

This fixes startup-frozen summary bytes after checkpoints. It deliberately does
not claim immediate thumbnail source publication: current scheduling waits five
seconds quiet or sixty seconds maximum age, and publication can wait for peer
revision acknowledgment. Live coalesced invalidation before checkpoint and
visible-only client recomposition/generation-specific images remain open. No
installation or graphical acceptance occurred.

## Client thumbnail replacement — CPU verification, 2026-11-16

The client now retains the current requested Home catalog IDs and selects at most
one completed map from that set per poll. Offscreen completed sources remain in
the existing completion list; clearing demand on leaving Home prevents image
composition there. Revision-specific output directories avoid reusing a texture
cache path after source changes. Failed composition retains the previous loaded
Area image path, or reports unavailable when no prior image exists. Session
cleanup still owns old image files after consumers release them.

`visible_home_areas` intersects the rendered window with actual viewport
visibility using the same row geometry predicate as DOM image replacement.
It returns a borrowed contiguous span, with empty output for missing/empty
viewports. The shell refreshes demand before polling and after window layout;
hidden Home clears demand. No additional per-row state or queue is introduced.
The transform scans only the rendered window, while completed-map selection
scans existing completions against current visible IDs. CPU composition still
runs synchronously, at most once per poll; this does not claim an asynchronous
compositor or measured latency improvement. Revision-specific image files remain
until session teardown, so derived disk use grows with regenerated revisions.

The client and broad `rollnw_test` target built successfully at -j2. The final
`tmp/server-client-verification/visible-minimap-refresh-final/` evidence passes
five headless checks, zero skips: three actual local-server minimap tests and two
CPU-only UI tests. They cover scrolling away during transfer and returning to
compose the retained complete source, no repeated regeneration or workspace
invalidation, selection before thumbnail completion, unavailable output storage,
and preserving the old PNG/path when replacement data is invalid. UI assertions
prove demand excludes overscan rows and image updates retain cards, scroll and
search focus while leaving offscreen placeholders intact. Display-scale layout
regressions also pass. Diff and 129-command ledger checks pass.

No installation or graphical run occurred. Live server invalidation before
checkpoint remains a separate open gate; these tests do not establish a complete
two-client tile-edit-to-thumbnail-refresh scenario.

## Live coalesced tile-summary publication — 2026-11-16

Tier 1 integration in the existing owner-thread maintenance lifecycle. Successful
durable tile edits mark their adopted documents' tile summaries dirty; rejection,
retry and unchanged cells add no new dirty mark. One optional timestamp starts
when maintenance observes pending summaries. After 250 ms, maintenance builds
only those summaries and publishes through the existing prepared catalog/peer
revision barrier. Pending acknowledgments defer work without serializing again.
Successful publication clears summary dirtiness, while file dirtiness remains
for the existing checkpoint schedule. Checkpoint publication also clears summary
dirtiness. A batch reverted to identical bytes produces no catalog publication.

The producer reuses the bounded grid-to-summary transform and atomic synthetic
publication rather than introducing a second transport or queue. Summaries are
derived from accepted authoritative state and recover through the durable edit
journal; they do not require an extra journal entry. Input/output caps and failure
behavior remain those of prepared summary publication. Failed preparation leaves
the catalog and pending flags unchanged and reports through maintenance's existing
error path. Native files are not serialized or drained by this path.

Cost: one dirty boolean per adopted document and one optional owner timestamp;
publication scans dirty document/catalog mappings and serializes their tile grids,
retaining bounded temporary JSON and replacement bytes. This is still owner-thread
CPU work. The 250 ms interval is an initial coalescing policy, not a measured
latency guarantee. Large-grid latency and multi-area publication costs remain to
be measured; peer backpressure can extend the interval.

Client same-name tile-only catalog patches now invalidate just cached summary
bytes/completion state, preserving the previous PNG and avoiding the workspace
refresh signal. No automatic download follows: visible-row demand reacquires the
summary. Label changes and other resources retain the existing workspace update
behavior; prior pending workspace changes are never cleared.

`live-tile-summary-publication/` passes 45 authoring/coordinator/revision transport
test executions. The composed-owner test now proves interval gating, one
coalesced publication after commit/undo/redo, fetchable updated summary bytes
while authored files and files_sequence remain unchanged, no repeated publication
without another edit, and eventual matching file checkpoint.
`tile-summary-ui-invalidation/` passes 107 browser revision/protocol/lifecycle
checks, including same-name tile-only invalidation without workspace refresh,
image preservation, no unsolicited download and normal label-change signaling.
Builds ran at -j2; no tests skipped. No installation or graphical run.

The remaining acceptance gate is the complete two-client tile edit to visible
thumbnail replacement, including a browsing-only peer and revision backpressure.
The individual server and client checks do not substitute for that scenario.

## Two-client thumbnail acceptance and installation — 2026-11-16

`ClientLocalServer.TileEditRefreshesBrowsingPeerThumbnailBeforeCheckpoint` starts
the real child server on an imported native project with a UUID-backed one-tile
Area. Two normal backend clients attach. One opens an Area subscription, captures
the profile-declared height field and submits a typed edit. The other stays on
Home with authoring disabled and no active Area subscription. Its PNG is composed
through the production backend from the compact catalog summary.

The browsing peer stops polling until the editor observes the new catalog revision,
leaving its revision acknowledgment outstanding. Its old revision/image remain
unchanged. Resuming polling and visible-row demand obtains the new summary and a
different completed PNG path. The summary has the edited height and exactly the
four compact map properties; the peer never downloads the authored Area. The
original Area JSON is still unchanged at this point, proving publication before
file checkpointing. Both old and replacement images exist until session cleanup.

`two-client-minimap-final/` passes this actual-host scenario plus the five local
server/CPU UI minimap regressions, zero skips. An initial test assertion incorrectly
counted empty view slots as active subscriptions; the corrected assertion inspects
nonempty slots. The scenario edits height, so it proves replacement delivery and
composition, not changed minimap pixel appearance. No GPU or graphical run.

The client/server were installed using their CMake install targets. Installed and
build ELF IDs match: client `05bf9d4cc348dbe89b606f008615bdfed2ec88a2`, server
`0091d8d27701b90f595f9b1453d101b8c895e1c2`. `ldd` reports no missing libraries;
both resolve `libGameNetworkingSockets.so` from the project's `bin/`. Diff and
129-command ledger checks pass. Remaining terrain acceptance includes graphical
pointer-to-commit behavior, large-grid publication latency, and full light/void/
door lifecycle coverage. Windows runtime checks remain unverified.

## Tile-summary publication cost — 2026-11-16

Tier 1 measurement, no production optimization. Read-only inspection of The
Awakening's 609 native Area files found a median grid of 8x8 and a maximum of
32x32 (two areas). The five most common shapes were 8x8 (116), 16x16 (28), 2x2
(22), 10x10 (20), and 4x4 (19). This is grid volume, not authored object count or
file size; a multi-megabyte Area can still have a small tile grid.

`GridSizes/WorkspaceTileSummaryCost.MeasuresCoalescedSummaryPublication` uses
synthetic uniform grids matching the observed median/maximum and a larger admitted
stress grid. Ten alternating single-cell height edits per size use the real
capture, durable admission and maintenance path. Timing surrounds only the due
maintenance call that publishes a changed tile summary, including JSON encoding,
comparison/copy and catalog publication. Admission, SQLite writes, file checkpoints,
network transfer and client composition are outside the timed interval. Tests
assert one publication per sample, waiting checkpoint status, and unchanged native
files throughout. This is a diagnostic timing test, not a fixed performance SLA.

Linux x86_64, AMD Ryzen AI 9 HX 370, release/O3 build, owner-thread CPU time measured
as elapsed steady-clock wall time (microseconds), ten samples:

| Grid | Summary bytes | Minimum | Median | Maximum |
|---|---:|---:|---:|---:|
| 8x8 / 64 cells | 8,764 | 52 | 53 | 80 |
| 32x32 / 1,024 cells | 139,326 | 711 | 730 | 763 |
| 128x128 / 16,384 cells | 2,228,288 | 13,105 | 14,166 | 15,757 |

The earlier run measured medians of 53 and 728 microseconds for the first two
sizes. Evidence is in `tile-summary-cost-admitted/` (three measurement cases plus
29 authoring regressions, zero skips). `tile-summary-cost-baseline/` retains the
initial attempt: its 256x256 fixture was rejected during Area loading by the
1,048,576 JSON-event budget, before timing. That rejection is not a measurement
of 65,536-cell publication. The wire cell ceiling and native document complexity
budget are independent limits; increasing either is not authorized by this test.

No serializer redesign follows from the observed-corpus results. A 128x128
summary can occupy the owner thread for roughly 14 ms on this machine; concurrent
multi-area bursts, other hardware, network latency and client compositor cost
remain unmeasured. If supporting larger authored grids becomes required, decide
the native document budget and publication latency target together rather than
loosening the parser limit in isolation. No project source files were written and
no GUI/GPU process launched. Only test code changed; installed production binaries
remain those from the preceding acceptance run.

## Received empty-tile and light lifecycle coverage — 2026-11-16

Tier 1 verification extension; no production code change. Input is a received
three-cell scene with one model light per tile and sorted batches replacing two
cells, then all cells, with the void tile sentinel. Output is the existing scene's
model/index/light arrays, followed by restoration from the original complete
tile rows. Tests run with CPU preview resources and no native Area allocation.

`NwnAreaScenes.ReceivedVoidTransitionsRemoveAndRestoreTileModelsAndLights`
verifies partial removal compacts the remaining model/light indices, retains the
untouched cell's transform, drops lights for removed models, and restores unique
tile/model/light bindings. It also removes every tile model/light and repopulates
the empty scene. Native object count remains unchanged.

The existing integrated tile asset/handoff test now repeats through void removal
and model restoration. Each step acquires the selected tile assets, updates the
same scene/camera/publication generation, updates installed and retained tile
snapshots, sends the exact applied control, and remains live after acknowledgment
without triggering reconciliation into a replacement Area scene.

`received-void-handoff-final/` passes 61 CPU checks, zero skips: the new topology/
light case, received refresh and preview cases, and 58 Area presentation cases.
The focused target builds at -j2; diff and command-ledger checks pass. No GUI/GPU
run or installation was needed because only tests changed. This does not enable
the destructive void gesture: coupled door lifecycle/admission remains required.
Tile-light palette/color updates and graphical lighting acceptance remain open;
the new light test proves model-light lifecycle and index integrity only.

### Received tile-light batch construction — 2026-11-16

Tier 1. Inspection found the light panel already renders received grids, but
`apply_area_tile_light_click` still requires a locally valid Area and the light
edit builder still reads native Area storage. This blocks server light edits.

The builder now borrows `AreaTileGridSource`, matching the terrain brush path.
Input is an area handle, dimensions, immutable tile span, sorted unique selected
indices and one light slot/color. Output owns only changed before/after tile rows;
no native Area is allocated or changed. Main colors accept 0..31 and source
colors 0..15, retaining existing NWN presentation policy. Invalid shapes, slots,
colors and indices clear output and return invalid_batch; allocation failures
return failed. Native callers wrap the same transform and retain local admission.
Server callers must submit through existing profile-declared tile admission.

Cost on the client CPU is one linear pass over selected cells and storage
proportional to changed rows (reserved to selection size); no grid clone, model
work, protocol extension or performance claim. Common case is a valid selection;
no observed selection-size distribution is assumed. Reusing the borrowed-grid
contract removes the native-object dependency and duplicate transform logic.

Verification: `rollnw_test` and its client dependency build with `-j2`;
`received-tile-light-builder/` records 48 terrain/door checks passing, zero skips.
The new case exercises all four light slots with a nonlocal handle, preserves
unrelated cell data, and rejects duplicate, descending, out-of-range indices and
mismatched dimensions. Existing local admission/undo tests remain passing.

This is a prerequisite, not completed light UI acceptance. Next: route received
light clicks through the existing acquisition lease and tile capture/submit
coordinator, preserving selection and rejecting stale presentation. Graphical
light updates and Windows runtime checks remain unverified; no GPU was launched.

### Received tile-light clicks use server authoring — 2026-11-16

Tier 1 follow-through. The actual release handler now routes server light clicks
through `apply_received_tile_light_click`; local clicks keep the local command
path. Shared `prepare_area_tile_light_click` consumes one captured UI event (a
true singleton event), validates selection/slot/mutation epoch, toggles the panel
or produces the selected-cell edit batch. It never writes the borrowed grid.

The server composition captures the current displayed-area lease before preparing
rows. Unavailable/stale views, active stroke/drag/preview, modal editing restrictions,
and pending authoring operations reject without queuing another edit. Valid rows
reuse `queue_received_tile_edits`, including profile field mapping and subsequent
capture/compare/submit. No new protocol, light-specific server command, native
Area clone, preview mutation or additional per-frame work is introduced. Cost is
selected-cell batch preparation plus the existing declaration/admission work per
click; no latency result is claimed. Local command admission remains in place.

Verification: client/test build passed with `-j2`. Evidence `received-light-clicks/`
has 103 passing checks: 3 panel, 1 local palette, 48 local terrain/door, 51 client
authoring. The received panel test captures real Rml controls, toggles the palette,
prepares a color edit without a native Area, retains selection/open slot, leaves
the source grid unchanged, and rejects disabled, stale-index, stale-epoch and
consumed clicks. The local palette test still applies a light color successfully.
The loopback coordinator initially failed to bind inside the sandbox; both checks
passed with required socket access in `received-light-coordinator/`. The command
ledger contains all 129 IDs and diff whitespace checks pass.

Installed the new client into `bin/`; server protocol/binary is unchanged. Install
log: `/tmp/rollnw-light-client-install.log`. Full-shell graphical color changes,
scene retention after a light commit and Windows behavior remain unverified.
No GUI/GPU process was launched. Destructive tile erase/door lifecycle remains open.

### Received light-color scene handoff — 2026-11-16

Tier 1 verification closes the CPU handoff gap left by light-click routing.
`BrowserAreaPresentations.TileAssetsAndScenePublishBeforeAppliedWithoutReplacingArea`
now supplies a two-cell model fixture with explicit ml1/ml2/sl1/sl2 light nodes.
After initial spatial/color replacement, separate light-only deltas set all slots
to black and restore four distinct palette values. Every handoff checks all
scene-light colors against their imported model lane and current cell palette,
and checks corresponding render-light buffer colors/positions. Scene pointer,
publication generation, camera, model references and transforms remain unchanged
for light-only updates. The same subscription then removes/restores the tile and
checks the four/eight light-row topology and exact applied acknowledgements.
The source snapshot, retained presentation and installed scene agree, and native
object count remains unchanged.

Input/output volume is two cells and eight light rows; tests explicitly constrain
this fixture rather than claiming coverage of arbitrary models or GPU appearance.
Existing renderer logic already handles the transform: no production change,
new cache, protocol or runtime cost was introduced. The test uses the existing
CPU/NullRender acquisition and presentation path, not a GUI process.

Evidence `received-light-scene/`: 58 selection/presentation checks plus two
received refresh/void-light checks pass (60 total, zero skips). Focused scene
build passes with `-j2`; this test's shadow warnings were removed. Installed
production binaries are unchanged. Full-shell pointer-to-color GPU appearance
and Windows verification remain open; CPU scene retention is now verified.

## Coupled terrain and placed-object lifecycle design — 2026-11-16

Tier 2. **Design recorded; not implemented or enabled.** This is the next
implementation gate for destructive terrain gestures, not permission to bypass
occupied-hook validation. The ordinary tile-only path remains unchanged.

### Evidence and boundary

- `ObjectAssignmentBatch::tiles` and RNOP v7 are explicitly tile-only
  (`object_assignments.hpp`, `workspace_operations.hpp`).
  `PreparedObjectAssignments::prepare` rejects mixing tile and other families.
  Inventory placements only change x/y of an already-owned item; they are not
  object membership changes.
- Local `build_area_tile_erase_edits` expands affected cells, collects attached
  doors, then validates tiles with those exact removals excluded. The local
  `AreaTileEraseState` coordinates membership and tiles, but is neither a wire
  contract nor a durable server operation.
- `WorkspaceDocumentIdentities` indexes live descendants and explicitly requires
  rebuilding after graph/lifetime changes. Existing target lookup alone cannot
  recover an object that a checkpoint has already removed.
- Area cuts currently carry spatial/tile changes, not object removal/insertion.
  Treating door deletion as merely a tile cut would leave stale client objects.
- Read-only corpus inspection: 609 Awakening CAFs, 453 containing doors, 1,791
  doors total, median one door per Area, maximum 67 in `ms_4city.caf.json`.
  Largest individual door JSON was 2,254 bytes and the 67-door collection was
  75,602 bytes when compactly re-encoded by Python. These are source-data sizes,
  not native serializer timings or bounds on all user modules.

Scope: one atomic membership-plus-tile operation usable by terrain erasure and
placed-object removal. NWN door-hook policy belongs in the selected profile;
common transport carries object membership and typed tile targets, never a
hardcoded `delete_doors` command. Creation from arbitrary blueprints, arbitrary
cross-Area transfer and recursive deletion of unrelated referenced objects are
outside this increment. Plan B is to keep rejecting destructive gestures until
all durability/recovery gates below pass; deleting only the tiles is not a fallback.

### Batch contract and authority

Input to capture: up to the existing 16 Area owners, explicit destructive intent,
current grid identities, selected cell indices and desired tile field rows within
the existing 2,048-field cap. Profile policy expands the gesture's structural
dependencies on the server. The capture returns a bounded candidate set of
membership targets and comparisons along with ordinary tile field captures.

Input to submit: exact captured target set and desired tile changes. A member row
names parent Area and child ObjectHandles, expected membership and structural
version; object type is validated against the native child rather than a client
permission claim. Reject duplicate children, cycles, stale grid/field/collection
versions, unauthorized owners, wrong parents, unknown profile dependencies,
missing assets, and excess counts before publishing any output.

Initial policy: at most 128 removed object roots and at most 4 MiB for the complete
durable operation, reusing current identity-request and journal-operation caps.
Nested descendants count toward existing graph and byte budgets. Do not split a
stroke into multiple commits. An oversized stroke fails visibly with counts and
bytes. These are admission limits, not claims about all future content.

The server re-derives the dependency set at admission. If a door has appeared,
moved, changed hook, or disappeared after capture, reject the complete operation;
never silently add a new removal. Any authored changes within a captured removal
subtree also invalidate its destructive comparison. Ordinary tile painting must
continue rejecting occupied-hook changes and must not acquire delete semantics.

### Preparation, durable publication and ownership

1. Resolve and authorize the roots, capture affected authored subtrees, validate
   the exact expected memberships and dependency set. Stage tile changes and
   candidate membership arrays together. Run profile geometry validation against
   the candidate membership, excluding only its admitted removals.
2. Prepare owned archive rows for removed subtrees with their existing UUIDs,
   source-preserving native JSON, parent identity and restoration order. Archive
   the latest accepted state, including journaled edits not yet checkpointed;
   serializing the last disk file alone is incorrect. Unknown authored JSON
   properties must survive removal/restore just as they survive checkpointing.
3. Reserve all identity, membership, version, history, view and retention changes
   before acceptance. No event-loop work or concurrent writer may intervene.
   Native destination pointers are permitted only in this exclusive prepared
   token, as in existing prepared assignments; wire/history tables use indices.
4. Append the typed forward/inverse lifecycle record and idempotent outcome in
   the existing SQLite transaction. Before this succeeds, discarding preparation
   must preserve every tile, membership, grant and history entry.
5. Publish preallocated membership/tile/version tables without allocation or
   fallible profile work. Revoke removed-owner view/edit grants and invalidate
   their outstanding captures. Mark the document dirty through the normal
   checkpoint mechanism; never require a CAF write to acknowledge success.

Keep detached native subtrees in a bounded history-owned retention table while
undo can restore them in this process. Retention is not a live workspace binding
or access grant. Charge retained native graphs and owned archives to history
budgets; reject before commit if capacity cannot be reserved. Releasing the last
history dependency destroys detached objects exactly once. Existing catalog/root
pins alone do not establish this ownership and must not be treated as sufficient.

### Recovery and personal history

Add a new versioned RNOP section for membership effects and bounded subtree
archives; preserve RNOP v1..v7 byte compatibility. Live handles remain ObjectHandle.
Durable archive/parent targets use project-relative document path plus existing
UUIDs, never serialized handles or positional identity.

Replay supports both source states: before a checkpoint (child present) and
after a checkpoint (child absent). Replay follows journal/checkpoint boundaries;
it must not guess acceptance from matching values. Recovery of a removal from a
present source verifies the expected subtree. Restoring an absent child constructs
it from the owned archive, verifies UUID uniqueness, and stages identity bindings
before publication. New live handles after restart are valid; UUID identifies the
same persistent object. No legacy GFF is admitted to these archives.

Undo is one inverse membership-plus-tile batch. It checks current tile guards,
restoration hook validity, absence of conflicting UUIDs, and parent collection
membership version before inserting archived children and restoring cells.
Redo requires the restored subtree still match its expected authored contents.
Nonstructural edits to other objects do not change this collection version.
Concurrent structural changes in the same parent collection may conservatively
conflict to preserve restoration order; this does not widen ordinary field CAS.
Undo must never overwrite another user's later edits to a restored object.

### Views, cost and implementation sequence

The Linux/Windows CPU owner thread pays bounded subtree serialization/comparison
for destructive captures/commits; normal scalar edits and tile painting do not
serialize subtrees. Cost is proportional to affected subtree bytes plus existing
profile hook traversal. Capturing source-preserving subtrees may initially scan a
whole source document; measure that separately rather than claiming sub-millisecond
latency. No asynchronous native graph traversal is introduced.

Implement in this order, with tests at each boundary:

1. Extract the local membership prepare/publish rules from
   `tools/client/object_edits_spatial.cpp` into a reusable native batch transform;
   preserve local erase/inverse behavior. Separate profile hook checks from common
   membership storage. No protocol changes in this first extraction.
2. Extend server assignment admission and effects with the coupled structural
   batch, exact dependency captures, retained-subtree ownership and explicit grants.
   Do not relax the current tile-family exclusivity until the coupled token exists.
3. Extend RNOP encoding, checkpoint patching, restart resolution and personal
   history together. Prove deletion followed by checkpoint/restart/undo, retry,
   SQL failure, capacity failure and history retirement before wiring controls.
4. Add atomic area membership cuts (remove/insert owners and their view records)
   alongside tile rows. Older peers get explicit resync; new peers apply the
   complete cut before acknowledging. Retain camera and unrelated selection;
   clear selection only when its owner is removed. Interrupted installation must
   reacquire, never expose half of the coupled change.
5. Wire the existing erase/void gestures to capture and submit this batch. Verify
   two clients, occupied and empty hooks, multi-cell groups, personal undo/redo,
   crash recovery, minimap refresh and no area reopen on ordinary erase.

Done requires all five steps and graphical acceptance. A passing native detach
unit test or successful tile-only void refresh is not acceptance of this gate.
Windows runtime verification remains separately outstanding.

### Native membership storage extraction — 2026-11-17

Tier 1 implementation of lifecycle design step 1. New
`lib/nw/objects/AreaMembership.hpp/.cpp` supplies `prepare_area_memberships` and
`publish_area_memberships`. Local membership application in
`tools/client/object_edits_spatial.cpp` now calls this shared core transform;
its duplicate per-type insertion/removal and capacity-reservation blocks are
removed. Existing local membership-count comparisons, profile door-hook checks,
navigation checks, retained-object ownership, selection and mutation notifications
remain in the local coordinator. No networking or NWN hook policy enters core.

Contract: one Area collection owner (singleton container), sorted nonempty batch
of `(ObjectHandle, collection index)` rows, and attach/remove direction. Prepare
checks live handles, supported member types, unique children, expected presence
or absence, index order/bounds and capacity. It owns its row copy and reserves all
insertion capacity before returning a ready move-only token. Failure preserves
membership values and any prior ready output; capacity may have grown. Allocation
and validation failures return false with diagnostics. Callers retain authority,
other-container ownership and profile validation responsibilities.

Publication consumes the token and inserts in ascending/removes in descending
index order without allocating. Native Area/ObjectManager borrows are justified
by existing pointer-based Area storage and are confined to the exclusive
prepare/publish interval: no service, lifetime, membership or event-loop changes
may intervene. Discarding or moving a token never destroys children. The caller
owns detached-subtree retention. This is not yet server admission or history.

Cost: owned selected rows plus a temporary sorted handle list during preparation;
attach checks scan the affected collections, and vector insert/erase shifts
existing pointer rows as before. The local adapter adds a selected-row copy.
No full native object clone or Area serialization occurs. No performance claim;
large structural-edit costs still require measurement. Simplification removes
nine duplicated insertion/removal branches and the client reservation machinery
in favor of one typed collection visitor and one shared batch implementation.

Verification: `native-membership-extraction/` has 49 terrain/door checks and 17
local object-edit regressions passing (66 total, zero skips), including deletion,
duplication, attached-door erase and undo. New direct coverage proves prepare is
nonpublishing, failed later rows preserve the prior ready token, moving consumes
the source token, duplicate child insertion rejects, and detach/restore preserves
handles and collection order. Final build with explicit standard includes passed
at `-j2`; no GUI/GPU run. Server durable lifecycle steps 2–5 remain open. Installed
binaries were not changed by this prerequisite.

### Membership preparation failure contract — 2026-11-17

Tier 1 correction before server lifecycle admission. Review found the extracted
bool-only API made local callers classify every failure as invalid input. That
would also be insufficient for a server deciding whether a rejection is terminal
or retryable. Reuse `FieldEditFailure` from native field preparation; no new error
hierarchy or diagnostic-string matching is introduced.

`prepare_area_memberships` now optionally returns typed failure facts: stale
handles/order/duplicate targets, changed attachment/index, capacity, unavailable,
or none on success. `std::bad_alloc` is always unavailable, matching native tile
preparation; length/capacity failure is capacity. Exceptions retain error context.
The local coordinator maps changed membership to stale_value, invalid targets to
invalid_batch, and capacity/unavailable to failed. Existing transactional output
and exclusive publication contracts are unchanged. This adds constant failure
metadata, no new traversal or per-frame work; no performance claim.

Evidence `membership-failure-classification/`: all 66 terrain/object-edit checks
pass after the final `-j2` build. Direct tests assert success clears the failure
code, wrong expected attachment/index reports value_changed, duplicate handles
report target_changed, and failed preparation preserves the earlier ready token.
Allocation exhaustion was not fault-injected; its explicit catch mapping was
reviewed, not claimed as runtime-tested. Server lifecycle admission, archive
recovery and coupled cuts remain unimplemented. No binaries were installed.

### Source-preserving Area member archives — 2026-11-17

Tier 1 prerequisite for lifecycle durability. `capture_workspace_area_members`
now captures bounded direct Area-member subtrees from `WorkspaceCheckpointSources`.
The cache already incorporates accepted operation overlays, so capture does not
read stale disk bytes or reserialize an entire native Area. Reusing its node
indices also preserves unknown authored fields and nested ownership data.

Contract: <=128 unique live handles, trusted current pinned checkpoint sources,
matching world/service/runtime generation. Output owns path/UUID/type identity,
original collection/index and native JSON subtree bytes per selected root, in
request order. Only direct authored members of Area roots are accepted; Area
roots, nested inventory requests, references, stale handles/UUIDs, duplicates,
wrong epochs and absent targets reject without replacing output or mutating
native/source state. This grants no permission and does not detach objects.
Native membership must remain unchanged through capture, as for the checkpoint
cache itself; admission must still validate exact current membership separately.

The existing bounded JSON measurer checks each subtree at depth zero before
encoding, with <=4 MiB aggregate archive payload and the existing event limits.
The final lifecycle record must additionally budget metadata and all other
sections; this helper's cap is not a complete-record-size guarantee. Output owns
all bytes and survives cache release. No new format is introduced: native JSON
only, retaining the existing UUID rather than inventing another live identity.

Cost on the server owner thread: per selected handle, scan the bounded retained
document table and binary-search its existing handle index; measure then encode
only selected subtrees. Storage scales with selected archive bytes. These two
passes enforce bounds before allocation, not an unmeasured optimization claim.
No whole-Area clone or additional object graph traversal occurs. Cold cache
construction retains its existing cost; no new asynchronous object access.

Verification `area-member-archives/`: 42 checkpoint and 20 identity tests pass
(62 total, zero skips), after focused target build at `-j2`. New cases prove
accepted nested edits and unknown fields survive capture, native membership is
unchanged, output survives cache release, duplicate/root/nested/stale/wrong-world
requests preserve prior output, and oversized archive rejection publishes no
bytes. Existing checkpoint fidelity, recovery-source and identity regressions
remain passing. No GUI/GPU run or binary installation.

Remaining: integrate archive ownership with admitted membership effects and
history, add durable lifecycle encoding/replay/checkpoint mutation, and publish
coupled membership/tile view changes. Capture alone does not enable deletion or
prove restart/undo recovery for removed objects.

### Explicit-grant removal preparation — 2026-11-17

Tier 1 admission prerequisite. `workspace_memberships.hpp/.cpp` adds
`prepare_workspace_area_removals`: trusted sorted `(Area, child)` grants plus
server-captured archives become owned current archives and one prepared native
membership batch per Area. Archives now also retain the live parent Area handle;
durable parent identity remains the containing document path.

At most 128 distinct roots, 16 Areas and 4 MiB archive payload. Authorization is
checked before subtree capture. The server recaptures accepted source data and
compares complete archive rows (parent, stable target, collection/index, bytes),
so even a nested authored edit invalidates the older destructive capture. Native
membership preparation then rechecks actual attachment/index. Targets are sorted
by Area/type/index using a small index vector; native batches remain unpublished.
This does not derive profile-specific dependent doors or grant their removal.

Failure preserves prior output and native membership. Missing grants, duplicate
requests and invalid payload counts reject; changed captured contents or native
membership conflict; owner limits report capacity; unclassified capture/allocation
failures remain unavailable. It uses `AdmissionFailure`/`FieldEditFailure`, not
message matching. Existing tile exclusivity remains enforced: this helper alone
cannot authorize an occupied-hook exclusion or a partial coupled commit.

Ownership: prepared archives own bytes; native tokens borrow pinned Area/object
state during the exclusive prepare/durable-accept/publish interval. Discard never
detaches or destroys children. The future coordinator must persist the complete
coupled record before publishing any membership batch, and supply history-owned
retention before it detaches. No network handler or erase control invokes this
incomplete lifecycle yet.

Cost: bounded grant lookup and selected-handle/index sorting, selected-subtree
recapture/byte comparison and existing native membership checks. Output stores
only affected archives/rows. No full-Area serialization, extra identity allocator,
new exception hierarchy or performance claim. Ordinary field/tile edits do not
call this path.

Evidence `area-removal-admission/`: 43 checkpoint/archive/admission checks and
20 identity checks pass (63 total, zero skips), after focused `-j2` build. New
coverage checks authorization, duplicates, nested edits between capture/admission,
changed native attachment, preservation of a prior ready output, and nonmutating
prepare/discard. Allocation failure and multi-Area publication are not claimed
runtime-tested here; there is no publication coordinator yet. Diff and command
ledger checks pass. No binary installation or GUI/GPU launch.

Next gate: durable membership effects and archive retention, then replay and
checkpoint structural changes. Profile dependency expansion, atomic tile/member
publication and sparse structural view updates remain required before UI enablement.

### Durable membership format RNOP v8 — 2026-11-17

Tier 1 format implementation under the Tier 2 lifecycle contract. Added
`WorkspaceMembershipOperation` to `WorkspaceObjectOperations` and RNOP v8 to the
existing bounded binary codec. It contains owner-table index, child UUID/type,
collection/index, before-attached boolean (desired is its inverse), and archive
text. Parent owners must be Area document roots; child document paths are inherited
from them. No live handles, pointers, per-session IDs or replica IDs are persisted.

V8 emits all prior sections, including possibly empty tile tables, then 1..128
membership rows. It permits membership-only or membership-plus-tile records;
other mutation families cannot be mixed in. Rows must be strictly ordered by
owner/collection/index, with unique child UUIDs per document, matching native
collection/type and indices below the existing 100,000-node bound. Existing
4 MiB wire/owned per-record and eight-record batch budgets include archive bytes
and metadata. Empty archives, nil UUIDs, unused owners, invalid parents/types,
duplicates and oversized records reject atomically. The codec bounds UTF-8 archive
text; native JSON/schema/UUID fidelity must be checked by lifecycle replay before
construction, not inferred from successful wire decoding.

Older records retain their version selection and section layout. Field-only
`prepare_workspace_operations` and checkpoint updates now explicitly reject
membership-bearing records. This prevents accepting a valid v8 record while
silently replaying only its tile portion. Do not persist these records from a
production operation until structural replay and archive retention are connected.

Cost: one bounded membership-table pass plus duplicate UUID checks over at most
128 rows, copying archive bytes through the existing writer/reader budgets.
Validation reuses the existing codec path. No performance improvement is claimed;
there is no new per-frame work. Simplification reuses RNOP owner/path tables and
tile sections rather than introducing another journal/envelope format.

Evidence `membership-journal-v8/`: 2 new codec, 29 operation and 44 checkpoint
checks pass (75 total, zero skips). Tests cover removal/restoration, combined tile
records, every truncated byte prefix of representative payloads, invalid table
rows and oversized payloads preserving prior output. Field replay/checkpoint tests
explicitly reject lifecycle records without changing membership. A subsequent
`membership-journal-v7-compat/` run passes both codec cases, including tile-only v7
version/roundtrip/truncation coverage. Focused final build passes with `-j2`.
No full v8 restart/undo claim: lifecycle replay is the next required implementation.
No binaries installed and no GUI/GPU launch.

### Admitted removals to durable records — 2026-11-17

Tier 1 bridge: `build_workspace_removal_operations` now builds RNOP v8 operations
from ready `PreparedWorkspaceAreaRemovals` archives, optionally combined with an
existing validated tile-only record. Removal-only callers provide active-profile
metadata and no unused tables. The active profile must match. Existing tile owner
indices are preserved; missing Area document roots are appended, and membership
rows are sorted by owner/collection/index. Archive bytes and stable identities
come directly from admission output, never another serialization or client JSON.

Inputs are borrowed during the exclusive prepared interval; output owns complete
durable fields. The complete record passes existing RNOP wire/owned-budget
validation, accounting for metadata and tile rows as well as archives. Mixed
unrelated families, non-ready preparation, different profile, unused tables,
excess owners/bytes and invalid final records reject without replacing prior
output. Building does not accept, detach, mutate source/native state or consume
native tokens. Lifecycle journaling/publication/replay is still not enabled.

Cost: copy bounded admitted archive payload and optional tile record, scan at most
16 owner entries per archive and sort at most 128 membership rows, then existing
record validation. No extra native traversal, Area serialization or new format;
no performance claim. This connects the admission and codec data paths but is not
a substitute for the remaining history/retention transaction.

Evidence `admitted-removal-records/`: 45 checkpoint/admission and two membership
codec checks pass (47 total, zero skips). The new case covers removal-only output,
combining two tile owners while retaining their indices, exact admitted archive
bytes, RNOP roundtrip, untouched inputs/native membership, and preservation of
prior output for invalid combinations, wrong profiles and discarded preparation.
Final `-j2` build, diff and command-ledger checks pass. No binaries installed or
GUI/GPU processes launched. Next required work is lifecycle replay/retention and
structural checkpoint publication before durable submission can be enabled.


### Membership archive validation before reconstruction — 2026-11-17

Tier 1 under the lifecycle design. `decode_workspace_membership_archives` now
validates the bounded RNOP record, parses its native JSON archives with shared
complexity limits, and uses `read_workspace_instance_identities` to traverse the
existing native ownership schema. Inputs are at most 128 roots within the 4 MiB
operation cap; traversal rejects more than 100,000 aggregate objects or ownership
depth greater than 64. Parsed JSON is caller-owned and only published after the
whole batch succeeds. Unknown properties remain intact. No native objects are
allocated or detached.

Root UUIDs must match their durable targets. Every owned descendant needs a
nonnil unique UUID, including across separate archived roots in the same document.
Separate document paths retain independent identity namespaces. Embedded legacy
objects, blueprint item references, malformed containers and invalid JSON reject
without replacing previous output. Existing `snapshot_children` supplies the
ownership rules instead of introducing a second inventory/equipment traversal.
Borrowed DOM pointers remain within the call; contiguous work rows carry traversal
state. Cost is bounded JSON parsing and ownership traversal plus sorting UUIDs;
no measured latency claim. Common valid archives follow one staged batch path.

Evidence: `membership-archive-validation/` passes 46 checkpoint/admission checks,
20 identity checks and two membership-codec checks (68 total, zero skips), after a
successful `-j2` target build. The new fixture checks exact preservation of a
creature/nested-inventory archive, root mismatch, missing/duplicate descendant
UUIDs, references, legacy tags, malformed JSON, same-document collisions,
independent documents and unchanged prior output/native membership.

Still required before lifecycle acceptance: native scalar/profile deserialization,
collision checks against objects remaining in the destination Area, transactional
reconstruction/retention, structural checkpoint mutation and coupled tile/member
publication. Existing field replay continues to reject lifecycle records rather
than silently applying their tile subset. No installed binary changed; no GUI/GPU
launch or graphical acceptance claim.


### Detached native reconstruction — 2026-11-17

Tier 1 implementation under the lifecycle design. The batch
`reconstruct_workspace_memberships` accepts restoration-only RNOP membership
rows, the active kernel ObjectManager/profile, nonzero world and aligned output
handle span. It first runs complete archive validation. Each root allocation is
recorded before initialization, following catalog blueprint staging, then loaded
through existing native component/propset JSON and native instantiation. Existing
workspace graph collection and snapshot topology checking verify the resulting
ownership; every root and descendant UUID must equal its archived UUID. This
avoids a second deserializer or identity allocator.

Success transfers detached root/subtree ownership to the caller only after all
rows pass. The caller must destroy cancelled roots or transfer ownership to
Area/history retention before releasing them. Archives remain the source of
unknown authored metadata; native reconstruction alone does not preserve that
metadata for checkpointing. Failure destroys newly allocated roots in reverse
order and leaves prior output and Area memberships unchanged. Registration in
native object/tag tables is temporary owner-thread state during this exclusive
call; no event-loop yield or external observation is allowed.

Input limits remain 128 roots, 4 MiB operations and 100,000 aggregate archived
nodes/depth 64. Cost is bounded deserialization/instantiation plus native graph
validation and owned native storage; no measured latency claim. Native graph
pointers are required by existing object/component APIs and remain confined to
owner-thread staging; durable data and outputs use handles/indices.

Evidence `membership-native-reconstruction/`: 47 checkpoint/admission tests,
20 identity tests and two membership codec tests pass (69 total, zero skips),
with successful `-j2` build. The new case reconstructs a creature with two nested
items using new live handles and original UUIDs, checks detached membership,
releases all three objects, then fails the second row of a batch during native
field loading and verifies object/tag counts and previous outputs are unchanged.
Diff and command ledger checks pass. No install or GUI/GPU launch.

This is reconstruction, not full lifecycle replay: destination live-UUID collision
admission, retained-subtree ownership, structural checkpoint/identity publication,
durable coordinator integration and sparse membership delivery remain required.
The field-only replay guard remains in place.


### Destination restoration preparation — 2026-11-17

`prepare_workspace_area_restorations` connects freshly reconstructed, unchanged
native roots to preallocated Area insertion tokens. It resolves document roots
through existing identity tables, walks current Area ownership rather than
trusting stale descendant indexes, checks archive topology/UUIDs against restored
roots and rejects live-handle sharing or per-document UUID collisions. Combined
current/restored graphs remain within the 100,000-node budget. It sorts native
insertion rows once per Area and reuses `prepare_area_memberships`; outputs align
with operation owners, with empty tokens for owners without restoration rows.

This Tier 1 batch borrows pinned roots during the exclusive owner-thread interval.
It neither consumes their ownership nor attaches them. Caller retains cancellation
cleanup responsibility and must not edit reconstructed roots before publication.
Failure preserves prior prepared output and membership values; capacity may grow.
Cost is bounded ownership traversal, UUID/handle sorting and insertion reservation;
no measured performance claim. Reuse removes a separate collision registry and
new insertion implementation. This is storage preparation, not authorization,
collection-version comparison or durable acceptance.

Evidence `membership-restoration-preparation/`: 48 checkpoint/admission tests,
20 identity tests and two membership-codec tests pass (70 total, zero skips).
The new test rejects both root and nested-only UUID collisions, prepares without
inserting, preserves a ready token after an invalid-index retry, publishes the
restored creature using the native token, and rejects repeated insertion. Build
at `-j2`, diff and 129-command ledger checks pass. No binaries installed or GUI/GPU
launch. Structural checkpoint/identity exchange, history retention and durable
coordinator integration still gate production deletion/undo.


### Source-preserving collection staging — 2026-11-17

Tier 1 checkpoint prerequisite: `prepare_workspace_membership_collections` takes
an RNOP batch and exactly its affected checkpoint collection arrays, sorted by
(owner, collection). It stages owned replacement arrays and before/after exact
JSON metrics at Area child depth one. Removal compares complete archived subtrees
at original indices, processing backwards; restoration inserts at final indices
in ascending order. Unknown fields, nested inventories and remaining order survive.
No cache/native/filesystem mutation occurs, and failure preserves prior output.

Input/output columns each use existing 64 MiB and 1,048,576-event measurement
limits before publication; at most 128 affected collections. The caller must still
check resulting whole-document budgets. Cost is copying/traversing affected
collections and shifting their JSON rows, not serializing/copying complete Areas.
This deliberately reuses the native JSON metrics and archive validators. It adds
no new wire or persistent format; performance has not been benchmarked.

Evidence `membership-collection-staging/`: 49 checkpoint/admission tests,
20 identity tests and two membership-codec tests pass (71 total, zero skips).
New coverage removes separated roots, preserves an untouched middle subtree,
restores the exact original collection, rejects changed captured metadata and
invalid indices, and verifies source/prior output preservation. Build at `-j2`,
format, diff and command ledger checks pass. No install or GUI/GPU launch.

These are prepared source values only. Collection swaps invalidate checkpoint
node pointers, so publication remains gated on staged replacement graph/depth/
live-order/identity indexes and complete metrics. History retention and durable
coordinator integration remain open; field-only replay still rejects RNOP
membership records rather than publishing inconsistent state.


### Candidate checkpoint graphs before structural publication — 2026-11-17

Tier 1 graph preparation now reuses `snapshot_children` with explicit Area-root
collection replacements. `prepare_workspace_snapshot_graphs` consumes batches of
pinned source DOMs, sorted replacement arrays and sorted UUID/live-handle bindings.
It emits flat breadth-first WorkspaceGraph rows plus aligned mutable JSON-node
borrows. The current Area memberships and checkpoint source remain untouched.
This permits candidate cache indexes to be built before the durable/native cut.

Contract: at most 64 roots, 100,000 aggregate nodes and supplied identity rows,
ownership depth 64; distinct document IDs and native ownership. Reject missing or
mismatched UUID/type/ResRef bindings, stale native handles, shared ownership,
unsorted/duplicate collections or identities and limits atomically. Caller owns
source byte/event limits and removed-subtree comparisons. Supplied bindings may
include removed nodes; only nodes reachable in the candidate source are emitted.
Candidate child pointers borrow the staged arrays and remain stable when those
JSON arrays swap into source fields. Owners must keep that storage pinned.

Cost: breadth-first traversal, binary lookup in UUID-sorted bindings per child,
and sorting live handles once to reject ownership duplication. No DOM clone,
serialization or native mutation. Pointers are necessary borrows into existing
JSON storage for later field updates; graph relationships remain numeric indices.
No latency claim. Reuse avoids a separate native ownership walker or temporary
Area mutation just to inspect the post-edit shape.

Evidence `membership-candidate-graphs/`: 50 checkpoint/admission, 20 identity,
25 existing graph and two membership-codec tests pass (97 total, zero skips).
New coverage prepares removal while the native creature remains attached,
prepares the complete nested graph from replacement values, rejects missing
bindings and shared ownership without replacing prior output, and verifies child
pointers survive source collection swap. Build at `-j2`, formatting, diff and
129-command ledger checks pass. No install or GUI/GPU launch.

Still open: constructing the complete checkpoint transaction (depth/live-order
indexes, document budgets and refreshed identity tables), then coupling its
publication with native membership/tile changes, durable history and retention.
Production deletion remains gated.


### Replacement durable identity tables — 2026-11-17

Tier 1: `prepare_workspace_snapshot_identities` derives owned replacement
WorkspaceDocumentIdentities from trusted, unmodified candidate snapshot graphs.
It reuses existing path validation, UUID extraction and native handle validation;
no UUID generation, native mutation or JSON serialization. Tables contain only
candidate-reachable descendants, with UUID-sorted rows and handle-sorted indexes.
They remain private until matching structural publication and confer no grants.

Batch contract: <=16 native Area paths and <=100,000 aggregate nodes, aligned
output tables; nonzero world/current manager, matching instance graphs, valid
node/JSON alignment, current nonnil UUIDs, distinct paths and native ownership.
Failures preserve all previous tables. Input JSON pointers are borrowed during
preparation; outputs own strings/indexes and retain only existing live handles.
Objects stay pinned until publication. Cost is linear field reads plus sorting
UUID/handle rows, paid on the server owner thread. No performance claim.

Evidence `membership-candidate-identities/`: 51 checkpoint/admission tests,
20 identity tests, 25 graph tests and two membership-codec tests pass (98 total,
zero skips). New coverage verifies removal makes an old item UUID unresolvable,
restoration maps that same UUID to a new native item handle, reverse lookup returns
the original durable target, invalid path preparation preserves prior tables, and
native Area membership remains unchanged. A UUID ranges-comparator build error
was corrected to the existing explicit comparator style. Final `-j2` build,
format, diff and ledger checks pass. No install or GUI/GPU launch.

The pieces now produce source replacements, candidate graphs and replacement
identity tables before publication. The next integration remains the checkpoint
transaction: depth/live-order indexes, complete document budgets and joint
publication guards, then native/tile/history/retention coupling. Production
membership editing is still gated.


### Combined structural checkpoint transaction — 2026-11-17

Tier 1 integration under the lifecycle contract. The explicit
`prepare_workspace_membership_checkpoints` entry point now uses the existing
PreparedWorkspaceCheckpointUpdates token for membership records and optional
coupled tile fields. Ordinary field-only preparation still rejects membership
records. Inputs include mutable, pinned identity-table destinations and sorted
candidate UUID bindings aligned with operation owners. This is checkpoint
preparation, not authorization or native membership admission.

Preparation stages affected collection replacements, candidate graphs, JSON-node
borrows, absolute JSON depths, handle-sorted indexes and owned replacement identity
tables. Existing metric calculation checks resulting complete document/aggregate
byte/event budgets; combined affected/unaffected graphs enforce the node budget.
The source DOM, identity tables and native objects remain unchanged. The token
retains exact destination addresses only across the exclusive prepare/accept/
publish interval; caller storage, source/service/profile generations and native
lifetimes must stay pinned.

Publication checks generations, field destinations, identity destinations and
candidate live handles before its first store. It then swaps prepared collections
and tile leaves and moves graph/depth/live-order/identity replacements without
allocation, followed by one source-generation increment. Stale tokens reject
before touching old DOM pointers. The caller must publish matching native
membership/tile state within the same accepted exclusive interval. Pending
baseline accounting and ordinary source reservations continue through the existing
checkpoint machinery.

Cost: affected collection copies, candidate graph/identity indexing and bounded
JSON-depth traversal, with no whole-Area cloning or serialization during prepare.
Publication is preallocated swaps/moves. No performance claim. Reusing the existing
token removes separate publication epochs that would otherwise invalidate one
another when membership and tile fields belong to the same operation.

Evidence `membership-checkpoint-transaction/`: 52 checkpoint/admission tests,
20 identity tests, 25 graph tests and two membership-codec tests pass (99 total,
zero skips). The new integration test removes a creature and changes a tile,
publishes the matching cache and empty descendant identity table, rejects a stale
second token, restores both to exact original JSON, then changes a nested item and
recaptures the creature archive through rebuilt indexes. Failed archive preparation
preserves an earlier ready token. Build at `-j2`, formatting, diff and command
ledger checks pass. No install or GUI/GPU launch.

Still required: durable lifecycle coordinator/native publication, bounded history
retention and inverse/version policy, grant revocation, restart replay, sparse
membership delivery and editor gesture routing. The checkpoint test supplies
matching native stores explicitly; it does not prove a durable delete/undo flow.
Production membership editing remains gated.


### Detached-subtree retention planning — 2026-11-17

Tier 1 ownership-policy prerequisite: `plan_workspace_membership_retention` uses
existing ObjectHistoryReference keys and flat root/dependency rows. A root may
have several history dependencies across streams. Retiring one dependency keeps
it; retiring the last produces a release handle only when detached. Attached
roots remain owned by the Area. The planner never destroys or takes ownership of
objects; the future coordinator must publish the plan after durable history
acceptance and consume its release list exactly once.

Contract: existing sorted unique roots/references, <=100,000 retained native
objects/reference rows, <=128 updates/additions/retired references per batch.
Updates carry post-publication attachment and admission-derived native/archive
byte charges; every updated root requires a surviving dependency. Ordinary field
history retirements with no subtree dependency are inert. Root charges plus owned
vector capacities and supplied other-history bytes must fit the existing 512 MiB
history budget. Other-history bytes exclude the table being replaced. Duplicate,
unknown-root, invalid or over-budget requests preserve previous output.

Cost: copy bounded flat metadata, apply root updates, sort dependency rows and
compute final dependencies. Native objects/archives are not copied. Full metadata
candidate copying is deliberate for transactional staging; latency is unmeasured.
There is no new object identity or per-object shared_ptr allocation. Admission
still must derive conservative native/variable-payload charges from actual profile
layouts and authored data; the planner enforces supplied charges, not their truth.
This does not yet establish a production native-retention owner.

Evidence `membership-retention-planning/`: 53 checkpoint/admission tests,
20 identity tests and two membership-codec tests pass (75 total, zero skips).
The expanded `membership-retention-transitions/` rerun passes all 53 checkpoint
checks after adding first-insertion and attached-state transition assertions.
Coverage verifies cross-stream last-dependency release, attached non-destruction,
duplicate/budget rejection, prior-output preservation and unchanged native object
counts. Byte charges in the test are explicitly synthetic, not measurements.
Build at `-j2`, format, diff and command-ledger checks pass. No install or GUI/GPU
launch. Durable ownership publication, measured charging, history effects and
client delivery remain open.


### Shared fixed-layout charging — 2026-11-17

Tier 1 reuse: extracted existing blueprint admission's fixed-layout calculation
into `measure_workspace_object_layouts`. Blueprint callers now use a batch-of-one
wrapper over that same implementation. Up to 128 placed-object types produce
aligned uint32 byte charges; duplicate types reuse a per-call cache. Charges retain
existing native sizeof/ObjectArrayPayload and reflected aligned PropsetHeader +
StructDef size accounting, including persistent and transient schemas. Invalid
types, mismatched spans or layout limits preserve prior output. No NWN schema
names or rule constants were added.

This intentionally measures FIXED layout only. Native dynamic components, VM
storage, allocator overhead and retained archive strings are excluded. It must
not be used as the complete subtree charge. Existing PropsetPool/component APIs
expose aggregate retained storage, not a complete per-subtree measurement; the
next accounting work must address that without inventing a byte multiplier from
JSON size. Retention admission/publication remains gated.

Cost: one reflection pass per distinct type (nine supported placed-object types)
per batch, bounded stack output/cache tables and the existing propset-type scratch
vector. This removes a duplicated future retention calculation; no latency claim.

Evidence `shared-native-layouts/`: 54 checkpoint/admission checks and all 30
CatalogBlueprintReading/Loading checks pass (84 total, zero skips). New coverage
checks repeated types, non-native-only charges, invalid types and atomic span
failure. Existing tests verify charge changes for newly registered persistent and
transient profile layouts and rejection of changed frozen layouts. Build at `-j2`,
format, diff and ledger checks pass. No install or GUI/GPU launch.


### Per-owner dynamic component storage — 2026-11-17

Tier 1 accounting extension in the existing component store. ObjectValueComponent
already owns an object-to-node index, including nested arrays and allocations that
remain after parent values are cleared. Its new `measure_objects` batch query,
forwarded by PropsetPoolManager::measure_object_storage, uses that index rather
than walking currently reachable propset values or scanning the whole pool.

Input: <=128 ObjectHandles and aligned ObjectValueStorage output rows. Output
counts all arrays and their concrete retained bytes plus the owner's node-index
vector capacity. Missing owners produce zero storage (not a live-object check).
Invalid spans/internal indexes or byte overflow preserve prior output. Duplicate
requests repeat the same charge. Owner lifetime and component storage must remain
unchanged during this synchronous const call. Fixed stack staging avoids allocation.

Cost: one existing owner hash lookup per request and a linear walk of that owner's
node indices; each node uses the existing concrete-array retained_bytes method.
The object/array pointers are existing storage, not new ownership indirection.
No timing/performance claim. This measures owned component array storage, not
shared entry/hash-table capacity, arbitrary VM references, native components,
allocator overhead or retained archive strings. Those distinctions remain required
before declaring a complete retention admission charge.

Evidence `object-component-storage/`: 67 native propset/text edit tests and
54 checkpoint/admission checks pass (121 total, zero skips). New tests verify
owner isolation, repeated requests, growth, retained capacity after clearing,
unchanged measurements/global state, invalid-span atomicity and zero owner charge
after native destruction. A nested array test counts four nodes and preserves the
same charge after parent clear, then reports zero after owner release. The profile
fixture is package-defined and does not load NWN schemas. Build at `-j2`, format,
diff and ledger checks pass. No install or GUI/GPU launch.

### Native local-variable storage accounting — 2026-11-17

Tier 1: deleted subtrees retain native local-variable tables as well as propset
arrays. LocalData now exposes a const retained_bytes singleton introspection query,
following LocString's conservative capacity accounting. It uses the vendored
Abseil AllocatedByteSize query for table storage and adds each live key/string
capacity including terminators. Inline string capacity is conservatively counted;
sizeof(LocalData) and allocator overhead are excluded. Overflow saturates to
size_t maximum for rejection by admission. No data or ownership is changed.

Cost is a linear table traversal without allocations, on the owner thread while
the table is stable. This reuses existing storage introspection rather than
estimating table metadata or introducing a second allocation tracker. No latency
claim. Aggregating native components into a complete retained-subtree charge and
connecting that charge to deletion admission remain unfinished.

Evidence: local-variable-storage/ runs all 15 LocalDataJson/ScalarVariablesTest
checks with zero skips. The new regression covers long names/values, repeated
non-mutating measurements, clearing a string slot while retaining its integer
sibling, and removal of the final slot. rollnw_browser_test builds at -j2.
No install or GUI/GPU launch.

### Native component storage batch — 2026-11-17

Tier 1: measure_workspace_native_storage accepts <=128 live placed-object handles
and aligned size_t output rows. It counts native name/comment capacities, present
component row sizes, local-variable retained storage, and buffer capacities for
geometry, visual models/lights, item properties/icons, inventories/store filters,
and ability loadouts. Fixed native/propset layouts remain separately measured.
Invalid/stale handles, unsupported types, span mismatch or arithmetic overflow
reject the complete batch without changing output. Calls require a stable
owner-thread interval; no object mutation, allocation or ownership change occurs.

Cost: existing indexed component lookups per handle and linear text traversal,
with 128 stack-staged output rows. Existing component borrows are used transiently
because the component system owns those allocations; no new pointer graph is
introduced. Simplification reuses component lookup and retained_bytes APIs rather
than maintaining a parallel allocation registry. No measured latency claim.

This is not yet the complete retention charge: shared component pool slack and
indexes, TextRef storage, effects/VM references and allocator overhead are excluded.
Those exclusions must be resolved in admission policy before production deletion.

Evidence native-component-storage/: all 55 checkpoint/admission tests pass, zero
skips. New coverage verifies reserved text/geometry/local storage, owner isolation,
duplicate queries, unchanged object count, and atomic invalid-handle/type/span
failure. Build passes at -j2. No install or GUI/GPU launch.

### Cold removal replay integration — 2026-11-17

Tier 1 integration under the lifecycle contract. Startup recovery now routes RNOP
membership records through replay_workspace_removals instead of the ordinary
field-only replay entry. This increment accepts removal rows only; restoration or
mixed-direction records reject before mutation. It does not enable live deletion.

Input is an already-durable bounded RNOP record, exact recorded document paths,
current profile bindings/version ledgers, mutable identity tables and the cold
checkpoint cache. Resolve Area/member UUIDs, validate/normalize archives within
the existing 4 MiB bound, compare current captured subtrees, prepare native
removals, prepare optional tile edits through ordinary profile validation, then
prepare structural checkpoint/index replacements. All preparation precedes native
stores. Publish tiles/memberships/cache in the exclusive owner interval and destroy
detached roots and descendants. No personal undo ownership survives cold replay.
Unexpected publication failure requires discarding the fenced host; detached
roots are cleaned up even then. There is no transport or peer admission here.

Cost: bounded archive parsing/normalization, existing source collection copies
and graph/index rebuilds, plus native collection shifts/destruction. Reuses the
existing removal, field and checkpoint transforms instead of a second serializer.
No performance claim. Native pointer borrows remain confined to the synchronous
owner-thread interval. Runtime schemas and existing profile validation remain
authoritative; there are no NWN field names in the replay implementation.

Evidence cold-removal-replay-final/: 57 checkpoint/admission, two membership codec
and 20 identity tests pass (79 total, zero skips). New coverage checks nested
subtree destruction, UUID-table retirement, unknown-source preservation, duplicate
replay rejection, compact/indented archive equivalence, changed archive rejection,
and successful coupled tile/removal publication. Invalid expected tile values
leave membership, cache and tile values unchanged. Build at -j2 passes.

Still open: restoration/mixed-direction replay, profile-coordinated occupied-door
exclusions, actual journal/restart integration tests, live history ownership and
client delivery. Ordinary tile validation deliberately still rejects occupied-hook
geometry changes; this must be connected before accepting those coupled records.
No install or GUI/GPU launch.

### Cold restoration replay integration — 2026-11-17

The cold replay entry is now replay_workspace_memberships and supports uniform
removal or restoration batches. This supersedes the removal-only restriction in
the preceding increment. Mixed-direction records still reject before mutation.
The production live-edit path remains gated.

Restoration reconstructs detached roots through the existing bounded native JSON
loader, validates destination collisions and insertion positions, and combines
existing document UUID bindings with reconstructed subtree bindings. Optional
tile fields and source/identity replacements are prepared before publication.
Ownership transfers to Areas when native insertion publishes; every preparation
failure destroys newly reconstructed roots. Post-publication failure still requires
discarding the fenced host, preserving Area ownership for teardown. No retained
personal undo is reconstructed across server lifetimes.

Cost: bounded detached native graphs, candidate identity vectors, existing
source-collection replacements and ownership validation. Existing reconstruction,
collision and checkpoint code is reused. No latency claim; repeated graph walks
remain a potential measured optimization, not grounds to weaken validation.
Owner-thread lifetime and input budgets are unchanged.

Evidence cold-membership-replay/: all 57 checkpoint/admission, two membership
codec and 20 identity checks pass (79 total, zero skips). Expanded tests replay
deletion then restoration of a creature with nested inventories, verify fresh
live handles and preserved UUID/source data, and reject duplicate restoration
without changing native object count. Coupled tile reversal passes; a bad expected
tile value after reconstruction leaves no new native objects, membership, tile or
checkpoint changes. Build at -j2, diff and command-ledger checks pass.

Still required: actual journal/restart integration evidence, mixed-direction
transactions, occupied-door exclusions, live history ownership and client delivery.
No install or GUI/GPU launch.

### Membership journal recovery through the real host — 2026-11-17

Tier 1 verification closes the gap between direct replay calls and startup
orchestration. The existing WorkspaceTypedStartup fixture supplies a separate
startup_replay_test profile, a native Area/Item with persistent UUID and unknown
source fields, and the real rollnw-server executable. No NWN propset schema is
loaded by that fixture profile. Four tests journal two committed records without
checkpointing, close storage, and start the headless host:

- Removal followed by restoration preserves the original document.
- Restoration into an empty baseline followed by an ordinary typed field edit
  resolves the restored UUID and persists the edited value.
- An ordinary field edit followed by removal persists an empty object collection.
- Invalid restoration after a valid removal refuses readiness, preserves the
  original source file, and leaves both durable records/receipts recoverable.

Each successful scenario verifies the checkpoint before readiness, stops the host,
reopens storage to verify commit/files sequence 2, no pending files, empty dirty
and recovery queues, and retained receipts. A second real host boot must preserve
identical checkpoint bytes. Unrelated module bytes remain unchanged. The fixture
reuses the existing bounded startup wait and CPU-only server process lifecycle;
no production protocol or GUI changes were required.

Evidence membership-host-recovery-final/: all four tests pass, zero skips. The
server and transport-test targets build at -j2; diff and 129-command ledger checks
pass. This proves replay of an already-committed uncheckpointed tail, not forced
termination during a live membership edit or during checkpoint draining. Those
fault-injection/live-authoring checks, mixed-direction membership transactions,
occupied-door exclusions, retained live undo ownership and client delivery remain
open. No install or GUI/GPU launch.

### Coordinated tile-removal profile context — implementation contract

Tier 2 boundary extension, scoped to existing prepared removals. Input: existing
sorted candidate tile rows plus <=128 sorted unique live ObjectHandles whose
removal the server coordinator has already prepared in the same exclusive owner
interval. Output: the existing profile Validation status/diagnostic. The borrowed
handle span is synchronous; script arguments own their arrays through the call.
No wire format, peer grant or core RPG policy changes. Ordinary calls pass empty
context. Core validates bounds/liveness/order; NWN filters relevant doors in its
own adapter and reuses the existing occupied-hook exclusion validator.

The optional fifth validate_tile_rows argument is array!(object). Existing
four-argument profiles remain valid for empty context but reject nonempty
context; omission cannot silently bypass profile policy. Cost: <=128 handle
copies and profile-array elements per coordinated batch, plus existing per-Area
hook traversal. No latency claim. This removes the need for a parallel tile
validator or temporary mutation of live Area collections during preparation.

Done for this increment: ordinary occupied-hook edits still reject; exactly
prepared removed doors permit the coupled change; stale/duplicate context rejects;
legacy hooks reject context they cannot inspect. Restoration hook placement,
mixed-direction collection transactions and live admission remain separately gated.


### Coordinated tile-removal context — verified 2026-11-17

The prepared removal coordinator now forwards its sorted live root handles through
workspace/object/tile preparation to the selected profile validator. The shared
runtime validates the <=128 handle bound, strict ordering and liveness; ordinary
edits supply no removals. NWN's adapter selects only doors actually belonging to
the candidate Area and reuses occupied-hook validation. No peer message can
supply this internal context. Four-argument profile hooks remain usable for
ordinary edits and explicitly reject nonempty context.

The coordinator regression proves that removing an unrelated creature does not
permit an occupied tile height change and leaves both collections and the tile
unchanged. Removing the occupied door together with the height change succeeds,
retires the door handle, preserves the creature subtree and publishes the exact
expected native JSON checkpoint. Runtime tests additionally cover a five-argument
non-NWN hook, legacy-hook rejection, oversized/duplicate/stale context and context
without tile rows.

Evidence: `tmp/server-client-verification/coordinated-tile-removal/` contains
58 checkpoint, 10 terrain-profile and 2 membership-codec checks, all passing with
zero skips. `coordinated-tile-removal-regressions/` contains 29 operation and 67
native-edit checks, also passing with zero skips. The workspace-targets build
passes at `-j2`; whitespace and the 129-command ledger checks pass. No performance
claim, install or graphical validation. The direct native adapter test source was
updated for its fifth argument but its separate `rollnw_test` target was not run
in this increment.

This closes removed-door exclusion in cold coordinated replay only. Restoration
hook placement, mixed-direction transactions, retained live undo ownership,
production admission/client membership delivery and live-edit crash acceptance
remain open; destructive controls remain gated.

### Combined native membership transaction — implementation contract

Tier 1 extension within the existing Tier 2 lifecycle design. Live lifecycle
coordination needs removal and insertion in one preparation; two independently
prepared tokens cannot validate final indices against the same initial collection.
Use the existing AreaMembership storage transform, not a second owner/history
system. Input is one live Area plus two borrowed batches sorted by (type,index):
removals address original indices; insertions address final indices after removals.
Handles must be live and disjoint across both batches. At least one batch is
nonempty. Failure preserves membership values and prior output; capacity may grow.
Preparation owns copies and reserves final capacity; publication removes backwards
then inserts forwards without allocation. The existing direction API becomes a
thin wrapper over this combined batch path. Retention remains the caller's job.

Real data: Area stores nine typed pointer vectors; normal current calls use one
nonempty direction. Server batches cap roots at 128/16 Areas; local callers retain
the existing vector/storage bounds. Stable data is object type; volatile data is
membership/index. Reuse the typed collection visitor and FieldEditFailure mapping.
On Linux/Windows CPU, cost is row copies, sorted duplicate detection, scans of
insertion collections and existing vector shifts; reserve only the final size.
No measured latency claim. Native pointer borrows are required by existing Area
storage and confined to the exclusive prepare/publish interval. No event loop,
object destruction or competing mutation may intervene.

Simplification: one validator/publication path handles pure and combined batches;
no temporary Area mutation or rollback collection is needed. Done: replacement at
the same index publishes correctly, invalid final indices/duplicate handles reject
without mutation, stale preparation replacement preserves an earlier ready token,
and inverse combined batches restore original order and handles. This does not
by itself enable live deletion, mixed RNOP replay or client membership delivery.


Combined native membership implementation is in place. The direction overload
now delegates to the combined preparation, and publication uses separate removal
and insertion passes. Tokens own two row vectors (one empty for ordinary calls),
adding one vector header versus the prior representation. Final-size reservation
avoids reserving removed slots again. No latency measurement is claimed.

Evidence `tmp/server-client-verification/combined-native-memberships/`: 59
checkpoint and 2 membership-codec checks pass with zero skips. The new test proves
same-index replacement, inverse restoration with unchanged live handles and
nested inventory, cross-direction duplicate rejection, and rejection of an index
that is valid before removal but invalid afterward. Failure preserves an earlier
ready token. The workspace-targets build passes at `-j2`. The broader local
terrain/native-profile target is rebuilding; those checks are pending. Mixed RNOP
replay and live history/publication remain open.

#### Mixed journal record integration boundary

Inspection after the combined native transaction found that RNOP membership
validation currently orders rows by (owner,collection,index), ignoring direction.
Consequently a remove at original index 0 plus insert at final index 0 cannot be
represented, although both native and checkpoint collection transforms have the
right two-pass semantics. Before enabling mixed replay, define direction-aware
uniqueness/order and its version compatibility explicitly; preserve bytes and
acceptance for existing v8 pure-direction records. Do not merely remove the cold
replay direction guard. Reconstruction cleanup must destroy only newly allocated
roots on failure, and only removed roots after successful publication. Final UUID
bindings and view cuts must publish with the same combined transaction. This is
an implementation boundary still open, not evidence that mixed replay works.

Priority clarification: mixed-direction replacement is not a prerequisite for the
first production delete/undo gesture. Deletion is removal-only (plus optional
tiles), and its inverse is restoration-only (plus optional tiles); both already
have cold replay paths. Leave mixed records explicitly rejected until a concrete
operation needs them. Next production work is retained live history ownership,
structural guards/durable history, and client membership delivery on this existing
uniform-direction path. Do not expand mixed-codec/replay support ahead of usable
delete/undo merely because the native combined primitive now exists.


### Native membership local regression acceptance — 2026-11-17

The full `rollnw_test` target and its client/server dependencies build at `-j2`.
Review restored the direction path's single handle-buffer reservation in the
combined implementation, with an explicit checked total before allocation; the
incremental rebuild also passes. No new runtime or latency claim is made.

`tmp/server-client-verification/membership-local-regressions/` contains 49 local
terrain/door tests, six native NWN tile-profile validation tests, 17 existing
object-edit regressions, and 59 checkpoint tests: all 131 pass with zero skips.
This closes the pending CPU regression gate for the combined native preparation
and the direct native five-argument terrain validator. Existing deletion/undo
across authored object kinds and occupied-hook behavior remain covered. The
focused combined replacement/inverse regression also passes in the final build.
Formatting, whitespace and the 129-command audit ledger checks pass. No GUI/GPU
launch or install occurred. Production deletion/history/client delivery remains
unfinished; these local tests do not establish server UI acceptance.

### Live subtree retention publication — implementation contract

Tier 2 lifecycle integration, using the existing retention planner. Add an owned
flat retention table to WorkspaceAuthoring and a prepared publication token bound
to that table's mutation serial. Inputs remain <=128 root changes/dependencies/
retired history references per batch, <=100000 retained objects/references, and
the existing combined 512 MiB history budget. Charges are supplied by admission;
this increment does not invent missing native-storage charges or enable deletes.
The common current case has no retained roots and skips retention preparation.

Prepare copies/plans bounded metadata, checks live root handles and reserves all
metadata before SQLite acceptance. Discard is inert. Publish checks owner/serial,
exchanges the prepared table, then destroys last-reference detached roots exactly
once; attached roots remain owned by their Areas. Native destruction can invoke
callbacks, so failure after publication requires fencing/discarding the host, not
retrying the edit. The table is confined to the existing exclusive kernel/host
interval; ObjectManager must outlive it, and ordinary close explicitly releases
detached roots before state teardown. Fenced teardown remains world teardown.

Connect stream retirement, dead-owner history expiry, accepted edit eviction and
clean close to this owner. Prepare retirement metadata before durable retirement,
then publish only after success. Add a read-only prepared-history byte total for
combined admission budgeting. No new journal format or peer operation in this
increment. Cost on Linux/Windows CPU is existing linear retention planning plus
bounded metadata copies when retention is nonempty; destruction scales with the
released subtree. No frame-loop scan or performance claim.

Simplification: reuse the planner and existing history expiry lists; no parallel
undo stack, observer system or per-object heap owner. Done: detached roots survive
until their final dependency retires; attached roots are never destroyed; stale
or discarded preparations cannot release roots; explicit close releases detached
nested graphs; existing authoring/retirement regressions remain passing. Live
membership admission and measured charges still have to populate the table.


### Live retention publication and checkpoint evidence — 2026-11-17

WorkspaceAuthoring now owns the retained-subtree table. Prepared metadata is bound
to the table address and mutation serial; discarded/moved/stale tokens cannot
release native objects. Publication exchanges metadata before destroying roots
whose last dependency expired. Attached roots remain Area-owned. Clean close
releases detached graphs explicitly; destruction failures require host fencing.
The table is connected to durable stream retirement, dead-owner expiry and
accepted edit eviction. Ordinary edits without expiry only check the combined
budget; they do not copy unchanged retention metadata. Empty tables release their
metadata capacity. Preparation bounds are checked before visiting changed roots.

The three new owner tests exercise nested subtree destruction after the final
reference, attached-root survival, inert discard, wrong-owner/stale publication,
and close invalidating outstanding tokens. The charges in those owner fixtures
are explicitly synthetic. Production membership admission still must measure and
register roots/references; this increment does not enable deletion. Existing
ordinary-authoring tests exercise the empty-retention path, not a live deletion
through the UI. Destruction-callback fault injection remains unverified.

`tmp/server-client-verification/live-retention-checkpoint/`: 62 checkpoint/owner,
38 object-history, 12 durable-history, 29 authoring, two connected-authoring and
four real-host membership-startup checks pass (147 total, zero skips). Both
workspace targets and transport test targets build at `-j2`. Earlier final local
terrain/profile/object-edit/checkpoint validation passed 131 checks. Formatting,
whitespace and the 129-command ledger checks pass. No install or GUI/GPU launch.
This state is a development checkpoint; live deletion/history admission, measured
retention charging, membership view delivery and graphical acceptance remain open.

### Retained native effect storage (implementation in progress)

Tier 1 continuation of measured deletion admission. Existing
`measure_workspace_native_storage` batches at most 128 live placed handles into
aligned byte charges, staging all outputs until validation succeeds. It already
counts native component capacities but omitted the object's EffectArray and its
live effect payloads. ObjectBase destruction removes those effects, so retaining
the object also retains those allocations.

Extend that existing pass: charge allocated handle slots (including unused
capacity), each referenced Effect's fixed inline storage, and its string
capacities including terminators. Resolve typed handles through EffectSystem;
stale references reject the entire measurement. Duplicate references conservatively
count twice. Add only EffectArray::capacity, following its existing size accessor;
no separate accounting subsystem. The getter observes one container, not a
transform, so singleton semantics apply.

On Linux/Windows CPU this adds a linear pass over attached effects and four
string capacities per effect, with no measurement allocations. Runtime timing
is unmeasured. Shared pool slack, allocator overhead, service-owned TextRefs and
VM references remain outside this partial native charge. Do not treat it as RSS
or a complete subtree admission charge. The regression adds a real effect with
a 4096-byte string, verifies exact charge and duplicate batch rows, then removes
it and verifies retained handle capacity remains charged. Build and checkpoint
suite are required before accepting this increment; live deletion stays pending.

Verification: `rollnw_workspace_targets_test` builds at `-j2` and
`tmp/server-client-verification/retained-native-effects-final/` passes all 62
checkpoint tests with zero skips. The regression additionally corrupts an effect
handle, verifies rejection preserves every output row, then restores the handle
and checks removal accounting. No GUI/GPU or install was run. Final subtree
charging still needs GC-backed propset strings and integration into live removal
preparation; this evidence proves only the native effect accounting increment.

### Measured removal preparation and propset strings

Tier 1 integration within the existing Tier 2 lifecycle contract. Inputs are the
existing 1..128 granted captured roots, at most 16 Areas, with <=4 MiB archives.
The common case is a few roots with nested inventory objects. Existing graph
collection validates each tree; aggregate nodes remain <=100000 and a final
sorted handle pass rejects overlap between trees. No new ownership model.

Preparation now emits sorted `WorkspaceRetainedSubtree` rows alongside archives
and native removal tokens. Charge each archived string capacity, fixed native
and reflected propset layout, native component/effect capacities, component-array
storage, and GC-backed propset strings. A string view charges its entire backing
allocation, not its visible length. Shared backing is conservatively charged per
reference; service-owned TextRefs, interned strings, pool slack/indexes and native
allocator overhead remain outside this logical ownership charge. This is not an
RSS limit. The combined root charge rejects above the existing 512 MiB history
budget; history metadata and other entries still require the retention planner's
combined budget check at live admission. Archive copies in history may therefore
be conservatively charged again.

Reuse `measure_object_storage` with a Runtime-aware overload, retaining the
component-only query for existing callers. `Runtime::measure_strings` validates
<=128 descriptor/backing references and string extents before publishing aligned
byte charges. No VM allocation, garbage collection, mutation or native pointer
retention occurs during measurement. Missing propset rows charge zero; removal
preparation establishes live handles separately. Invalid heap references and
arithmetic overflow reject atomically. Native pointers are temporary borrows
into existing storage on the exclusive owner thread, never persisted identity.

Cost on Linux/Windows CPU: bounded graph traversal and owner/field scans, plus
O(nodes log nodes) overlap checking and O(nodes) temporary handles. No performance
claim is made; timing remains unmeasured. This deliberately reuses the existing
graph/measurement transforms rather than introducing a separate memory tracker.
Tests must cover full backing retained by a one-character view, malformed
backings/extents, duplicate owners, unchanged outputs on failure, and actual
three-object removal charges. Production request admission and client delivery
remain subsequent integration work.

Verification: `rollnw_workspace_targets_test` and
`rollnw_workspace_transport_test` build at `-j2`. The final runs in
`tmp/server-client-verification/measured-removal-storage-final/` pass 62 checkpoint,
68 native-edit and 38 history checks. `measured-removal-host/` passes four actual
headless-host membership recovery scenarios and 29 ordinary-authoring checks:
201 total, zero skips. The removal test passes measured rows directly into the
retention planner and verifies combined-budget rejection preserves its output.
The initial run caught a zero temporary graph-document ID; the corrected isolated
collector uses local ID 1 without changing document paths or durable identities.
No GUI/GPU, installation, commit or push was performed. Live client deletion,
retained-history acceptance/publication and membership delivery remain open.

### Native structural capture guards

Tier 1 continuation toward live history. ObjectHistory currently retains field
partitions, but membership history additionally requires parent-collection guards.
Byte equality and an unchanged index alone miss remove/restore ABA transitions.
Use the existing Area lifetime and prepared native membership transform rather
than adding a separate server hash table or widening document revisions.

Each Area has nine nonserialized uint64 revisions (72 bytes), one per existing
placed-object collection, starting at 1. Preparation checks touched counters for
exhaustion and stages a nine-bit mask. Publication increments each touched
collection exactly once, including combined removal/insertion batches. Other
collections and ordinary field edits leave those counters unchanged. Discard and
failed preparation do not change counters. Native Area clear advances nonempty
collections, saturating rather than wrapping because destruction cannot fail.
Direct vector writes remain initialization-only for guarded authoring; any new
live mutation route must use prepared membership publication. This is not a claim
that all gameplay direct-write routes have already been migrated.

Server removal captures carry the live collection revision; exact recapture
comparison rejects structural round trips even when source bytes, handles and
indices match. These counters never enter native JSON or RNOP: recovery starts
new native lifetimes and must derive fresh guards. Persistent identity remains
path/UUID, live identity remains ObjectHandle. The first history integration must
retain and rebase these guards along with membership effects; it cannot infer
permission from them.

Cost: 72 bytes per Area, a bounded nine-entry scan per publication and no added
heap allocation. No latency claim. Existing native destination borrows remain
limited to the exclusive prepare/publish interval. Tests cover inert preparation,
exact same-handle removal/restoration, unchanged other collection counters,
stale capture rejection and nonwrapping counter exhaustion. Full personal-history
membership entries, durable history envelopes and live request admission remain
open; this change supplies their structural conflict guard on the actual native
publication and capture paths.

Verification: the workspace-targets build passes at `-j2` and
`tmp/server-client-verification/membership-structural-guards-final/` passes 63
checkpoint, two membership-codec and 38 history tests (103 total, zero skips).
The combined native replacement test verifies one increment per collection per
publication. The initial cold-removal test failed because replay constructed an
expected capture with revision zero; replay now derives fresh revisions from its
new live Area while continuing to compare the durable subtree archive. The cold
removal/restoration tests pass after that correction. Actual-host recovery and
local GUI regressions were not rerun for this revision increment; prior host
results cover the preceding measured-storage state. No GUI/GPU, install or commit.

Next implementation stays on live deletion: extend the existing ObjectHistory
entry/prepared-effect/guard machinery with collection membership effects and
bounded archives, then its durable history envelopes and authoring coordinator.
Use one guard per affected (Area handle, collection), not one increment per child;
multiple children in one collection share the same structural transition. Retain
existing request receipts, stream retention and personal compensation semantics.
Do not create a second independent undo ledger or expand mixed-direction RNOP
support as a prerequisite. The memory-accounting and structural-capture work above
is ready for that integration; it does not satisfy the live deletion gate alone.

### Membership partition in the existing live history owner

Tier 1 implementation step within lifecycle integration. Extend ObjectHistory's
existing entry, prepared token, receipts, retained-byte calculation, stream
retirement and compensation guards. Do not allocate another undo ledger.

Input: trusted, already-admitted native subtree archives, sorted membership rows
(<=128 children, <=16 Areas, <=4 MiB total archive text), and sorted used collection
transitions. Initial rows are removals only; selected same-stream compensation
builds the exact inverse from retained rows and active guards. All children use
one direction. This internal API does not replace permission, source-preserving
archive comparison, UUID collision or profile/hook admission. In particular,
redo's current authored-content comparison remains the coordinator's obligation.

Output: the existing PreparedObjectHistory owns prepared native membership tokens
and a candidate history entry with member records, collection transitions and
one active guard per collection. The entry owns archive strings; the separate
retention owner continues to own detached native subtrees. Preparation/discard
changes neither native membership nor history. Publication preflights history
serial, runtime generation, child liveness and collection revisions, then performs
reserved native publication and existing history publication. Logical retirement
reports the same references; it does not independently destroy retained objects.

Compensation preserves ObjectHandles and original operation identity. Consecutive
same-stream undo/redo rebases only matching active collection guards whose value
matches the selected transition's before version. Intervening structural changes
otherwise conflict; field CAS remains unchanged. Counter exhaustion rejects.

Cost: three additional vector headers per history entry, charged through existing
reserved header budgets, plus actual member/collection/guard capacities and
archive string capacities charged to existing per-stream/global limits. Preparation
copies at most the bounded admitted archives and prepares at most 16 native batches;
publication allocates nothing. Native pointer borrows remain owner-thread-only.
No latency claim. We reuse native preparation and history retention algorithms;
no callback interface, extra persistence identity or network protocol is added.

Until membership RNHS/RNHI encoding is implemented, durable history preparation
and retirement explicitly reject this partition instead of emitting incomplete
field-only records. No production handler invokes the new path yet. Verification
must exercise real native same-handle removal/undo/redo, stale publication,
same-stream guard rebasing, bounded retirement, and fail-closed durable encoding.
Next is durable membership history encoding and coordinator integration, not
additional accounting helpers or mixed-direction expansion.

Verification: `rollnw_workspace_targets_test` builds at `-j2`.
`tmp/server-client-verification/membership-live-history-final/` passes 41 history,
12 durable-history and 63 checkpoint tests (116 total, zero skips). Three new
history tests cover same-handle remove/undo/redo, preserved ready output after
malformed/oversized input, moved-from tokens, publication after an intervening
structural round trip, consecutive same-stream compensation rebases, remote
round-trip conflicts, cross-stream selection rejection and reference retirement.
The fixtures use explicitly synthetic admitted archive bytes; they do not prove
upstream archive/profile admission. Durable preparation rejects membership rows
without overwriting output. The native history path is not a production commit:
SQLite envelope encoding, admission/retention registration, coupled tile history
and client membership delivery remain unfinished. No GUI/GPU, install or commit.

### Work-in-progress checkpoint — 2026-11-17

The latest working tree adds version 8 membership history envelope encoding in
`workspace_history.cpp` and two tests in `server_workspace_history.cpp`. These
latest changes have not yet been built or executed. The 116-test evidence above
applies to the preceding implementation, not this encoder draft. Resume with
format/build checks and the history, workspace-history and checkpoint suites.
Live server admission and client delivery remain unfinished.

### Durable membership history envelopes verified — 2026-11-17

The checkpointed encoder now builds. Its test translation unit needed the complete
GffBuilder declaration for native serializer overload resolution; the archives
under test remain JSON. Added the explicit tuple include and formatted the draft.

RNHS/RNHI v8 carries membership collection guards after the existing columns,
while membership-free entries retain versions 1–7. RNOP v8 supplies native JSON
archives and path/UUID destinations. Detached roots resolve through their retained
live handles instead of requiring membership in the active Area identity table.
Guards are ordered by RNOP owner index and ObjectType. Preparation owns its output,
rejects invalid archives/identities atomically, and retains the existing 128-member,
4 MiB RNOP and 64 MiB prepared-history limits. Coupled field/membership entries
remain rejected pending lifecycle coordination. No new wire or storage subsystem.

Evidence: `tmp/server-client-verification/membership-history-v8/` contains 41
object-history, 14 workspace-history and 63 checkpoint tests: 118 passed, zero
skips. Tests cover v8 layout, unknown archive fields, detached undo capture,
same-stream metadata rebasing, retirement bytes and mismatched UUID rejection;
existing envelope regressions also pass. CPU target built with `-j2`; no GUI/GPU
launch. Encoding cost is bounded by archive bytes plus guard rows; no performance
measurement or latency claim is made here.

This supersedes the checkpoint's unverified-encoder status. Production lifecycle
admission, atomic SQLite acceptance/retention publication and client delivery
remain unfinished; these tests do not establish accepted live deletion.

### Membership SQLite/publication integration — 2026-11-17

Tier 1 verification of the existing components together: one granted Area item,
source-preserving JSON, measured retained storage and common membership history.
The new WorkspaceOperations test prepares history, checkpoint/identity replacements
and retention before committing RNOP and history through the real WorkspaceStore.
Only after committed acceptance does it publish native ownership, checkpoint
identities and retained roots. Undo repeats that transaction and restores the exact
live ObjectHandle. Duplicate commits return the retained receipt without another
commit; reopening SQLite preserves both RNOP records and the exact final history
metadata (verified by guarded retirement). Attached roots survive retention close.
No new protocol, coordinator abstraction or storage path was introduced.

The first run found a temporary-string lifetime bug in the test's borrowed source
path. It now borrows the fixture's static path. Final evidence:
`tmp/server-client-verification/membership-history-store-final/`: 30 operation
suite tests passed, zero skips. CPU target built with `-j2`, no new warnings.
Cost is two synchronous SQLite commits in this integration test; latency was not
benchmarked. Existing admission/archive/history caps and ownership contracts apply.

This proves component compatibility under a real store, not peer admission. Next:
route bounded membership requests through WorkspaceAuthoring with exact session
grants and receipt identity; stage candidate bindings and measured retention in
that production coordinator; publish membership view changes to subscribers.
Coupled tile/membership history remains an additional required integration.

### Membership request identity and wire contract — 2026-11-17

Tier 1 step within the lifecycle subsystem. Existing RNWI identity/codec and
WorkspaceAuthoring receipt lookup are reused; no second transport or receipt
mechanism. RNWI v8 `remove_members` carries 1..128 sorted unique Area/object pairs,
collection revisions, original indices and canonical SHA-256 subtree digests.
At most 16 Areas, globally unique children, revisions 1..UINT64_MAX-1. Assignment
columns are empty in this version. Ordinary assignment/compensation bytes remain
unchanged. Rows contain no JSON archives; server capture/admission must recapture
exact source-preserving archives and compare these digests before preparing edits.
This avoids transferring complete subtrees to the client simply to delete them.

The common case is a small selected batch. Validation scans bounded contiguous
rows (duplicate-child checking is bounded quadratic at 128); wire storage is 96
bytes per row plus existing header/discards, under 16 KiB for 128 rows without
large discard lists. Cost is paid on the host/client CPU per request; latency is
unmeasured. Invalid shape, unsupported member type, noncanonical digest, excess
Areas/counts, stale-shaped handles and truncated/version-mismatched frames reject
without output publication. Actual liveness and permissions remain admission work.
Owned requests outlive decode; no borrowed archive or native pointer crosses wire.

Production authoring explicitly fails closed for this kind after trusted-stream
receipt lookup, until its preparation/publication and subscriber path are wired.
Do not expose a destructive client control yet. Coupled tile/removal requests
remain required by the broader plan; standalone v8 is not their substitute.

Evidence: both workspace test targets built with `-j2`; existing test warnings
remain. `tmp/server-client-verification/membership-intent-v8/` records 54
codec/history adapter tests and 29 authoring tests passing (83, zero skips).
New tests cover 128-row round-trip, every truncated prefix, identity contribution
of each comparison, duplicate children, 17-Area rejection, invalid kinds/versions,
empty/mixed payloads and revision bounds. The first compile caught ObjectID enum
conversions in the new tests; corrected explicitly. No GUI/GPU launch.

Server-side capture now exists on WorkspaceAuthoring: `capture_workspace_removals`
uses exact sorted (Area,object) grants, validates live direct ownership before
adoption, and reuses checkpoint-source archives for digests. It accepts 1..128
members across <=16 Areas and returns owned revision/index/digest comparisons.
It does not consume an edit sequence or detach objects. Missing UUIDs may use the
existing durable bootstrap path; clean adopted sources are released after capture.
Failure leaves output unchanged. Peer capture now routes through this API and
retains exact removal grants in the existing per-connection field grant storage.

Cost: native graph validation visits the selected Area graphs (existing 100,000
node/depth caps), then source capture encodes/hashes only selected subtrees under
the 4 MiB aggregate archive cap. Existing dirty source data is reused. This is a
cold capture operation, not a per-frame transform; latency is unmeasured. Native
pointers stay inside existing graph/serialization APIs on the exclusive owner
thread. No new ownership traversal or archive format was added.

`tmp/server-client-verification/membership-capture-authoring/`: 31 authoring tests
pass, zero skips; transport target built with `-j2`. New checks prove the digest
includes an accepted uncheckpointed text edit and remains stable after checkpoint;
absent grants, stale epochs and wrong parents preserve source/commit/output state.
No GUI/GPU launch.

Peer routing evidence: RNWQ v9 queries carry sorted Area/object pairs (16 bytes per
target); RNWC v8 ready replies carry the same 96-byte comparison rows as RNWI v8.
Failed replies contain no comparisons and retain empty v1 encoding. Existing wire
versions are unchanged. Query/reply/intent validation and comparison codecs share
one implementation; the Area/object pair now lives in the common workspace target
header rather than requiring the lifecycle implementation header.

Toolset capture requires current Area and placed-object scope; direct grants use
exact stored pairs. Server capture validates the actual parent before granting.
Revocation denies subsequent captures; closing the live toolset scope denies them
even if comparison grants remain remembered. No JSON archive crosses this boundary.
`tmp/server-client-verification/membership-peer-capture/`: 55 codec/history,
31 host authoring and 14 peer-authoring tests pass (100, zero skips). The new
connected two-peer test covers grant separation, revocation, automatic toolset
scope and scope closure, with a 133-byte one-member ready reply. Codec tests check
128-row payload sizes, every truncated prefix, mixed values and failed replies.
Both test targets built with `-j2`; no GUI/GPU launch. Wire cost is bounded by row
count; latency has not been benchmarked. No new permission model or transport.

Initial deletion is now accepted through the production WorkspaceAuthoring and
peer transport paths. It checks current grants and each captured Area/object,
index, collection revision and subtree digest; semantic failures receive durable
rejection outcomes. Exact retries precede current liveness/grant checks. Source
capture is shared with admission to avoid a second adoption path. Prepared
removal output now exposes the already-collected sorted descendant handles so
publication revokes detached field grants without another ownership traversal.

The owner prepares common history, source/UUID replacements, filtered root view
bindings, catalog source reservations and measured retained-subtree dependencies
before SQLite acceptance. It publishes these only after commit, marks the source
dirty, and keeps detached handles alive until history retention releases them.
Close checkpoints the removal and destroys detached roots. Catalog native-node
reservations remain conservative (not decreased on deletion); no memory saving or
latency claim is made. Source bytes are bounded by the existing archive/checkpoint
limits; temporary prepared data is owned across the exclusive owner-thread cut.
No new storage subsystem, commit protocol or UI control was added.

`tmp/server-client-verification/membership-production-removal/`: 34 authoring,
15 peer-authoring and four actual-host recovery tests pass (53, zero skips).
New checks cover accepted removal, exact retry after grant removal, unchanged CAF
before checkpoint, exact checkpoint contents, retained handle release on close,
stale subtree rejection/fresh recapture, SQLite failure before native publication,
peer isolation and revocation of detached field grants. Transport target built
with `-j2`; format and 129-command ledger checks pass. No GUI/GPU launch.

Remaining gates: production compensation verification, coupled tile/membership admission and sparse membership view
delivery. Initial structural publication currently uses the existing resync cut;
this is not final viewport acceptance. Keep the client deletion control disabled
until undo and viewer delivery are complete.

Checkpoint `3bb1f2ce4` preserved initial deletion and unfinished undo routing.
Subsequent verification (2026-11-17) routes membership undo/redo through production
admission and returns candidate identity bindings from restoration validation.
Restoration matches retained roots by owning document and UUID together; UUID
alone does not identify an object across documents. The UUID ordering uses the
existing identity-table comparator.

This continues the Tier 2 membership contract: bounded batches of retained roots
and durable owner/UUID rows produce staged native insertions and replacement
identity tables. These buffers live through the exclusive owner-thread commit
interval. Reuse of restoration's existing graph traversal avoids an additional
identity traversal; candidate tables require storage linear in destination and
restored descendant count on the server. No latency improvement is claimed.
Invalid owners, missing roots and identity collisions fail before durable commit.

`tmp/server-client-verification/membership-production-undo/`: 35 authoring,
15 peer-authoring and four actual-host recovery tests pass (54, zero skips).
The added production test exercises delete, checkpoint, undo, checkpoint, redo,
checkpoint, undo and close. It verifies exact original-handle retention, native
membership and checkpoint JSON membership at each step. The transport target
build passes with `-j2`; no GUI/GPU launch. This evidence establishes the basic
production compensation path, not complete compensation acceptance.

Follow-up failure and peer verification uses the same production admission and
temporary SQLite fixtures; no additional production abstraction was needed.
`tmp/server-client-verification/membership-compensation-failures/` passes 37
authoring, 15 peer-authoring and four host recovery tests (56, zero skips).
New cases prove that an accepted authored change after restoration prevents redo
from deleting that changed subtree, and that a SQLite journal insertion failure
during undo leaves native membership detached, history unchanged and checkpoint
bytes untouched while fencing the owner. Both run through real commits rather
than mocked outcomes.

`tmp/server-client-verification/membership-compensation-peer/` passes all 15
peer-authoring tests after extending the two-peer deletion scenario with wire
undo/redo/undo, exact retries, grant revocation, denial and reauthorization.
These checks cover explicit peer grants. A subsequent toolset scope test in
`tmp/server-client-verification/membership-toolset-scope-final/` passes all 16
peer-authoring tests. It proves stale-scope denial after deletion, undo with a
renewed live Area scope, redo denial after scope closure, and redo after renewal.
The fixture installs admitted subscription rows directly and validates interleaved
resync controls before reading correlated outcomes. It does not prove the client
resubscription UI or full wire subscription establishment. Those end-to-end checks
and cross-document UUID collision regressions remain unverified. Builds use `-j2`;
no GUI/GPU launch. Sparse client membership delivery and coupled terrain
operations remain separate unfinished gates.

### Selected display capture for sparse membership delivery (2026-11-17)

Tier 2 continuation. Inspection found that `workspace_views.cpp` already owns
the profile projections and bounded model/light/overlay capture used by area
views, but the entry point also validates and copies the complete tile grid.
Restoration needs selected retained roots, including detached objects before
native publication. Reuse the existing projections and capture loop; do not
capture a whole area and discard unselected rows.

The new `capture_workspace_object_visuals` batch accepts 0..128 unique live
placed-category handles and an explicit toolset-overlay selection. Input order
is preserved. The native owner pins the objects and prepared components for the
call; membership and peer authorization remain caller responsibilities. Output
`ViewObjectRows` owns objects, models, lights and optional overlay buffers with
local index ranges. It contains no grid, environment, native pointers or storage
identities. Invalid incarnation, stale/duplicate/unsupported handles, malformed
visuals or exceeded row/storage bounds reject the whole batch without replacing
prior output. Empty batches publish empty rows. Both ordinary full-area capture
and selected capture use the same internal object transform.

Cost on the server CPU: bounded handle copy/sort for duplicate validation plus
profile projection and linear capture of selected component rows. Output capacity
is capped at 16 MiB, with existing model/geometry row limits. Old output remains
alive until staging succeeds. Native pointer access is inherited from pinned
component lookup; published ranges are indices into owned contiguous arrays.
No latency claim is made. The full-area path retains exact overlay-count charging.
This removes tile copying and unselected object projection from selected capture,
without changing the existing wire format or enabling the deletion UI.

`tmp/server-client-verification/selected-membership-visuals/`: 21 workspace-view
and 59 subscription tests pass (80, zero skips), including exact full-area versus
selected-row equivalence across all nine placed categories, subset order/ranges,
detached capture, overlay opt-out, independence from invalid tiles/unselected
objects, empty batches and atomic rejection. Target build passed with `-j2`.

Next deliverables: bounded versioned membership delta encoding with removed
handles and selected inserted display rows; retained subscription continuity and
acknowledgment; client model preparation and atomic scene membership exchange.
Keep camera and surviving selection unchanged, clear deleted selection, preserve
old scene until inserted assets are ready, and never publish a partial update.
Existing resync remains fallback for unsupported cuts, not the final acceptance
path. End-to-end graphical validation remains open.

### Membership display wire contract (2026-11-17)

`AreaMembershipDelta` now has bounded batch codecs. RNWV v1 kind 18 contains the
existing context header, baseline sequence, Area handle, counted sorted removed
handles and selected inserted object/model/light rows. Flag 1 adds the existing
toolset overlay rows. It contains neither tiles/environment nor authored archives.
Removed and inserted owners must be unique and disjoint, with 1..128 total changed
owners. Insertions preserve sender order and use local buffer ranges. Baseline
must strictly precede the new sequence; matching an installed snapshot remains
the receiver installation gate, not a claim made by syntax decoding.

Full-area and membership codecs share object-row validation and field-by-field
serialization; existing area snapshot layout is unchanged. Invalid context,
handles, flags, versions, counts, ranges, duplicate/overlapping owners, truncated
or trailing bytes fail atomically across the entire batch. Existing UTF-8,
finite-number, model, light and overlay checks apply. Output owns strings and
rows after decoding; inputs are borrowed only for each synchronous call.

Server/client CPU cost is linear in encoded display rows plus bounded handle
sorting/search for uniqueness and disjointness. Existing 16 MiB per-payload and
aggregate batch wire/owned-storage budgets remain enforced before row allocation.
A single removal is 72 uncompressed bytes before transfer framing (verified by
test). This is a layout size, not a latency measurement. No alternative model
codec or per-widget protocol was introduced.

`tmp/server-client-verification/membership-display-codec-final/` passes all 188
protocol/transfer/interest tests (zero skips). New tests cover mixed display rows,
every truncated prefix, atomic multi-message rejection, corrupted headers/counts,
invalid visual ranges, overlap and the maximum 128 removals. Build uses `-j2`;
format/diff and command-ledger checks pass. The codec is not yet routed through
`ViewSnapshot`, transfer dispatch or subscription opt-in; those and retained-scene
installation remain next, so deletion still uses resync.

### Membership transfer integration (2026-11-17)

`ViewSnapshot` and RNWT transfer dispatch now carry `AreaMembershipDelta` as
kind 18. Sender and receiver reuse existing immutable encoded buffers, paced
chunk requests, compression, correlation, final receipt and lease handling.
No new queue/state machine was introduced. Membership transfers enforce the
16 MiB payload cap at announcement validation and receive storage admission;
only a fully decoded payload matching the expected context replaces output.
The installed snapshot remains intact on cancellation, expiry, stale keys,
oversized announcements and corrupt inner context. RNVI membership interest is
still rejected pending explicit subscription opt-in and continuity integration.

`tmp/server-client-verification/membership-display-transfer-final/`: all 190
protocol/transfer/interest tests pass, zero skips. New checks cover removal and
multi-chunk inserted display payloads, complete-only publication, duplicate final
parts, final receipts and the failure cases above. The initial run exposed a
separate RNWT decoder kind bound; both encoding validation and decoding now admit
the new kind while ordinary subscription opens remain rejected. Build uses
`-j2`; no GUI/GPU run. Owner/subscription publication and retained-scene client
installation are not yet connected, and the application still resyncs deletions.

### Subscription continuity for membership updates (2026-11-17)

RNVI v20 carries membership controls on an existing subscription. RNVI v21
explicitly opts an Area into spatial, tile and membership updates together;
membership-only subscription opens are rejected. Previous versions retain their
layout and opt-in meaning. `ViewAreaCut` can now retain an exclusive membership
change, and selection follows the existing <=8-cut contiguous revision chain.
Missing continuity, unsupported intervening kinds, invalid changed-owner counts
or mixed spatial/tile/membership cuts require resync. Output uses the installed
subscription context and baseline; gameplay selection strips toolset overlays.

Transfer completion still precedes installation acknowledgment. The pending
revision cannot become the installed revision until the matching kind/context is
received and applied. Repeated applied controls remain idempotent. GNS offers
compare the proposed membership payload with the currently selected authoritative
update, just as they do for spatial/tile payloads. No new transfer state machine
or independent membership grant was introduced.

Batch contract: existing peer/key spans produce caller-owned snapshots and status
rows; retained cut buffers belong to the authority until retirement. Selection
copies bounded changed-display rows only. It grants no newer scope. Cost is the
existing bounded cut scan plus selected payload copies; no timing claim is made.
Before production publication, authoring must reserve and account retained
membership buffer capacity across roots/cuts. Inspection of subscription opening
confirmed Area rows do not observe individual member handles: only selected
inspection/list/inventory views populate those dependencies. Retiring a detached
handle therefore needs no new Area observation table or acknowledgment rewrite.
The normal browser-open capability is not enabled by this increment.

`tmp/server-client-verification/membership-subscription-continuity/`: 191 protocol,
60 subscription, 37 authoring, 16 peer-authoring and four actual-host recovery
tests pass (308, zero skips). New cases verify explicit versions and interleaved
spatial/membership delivery, opt-out resync, wrong-kind rejection and exact
installation acknowledgment. Protocol, targets and transport test binaries built
with `-j2`, including client-core compilation. No GUI/GPU run. Next: durable
owner publication with retained-byte budget, then client snapshot/scene install
and browser capability negotiation. Deletion still uses resync in the application.
### Committed membership publication (2026-11-17)

`view_membership_updates` now prepares removal handles or selected restored
display rows before durable acceptance. The authoring coordinator moves these
cuts into the existing revision chain only after SQLite, native history,
checkpoint bindings and catalog retention publish successfully. Sequence comes
from the committed store revision. Unsupported display capture or retention
pressure logs the reason and retains the full-resync fallback; it does not
reject a valid authored operation merely because incremental display is unavailable.

Batch contract: <=16 unique root slots plus <=128 sorted unique trusted
(Area, object) targets, uniformly removing or restoring, produce one owned cut
per slot. Native objects remain pinned through preparation/publication. The
helper reuses selected visual capture, whose optional accounting output reports
conservative owned vector/string capacities. It does not serialize whole areas.
Removal payloads own handles only; restoration payloads own all display rows.

Retention is capped at 64 MiB across the authority and eight cuts per root.
Accounting includes fixed cut storage and vector/string capacity, conservatively
double-counting some inline storage. Preparation scans at most 64 roots × 8 cuts,
excludes only the oldest revision that matching publication will evict, and
charges new payloads before publication. Prior retained buffers remain alive
during staging: the retained cap is not a total process/temporary-memory claim.
Invalid batches, missing display state and budget excess preserve the previous
output; root vector capacity may grow before acceptance but revisions do not.
No measured latency claim is made. This separate helper keeps the coordinator
under the repository's approximate 1,500-line target.

`tmp/server-client-verification/membership-committed-publication/`: 61 subscription,
21 capture, 37 authoring, 16 peer and four host-recovery tests pass (139, zero
skips). New budget checks cover global pressure, oldest-cut eviction accounting,
duplicate-root rejection and preserved output. Production delete/checkpoint/
undo/redo verifies committed removal/insertion payloads and original handles.
Targets and transport builds passed with `-j2`; no GUI/GPU run. Area subscription
member-lifetime dependency was inspected rather than adding an unnecessary table.

Server publication is now connected. Normal browser opens still omit membership
opt-in until client snapshot validation and retained-scene installation exist.
End-to-end negotiated delivery and graphical acceptance remain unfinished.

### Atomic membership snapshot application (2026-11-17)

The shared display protocol now provides batch preparation/application against
previously decoded installed Area snapshots. Preparation verifies exact world,
subscription, Area and baseline, validates the delta and installed object ranges,
rejects missing removals and already-present insertions, then builds only new
object/model/light/toolset buffers. Surviving objects retain their order and
inserted objects append in delta order. Every referenced range and sound index is
rebased into the new buffers. Tiles, environment and tile metadata are untouched.
Application swaps all display buffers and advances contexts only after the whole
batch succeeds; a bad later row cannot partially publish an earlier row.

Input/output contract is <=16 matching snapshots/deltas, <=4096 resulting owners,
existing model/geometry limits and <=16 MiB aggregate staged owned storage.
Inputs are borrowed for the synchronous owner-thread call; outputs own their rows
and strings. The caller may prepare renderer resources from the delta before
calling application. The code reuses wire validation in sizing-only mode and
the existing object-range validation; no serialization round trip or native
object lookup is performed. Buffer counts are computed before allocation, with
owned capacity/string charging during construction. Error paths capture context.

Cost on the client CPU includes installed-row validation, bounded membership
lookups and copying surviving display rows into compact buffers; it is not a
constant-time update. Insert collision checks currently scan installed owners
(at most 128 × 4096 comparisons). No timing claim is made. The tile grid is neither
copied nor scanned by this transform. Existing installed buffers remain alive
until successful publication, so the staged cap is not total resident memory.

`tmp/server-client-verification/membership-snapshot-application/`: all 193
protocol/transfer/interest tests pass, zero skips. New cases cover mixed removed
and inserted models/lights/sounds/geometry, survivor order, rebased ranges,
unchanged tile allocation, re-encoding the result, stale contexts, unknown and
duplicate membership, malformed ranges and atomic multi-snapshot rejection.
Build uses `-j2`; format/diff/ledger checks pass. Browser transfer-state integration,
retained-scene installation and normal browser opt-in remain next.

### Browser membership receipt checkpoint (2026-11-17)

The browser now stages membership transfers on the existing Area update path.
An explicit installation applies the validated snapshot transform before queuing
the applied acknowledgement. Receipt alone preserves the installed snapshot;
missing opt-in and removals absent from that snapshot are rejected without
publishing a replacement or acknowledgement.

`tmp/server-client-verification/browser-membership-checkpoint/`: all 87 browser
view tests pass. The browser test target linked successfully with `-j2`.
Diff whitespace and the 129-command audit ledger checks pass. This checkpoint
includes server membership compensation, sparse display delivery, atomic snapshot
application and browser receipt/installation state. It does not enable normal
browser membership opt-in: retained viewport scene installation and connected
client acceptance remain next. No graphical or Windows runtime checks were run.

### Prepared viewport membership transform (2026-11-17)

Tier 2 continuation. The input is an installed external Area scene plus 1..128
disjoint removed handles/prepared inserted scenes, matching the display protocol
cap. The output retains the scene and tiles, removes owned rows, appends prepared
visuals and updates membership. Handles are server identities, not local native
objects. Membership changes occur on accepted edits; unchanged scene data is the
common case. ASSUMPTION: actual edit-batch distributions remain unmeasured; the
protocol cap bounds this transform rather than a claimed typical batch size.

Patterns and architecture: `exchange_prepared_area_visuals` already moves owned
model/runtime rows but requires existing members. `replace_area_object_visuals`
requires local native objects. The new `update_prepared_area_memberships` reuses
their model compaction, runtime movement, overlay validation and render-record
rebuild helpers without native reconstruction. It lives beside the existing
prepared exchange in `preview_scene.cpp` because those private helpers own the
column invariants; splitting this already oversized file remains separate work.

Batch contract: the caller borrows the Area and owns detached insertion scenes,
already positioned and loaded. The call requires completed prior GPU use on the
render owner thread. Missing/repeated removals, existing/overlapping insertions,
invalid model columns, cross-owner attachments and invalid overlays reject before
Area mutation. Success consumes inserted scenes and retains surviving selection;
removed selection clears. Publication failure can partially mutate the Area and
requires caller teardown, matching the existing exchange contract. No pointers
to native objects are introduced; scene ownership pointers remain necessary for
the existing renderer resource lifetime. Model rows are traversed by index.

Cost: Linux/Windows client CPU scans and compacts existing scene columns, moves
inserted runtime rows and rebuilds dynamic records. Scratch storage includes the
membership list, overlay buffers and model-index maps. Per-insertion overlay
validation currently copies accumulated scratch geometry through the existing
exchange helper, bounded by 128 insertions; no latency improvement is claimed.
Simplification removes native reconstruction and resource loading from this
transform. Resource acquisition and session/publication fencing remain in the
browser/ViewerSession handoff to implement next; no alternate scene loader was
introduced. Done for this transform means preserved tile/survivor instances,
correct membership/selection and rejection without publication.

Implementation: `preview_scene.hpp/.cpp` add the batch API;
`render_viewer_prepared_exchange.cpp` adds mixed insertion/removal, geometryless
member, selection, survivor-instance and invalid-input checks. The CPU-only
`rollnw_browser_scene_test` target built with `-j2`; all 11
`PreparedVisualExchange.*` cases pass. Evidence:
`/tmp/rollnw-membership-scene-tests.xml` and matching `.log`.
No GUI/GPU or Windows runtime checks were run. Browser retained-scene handoff,
normal membership opt-in and connected acceptance are still incomplete.

### Viewer membership publication fence (2026-11-17)

`ViewerSession::update_prepared_area_memberships` now exposes the prepared batch
transform at the existing render-safe boundary. The input adds exact scene and
visual-publication generations to the removed/inserted batches. Stale generations
or an exhausted counter reject without consuming scenes. A successful handoff
waits for prior GPU resource use, applies membership, refreshes picking/frame
caches, retains surviving selection and camera, and advances the shared visual
publication counter. Thus an older speculative visual replacement cannot restore
over a committed membership change. Publication failures clear the viewer using
the same policy as prepared visual replacement.

Simplification: both public batch APIs use one private publication path; no new
session state or alternate resource-lifetime scheme. `session.hpp/.cpp` carry the
shared implementation. The input spans borrow only for the synchronous call and
inserted scenes transfer on success. The viewport itself is a true singleton;
the edits remain batches. Cost includes the existing GPU-idle wait and viewport
cache rebuild; no performance measurement or latency improvement is claimed.

`rollnw_browser_scene_test` builds at `-j2`. All 12 `PreparedVisualExchange.*`
tests pass, including stale scene/publication rejection, preserved scene address,
generation/camera/selection, removed selection clearing, and rejection of an old
visual handoff after membership publication. Evidence is
`/tmp/rollnw-membership-session-tests.xml` and matching `.log`. All 58 browser Area
presentation regressions also pass in
`tmp/server-client-verification/membership-session-area-regressions/`.
GUI/GPU execution and Windows remain unverified. Next: browser asset preparation
in the existing 16-object batches, one complete membership handoff, normal opt-in,
and connected acceptance. None of those are implied by these CPU tests.

### Browser prepared membership handoff (2026-11-17)

The browser presentation layer now connects a ready membership transfer to the
viewer transform and then to snapshot installation/applied acknowledgement.
`install_browser_area_membership_presentation` in
`tools/client/browser_area_presentation.hpp/.cpp` follows the existing tile
handoff, taking the acquisition's exact transfer key, resource generation,
viewer publication and prepared insertion scenes in received order. These values
must be captured during preparation, not synthesized immediately before install.
The active Area is a singleton; removed/inserted data remains a bounded batch.

The boundary rejects stale session, source, transfer, resource or publication
state; expired receipt leases; wrong insertion count/owners; and invalid snapshot
transforms. An occupied control queue returns false with no error and no handoff.
After preparing retained object rows, it publishes the renderer update, installs
the browser snapshot, swaps retained display buffers and retires old inspection
bindings. A post-publication failure clears the scene. Tiles are neither copied
nor replaced. Surviving model instances, scene generation and camera persist.

Simplification reuses the shared membership validator/application and existing
browser control publication rather than another acknowledgement path. Cost is
two compact object-row preparations for the two existing snapshot owners, plus
renderer compaction; no performance claim is made. The retained source swap
itself allocates nothing. Profile asset loading is outside this synchronous
handoff, and no native game objects or authored resources are reconstructed.

Verification: `membership-browser-handoff` passes all 59 browser Area tests.
The new test supplies a real received delta, rejects stale preparation and wrong
owners, installs a removal plus geometryless insertion, checks surviving model
and tile allocations and scene/camera identity, then verifies the exact applied
control and server reply transition. Build uses `-j2`; the test shadow warning
was corrected. This test manually sets negotiated membership flags and supplies
prepared scenes: normal browser negotiation and insertion asset acquisition are
still not connected. GUI/GPU and Windows checks remain open. Next is bounded
object-only acquisition/build followed by this handoff in the application loop.

### Membership insertion asset inputs (2026-11-17)

The existing area asset job and placed-object builder now accept membership
delta insertion rows directly. `begin_nwn_area_member_assets` selects 1..16 sorted
unique insertion indices; `build_nwn_area_member_scenes` consumes the matching
completed acquisition. Preparation and conversion share the existing row
transforms with full Area/object-only callers. No artificial Area grid, copied
tiles or authored document is required. Existing profile model/helper selection,
installed resource precedence, optional fallback and model-graph publication are
unchanged. Module-owned dependencies still use the existing bounded asset path.

Input contract: a validated <=128-change membership delta and 1..16 selected
insertions from it. Public `validate_area_membership_deltas` reuses the wire
writer in sizing-only mode, including batch/byte/row caps. Invalid indices,
render mode, world, context or acquisition bindings reject with error context;
caller output remains unchanged. Jobs own their selection and recipes, and built
scenes own their render data; input rows are borrowed only during each call.
The delta must remain immutable between acquisition and build, as with existing
snapshot jobs. Output scenes retain server ObjectHandles and create no local
native objects. The model and overlay conversion uses contiguous indexed rows.

Implementation: `nwn_area_assets.hpp/.cpp`, `nwn_area_scene.hpp/.cpp` and
`view_protocol.hpp/.cpp`. Simplification reuses asset progression/publication and
generalizes the existing row conversion rather than adding a separate loader.
Cost includes validation of the compact delta and the existing selected model
graph work per batch; a full 128-insertion update can require eight jobs. No
latency claim is made. Application-loop scheduling and cancellation are next.

Verification: the `-j2` browser scene build succeeds. All 13 non-graphics
`NwnAreaScenes` tests pass (`NwnAreaScenes.*-NwnAreaScenes.Offscreen*`), covering
existing full/object-only conversion and the new membership path. The new case
selects one insertion with a valid model while leaving a malformed unselected
model untouched, asserts no tile/SET job, checks placed output and stale-context
output preservation. Evidence: `/tmp/rollnw-membership-assets-tests.xml` and
matching `.log`. No GUI/GPU or Windows runtime checks were run. Normal browser
membership opt-in remains disabled until application integration is complete.

### Paced membership preparation in the application (2026-11-18)

`browser_membership_assets.hpp/.cpp` now coordinates the existing acquisition
jobs and detached builders. It owns one active Area's update key, scene/resource/
publication generations, one optional asset job, a completed-row count and at
most 128 prepared scenes. Inputs are borrowed from the immutable pending browser
delta. Each call starts a job, advances one acquisition step, or publishes and
builds at most 16 inserted owners. No scene installation or acknowledgement occurs
during preparation. Removal-only batches are immediately ready after validation.

The application loop now invokes preparation for membership transfers, then uses
the prepared batch handoff. Area release discards staging; already queued asset
downloads remain session-owned. Stale view/session/catalog/service generations,
changed transfer keys, expired leases and intervening viewer/resource publication
reject with a diagnostic. The application reports failure rather than retrying an
old update. Completed scenes are consumed only at the full handoff. This reuses
the existing workbench selection restoration and applied-control flow.

Platform/cost: Linux/Windows client owner-thread work retains at most one active
asset graph and up to 128 prepared scene owners alongside the displayed Area.
One call may still spend the synchronous cost of building 16 models/overlays;
this is pacing, not a measured frame-time guarantee or total GPU-memory cap.
Scene ownership uses the renderer's existing unique pointers because resource
lifetimes extend across calls; batch indices select rows without native lookups.
Simplification avoids a second download queue, worker scheduler or separate
membership scene loader. The existing singleton viewport controls the batch.

Implementation touches the new controller, client application state/release/update
loop and the scene-library CMake source list. Both `rollnw-client` and
`rollnw_browser_scene_test` build successfully at `-j2`. All 60 Area presentation
tests pass in `membership-application-preparation-final`. The new test prepares
17 insertions across two batches while preserving the installed Area/baseline,
then installs once; it also rejects stale update/resource/publication state and
discards that staging before fresh preparation. Format/diff and command-ledger
checks pass. The executable was built, not launched; no GPU/GUI or Windows runtime
acceptance is claimed. Next: normal browser capability/open negotiation for
membership updates and connected acceptance. Normal browsing still resyncs until
that opt-in is enabled.

### Normal browser membership negotiation (2026-11-18)

Normal Area loading now requests membership updates when the server advertises
RNVI 21. The server advertises that revision and transfers the browser request's
membership flag into the authoritative Area subscription. Existing lower RNVI
revision choices still request only their supported spatial/tile modes.

The strict browser control contract advances from v7 to v8, adding a required
boolean `membership_updates` to `area_open`. Membership requires tile and spatial
opt-ins; absent, non-boolean and inconsistent combinations reject. Browser
versions continue to require an exact match: this is a coordinated client/server
upgrade, not backward wire compatibility. The RNWV membership payload is unchanged.
The new field is paid once per open, not once per object or frame.

Implementation updates browser control codecs, transport capability/open routing,
the batch-backed browser open API and normal Area loader. Tests retain the lower
revision choices and add normal membership negotiation, strict field validation
and matching grants for two independent clients. No additional session state or
editor-specific object protocol was introduced.

Both client/server and the browser/scene/transport test targets build at `-j2`.
`tmp/server-client-verification/membership-normal-negotiation/` passes 165 checks:
96 browser protocol/view checks, 61 Area presentation checks and 8 connected view
transport checks. The two-client native Area test requests membership updates,
passes separate install barriers and verifies both client and server accepted
flags. Version rejection tests now cover older v7 and unknown v9. Diff/format and
129-command ledger checks pass. Compilation emitted a vendored nlohmann potential
null-dereference warning; no build failures occurred.

This enables the previously tested preparation/handoff path during normal opens.
It does not prove a complete production deletion/undo presentation sequence or
graphical behavior. Those remain the next acceptance work; no GUI/GPU was launched
and Windows runtime verification remains open. Initial identity bootstrap and
unsupported/incomplete retained histories can still require the existing resync.

### Production two-client deletion history and delivery (2026-11-18)

A real connected authoring/browser-pump test now opens two independently cached
Area subscriptions, captures a removal, commits it through production authoring,
and invokes the normal client undo/redo entry point for undo → redo → undo. Both
clients receive and explicitly install membership deltas on their original
subscription/request IDs. The test checks each installed membership and restored
ObjectHandle, waits for applied replies, and checkpoints the four committed edits.
No server subscription rows or client history entries are fabricated by the test.
Explicit authoring grants are supplied by the fixture, as in existing peer tests.

This exposed a real client omission: successful removal intents were excluded
from history because only changed assignment columns were considered. New
removals also failed to discard the client's redo branch. `browser_authoring.cpp`
now includes nonempty removal batches in both decisions. Rejected operations leave
history intact. This is two existing admission/publication predicates extended
for the already-supported intent family; no new history storage or protocol.
Cost is a constant-time vector-empty check per submitted/accepted edit.

The synthetic authoring profile now declares the display hooks needed to advertise
area browsing, with explicit errors for unexpected non-item rows. Its prior lack
of those hooks correctly prevented the new test from opening an Area. Production
capability admission was not weakened. The test uses the actual client-reported
history rather than consulting the server history to construct compensations.

Verification: `membership-production-history` passes 106 checks: 17 connected
authoring peer tests, 37 production authoring tests and 52 browser authoring tests.
The client-history regression checks both rejected and committed removals against
an existing redo entry. Client and test targets build at `-j2`; format/diff/ledger
checks pass. The initial direct invocation was blocked by sandbox socket policy;
the verified run used the approved headless runner with local sockets enabled.

Scope limit: the connected fixture exercises browser snapshot installation and
deliberately finalizes its minimal session without mounting graphical consumers.
It does not prove the full production renderer/selection handoff in one combined
scenario, nor GUI/GPU/Windows behavior. The independently verified scene path
remains separate evidence; combined presentation acceptance is still open.

### Membership presentation checkpoint (2026-11-18)

The connected test now includes one CPU viewer alongside two independent client
connections. The geometryless variant passed all 17 peer tests in
`membership-production-scene-catalog`, retaining its scene and camera through
deletion and compensation. Only one viewer mounts resources because the fixture
shares the process-wide resource manager; this is not two graphical clients.

The next extension supplies a module-owned dummy-root model and checks that only
the rendering client acquires it, neither client downloads the authored area, and
model rows are removed/restored through history. This extension is unfinished:
`membership-checkpoint` fails
`WorkspaceAuthoringPeer.ProductionMembershipUndoKeepsTwoClientSubscriptionsLive`
at initial presentation, expecting one static model but finding zero. Later
transfer/history assertions are therefore not verified. The runner stops at this
failure, so the requested subsequent authoring group did not run. Investigate
the synthetic profile/model projection before attributing this to production.

The transport test target linked successfully at `-j2`. `git diff --check` and
the 129-command coverage ledger pass. This checkpoint deliberately preserves
the failing regression for follow-up; GUI/GPU and Windows remain unverified.

### Connected model presentation verified (2026-11-18)

The checkpoint failure came from the fixture's visual row: it used the default
`root` kind for an Item. `add_item_visual_models` correctly accepts only
`item_model` rows. The fixture now supplies that existing kind explicitly; no
production admission, acquisition, or rendering rules changed. This is a Tier 0
fixture correction with no production runtime cost or new abstraction.

`membership-model-kind` passes all 54 checks (17 peer and 37 authoring tests).
The combined test now verifies initial model acquisition, deletion/undo/redo/undo,
unchanged scene and camera, restored model rows and selection behavior, and
applied acknowledgments on both original subscriptions. The rendering client
alone acquires the module model; neither client acquires the authored CAF file.
The model has a dummy root, so this proves model-row/resource lifecycle, not
visible mesh or texture correctness. One CPU viewer and two network clients share
the test process; two independent graphical clients and Windows remain unverified.
The test target builds at `-j2`. This supersedes the checkpoint failure above.

### Normal subscription authority acceptance (2026-11-18)

The connected membership presentation regression now enables the host's existing
toolset policy rather than manually injecting a removal grant. It opens an
authoring stream before opening the Area and verifies capture is denied with no
comparison rows or commit. After both actual client subscriptions are installed
and acknowledged, the same request captures and completes deletion/undo/redo/undo
through the existing policy. Closing the editing peer's subscription then denies
capture again despite its remembered comparison grant; commit sequence stays four.
No subscription rows or grants are fabricated. The second peer remains connected.

`membership-scope-revocation` passes all 17 peer checks; target build at `-j2`
passes. This adds authority-boundary coverage to the model/scene lifecycle evidence
above without a production behavior change or new protocol. The input is one
batch-of-one removal target across absent/live/closed subscription states. It reuses
the existing test and client pump, so the cost is two bounded capture round trips
and one close; no runtime performance claim. Existing explicit-grant tests remain.

Current-state correction: `prepare_workspace_area_removals` already combines
fixed layout, native capacity and per-owner VM storage measurements; production
acceptance prepares retention before SQLite commit. Earlier notes saying live
measurement integration is open are historical. Standalone deletion still needs
the client command/capture coordinator and shell acceptance. Coupled tile/member
admission and destructive terrain gestures remain a separate unfinished gate.

### Client deletion command and coordinator (2026-11-18)

Tier 1 integration into the existing authoring pipeline. Input is a sorted batch
of 1..128 Area/object pairs plus local publication/request identity. The common
gesture is one selected placed object. BrowserAuthoring owns queued targets until
capture completes; the application owns the existing BrowserAreaSelection lease.
Capture/query codecs enforce limits and identity shape. No archive or native
client object is introduced, and scene membership stays unchanged until the
server's accepted delta installs.

`advance_browser_removals` uses the existing correlated capture and submission
APIs. It sends one capture, waits, validates the matching target batch, and submits
the returned comparison rows as `remove_members`. Lost selection/publication
drops unsent work; disconnect drops queued targets while preserving ambiguous
submitted intents for existing reconnect reconciliation. A denied capture or
failed session clears the gesture and reports its diagnostic. Other authoring
gestures and automatic Details capture wait while a removal is queued.

The normal `area.object.delete` command is now opted into server authoring and
bound through the existing backend callback convention. The viewport Delete key
uses it for placed objects; a selected encounter spawn point retains its existing
point-removal behavior. Commands reject unavailable context, preview mode, stale
selection, or overlapping edits/strokes. Native local-workspace deletion retains
its existing path. No optimistic detachment, extra history, protocol, schema,
or core networking changes were needed. Area teardown clears queued removal leases.

Cost on the Linux/Windows client owner thread: one bounded target vector and an
optional existing selection lease per queued gesture, one capture round trip then
one durable submission. Network latency is unchanged in kind from other edit
families; no timing claim. Simplification reuses comparison validation, stream
correlation, undo and membership presentation rather than another delete service.

Verification: `client-removal-final` passes all 70 checks (53 client-authoring,
17 connected peers). The new coordinator regression covers successful submission,
no duplicate capture while waiting, stale selection before and after capture,
denial, disconnect and failed-session cleanup. The real two-client deletion test
now uses the coordinator and still passes normal scope admission/revocation,
model acquisition, retained scene/camera, delete/undo/redo/undo and checkpointing.
Client and both test targets build at `-j2`; no GUI/GPU was launched. The shell
command/key wiring is compiled but not graphically exercised. No install or commit
was performed for this increment; coupled terrain edits remain unimplemented.

Backend-routing follow-up: `deletion-backend-routing` passes seven checks: one
real owned-server/NullRenderInterface test and six command-bus/terminal tests.
`ServerDeletionCommandsUseBoundHandlerWithoutNativeFallback` confirms both
`area.object.delete` and `delete` reach the bound server handler, missing/unbound
handlers reject, and Duplicate remains blocked in a server workspace. The handler
is intercepted deliberately: this proves command dispatch, while the preceding
connected coordinator test proves actual mutation. No graphical event or deletion
is claimed by the dispatch test. The full `rollnw_test` target rebuilt at `-j2`;
the namespace typo found during review was corrected after stopping the first
build, then the resumed build and runtime checks completed successfully.
Selection review found the existing rebind rejects an absent member and the shell
clears its pending workbench restoration; graphical behavior remains unverified.

### Combined history preparation — implementation contract (2026-11-18)

Tier 1 step within the existing Tier 2 lifecycle design. `PreparedObjectHistory`
already owns native field preparation and native membership preparation, and its
publication writes both before publishing one history entry. Extend the existing
membership preparation with an optional moved `PreparedObjectAssignments` token,
restricted to tile effects. No new history class, operation, wire version or UI.

Inputs: existing <=128 admitted membership roots / <=16 Areas / <=4 MiB archives,
plus an already profile-validated tile token (<=2048 fields, <=16 grids). Every
tile grid must belong to a membership Area. The common existing membership-only
case supplies an empty token. Initial edits retain both effect families in one
entry. Compensation requires the exact reversed tile targets, values and current
personal guards alongside the existing collection guards. Reject missing, extra,
foreign or non-tile effects; output and native values remain unchanged on failure.
The moved tile token is consumed by the call even on failure; discarding it is inert.

The caller owns profile dependency/geometry admission, including restoration hook
validity against candidate tiles. This helper does not establish that authority.
Prepared tokens borrow the existing native storage and ledgers during one exclusive
owner-thread interval. No callback/event loop may intervene before publication.
Cost on Linux/Windows CPU: move the existing token, linearly compare bounded tile
effects/grids, then reuse existing history capacity charging and same-stream guard
rebasing. No additional native graph, serializer or performance claim.

Done: prepare/discard is nonmutating; combined publication removes a member and
changes tiles together; inverse restores both and redo repeats both; malformed
inverse/foreign grid/non-tile token rejects; stale publication preserves both.
Durable combined encoding, production admission, profile dependencies and atomic
client delivery remain separate required gates before destructive terrain UI.

Implemented evidence: `combined-history-final` passes 88 checks: 33 tile-assignment,
41 object-history and 14 workspace-history tests. The new combined regression
prepares a light-field change plus Item removal without changing either, publishes
both in one history entry, and restores/repeats both through undo/redo. Missing or
wrong inverse tiles, a non-tile preparation and a foreign Area grid reject; failed
replacement preserves an earlier ready preparation. An intervening second-stream
tile edit prevents stale combined publication without inserting the Item. The
first run's assertion incorrectly counted an unchanged height as an effect; the
test now expects only the changed field, matching existing history compaction.
Builds use `-j2`; no GUI/GPU, install or commit. The profile-independent token
remains internal: current production callers still pass no tiles.

Outstanding profile-admission finding: `prepare_workspace_area_restorations`
checks ownership, archive identity, UUID collisions and membership positions;
`prepare_object_history_memberships` checks collection revisions. Neither performs
the local toolset's door-hook placement validation. A later tile change or movement
of another existing door need not advance that collection revision. Thus Item
restoration evidence must not be treated as valid door-restoration evidence.
Add selected-profile batch validation against candidate tiles and occupants in
live restoration admission (and the corresponding recovery contract), reusing
existing profile geometry facilities. Keep NWN door rules out of common history
and wire code. This is required independently of enabling coupled terrain erasure.

### Shared placement validation prerequisite (2026-11-18)

Tier 1 within restoration admission. Patterns: client
`object_edits_spatial.cpp:128` owns the batch door-transform check; profile
`area_door_hooks.cpp` already owns hook construction, occupancy and profile hook
kinds. Move that check into the existing profile module and retain the client
alias, rather than duplicate placement policy in server code. This is a
prerequisite, not completion of live/recovery admission.

Input/output contract: one live Area handle and a borrowed contiguous batch of
ObjectSpatialState, plus existing self-occupancy exclusion for moving live doors;
return success or a diagnostic, with no native writes. Non-door rows pass through
this door-specific policy. Door positions/orientations must be finite, agree
with a compatible unoccupied hook within the existing squared tolerance 1e-6,
and claim distinct hooks within the batch. Invalid Area, stale doors, unavailable
policy, malformed transforms or occupied hooks reject. Build one temporary hook
snapshot only when a door is encountered. Handles are required to resolve existing
native objects/profile state; no new identity table or ownership abstraction.

On Linux/Windows CPU the cost is the existing snapshot construction plus local
hook searches and one linear claim lookup per door. No performance improvement
is claimed. Stable profile/tile metadata and volatile occupancy are read together
on the owner thread; the snapshot dies on return. Simplification removes the
client-owned policy copy; no new wire format or speculative candidate-tile API.
Next integration must supply validated candidate geometry for combined edits.

Implementation: modify profile area_door_hooks.hpp/.cpp, client compatibility
header and object_edits_spatial.cpp, and existing CPU profile geometry tests.
Verify existing local callers plus empty/mixed batches, occupied/self-excluded
hooks, two restorations colliding, nonfinite transforms and out-of-range lookup.
Build at -j2, no GUI. Follow with selected-profile admission and recovery wiring;
this helper alone does not close the restoration gap.

Evidence: `shared-door-validation` passes 56 CPU checks (7 profile validation,
49 local terrain/hook checks) after rebuilding `rollnw_test` at -j2. The shared
helper preserves local behavior, rejects a second door claiming the same hook,
permits explicit live-owner exclusion, rejects nonfinite orientation and mismatched
height, and does not mutate membership. Hook lookup now clamps floating tile
coordinates before integer conversion, avoiding out-of-range conversion for large
finite input; tests exercise both signs of the largest finite float. The initial
build found an implicit invalid-handle initializer in the new test; it was fixed
with explicit ObjectHandle construction after the process terminated. No GUI,
server admission, recovery acceptance or performance claim follows from these
checks. The selected-profile insertion hook and restoration callers remain next.

### Selected-profile restoration admission contract (2026-11-18)

Tier 2 extension using the existing selected-profile validation hook/result
pattern (`runtime.cpp`, `profile_displays.cpp`, `nwn1/terrain_native.cpp`).
Input is one Area context (a true singleton shared by the root batch), <=128
unique live insertion roots and <=16384 sorted unique candidate tile rows for
that Area. Candidate rows are already prepared against native source values;
profile validation receives only tile indices and replacement values. Output is
accepted/rejected/conflict/unavailable plus bounded diagnostic, no native writes.
Missing policy rejects as unavailable; an empty root batch needs no policy.
Runtime borrows inputs synchronously and roots VM arrays until result decoding.

Implement `validate_area_insertions(area, objects, cells, after)` as a selected
profile hook, not a common NWN rule. NWN's provider builds candidate tiles only
when supplied, reads root spatial components and calls the shared hook validator.
Non-door objects impose no additional NWN hook rule. This does not grant access
or replace native membership/identity checks. Cost: bounded column transposition,
one VM call per affected Area, and the existing profile geometry work; candidate
tile copying occurs only for a combined edit. No latency claim.

Live restoration prepares identity/membership state then validates before durable
acceptance. Profile rejection returns a normal rejected edit; unavailable policy
remains an infrastructure failure. Cold recovery uses the same candidate-state
check after tile preparation and before either tile or membership publication;
failure stops recovery without publishing the invalid batch. This deliberately
fails closed if the selected profile/dependencies changed since durable acceptance.
No silent dropping of accepted journal records. Recovery callers must retain the
journal for diagnosis. Identity/archive integrity failures remain separate.

Implementation map: runtime header/bootstrap and profile_displays.cpp; NWN profile
and terrain scripts/native provider; shared profile hook candidate input;
workspace restoration helper and replay sequencing; live authoring rejection
classification; CPU profile/checkpoint/connected tests and explicit synthetic
profile policy. Reuse PreparedObjectAssignments::tile_rows, no new identity,
network message or persistence format. Verify candidate-only valid restoration,
occupied/mismatched hooks, missing policy, all-or-nothing preparation, existing
membership replay and connected undo. GUI remains out of scope for these checks.

Implemented evidence: `profile-restoration-fixed` passes 138 checks: 8 NWN
profile validations, 12 selected-profile declaration/validation checks, 63
checkpoint/replay checks, 38 production authoring checks and 17 connected peer
checks. The new selected-profile tests reject missing/malformed hooks. The NWN
provider rejects an occupied hook and a mismatched height, accepts a candidate
height without changing native tiles, and rejects duplicate/stale input rows.
The combined replay regression first rejects mismatched replacement terrain while
preserving object count, membership, tiles and source cache, then restores the
archived door together with matching terrain. The live owner regression consumes
policy rejection without fencing or changing retained history, then accepts a
later undo after the profile permits it. Existing two-client deletion/undo/redo
continues to pass under the explicit synthetic profile policy.

The first runtime run failed profile bootstrap because the native Smalls function
declaration was missing; adding it to nwn1/terrain_native.smalls and rebuilding
runtime assets resolved the failure. All three C++ targets build at -j2. No GUI
or GPU was launched. No network/persistence format changed. Common server code
calls only the selected profile, with NWN door geometry remaining profile-owned.
The validation-result decoder is shared with tile policy rather than duplicated.
This closes the restoration-admission gap identified above for current membership
operations and existing combined recovery. Coupled live terrain commands, durable
history integration and atomic client delivery are still outstanding.

### Combined durable history encoding (2026-11-18)

Tier 1 within the coupled lifecycle gate. Existing RNOP v8 and RNHS/RNHI v8
already describe tile fields and membership collections together; the prepared
native token now owns both. The remaining encoder restriction is in
workspace_history.cpp::capture_memberships. Extend that function to accept only
its existing membership family plus prepared tile effects; other authored field
families remain rejected. No new format, version, recovery decoder or UI.

Input: one described prepared history token, <=128 membership roots/<=16 Areas,
<=2048 tile fields with explicit current TileBindings, and current stable document
identities. Output: one owned bounded RNOP record and existing history envelopes,
including both guard columns. Preserve the membership owner-table order because
its collection guard ordering depends on it. Reuse capture_workspace_operations
for canonical tile descriptors/values, remap each tile grid's owner into that
membership table by stable workspace target, then move its tile columns. Missing
or foreign owner, stale bindings, invalid archives or record capacity rejects
without publishing native values or replacing prior output.

The dominant CPU work is the existing bounded tile capture/encoding and at most
16x16 owner comparisons on Linux/Windows; temporary tile capture owns its vectors
only through this function. No performance claim. Simplification removes a second
potential tile serializer and avoids changing stored identities/guard order.
Test a two-Area membership batch where only the second Area has a tile edit
(the owner-index remapping case), forward/undo/redo values and both version
columns, plus missing bindings and unchanged native values until publication.
Production coupled intent admission and client updates remain subsequent gates.

Implemented evidence: `combined-durable-history` passes 89 checks (34 terrain
assignments, 41 object history, 14 workspace history). The two-Area regression
encodes tile owner 1 after standalone tile capture used owner 0, preserves both
membership archives and the independent Area's unchanged tiles, roundtrips RNOP,
and verifies exact RNHS/RNHI tile and membership guard columns through forward,
undo and redo. Missing TileBindings preserves prior output; encoding never changes
native state before publication. The existing membership-only history/rebase tests
remain green. Initial test compilation needed the existing serializer overload
header and correction of Area serialization's void return; no legacy format is
read or written by this change. Both test targets build at -j2. No GUI, install
or commit. Coupled live intents, durable acceptance integration, sparse combined
view delivery and destructive gesture enabling remain open.

### Coupled production admission (2026-11-18)

Tier 2 continuation. RNWI v8 removal intentionally has no assignments; v7 tiles
already carry bounded typed comparisons. Introduce RNWI v9 for remove_members
with a nonempty tile-only assignment section followed by v8 removal comparisons
and discards. Keep all existing versions byte-identical; no mixed property edits.
Capture remains the existing two bounded requests, with server-side comparisons
rejecting any intervening changes. Client gestures remain disabled until atomic
combined presentation is implemented.

Transform: validate <=128 unique removal roots and <=2048 tile fields/<=16 Areas;
verify current removal and tile grants; prepare authoritative archives/retention;
prepare tile changes with only those already-admitted removals excluded from
profile geometry; consume both in one PreparedObjectHistory; encode/checkpoint
one RNOP record; durably accept before publishing both native changes. Every tile
Area must be among affected membership Areas. Compensation derives reversed tile
values and personal guards from the retained entry and rechecks current grants.
Restoration validation receives the prepared candidate tiles. Missing grants,
changed values/versions or profile rejection consumes a rejected outcome without
mutation; unavailable/internal failures retain existing fencing rules. No-op tile
rows are validated then omitted from the resulting membership history.

Until the combined sparse consumer exists, publish a complete Area invalidation
for a coupled change; never send only the membership half as if it represented
the full accepted state. This is an explicit temporary presentation limitation,
not final acceptance or permission to enable destructive gestures. The final
state still requires atomic incremental tile/membership delivery.

Reuse existing prepare/reverse/history/checkpoint functions and retained-subtree
budgets. Cost on Linux/Windows owner CPU: existing bounded membership preparation
plus tile preparation/serialization in one transaction; no extra whole-file save
on the hot path. No performance claim. Tests must cover RNWI v9 roundtrip and
malformed frames, grant denial, policy rejection, retry, combined undo/redo,
checkpoint values, SQL failure before publication, and explicit complete-view
invalidation pending the sparse consumer.

Implemented evidence: `coupled-admission` passes 113 checks (56 intent/history
adapters, 40 production authoring, 17 connected peers). RNWI v9 roundtrips both
families, rejects every truncated frame and wrong-version payload without replacing
outputs, includes tile changes in request identity, and rejects unrelated authored
field families. Production acceptance rejects missing tile grants on initial edit
and undo; after permission is restored it commits, retries without a second commit,
undoes and redoes both native changes, and checkpoints matching membership/tile
values. Profile rejection and an injected SQLite recovery-record failure publish
neither half; the latter fences according to existing infrastructure semantics.

Native combined publication deliberately clears incremental Area cuts, so no
membership-only delta represents a combined accepted state. Existing connected
membership-only tests still pass. This is verified full-invalidation fallback,
not a claim of combined incremental rendering or GUI acceptance. Separate capture
requests remain safe through their exact comparison checks at admission. Both
workspace targets build at -j2. No GUI/GPU, install or commit. Next implement
combined Area cut encoding, negotiation, transfer and one client preparation/
publication transaction; then wire destructive gestures to this accepted path.

### Combined Area payload and snapshot application (2026-11-18)

Tier 2 continuation, first wire/data step before renderer integration. Reuse
AreaMembershipDelta (same context, baseline, Area and owner changes) with an
optional sorted tile-row vector. RNWV kind 18 v1 bytes stay unchanged; v2 appends
u32 count plus existing 23-byte tile rows and requires at least one tile. This
avoids a second correlation key, update kind, transfer or acknowledgement.

Input/output contract: <=16 deltas, <=128 changed owners and <=2048 tile rows per
Area, existing aggregate 16 MiB budgets. Context/baseline must match installed
snapshot; tile indices must be sorted unique and within its valid fixed grid.
Prepare replacement object buffers and validate tile ranges for every batch row
before publication. Only then swap object buffers, assign bounded tile cells and
advance context, with no allocations in publication. Preserve tile vector storage;
no full tile-grid/environment copy. Any invalid later row leaves all outputs
unchanged. Reuse tile syntax/grid validators, not a duplicate tile codec.

Cost on Linux/Windows CPU: existing membership survivor preparation plus O(changed
tiles) validation/writes; extra storage is the bounded delta rows, not the entire
grid. No measured latency claim. Existing BrowserViews must reject nonempty
membership tiles until explicit newer capability and combined renderer handoff
are implemented. Server publication remains full invalidation in this increment.
Tests: v1 compatibility, v2 roundtrip/truncation/wrong version, sorted/range limits,
atomic multi-row failure, and unchanged tile storage on successful combined apply.
No GUI or gesture enablement follows from data-only acceptance.

Implemented evidence: 116 checks pass: `combined-area-payload` passes all 28
ViewProtocol cases; `combined-area-payload-browser-fixed` passes 88 BrowserViews
cases. The new v2 regression roundtrips both families, rejects every truncation,
v1/v3 relabeling and empty v2 tile sections, and preserves every output on a bad
later batch row (unknown owner, bad grid index, repeated/oversized tile rows or
invalid orientation). Successful application preserves tile vector storage while
publishing changed cells, replacement object rows and context together. Existing
membership-only bytes and tile-only tests remain green.

BrowserViews explicitly rejects combined data on receipt and direct install
until the renderer/capability step exists. The new transfer test confirms the
installed snapshot/context remain unchanged. Its initial acceptance fixture
incorrectly copied Area-only opt-in flags into a delta message; matching the
existing delta acceptance shape fixed the fixture. Both targets build at -j2.
No GUI/GPU, install or commit. Server combined publication still deliberately
invalidates the full Area; next negotiate the new payload and compose tile/member
asset preparation into one frame-boundary handoff before removing this gate.

### Combined update negotiation and server cuts (2026-11-18)

Tier 2 continuation. Add an explicit membership payload version (1 or 2) to
existing Area opt-in metadata, default 1. RNVI v22 encodes membership version 2
without extra payload; v21 retains version 1 and all preceding bytes stay intact.
Browser area_open v9 adds membership_version=2; all other browser messages and
ordinary opens retain v8. Highest interest revision advertises v22. Normal client
loading still requests version 1 until combined render publication is ready.

Retained membership cuts may include <=2048 prepared tile rows, charged to their
existing global 64 MiB retained-capacity budget. Preserve one baseline/sequence,
one transfer and one acknowledgement. Version-2 subscriptions select combined
kind-18 payloads; version-1 subscriptions resync on combined cuts. They must never
receive a membership-only half. Controls for the delta itself retain RNVI v20 and
clear the Area-only opt-in metadata. Renewed Area controls require the exact
accepted payload version. Server display-preparation failure still invalidates
continuity without rejecting an otherwise valid durable edit.

Reuse existing root cuts, selectors, paced transfer and response builders. The
incremental memory cost is changed tile vectors plus one version byte in the
existing request records. Preparation scans <=16 Area contexts over bounded rows;
no performance claim. Input mismatch/unknown versions reject, unchanged outputs
on preparation failure. Test versioned roundtrips, invalid version combinations,
two peers with different negotiated versions, one combined payload/ack, and
retained preparation charging. Final client opt-in/render integration remains
separate and must precede normal combined receipt.

Checkpoint status (2026-11-18): negotiation metadata and version dispatch are
partially implemented but have not yet been built or tested. Retained combined
cut preparation, production delivery, negotiation regression tests and client
renderer integration remain unfinished. The passing checks in the preceding
sections apply to those completed increments, not to these latest negotiation
changes. Normal client combined receipt remains gated. This checkpoint preserves
work in progress and is not a release or acceptance milestone.


Implemented server negotiation/delivery evidence (2026-11-18):
`combined-negotiation-final` passes 268 checks: 63 subscription, 42 interest/transfer,
98 browser protocol/view, 40 authoring, 17 authoring-peer and eight transport
lifecycle cases. All four targets build with -j2. New coverage checks v21/v22
interest roundtrips, v8/v9 browser envelopes, invalid versions and missing opt-ins,
two peers selecting combined delivery versus resync, exact receipt/application
acknowledgements, tile capacity charging, foreign roots/duplicate cells with
unchanged output, and combined production undo/redo retaining both changes.

Preparation now takes optional prepared tile rows, stores changed cells with the
membership cut and charges their allocated capacity to the existing global
64 MiB budget. Production admission uses that cut for combined edits. Failed
display preparation still falls back to full invalidation. No new journal format,
identity allocator or second acknowledgement is introduced. Server selection
never strips the tile half for a legacy subscriber.

The new browser roundtrip exposed the shared JSON reader's ten-key cap; the
versioned area-open envelope has eleven keys. The bound now accommodates exactly
that observed maximum. The earlier compile failure was a uint8/uint32 decoder
argument mismatch, fixed by range-checking a temporary before narrowing.

Remaining: normal client opt-in and atomic tile/member renderer handoff, then
coupled destructive terrain gesture wiring. Browser receipt remains gated until
that renderer work is verified. No GUI/GPU, Windows runtime, install or new commit
was performed. The preceding checkpoint's unbuilt negotiation status is superseded
by this evidence; the overall editing goal remains incomplete.

### Combined client renderer handoff (2026-11-18)

Tier 2 continuation. Existing membership staging owns <=128 inserted scenes and
builds <=16 per call; existing tile acquisition resolves <=2048 changed cells.
Compose those jobs under one update key, resource generation and scene/publication
fence. Installed assets remain local winners; module assets use the existing
bounded acquisition path. No full Area graph download or scene clone.

Transform: validated combined delta -> tile assets plus insertion scenes ->
preflight tile/model/grid and membership ownership -> synchronous render-owner
publication of both changes -> installed snapshot/retained source -> one applied
control. No draw or acknowledgement intervenes between the publications. Reuse
tile preflight for tile-only and combined paths. Failed preflight preserves the
scene; failure after publication starts clears the consumer through existing
recovery. All state is session-owned and staging is discarded on stale identity.

Cost on Linux/Windows: bounded changed-cell copies and staged inserted scenes;
existing render-resource waits and publication costs are retained, not benchmarked
here. No latency claim. The common membership-only case creates no tile job.
Normal area opens opt in to version 2 only after the complete renderer path exists.
Verification: CPU scene identity/camera/selection and tile/object content, one
acknowledgement, missing/stale preparation rejection, old-version refusal and
normal negotiation. GUI/GPU and Windows runtime checks remain unverified.


Implemented client handoff evidence (2026-11-18): 217 checks pass across
`combined-client-fixed` (64 Area presentation, 88 BrowserViews) and
`combined-client-authoring` (40 authoring, 17 authoring-peer, eight transport).
The client executable and affected test targets build with -j2; no GUI/GPU launch
or installation was performed.

Membership staging now completes/publishes insertion batches before beginning
changed-cell acquisition. This ordering matters because publishing a module-owned
object model can advance the resource generation. Tile-only and combined handoffs
share tile/model/grid preflight. A combined render-owner call installs membership
and tiles before snapshot publication and one applied control. Normal loading
negotiates membership version 2 with supporting servers, retaining version 1 for
older servers. Unnegotiated combined payloads still reject.

New CPU coverage stages 17 insertions including an acquired module model, one
removal and one tile change. It preserves the scene instance/generation, camera
and surviving selection; installed and retained snapshots match rendered tiles.
Bad SET preparation preserves the original scene and baseline. A deliberately
invalid scene grid forces failure after membership publication and verifies scene
clearing, unchanged installed snapshot and no acknowledgement. Normal discovery
negotiates version 2. Initial fixture failures were overlapping model ranges and
a simulated reply omitting membership_version; both are corrected.

Self-check: bounded batch preparation and existing session ownership are retained;
no second acknowledgement or full scene clone. Borrowed tile preparation contains
references only during one synchronous singleton Area handoff, not a persistent
hot-path graph. No performance improvement is claimed without measurement.
Remaining: coupled destructive terrain gesture wiring, graphical acceptance and
Windows runtime checks. Earlier notes that combined receipt/rendering remains
gated are superseded by this implementation and CPU evidence. No new commit.

### Coupled terrain capture and gesture queue (2026-11-18)

Tier 2 continuation. Observed blocker: RNWI v9 accepts combined tile/removal edits,
but RNWQ v9 and RNWC v8 capture only removals. BrowserTileEdit and its advance path
capture only tiles. Extend these existing batches rather than issue independent
captures whose local grants overwrite one another.

Contract: RNWQ v10 carries the existing removal-target prefix followed by the v8
tile selector columns; RNWC v9 carries the existing removal comparisons followed
by v7 tile assignment columns. Both parts must be nonempty and all changed grids
must belong to selected removal Areas. Keep <=128 removals, <=2048 tile fields,
<=16 Areas and <=64 KiB frames. Reject other mixed families and malformed versions;
failed replies contain neither half. Capture validates both peer scopes and
publishes one combined grant only after successful capture. No native mutations.

BrowserTileEdit gains optional removal targets; its normal tile-only case is
unchanged. One request captures exact values/versions and membership comparisons;
one intent forwards captured comparisons plus desired tile fields. Stale displayed
values/targets or rejected capture drops the whole queued gesture. Actual profile
policy and durable admission stay on the server. CPU cost is bounded linear
validation/copy of the existing columns; no measured latency claim. Verify codec
compatibility/truncation, mixed-family rejection, client atomic failure and live
peer capture/admission before wiring the destructive pointer gesture.


Implemented capture evidence (2026-11-18): `coupled-capture` passes 129 checks
(57 intent/history adapters, 54 client authoring, 18 live-peer authoring). Three
affected targets build at -j2. RNWQ v10/RNWC v9 preserve earlier encodings and
reject truncations, mixed families, foreign tile grids, changed baseline values
and failed replies carrying either half. BrowserTileEdit now captures/remits both
families under one request and one intent, retaining exact server comparisons.
Stale UI, changed values, mismatched removal targets, denial and suspension never
submit a partial edit.

The live-peer regression checks explicit grants, an ungranted second peer,
current toolset Area scope, preservation of both grants after bad grid metadata,
and one committed removal plus tile change. Combined toolset capture validates
the tile baseline before replacing remembered grants. No archives are downloaded.
No GUI/GPU, installation or new commit. The overall terrain gesture remains open.

Next observed integration seam: received-grid eraser fitting already expands SET
groups, but void fitting and occupied-door collection still accept native Areas.
Reuse those algorithms with borrowed received grid/door-position columns; do not
create native replica objects or infer affected doors from model names. Occupancy
currently uses positions against profile SET hooks, so received object poses are
sufficient input. Keep this in NWN profile/client code; generic capture stays
unchanged. Wire the resulting selected-door targets into BrowserTileEdit.removals
and its existing selection/preview lease, then verify pointer/command routing and
combined undo/recovery. This remains required before enabling void gestures.

### Received-grid destructive terrain gestures (2026-11-18)

Tier 2 implementation plan. Inputs are the installed <=65536-cell Area snapshot,
immutable parsed SET, displayed object poses and one <=2048-field pointer gesture.
Common non-destructive gestures keep their existing path. For erase/void, expand
picked cells to complete SET groups, fit/void tile rows, identify occupants of
changed targeted hooks, and capture/submit those removals together with tile CAS.
No native Area replica, object load or authored document transfer is required.

Reuse nwn1::build_area_door_hooks with borrowed grid/door-position columns; native
callers materialize their existing door list into that batch. Hook occupancy keeps
its existing 0.05 distance threshold and order. References to the parsed SET and
spans exist for one synchronous transform only; outputs own flat hook arrays.
Use the existing group expansion and void construction for both received/native
paths. Invalid grid/selection/metadata rejects before queueing; no partial output
is published. The server revalidates occupancy, placement inverses and peer grants.

Costs: group resolution already uses O(area cells) scratch; cold hook construction
uses O(cells + hooks) storage and the existing hook-by-door occupancy scan. This is
paid on released destructive gestures, not every pointer update. No measured
speedup is claimed. Preview uses tile fitting only; selected removals are computed
on release. Keep exact area/scene/context lease throughout capture and preview.
Verify native/received void parity, grouping and invalid grids, received door
occupancy/bounded target output, queue/lease correctness, production combined
capture/commit/undo and CPU scene publication. Graphical and Windows checks remain
explicitly unverified. No added protocol variants beyond the implemented captures.


Implemented gesture evidence (2026-11-18): `received-destructive` passes 177
checks: 50 local terrain/door, eight profile validation, 55 client-authoring and
64 Area presentation. rollnw-client, rollnw_test, rollnw_browser_test and
rollnw_browser_scene_test build with -j2. No GUI/GPU launch or installation.

The profile hook builder accepts borrowed tile/door-position arrays; native callers
use that same transform after capturing existing spatial rows. Received-grid void
construction and group expansion share the native algorithm. The server viewport
now previews void rows and, on erase/void release, queues changed fields plus doors
occupying changed targeted hooks. Fitted neighboring cells do not implicitly add
doors to the removal list. Ordinary gestures avoid this cold occupancy pass.
Queued membership targets remain tied to the installed Area/scene/context and
must still be present in that received snapshot before capture advances.

New tests prove void parity after native Area destruction, complete grouped-cell
voiding with height retained, invalid-grid rejection, received hook occupancy,
untargeted-neighbor preservation, unchanged-cell handling, distance threshold,
and output preservation on stale or duplicate input. Existing local erase/door
undo and server inverse-policy checks remain green. The direct UI audit now records
the server stroke route alongside the existing local route.

Self-check: native authoring is not used as client authority; inputs are borrowed
for one call and outputs own bounded arrays. No gameplay/profile rule enters the
network protocol. The cold native wrapper adds one temporary door-position vector;
no performance improvement is claimed. Remaining acceptance is full-shell pointer
interaction and actual-server erase/void-to-undo/restart coverage with the new
release route, plus Windows runtime checks. The overall editing plan is incomplete.
No new commit; earlier statements that these gestures are disabled are superseded.

### Combined commit actual-host recovery verification (2026-11-18)

Tier 1. Reuse WorkspaceTileStartup's real client/server restart fixture in
tests/server_workspace_transport.cpp: one received tile, one UUID-backed placed
item, and three server lifetimes. Extend its existing queued tile submission with
one removal on the first boot. The output is one durable operation whose tile
and membership changes both survive SIGKILL recovery and subsequent clean shutdown.
This deliberately isolates generic durability from NWN door-hook selection;
full-shell erase/void acceptance remains separate.

The test owns its temporary project and child server; received handles live only
within a connection. Reuse existing bounded capture, edit, and restart helpers,
without another fixture or production abstraction. Reject any denied/partial
outcome; compare complete checkpoint JSON, including untouched extension data,
after restart. Linux CPU/local sockets only; cost is one additional three-boot
integration case, with existing ten-second bounded waits. No performance claim.
Build the transport test at -j2, then run the terrain-startup group. A mismatch
in either recovered half disproves completion of this gate.

Evidence: `combined-host-fixed` passes all 11 terrain/startup cases after rebuilding
rollnw_workspace_transport_test at -j2. The first run rejected the new combined
case because this synthetic profile declared the legacy four-argument tile
validator. Updating the fixture to accept removal context made the test pass;
production admission was not weakened. The client queues both changes together,
receives one committed history entry, and is killed before the source file is
checkpointed. The next server recovers both halves; a subsequent tile edit, clean
shutdown, and third boot preserve the exact expected document and unchanged module.

Self-check: existing fixture and production queued-edit path reused; no production
state or protocol added. Inputs/outputs and bounded failure waits match the plan.
This establishes combined item-removal/tile recovery, not door-hook selection,
undo/redo over the actual host, or graphical gesture acceptance. Those checks and
Windows runtime validation remain open. No GUI/GPU launch or installation.

Next Tier 1 verification: extend the same actual-host combined case with applied
receipt, undo, and redo before SIGKILL. Reuse BrowserViews' staged update and
history submission paths. Require a combined membership delta on the same
subscription, one tile row and one inserted/removed object, then verify the
installed snapshot and history phase after each cut. The synthetic profile must
explicitly accept candidate-grid insertion validation for undo. This adds two
bounded network round trips, no production abstraction, no renderer, and no
performance claim. Fail on resync/full snapshot rather than accepting an area
reopen as evidence of incremental editing.

Observed failure: actual-host undo returns "Tile target is not granted" after
the combined cut is installed. Compensation's generic owner-scope check includes
the removed member, which is deliberately absent from the current area. This
prevents granting the still-visible area's tile fields. Fix the tile grant pass
to validate its own bounded field-target owners against current toolset scopes,
independently of unrelated detached membership owners. Membership restoration
keeps its existing area/retained-object admission. No remembered capture grant or
closed-area scope may authorize undo. Verify the actual-host regression and the
existing peer grant/revocation suite; no protocol change.

Verified: `combined-host-undo-scope` passes 29 checks (11 terrain/startup,
18 peer-authoring). The actual child server sends combined membership/tile deltas
for commit, undo, and redo on the same subscription. Installed snapshots retain
the original object handle on restoration and the expected tile height. The test
closes the area, waits for the server close reply, and verifies further undo is
rejected without changing history. SIGKILL recovery then preserves the final redo;
clean shutdown and third boot remain covered. No authored CAF is downloaded.

The fix independently derives tile compensation grants from current tile-owner
scopes instead of checking unrelated detached history owners. It keeps existing
batch limits and scope denial, and adds no persisted or wire state. The transport
test/server builds with -j2; no performance improvement is claimed. Full NWN
door-hook gesture integration, graphical acceptance and Windows runtime checks
remain open. This supersedes the preceding actual-host combined undo gap.

### NWN received-grid void and occupied-door integration

Tier 1. Reuse WorkspaceStartup's actual headless server, native JSON fixture
serialization, bounded browser pump, and prior combined-update assertions. Input:
one SET tile with a door hook, one native door with a stable UUID on that hook,
and one received selected-cell index. Build void rows and removal targets using
the same borrowed-grid helpers as gesture release; submit via BrowserTileEdit.
Require the NWN profile to accept commit/undo/redo and emit combined deltas on
the same subscription, then recover the final void/removal after SIGKILL.
Client construction uses received rows and parsed SET bytes, never native replica
objects. Fixture natives are destroyed before connection. No UI/GPU launch.
Cost: one small area, one child-server restart, existing ten-second network waits;
no performance claim or production abstraction. Invalid helper results, rejected
outcomes, full resyncs, or differing persisted membership/grid fail acceptance.
Graphical picking, full-shell interaction and Windows remain separate gates.

Evidence: `door-void-host-fixed` passes the new NWN integration case plus all
11 terrain/startup regressions. The test destroys native fixture objects before
connecting, builds void rows from the received grid, selects the occupying door
from received poses and SET hooks, and submits through BrowserTileEdit. Commit,
undo, and redo each deliver one combined tile/membership delta on the original
subscription; undo restores the same live door handle. No authored CAF is fetched.
SIGKILL precedes checkpointing, the next server recovers the void tile and removed
door, and clean shutdown preserves the exact expected native JSON and unchanged
module file.

The first runtime attempt exposed a fixture pose mismatch: the loaded blueprint
orientation differed from the SET hook. NWN insertion validation correctly denied
undo. The fixture now sets both position and orientation from the hook, without
changing production validation. Rejected outcomes terminate the wait immediately.
The transport test/server build passes at -j2. This closes the CPU actual-host
received-grid void/door route; eraser fitting, graphical pointer interaction and
Windows runtime acceptance remain separate. No GPU or GUI was launched.

Next Tier 1: reuse the actual-host door test for eraser fitting. Its second case
uses a two-cell SET group with one occupied hook and one plain ground candidate.
Selecting one group cell must expand to both cells, fit both to ground, and send
one door removal. Run the existing received-grid brush and target-expansion APIs,
then the same commit/undo/redo/crash checks. This tests group expansion rather than
only a single-cell replacement. Add no production state; one additional bounded
two-boot test pays the cost. Whole-grid and JSON comparisons reject partial
fitting/restoration. Graphical gesture dispatch remains unverified.

Verified: `door-eraser-host` passes both actual-host destructive terrain cases
plus all 11 terrain/startup regressions (13 total). Selecting cell zero expands
the two-cell group, fits both cells to the sole plain-ground tile, and selects
the occupying door from the received poses. NWN admission accepts the combined
edit, undo restores both original group tiles and the same live door, and redo
removes them on the original subscription. SIGKILL recovery and subsequent clean
shutdown preserve the complete expected native JSON. The ordinary void case
remains green with the same parsed topology fixture. No source project copy or
authored CAF download is used by the client operation.

Self-check: existing fitting, expansion, capture, and restart paths reused; only
test fixture data and coverage changed in this increment. Transport test/server
build succeeds at -j2. No performance claim, GPU/GUI launch or Windows runtime
verification. Actual-host eraser fitting is now covered; graphical gesture
acceptance remains open.
