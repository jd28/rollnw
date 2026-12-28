# Profile Packages And Bootstrap

- **Version**: 0.1.0
- **Last Updated**: 2026-09-02
- **Status**: Normative architecture

## Purpose

This document defines how one configured profile root selects a SmallS package,
how conventional module names are derived, and what must be ready before object
creation or deserialization. Ownership rules are defined in
[`conventions.md`](conventions.md).

## Inputs And Outputs

Inputs:

- one logical profile root from `ConfigOptions::profile`;
- an ordered set of filesystem module search paths supplied before runtime
  initialization;
- the shipped `core` package; and
- the selected profile package, including `resources.json` and sorted
  `data_specs/*.json` declarations.

Outputs:

- one resolved selected profile package;
- one validated resource-container batch expanded from `resources.json`;
- registered and validated profile propset schemas;
- validated mandatory profile hooks, initialized native/config domains, and
  optional gameplay registrations; and
- a runtime ready to create or deserialize objects.

The selected profile is a true singleton for one kernel service generation.
Batch semantics apply inside its schema, config, and native data transforms, but
there is no useful second profile to initialize in the same runtime.

## Root Versus Filesystem Path

The configured root is a logical module prefix:

```text
profile = "nwn1"
```

It is not `stdlib/nwn1`, a source-checkout path, or an install directory. Module
paths tell the runtime where to search. A package directory containing
`package.json` establishes its directory name as the top-level namespace. If
`<package path>` ends in `nwn1`, then:

```text
<package path>/package.json
<package path>/propsets.smalls   -> nwn1.propsets
<package path>/baseitems.smalls  -> nwn1.baseitems
<package path>/data/classes/*    -> nwn1.data.classes
```

The actual runtime currently registers package directories such as
`stdlib/core` and `stdlib/nwn1` directly. Development tools may discover those
directories from a workspace; installed tools receive them from packaging.

A profile root must match `[a-z_][a-z0-9_]*`, which is the lowercase subset of
one SmallS module-path identifier, and therefore cannot contain a dot or
filesystem separator. An invalid root is rejected during configuration. A
required module that resolves from more than one provider is a configuration
error; search order must not silently choose a profile ABI or persistence
schema.

## Resuming interrupted actions

An optional `<root>.profile` hook receives the active command and the incoming
command when an actor interrupts an attack or a walk to a clicked point.
For example, our NWN1 profile chooses to resume both after item use.

~~~smalls
import core.actions as Action;

fn should_resume_action(actor: Creature, previous: int, target: object, destination: vec3,
                        incoming: int, incoming_target: object): bool {
    return incoming == Action.use_item && (previous == Action.attack || previous == Action.move_to);
}
~~~

The previous target identifies the attack victim. For a point move the
target is invalid and the destination is the original world position.
The incoming target can identify the item or ability target. These handles
describe requests and can be stale. Check validity before reading an object.
Use the named action kinds in `core.actions`. The hook runs on the simulation
thread when a request replaces the current action, before any effects apply.
It should only decide whether to resume.

A true result retains one command per actor. After the interruption and its
recovery pose, the next prepare step validates the command and recomputes
movement. A refusal such as full health also returns to the saved command.
Repeated requests of the same kind reconsider the original command. Changing
commands, steering, explicit cancellation, death, movement failure or a
profile error discards it. Item transfers, casts and uses are never replayed.
Object approaches belong to the interaction that requested them.

An absent hook or false result keeps the ordinary replacement behavior.
An invalid signature fails profile startup. An execution error is logged
and discards the saved command. No callback or script value survives the call.

## Optional Terrain Authoring Policy

`<root>.profile` may expose these hooks:

```text
tile_assignments(): array!(core.replication.TileAssignment)
validate_tile_rows(owners: array!(object), cells: array!(int),
                  before: array!(int), after: array!(int),
                  removed: array!(object)): core.replication.Validation
```

Declarations are compiled at bootstrap; an absent declaration hook exposes no
tile fields. Validation is called on a prepared batch. Missing validation policy
reports nonempty batches unavailable, and an invalid hook signature fails bootstrap.

