# Visual Asset Protocol

This document describes how gameplay/script decisions become renderer-visible
model, light, and icon resource references.

The goal is to keep the renderer source-neutral. Smalls and rules modules decide
which semantic assets an object needs. C++ owns object-component storage,
resource loading, validation, and renderer submission. Renderer passes consume
uploaded renderer data, not NWN table policy or model-name rules.

## Data Flow

```text
propsets, native Info rows, load_config Rules rows, equipment, appearance state
  -> Smalls resolver functions
     nwn1.placeables.update_visual
     nwn1.doors.update_visual
     nwn1.creature.update_visual
     nwn1.item.update_visual_for_slot
  -> core.visual native row functions
     clear_visual, clear_visual_slot
     set_visual_hold_animation
     add_visual_model, add_visual_model_row, add_visual_part
     add_visual_light
  -> C++ object components
     ObjectVisualState
     ObjectVisualModel[]
     ObjectVisualLight[]
  -> viewer/runtime assembly
     load model ResRefs at the renderer boundary
     apply PLT/material/animation/socket compatibility data
     create model instances and light lists
  -> renderer frame protocol
     RenderModel, ModelInstance
     PreparedModelDraw, PreparedModelSurfaceDraw
     light packets and renderer passes
```

The common case is a batch of rows for one changed object. A single static
object has one root model row. A weapon or shield has one or more item model
rows. A humanoid creature has body/loadout rows, plus equipment rows owned by
slot. Area and viewer code later collect these component rows into renderer
instances and flat draw streams.

## Equipment Boundary

Equipping is an engine transaction. C++ owns the mutation of equipment slots,
inventory ownership, object/component versions, and effect ownership. Smalls
does not replace that transaction.

Visual resolution happens after the equip state changes. The input is the object
and its current equipped item handles. Smalls reads the relevant creature/item
propsets and `load_config` data, then emits the rows the renderer needs:

- creature body/loadout rows for the owner object
- equipped item rows partitioned by slot
- optional attachment rows such as wings, tails, shields, cloaks, and weapons
- object-wide hold animation state for the assembled visual

Render passes consume the models and materials prepared by scene assembly.
The NWN scene adapter loads the resolved `ObjectVisualModel` rows; it does not
inspect native equipment objects or base-item IDs.
If an equipped item changes the visible model, icon, attachment, or animation
state, that change must be expressed as explicit row data before renderer
assembly begins.

Creature model assembly accepts prepared `ObjectVisualState` directly through
the batch `build_creature_visual_scenes` entry point. It uses visible row
kind/slot membership for equipment and cloak assembly; native `Item` or inventory
objects are unnecessary. The selected-profile `project_creature_models` batch
maps the existing appearance/body-variant integers into owned root candidates,
humanoid assembly mode, attachment/helmet scales and hand visibility/scale.
Candidates are ordered by the profile; consumers select the first available one.
The hook needs no native creature, inventory or propset lookup.

`NwnCreatureAssets` resolves those candidates against the complete server catalog
and installed resource precedence, then acquires root dependencies through the
existing paced model job. It never downloads installed winners. Its bindings
hold the selected root and exact policy for the prepared scene overload; that
overload does not repeat base-rig resolution. Publication and generation checks
must finish before synchronous scene loading. Specialized NWN wing mesh
compatibility filtering remains a separate concern.
Existing local loaders and gameplay action timing consume the same profile
producer; local loaders select against the current resource registry and call
the common assembly implementation.

Recipe batches contain at most 4096 rows with 16 MiB of owned storage. Candidate
names are nonempty resrefs and scales finite/nonnegative. Unknown appearances
produce explicit row diagnostics; missing hooks, malformed results, unavailable
roots or stale acquisition scope reject without replacing prior outputs. These
recipes are local intermediates, not additional wire data or a new identity.

`NwnAreaAssets` composes decoded `AreaViewSnapshot` batches into one acquisition
job for selected tiles, rigs, visible visual rows and toolset helper models. It
reuses the wire validator, rig resolver, SET decoder and model dependency graph.
The selected-profile `project_model_uses` hook interprets kind/slot/part metadata;
`project_toolset_models` supplies helper names, scale and rendered/CPU source use.
NWN slot choices and helper names remain in `nwn1.display`. No native objects or
propsets are needed to run either projection.