Owners/cells have one entry per sorted unique Area/cell row. Before/after each
contain eleven integers per row in the order id, height, orientation, animloop1,
animloop2, animloop3, mainlight1, mainlight2, srclight1, srclight2, liquid. The runtime
checks live source rows before calling the hook. These are native in-process
storage columns, not public field IDs or a network representation. There are at
most 16,384 rows and 16 distinct owners per call.

`removed` contains at most 128 sorted unique live objects whose removal the
server coordinator has already prepared in the same owner-thread interval.
Ordinary tile edits pass an empty array. This context is internal, not a peer
request or authorization grant; profile policy decides how removals affect tile
validation. Four-argument hooks remain supported for ordinary edits, but reject
nonempty removal context before execution.

Return `core.replication.Validation` with status `validation_accepted` (0),
`validation_rejected` (1), `validation_conflict` (2), or
`validation_unavailable` (3). Acceptance requires an empty diagnostic; other
statuses require a nonempty UTF-8 diagnostic of at most 16 KiB without NUL.
Unknown statuses, malformed results, missing hooks and execution failures are
unavailable, not policy rejection. Native source changes are conflicts. Resource
failures must report unavailable so they cannot become durable rejection receipts.
The hook must
not mutate authored state. It grants no peer permission and does not replace
field-domain checks, native publication guards or durable commit coordination.
The profile owns geometry and cross-field policy; core does not infer it from
profile or schema names. This entry point does not itself enable terrain edits.

The shipped NWN profile explicitly forwards through `nwn1.terrain` to the native
`core.terrain_native` module, which reuses NWN geometry/occupied-door-hook
validation. Registering that native module makes it available for explicit
imports; it does not select it for other profiles. It exposes no mutation or
door-removal operation.

## Conventional Module Roles

Consumers derive names by appending a fixed role to the selected root. Full
module names are not repeated in normal configuration.

| Role | Derived name | Required when | Consumer and failure point |
|---|---|---|---|
| Resource declaration | `<package>/resources.json` | Always | Resource preflight; missing or invalid fails startup |
| Propset schema | `<root>.propsets` | Always | Runtime bootstrap; missing or invalid fails startup |
| Profile hooks | `<root>.profile` | Game mode | Runtime bootstrap; a missing hook or invalid signature fails startup |
| Profile initialization | `<root>.init` | Normal game/runtime startup | Runtime; tools may explicitly disable execution |
| Combat policy | `<root>.combat` | Game mode | Runtime bootstrap; missing exports or an invalid result layout fails startup |
| Effect policy | `<root>.effects` | Effect subsystem enabled | Effect subsystem initialization |
| Config table | `<root>.data.<table>` | Owning domain requires the table | Domain/profile initializer |
| Domain policy | `<root>.<domain>` | Owning profile or subsystem requires it | That consumer's initialization |

`nwn1.baseitems` is therefore a required NWN1 domain module because the NWN1
profile consumes base-item definitions. It is not a universal requirement for a
profile whose data has no base-item concept.

Explicit full-name overrides are test or tool seams. Their default is empty,
meaning derive the conventional name from the root. An override does not change
the selected profile or permit modules from multiple profile roots to be mixed
in one runtime.

## Profile Package Layout

The NWN1 target layout is:

```text
nwn1/
    package.json
    resources.json
    propsets.smalls
    profile.smalls
    init.smalls
    combat.smalls
    effects.smalls
    baseitems.smalls
    classes.smalls
    feats.smalls
    item.smalls
    creature.smalls
    ... other domain policy modules ...
    data_specs/
        appearances.json
        ... one source-domain declaration per file ...
    data/
        baseitems/
            longsword.smalls
            ...
        classes/
            fighter.smalls
            ...
```

Conventions define roles, not a closed module inventory. A domain module exists
when an observed consumer requires its data or policy.

All persistent and transient propset declarations for the selected profile live
in `propsets.smalls`. The current NWN1 schema has 16 production propsets and all
are required for normal object import/export, so a per-domain schema-module list
adds states without avoiding work. One module also gives durable propset names a
single predictable prefix.

Schema helper values that exist only to define profile state live in
`<root>.propsets`. Fixed-layout copied C++ values remain declared in `core.*`
and may be imported as propset fields when the propset field contract permits
them. `core.*` never imports `<root>.propsets`.

## Client information declarations

The optional `replication_views()` profile hook returns named views of existing
propset fields. Declare a field once with `R.shared` when both clients need it;
use `R.game` or `R.toolset` for one audience. No annotations are required.

```smalls
import core.replication as R;
from core.replication import { View };

fn replication_views(): array!(R.View) {
    var state = "mygame.propsets.Status";
    return {View {name = "status", fields = {
        R.field(state, "current", R.shared),
        R.field(state, "authored_base", R.toolset),
        R.field(state, "history", R.toolset, 1024),
    }}};
}
```

`schema` and `field` refer to existing propset storage; this does not declare a
second schema. `maximum` is the permitted total dynamic-array length, not the
amount transferred. It defaults to 65,536, is ignored for scalar/fixed extents,
and is checked without truncating source data. If an actual selected array
exceeds its maximum, capture fails with schema/field context. Collections still
use selected pages of at most 128 values. Scalar fields always select one value.

The host reads this declaration batch and compiles its union through the existing
propset export binder. It selects named-view indices, owners and one audience;
shared rows apply to either audience. Each view's compiled rows use the canonical
manifest field order. Client requests must still pass separate host scope and
field policy; selecting `toolset` is not permission. A trusted host may grant exact
owner/field rows or named-audience access within explicitly granted native scopes.
The default audience mask is zero (exact grants only); nonzero masks are host
policy, never accepted from a client request. Inventory descendants and referenced
objects remain outside an Area's direct bindings. Binding IDs are local
to the world/schema generation and must not be persisted across replacement.
Changing view membership requires a new generation even when the union of exported
field schemas is unchanged.

Limits are 256 unique view names, 4,096 field rows across all views, identifiers
of 1–256 UTF-8 bytes without NUL, and 1 MiB of declaration storage. Empty batches
expose nothing; empty views, duplicates within a view, invalid client masks,
missing fields, unsupported snapshot types and inconsistent maxima between views
fail atomically. The current snapshot path accepts integer/newtype, float and
boolean fields and their supported primitive arrays. Text, object references and
nested records need their consumer contracts before they can be selected here.

The hook is trusted owner-thread metadata code: it must not read or change live
objects. It runs when the host explicitly requests declarations, with the existing
bounded profile execution budget. Read/compile once per schema generation; the
returned metadata owns its strings and survives VM/source teardown. Missing hooks
return an empty batch, while an incorrectly typed hook fails profile startup.

Hosts can register the batch with `register_view_information`. The existing
manifest subscription carries canonical named membership in RNPS v2, or RNPS v3
when any view advertises presentation audiences. Field-only manifests retain
RNPS v1. Add `presentation_clients = R.shared` (or `R.game` / `R.toolset`) to a
View initializer to advertise server-resolved presentation. Zero, the default,
advertises no presentation even when its raw fields are shared. Advertising a
presentation without `project_information` rejects host registration. View IDs are sorted positions plus one in
that world/schema generation. The metadata shares the existing 256 KiB wire and
1 MiB owned manifest limits; exceeding either fails rather than dropping rows.

Receivers install the descriptor in `PropsetReplica` and pass its manifest to
`select_propset_views`. The common helper expands owner/view/audience/page batches
into existing field-page requests without a receiver Runtime or profile scripts.
All audiences receive the same structural metadata, including schema names and
audience masks; only selected, host-granted values are transferred. Metadata is
not confidential or a read grant. Reusing a generation with changed names or
membership is rejected, and closing/resetting the replica discards discovery
along with values. Do not retain view IDs across manifest replacement.

The browsing host reads and registers the selected profile's declarations after
startup resources. Catalog discovery advertises information capability only when
named views exist and authorizes the toolset audience for that authenticated
endpoint. Discovery grants no native scope and opens no document. Module/Area
opens grant their existing explicit scopes. A game host can grant the game
audience through the same trusted API. Audience membership is compiled once into
a bounded field-index table, without per-object permission-table expansion.