Model-use output is 0 to skip, 1 to include, 2 for the first visible nonempty row,
or 3 for the first visible row even if empty. There is one first-row selection per
object: the static root or creature cloak. Visibility is applied before selection;
ground-item rows retain the existing consumer's game-mode visibility. Missing
optional rows/helpers retain fallback bindings. Missing required rigs/SETs,
malformed sources, IO failures and stale generations reject publication.

Bindings index the caller's immutable snapshot arrays and retain server context
and ObjectHandles. Acquiring a job owns the selected names and policies, with no
borrow from those arrays. One catalog index and graph serve the complete batch;
installed resource precedence is preserved and only winning module sources need
transfer. CPU helpers omit materials and emitters, while retaining bitmap files
whose presence affects imported topology. No scene is installed or acknowledged
by this job; publication occurs explicitly at a consumer-safe boundary.

After publication, `build_nwn_area_scenes` validates snapshot identity, acquisition
scope, recipe/index shapes and publication of this job's dependency keys against
the active kernel registry. It translates selected rows to `PreparedAreaVisual`
batches, keeping transport types outside the renderer. `build_area_visual_scenes`
then uses the existing tile placement, model caches, creature bindings, item-ground
pose, palettes, lights and overlay transforms to return owned `PreviewScene`s.
Failed batches leave all previous output scenes intact. Staging can retain normal
resource-cache acquisitions even when scene construction fails.

Prepared scenes mark their identities as external. Picking and record statistics
validate those presentation handles without querying the local object pool, and
destruction never treats an external root as native ownership. Root handles are
otherwise left invalid by assembly. This prevents a server handle whose bits
coincide with a local object from borrowing that object's state or destroying it.
Ordinary local scenes retain their existing native validation and ownership.

The overlay batch accepts borrowed point/spawn/sound rows and explicit marker
source/scale values. Native wrappers and prepared consumers share the same batch
implementation. Indices and server ObjectHandles identify renderer records;
resource/model leases retain the existing renderer lifetime rules. Scene assembly
is synchronous after acquisition, with no network waits or native object creation.
UI installation and frame-budget measurement on large areas remain separate
gates; no editing route is enabled by these APIs.

The client `BrowserViews` lifecycle now receives these snapshots through the
existing catalog/RNVI/RNWT protocols. Capability discovery is explicit after
browser readiness and opens nothing. Its two indexed slots cover the pinned Area
viewport and one replacement; the common receiver pulls bounded compressed parts
alongside ordinary resource traffic. A complete receipt exposes staged data but
never sends an applied acknowledgment. `install_browser_area_views` is an explicit
consumer assertion that installation succeeded and the prior scene was released;
it queues applied, then closes the previous live interest. The application does
not call this assertion yet. Cancellation, resync and disconnect discard staging,
and reconnect requires a fresh explicit selection. Consumer-owned scenes must
observe invalidation before drawing or exposing stale data to inspection routes.

The batch entry point does not resolve the supplied owner handle or create
native creatures/items. Its scenes have no native root-object ownership;
the receiving application keeps server identity in its presentation mapping.
Only a complete successful scene batch replaces outputs. This is a renderer
input boundary, not a network format or permission to expose partial native
objects to gameplay scripts. Store inventories and other editing data are
separate subscriptions and do not enter this display contract.

Rows are mode-filterable data. Default rows render in both game and toolset
contexts. Producers can mark a row hidden in game mode or hidden in toolset mode
when editor helpers, placement previews, or gameplay-only visuals need different
visibility. The renderer consumes those flags as data; it does not infer the
mode from model names or source tables.

## Row Contract

Smalls writes visual rows through `core.visual`. The native functions are generic
over `object`; they do not know whether the object is a door, item, creature, or
placeable.

`ObjectVisualModel` is the C++ storage row:

- `model`: semantic model `ResRef`
- `attach_to`: socket or target node name, if the row is attached
- `attach_from`: source socket/node, if needed
- `kind`: root model, item model, creature model part, or creature attachment
- `slot`: equipment/loadout slot, or `-1` for no slot
- `part`: source item/body part vocabulary
- `source_part`: authored part number before mapping
- `model_part`: resolved dynamic model part number
- `flags`: row behavior such as `requires_wearer`, `hidden_in_game`, or
  `hidden_in_toolset`