BrowserViews exposes `open_browser_information`, a borrowed live manifest through
`browser_information`, and `open_browser_propsets` for named selection batches.
Both the manifest and the selected Area/Module must be installed/live before
selection. `build_browser_propset_values` returns owned, fully validated selected
values after receipt; installation still requires the explicit existing applied
acknowledgment. Call the builder at publication, not each frame. Closing/resyncing
either parent releases its selected values. Close before reopening either of the
two singleton information slots. Connection close resets all discovery/values.

Normal widget dispatch remains gated; these APIs do not automatically select data.
Existing server-side display projections continue to supply rule-derived values;
raw propset state alone does not establish their freshness. In particular, the
NWN health declaration does not substitute cached `hp_max` for the hit-point rule
calculation used by the existing character-sheet projection.

For rule-dependent text, the optional server-side hook is:

```smalls
fn project_information(objects: array!(object), names: array!(string),
    clients: array!(int), languages: array!(int)): array!(core.inspection.View)
```

It returns one existing group/label/value row batch per selection. Names are the
profile's explicit information-view keys; clients are exactly game (1) or toolset
(2). The host must admit declaration membership, audience, native scope and source
generation before calling `Runtime::profile_information`. The Runtime validates
live handles, input syntax and owned output; this API itself grants no access.
Profile code may refresh derived caches but must not modify authored state. A
missing hook fails an actual request; a declared signature mismatch fails startup.

Output owns its strings and survives object/VM teardown. Limits match inspections:
16 selections, 128 displayed rows including group headings per selection, 16 KiB
per string, and 1 MiB aggregate owned capacity. Invalid UTF-8/NUL, empty group or
label, duplicate selections, invalid audiences and exceeded bounds reject the
complete batch. Values may be empty and remain text; clients do not parse them
back into rule inputs. Unsupported selections must fail explicitly, not return
an empty view that appears to mean no assigned state.

The NWN profile declares shared `creature_progression` arrays alongside health.
Its named projections resolve class labels and current/maximum HP on the server;
authored health rows are toolset-only. The existing Classes widget has an owned
read-only adapter for these rows with disabled mutation controls and no edit slots.
Named presentation delivery uses the existing inspection kind with explicit
RNVI v8 interest and RNWV v2 snapshot versions. `open_browser_presentations`
requires the installed manifest and live Area/Module parent, and sends the exact
source sequence. `build_browser_presentations` copies complete correlated owned
rows without a Runtime or local rule evaluation. Named selections reuse inspection
slots, including replacement and cleanup; close/resync of either parent releases
them. When one consumer needs both raw pages and text, build both at the same
source sequence, publish together, and pass both request IDs to the existing
atomic installation call. Receipt alone never acknowledges installation.

The host grants derived text independently through `read_information_views` and
`ViewReadGrant.presentation_clients`. This mask defaults to zero; raw field grants
never imply permission to read derived rows. The catalog endpoint grants toolset
presentations only, within scopes explicitly opened by that peer. Generation,
manifest installation, scope, source sequence and declared audience are all
checked before calling the profile hook. Revocation invalidates the subscription.
Normal remote widget dispatch and retirement of the old Classes route remain
gated on UI acceptance. No automatic subscription is introduced.

## Bootstrap Transform

The startup transform is ordered and fails before ordinary object work:

```text
configured module search paths + selected root
    -> resolve exactly one selected package directory
    -> validate resources.json and expand the enabled container batch
    -> initialize the resource search path
    -> register VM types, intrinsics, and native core ABI
    -> load and validate <root>.propsets
    -> register PropsetSchema[] and prime pools once
    -> register sorted data_specs/*.json independently
    -> load and validate mandatory <root>.profile hooks
    -> load and validate mandatory <root>.combat policy
    -> <root>.profile::init initializes every native/config domain
    -> execute <root>.init when enabled
    -> permit object creation and deserialization
```

Boundary contracts:

1. Module paths are complete before the service start phase invokes runtime
   initialization.
2. `resources.json` is validated completely before any declared container is
   applied. Missing declared containers are optional and skipped.
3. Native value layouts are registered before profile source using them is
   resolved.
4. `<root>.propsets` is required and has no module-level dependency on profile
   initialization or toolset code.
5. Every propset declaration is validated as a batch before pools are used.
6. Pools are primed once after the complete schema module is valid.
7. `<root>.profile` must provide `init`, `object_instantiated`, and
   `match_qualifier` with their exact signatures. Compiled-function references
   live only for the Runtime service generation.
8. Each data-spec file is registered independently. A malformed file disables
   only its domain; profile initialization attempts every remaining domain.
9. `<root>.combat` must provide
   `resolve_attack(Creature, object)` and
   `resolve_attack_cooldown_ticks(Creature, int) -> int`. The first result is a
   value struct containing the integer fields `attack_type`, `attack_result`,
   `attack_roll`, `attack_bonus`, `armor_class`, `nth_attack`, `damage_total`,
   `critical_multiplier`, `critical_threat`, `concealment`, and
   `iteration_penalty`; the boolean fields `is_ranged` and
   `target_is_creature`; and the array fields `effects_to_apply` and
   `effects_to_remove`. The native scheduler caches the validated module,
   functions, and field offsets for the service generation.

## Optional Server Preview Resources

The selected `<root>.profile` may export
`preview_resources(array!(object)) -> array!(core.preview.Resources)`.
This selects child preview sources without loading them. Host integration must
separately admit the parent, acquire the selected resource winners, own the
temporary native graphs, and release them with the parent view. Selection does not grant
client access, mutate authored state or instantiate native objects.

The Runtime accepts at most 16 distinct live owners and returns aligned owned
results. Each result contains `total`, `resources` and `diagnostic`. Preserve the
first `min(total,16)` resource keys in order, including duplicates and empty names.
An empty name retains an unavailable source row. A whole-selection failure can
return zero total/resources and an explanation. Missing hook means no children;
a present hook with the wrong signature fails bootstrap.

Resource names must be valid UTF-8 without NUL and fit the existing 4096-byte
resource-name bound. Diagnostics have the same text rules with a 16 KiB bound;
the complete owned result is bounded to 1 MiB. Unknown/category resource formats,
invalid counts, stale owners or script failures preserve prior output. Blueprint
format support and aggregate native admission remain separate host checks.
Resource names use the kernel interner; no VM storage or native object pointers
escape selection. NWN selects Encounter's ordered Creature spawn references;
other profiles supply their own policy through this same contract.

## Optional Client Startup Models

The selected `<root>.profile` may export `startup_models() -> array!(string)`.
These are optional parsed-model preload hints for the client, declared once per
service generation. Absence means an empty batch. Names and their order belong
to the profile; the generic client/cache must not supply a profile-specific list.
The NWN profile currently declares the five shared sound/store/spawn markers
used by its viewer. This hook declares a stable list, not a resource-availability
query; it must not mutate gameplay or object state.

The Runtime returns owned lowercase names, coalescing duplicates in their first
declaration order. It reuses the display producer bounds of 4096 rows, 16 MiB of
string storage and the resource-name length limit. Empty/overlong names, invalid
results or script errors reject the entire declaration without changing output.
A present hook with the wrong signature rejects profile bootstrap.

After dependencies and startup support resources are available, the client warms
one declared root per frame using the existing synchronous model loader. Installed
HAK/game winners are read locally; this consumer performs no downloads or GPU
uploads. Resident sources survive ordinary `load`/`release` users until cache or
service teardown. Resource publication restarts the warmup pass with current
generation checks; it cannot return an old source when replacement bytes fail.
Missing/malformed optional preloads warn once per attempted row/generation and
do not block navigation or later rows. A malformed declaration warns once and
waits for a new service generation. Required resource acquisition remains a
separate startup/opening contract.

Cost is one owned name vector/cursor in the client, one residency flag per cache
entry, and resident parsed roots/supermodels. No renderer speedup or frame-time
bound is implied by pacing one root per frame.