`ObjectVisualLight` is the C++ light row:

- `light_color`: semantic palette/index value
- `light_offset`: local-space offset

`ObjectVisualState::hold_animation` is the object-wide steady-state animation
selected by the rules layer. It is a true singleton rather than a row: one
state applies to the object's root visual assembly. The renderer performs the
named lookup once when the visual is loaded or refreshed. A missing named clip
leaves the model in bind pose; it does not select an unrelated fallback clip.
Standalone blueprint previews request the authored `default` hold pose instead
of applying persisted gameplay state. Gameplay states can deliberately move
meshes below the world floor, which is not a useful isolated authoring view.

Out-of-range behavior is explicit at the producer boundary. Invalid appearance
rows fail the resolver. Invalid attachment indices return an empty row. Empty
model `ResRef`s are rejected by the row consumer. Missing resources are counted
or warned at the loading boundary, not inferred by renderer passes.

### NWN door appearance inputs

NWN door state does not index one interchangeable appearance catalog. The two
persisted fields have different sources:

- `Appearance == 0`: `GenericType` indexes `genericdoors.2da`. These are the
  portable door appearances exposed by the editor chooser.
- `Appearance != 0`: `Appearance` indexes `doortypes.2da`. These rows describe
  tileset-specific doors referenced by tile door slots in SET data. Existing
  objects must remain loadable, but these rows are not offered as generic
  replacements because their required tileset or optional content may not be
  active.

Either table can refer to a model supplied by content absent from the active
resource set. Resolution reports the missing model and the renderer uses its
explicit missing-resource visualization; it does not derive replacement model
or texture names.

## Models

Smalls communicates semantic model references as `ResRef`, not as concrete
filenames and not as `Resource`.

That distinction is intentional:

- Smalls decides which model identity should exist for the object.
- C++ decides which concrete resource type and upload path satisfy that identity.
- Renderer code sees uploaded model data and draw records.

NWN `nwn1.*` modules construct model resource identities from table data. That
source policy stays in `nwn1.*`, not inside `nw::render` and not in low-level
object components. Another rules module can emit different `ResRef`s or row
kinds without changing renderer passes.

## Icons

Icons are not model rows and are not part of the model renderer protocol.

Item icon resolution returns icon `ResRef`s for UI/tooling consumers. The C++
side can ask Smalls for an item icon when a UI or preview tool needs one, then
the texture/image loading boundary decides whether the concrete source is TGA,
DDS, KTX, PLT, or another supported image format. The renderer should not care
which authored image format produced the icon.

Model rows may carry an icon hint for tooling, but renderer model loading does
not depend on that hint.

## Ownership

Smalls owns policy:

- resolving base-item, appearance, placeable, door, and creature state
- lowering current equipment into visual rows
- mapping equipment changes to visual rows
- deciding when a row requires wearer context
- emitting root, item, body/loadout, attachment, and light rows

C++ object components own storage:

- mutating equipment and inventory state before visual rebuilds
- `ObjectComponentSystem` stores visual rows by object handle
- rows are cleared and rebuilt on object load or on relevant state changes
- rows are contiguous per object and cheap to scan for viewer/runtime assembly

`nw::render` owns renderer meaning:

- validating and loading model assets
- applying material, PLT, animation, socket, and deformer data
- creating `RenderModel` and `ModelInstance` data
- collecting `PreparedModelDraw` and `PreparedModelSurfaceDraw` arrays
- submitting renderer passes through `nw::gfx`

## Boundary Rules

- Do not resolve model names in renderer passes.
- Do not infer rules from model, texture, or node names.
- Do not make C++ read propsets for visual policy, except for narrow temporary
  migration bridges.
- Do not return `Resource` from visual/loadout resolvers. Emit semantic
  `ResRef`s and let C++ pick the concrete load path.
- Do not add per-frame visual resolution. Resolve on object load or state change,
  then iterate stored rows.
- Keep NWN oddities in `nwn1.*` lowering code until they can be replaced by
  source-neutral authored data.

The renderer boundary is explicit data, not a name convention.