The selected profile and configuration are singletons. The schema declarations,
config entries, and native publications they produce are batches. Changing a
combat-policy override requires a new service generation; requests reject a
configuration that no longer matches the cached policy.

## Propset Schema Contract

Input:

- one resolved `<root>.propsets` module;
- its complete batch of `[[propset(ObjectType)]]` declarations; and
- native field types already registered under `core.*`.

Output:

- one registered schema row per qualified propset type;
- object-type-to-propset indexes; and
- empty, ready propset pools owned by the runtime.

Lifetime and identity:

- schema metadata and pools live for the runtime service generation;
- pool rows are keyed by propset type and `ObjectHandle`;
- the exact qualified type name is the durable serialization key; and
- transient propsets share the namespace but are omitted from durable output.

Failure behavior:

- missing module, parse/type diagnostics, duplicate qualified names, unsupported
  object targets, or invalid field layouts fail profile initialization;
- no `core.*` schema fallback is loaded; and
- no partially registered profile is allowed to create objects.

## Config Batch Contract

Config paths are derived from the root but remain separate from module roles:

```text
<root>.data.<table>
    -> sorted direct entry resources
    -> validate typed rows and integer [[index]] values
    -> cached array!(EntryType)
    -> domain lookup/policy module
```

The runtime owns the cached array for the service generation. Rows are ordinary
values; they may contain registered native values but are not propsets and do
not contain propset instances. If config rows seed object state, a profile batch
transform applies ordinary seed rows to destination object handles.

Required tables load during profile initialization. A table that is validly
empty must be declared as such by its consumer. Structural source failure
publishes an empty domain and reports degraded initialization without
discarding successful siblings. Sparse holes and out-of-range IDs are handled
by the domain lookup API, not by unchecked array access.

## Tool And Packaging Contract

A process that starts the selected profile runtime must have the selected
profile package available before services start. This includes an LSP binary
that constructs full kernel services rather than a language-only runtime.

Packaging therefore copies complete package directories, including
`package.json`, instead of selecting source files by current import reachability.
The packaged package is the same data shape used by the game/runtime; packaging
must not silently omit a required convention module.

A language-only tool that does not initialize a game profile may load `core`
without a profile package. That is a different entry point and must be explicit;
failure to locate a selected profile is not downgraded merely because the
process is called a tool. Such a process starts kernel services with
`ServiceMode::language`, which constructs the string table, resource manager,
and SmallS runtime, initializes only the runtime, and performs no profile
schema, rules, resource, or object bootstrap.

## Failure Matrix

| Failure | Result |
|---|---|
| Empty or invalid profile root | Reject configuration |
| Required package directory absent | Fail startup |
| Duplicate provider for required ABI/schema module | Fail startup |
| `resources.json` absent, malformed, or unsafe | Fail startup before applying containers |
| Declared install/user container absent | Skip the optional container |
| `<root>.propsets` absent or invalid | Fail startup before object load |
| `<root>.profile` absent or missing a required hook | Fail startup before rules/object work |
| `<root>.combat` absent or its required contract is invalid | Fail startup before rules/object work |
| Required subsystem policy absent | Fail that subsystem's initialization |
| `<root>.init` disabled explicitly | Skip only init execution; schemas remain required |
| Required config table absent or invalid | Publish an empty owning domain, report degraded initialization, and preserve siblings |
| Optional tool data absent | Empty projection plus bounded diagnostic |

## Focused Follow-up Work

The package/bootstrap ownership migration and the foundational
[object-workbench milestone](../../../../issues/closed/rollnw-client-object-workbench-and-property-surfaces.md)
are complete. The workbench closure record links the active inventory, Encounter,
and spell presentation follow-ups and preserves their verification history.

## Selected object records

The optional `information_records()` hook declares named projections with
`core.replication.records(name, source, fields, parameters, clients)`. A source
normally takes `(array!(object), array!(array!(int)))` and returns one array of
ordinary typed records per selection. The host validates the entire selected
batch (at most 16), groups selections by source, invokes each source once, and
restores input order when copying the selected fields into owning record pages.
An audience declaration describes available information; it does not grant access.

Selected records support full ObjectHandle references in scalar and fixed-array
fields, alongside the existing integer, float, boolean, string and ResRef fields.
Object cells retain all ID/type/generation bits and may use the exact invalid
sentinel (`core.object.invalid`) for absence; providers must assign it explicitly.
Partial invalid handles and unknown core types reject the complete batch.
These are identities within the enclosing server incarnation and
sequence, not client-local objects or implicit read grants. Object columns require
RNPS manifest v7; populated object buffers use RNWV selected-record payload v4.
Scalar-only responses retain their existing bytes. Frozen rule catalogues and
static data specs cannot contain runtime object references.

A source that needs the containing object may opt into a third `array!(object)`
parameter. This aligned batch contains host-admitted parents, or `core.object.invalid`
for directly bound/top-level owners. For a nested inventory Item, the server
retains its parent from the requesting peer's live, installed inventory page.
The client cannot supply a parent ID. Closing that page, changing its source
sequence, or losing its grant invalidates the dependent records. Existing
two-argument sources allocate no parent array.

A fourth `array!(object)` parameter optionally supplies the outermost admitted
inventory owner, distinct from the Area scope. The server derives this handle
through the same peer's installed page ancestry; it does not scan world
inventories or accept client context IDs. This root equals the direct parent for
a single-level inventory. Directly bound owners receive invalid parent and root
handles. Three-argument providers keep direct-parent semantics and allocate no
root array. A trusted local capture may omit root context while supplying a
direct parent; a provider decides whether that limited context is sufficient.

All nonempty parent handles must be live, exact handles distinct from their owner;
invalid context rejects the whole batch before any source executes. Host callers
must also supply an exact live non-self root or an invalid root. A nonempty root
requires a parent and may equal it. Broken or cyclic admitted ancestry rejects
before providers run, and ancestor invalidation retires dependent records.
Host callers of `profile_record_sources` are responsible for admitting the
relationship: the runtime validates handles, not world ownership. VM inputs/results are rooted only
during capture; returned network records own their data and contain no VM borrows.
Provider arity is server-local metadata and does not change the wire schema.

A fifth `array!(core.preview.Context)` parameter optionally supplies aligned,
host-admitted standalone preview selections. Each context carries `prepared`,
`total`, ordered `objects`/`resources`/`diagnostics` arrays and a whole-selection
`diagnostic`. An absent context has `prepared == false` and no values; a prepared
empty selection has `prepared == true` and zero rows. A populated selection has
the first `min(total, 16)` rows. Unavailable sources retain their Resource and
diagnostic with an invalid ObjectHandle. Available rows carry distinct live,
non-self handles. Contexts do not grant clients direct access to those children.

The server supplies these contexts only for the retained standalone scope owner,
with matching parent identity, sequence and resource generation. Inventory and
placed objects cannot inherit them. The runtime validates the complete batch
before invoking any provider: concrete resource formats, UTF-8 text without NUL,
diagnostics up to 16 KiB and aggregate copied context data up to 1 MiB. Repeated
selections count toward that budget separately. Context inputs are copied into
rooted VM values; providers with fewer than five parameters allocate none of
these preview arrays.

NWN's toolset-only `preview_gallery_entries` record uses this context to expose
source ordinals, totals, ResRefs, availability, diagnostics and child ObjectHandles.
Empty or absent selections produce a header row with index `-1`.
`preview_gallery_setups`, `preview_gallery_models` and `preview_gallery_lights`
reuse the shared resolved visual providers for the retained children. Each flat
row adds an `entry` index into the ordered entry table; only entries carry object
identities. Missing children have diagnostics and no visual rows. All four views
are toolset-only and use the same host-admitted preview contexts, record budgets
and existing wire codecs. A single parent request can acquire the whole bounded
gallery without child subscriptions or authored creature documents.

Installed gallery bindings select the four consumer roles and their field names.
The client checks complete correlation, entry indices and child identities, then
copies the values into the existing object-preview inputs. Ordinary direct
requests keep the five-owner bound; owned gallery batches and the shared paced
asset helper support the existing 16-child prefix. Received gallery scene
composition and normal application routing remain separate requirements.

## Shared resolved rule catalogues

The optional `rule_catalogues()` hook declares ordinary shared record projections.
It uses existing record types rather than object propsets or a second schema:

```smalls
import core.replication as R;
type Choice { key: int; title: string; weight: float; };

fn choices(): array!(Choice) {
    return {Choice {key = 42, title = "Steady", weight = 1.5}};
}

fn rule_catalogues(): array!(R.Catalogue) {
    return {R.catalogue("choices", "choices", {"key", "title"}, R.shared)};
}
```

`source` names a zero-argument provider in the selected `<root>.profile` module.
Its return type must be an array of ordinary records. Providers can wrap domain
APIs that read already resolved configuration. The first selected field is the
unique signed integer/newtype record key; row position is not identity. Remaining
fields use the existing record copier's static scalars and fixed arrays; runtime
object references are rejected even when the catalogue is empty.
Different projections may select different fields from the same source; the
source runs once per declaration batch. `clients` defaults to shared and is
information membership, not a permission grant. `language` defaults to -1
(language-independent); localized projections declare their exact language ID.

The host validates all declaration names, provider signatures and reflected field
names before invoking any provider. Each provider and the declaration hook use
the existing bounded profile execution budget. These are trusted startup/config
functions, not client-selected arbitrary script entry points; they must not read
or mutate authored objects. Missing hooks return an empty batch. Invalid metadata,
missing fields, unsupported selected values, excessive counts or duplicate record
keys fail the generation instead of exposing truncated data.

The batch limits are 16 projections/providers, 64 selected fields per projection,
65,536 source records, 1–256 byte UTF-8 identifiers without NUL and 1 MiB of owned
declaration metadata. Returned arrays remain rooted only through capture; frozen
server pages own their data independently of the Runtime. A new generation is
required to change any published values or metadata. Server catalogue storage is
bounded at 16 MiB; transfers and receiver caches have their separately documented
limits in the server-owned client plan.

The standalone host freezes these declarations after module/dependency resources
are ready and before publishing startup readiness. `--profile ROOT` chooses its
package; `nwn1` is the application default. The initial NWN projections contain
shared feat/spell IDs and name references. Character-dependent eligibility, levels,
known/usage state and edit validation remain server computations. Models and other
asset bytes keep their existing resource paths. Catalogue requests use explicit
host grants for one game/toolset audience and exact catalogue IDs. Manifest
metadata grants no access to record values. Pages require that same peer's live,
installed manifest and current generation; grant/generation/service changes
invalidate them without native object pins. The standalone browsing endpoint
grants toolset-eligible catalogues after authentication and dependency readiness.
Normal client widget acquisition remains a separate integration gate.

## Verification

The profile-package migration is complete when tests prove:

- one configured root derives every default module role;
- module paths are registered before runtime service initialization;
- resource declarations are validated and applied in exact order before the
  Runtime reads active game data;
- missing or duplicate required package providers fail startup;
- `<root>.propsets` registers the complete schema batch and pools are primed
  once before the first object;
- missing `match_qualifier` rejects game startup before requirement evaluation;
- missing or structurally invalid combat policy rejects game startup, and a
  structurally valid package-specific result type drives native scheduling;
- disabling init does not disable schema registration;
- row-local domain config failures preserve valid indexed entries, while a
  structural source failure publishes an empty domain without stopping
  unrelated profile initialization;
- packaged game, client, and LSP distributions contain complete required
  packages; and
- serialized propset names, GFF conversion policy, fixtures, and tests all use
  `<root>.propsets.*` with no fallback names.

## Cost

Module-name derivation and schema validation occur at startup. No performance
change is claimed. The migration cost is repository-wide because changing the
propset module changes durable keys and because moving schemas out of `core.*`
also requires moving scripted consumers to preserve the dependency direction.
The existing issue records the observed change surface and verification work.
