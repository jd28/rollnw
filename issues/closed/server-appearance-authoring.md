# Server Appearance and Item properties authoring

> **Closed 2026-12-16.** Connected selectors, appearance edits, item properties, two-client publication and crash recovery passed. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2 family; active after Sound. Preserve the existing workbenches. Completion
requires received controls, server admission, exact personal history, checkpoint/
recovery, independent peers and retained scene/selection. Item properties remain
part of this family, not deferred feature work.

## Appearance candidate producer — 2026-11-25

Tier 1 first implementation step. Patterns: `workbench_choices.cpp` consumes
profile-produced integer assignment rows; `nwn1/authored_text.smalls` owns their
nine-column shape. `nwn1/creature.smalls:set_appearance` initializes 20 body parts
when changing to a humanoid with no existing segments. Door policy validates an
appearance/generic-type pair; Placeable policy validates one selector. All three
policies currently mutate native objects and rebuild visuals.

Input: 0..16 live Creature/Door/Placeable owners and two integer selectors per
owner (appearance, generic type; second selector must be zero for other types).
Output: one owned array of typed integer assignment records per owner, at most
21 rows each. Each row names the actual profile schema/field and expected/desired
value. Creature candidates include all body fields as conditional writes so a
concurrent body change cannot silently invalidate default initialization. Reads
must find existing propsets; invalid owners/selectors/shapes reject the batch.
The provider never writes objects or updates visuals. The Runtime owns transient
VM arrays; the record capture owns the resulting wire columns.

The common case requests one selected appearance, not every possible appearance
multiplied by every body field. Cost on Linux/Windows CPU is one model-policy
lookup and at most 21 output records per owner, plus normal VM/record allocations.
No performance claim. Stable field identities stay in the profile. Reuse the
existing default-body policy and record transport; no appearance opcode, version
fallback, full-document transfer or speculative generic command dispatcher.

Implementation: add `nwn1/appearance_authoring.smalls`; declare/export its record
source from `information_records.smalls` and `profile.smalls`. Verify candidate
rows, invalid inputs, unchanged native JSON and reflected provider metadata in
the existing server profile test target. This producer alone does not enable UI
editing or establish server write admission. Next: enforce the same coupled
candidate policy at admission, wire the existing selector to acquire/submit it,
and verify history/recovery and view refresh before claiming completion.

Admission step: partition only changed appearance-selector owners from the
already bounded primitive batch. Compute each selected profile candidate from
current native state and the proposed selector pair; require every changed body
value to match. Generic admission has already checked CAS/types/unique targets;
equal-value writes do not reach policy, so missing unchanged rows use native
values. Reject invalid selectors and incomplete/inconsistent initialization.
Personal inverse validation remains structural, preserving exact historical
values. Cost is bounded scans of at most 128 admitted rows per selected owner;
no core schema names, protocol changes or additional persistent state.

The real history test disproved the assumption that primitive inverse policy was
already structural: `PropsetAssignmentChanges::validate_policy` unconditionally
ran the forward hook. Pass the existing server-only `ObjectAssignmentOrigin`
decision to that internal helper. Retained history skips only the forward hook;
generic admission/CAS and profile-derived record preparation remain in place.
Verify appearance restoration plus existing class/history regressions, especially
rejection when restoration would require unrecorded spellbook effects. This adds
no client-selectable bypass or wire field.

## Verified server candidate/admission step — 2026-11-25

Implemented the profile source and coupled forward validation. One new case in
the existing workspace target covers mixed Creature/Door/Placeable candidates,
invalid selectors/shapes, no native mutation during capture, reflected source
metadata, missing/altered body-part rejection, and real capture/admission/history.
The committed Creature JSON matches the existing native appearance policy;
undo restores its original empty body and redo restores the exact candidate.
All 211 selected profile, primitive-validation, object-assignment and history
cases pass (79.501 seconds locally). Earlier producer/profile checks passed 103
cases; these overlap the final run and are not additional coverage. Build -j2,
formatting and diff whitespace checks pass. Evidence:
`tmp/server-client-verification/appearance-candidates/`.

Compiler constraints encountered: nested index expressions with adjacent closing
brackets require intermediate offsets, and generic `array.push` of a Creature
into `array!(object)` requires a cast. Follow existing script conventions here;
do not expand this family into compiler work.

Self-check: one current record source, no new wire type, profile owns schema and
default-body rules, batch output is bounded and invalid input fails explicitly.
ObjectHandles identify live owners; schema/field indexes are resolved by existing
manifest binding. No new pointer-heavy core path or performance claim.

Next: received Appearance selector acquisition/submission, including retained
scene/selection and stale-popup rejection; then body/color and Item properties
controls. The producer and history tests do not establish UI, connected-peer,
host crash, graphical or Windows acceptance for this family.

## Received selector path

Reuse `AppearanceCatalog` filtering/list rendering, but populate connected options
from server profile records instead of client rule tables. Installed UI bindings
name the option and candidate sources; no source/schema names enter generic
transport. Current Appearance records supply display values; each selected option
requests one candidate (at most 21 assignments), closes its temporary interest,
then uses existing integer capture/CAS submission. Do not transmit all candidate
body values for every possible appearance.

Extend the existing integer-choice row converter to also accept a single selected
candidate with explicit provider parameters. Preserve its manifest/type/owner,
duplicate-target, byte/row and atomic-output checks. Existing complete choices
must still advertise their current option; a selected candidate need not do so.
Reuse record acquisition ownership and cancellation machinery, retaining one
queued gesture and releasing the old Appearance interest before consuming a
second record slot. Stale tab, owner, publication, connection or manifest cancels
before submission; server capture remains the authority for revisions.

CPU cost: bounded option metadata when the selector is requested, then one small
candidate response and existing capture/commit round trips per selected edit.
No asset download or client native-object lookup. No latency claim. Verification
must include malformed candidates, close backpressure/cancellation, real existing
command routing, received clicks, commit/history and scene/selection retention.

Open Item-properties boundary: native `ObjectItemPropertyState` is not a reflected
record array. Resolve this against generic record authoring without adding an
NWN-specific wire family; preserve actual project data.

## Received candidate and command evidence — 2026-11-25

Implemented a profile-owned `appearance_options` metadata source (no model loads),
the selected integer-candidate converter and asynchronous acquisition. Complete
choice menus still require their current option; a selected candidate shares the
same row/type/target checks without that requirement. Cancellation retains its
request until the close can be queued; session replacement drops only old state.

Installed Appearance bindings now resolve the candidate source. Existing
`object.set_appearance` and `object.door.set_appearance` commands queue server
candidates, fenced by displayed owner/publication, tab, session and metadata.
The old Appearance subscription closes before candidate acquisition, retaining
displayed values until ordinary reconciliation. No new wire command or legacy
version adapter was introduced. Generic capture/CAS/history owns submission.

Verification: client and tests build at -j2. The 56 Appearance binding/acquisition
cases pass. All 82 choice and authoring cases pass, including malformed candidate
atomic rejection, cancellation/backpressure and closed-before-capture ownership.
One actual owned-server Creature command case passes selected-candidate receipt,
commit, refreshed Appearance, undo/redo and exact saved JSON matching the native
profile policy, with no client native mutation. Its explicit root reacquisition
does not prove in-place scene retention. Evidence:
`tmp/server-client-verification/appearance-commands/`.

Self-check: one bounded selected candidate (up to 21 rows for this profile),
existing record slots and integer mutation batches, no additional persistence or
core profile names. Invalid/stale inputs reject before submission. No measured
performance claim. The visible selector remains disabled: connecting option
metadata to its existing filtering/click/keyboard controls is next. Body/colors,
Item properties, placed-scene retention, peer/recovery, graphical and Windows
acceptance remain open; this is not family completion.

## Received selector implementation — 2026-11-25

The main Appearance selector is enabled for received Creature/Door/Placeable
presentations whose installed bindings provide options and a candidate source.
Accessory/body/color and Item controls remain separate outstanding work.

Batch contract: 1..16 unique live owner selections plus language/cursor/count
arguments produce one owned page per owner, at most 512 option rows each,
within the existing record wire/byte limits. Installed bindings specify all five
column names; the converter validates complete replies before publishing any
output, rejects duplicate/negative IDs, malformed columns, missing names/models,
unsupported owners and mixed languages. Options contain metadata only. No native
objects, client rules or model resources are read by the conversion.

On Linux/Windows CPU the cold transform copies received strings, builds existing
case-folded filter keys and sorts N rows in O(N log N), with O(N + text bytes)
owned storage. Existing catalog preparation is shared with local loading.
The per-frame installed path does not regenerate options. No performance claim.
Opening the selector releases the baseline interest while retaining display
values, then uses that record slot for options; the temporary interest closes
before publication. Navigation closes only a matching owned request. Baseline
and option values remain fenced by root/metadata/publication identity. A selected
row uses the already verified selected-candidate path. No new protocol format.

Verification: all 88 selected Appearance conversion, native catalog/control,
received publication, acquisition/cancellation and connected-selector cases pass
(65.295 seconds). The connected case opens the actual field, acquires options,
filters them, rejects a stale-publication click, selects the row, then checks
commit/undo/redo/refreshed values and exact saved JSON. A synthetic alternate
profile checks reordered column names, 130 rows spanning pages, shared filtering
and atomic rejection of duplicate IDs. The initial sandbox run passed 15 CPU
cases but could not start the local host; rerun with local-server access passed.
Client/test builds at -j2 and whitespace checks pass. Evidence:
`tmp/server-client-verification/appearance-selector/`.

Remaining acceptance: connected Door/Placeable navigation and keyboard coverage,
including first-use previous/next when options have not yet been requested;
cancel/reopen while options are in flight; placed scene retention; peer and host
recovery. Graphical/Windows checks remain open. Then complete body/colors,
accessories and Item properties before moving to Inventory/Store. Earlier notes
that the visible main selector is disabled are superseded by this implementation.

Selector completion step (Tier 1): Door/Placeable previous/next controls are
visible immediately on entering Appearance, but currently have no rows until the
chooser opens. Acquire their bounded option metadata on explicit section entry;
disable cycles until receipt and include catalog status in workbench change
detection. Creature options remain chooser-triggered. Reuse the same acquisition,
conversion and close path; no new protocol or pending-cycle state. Cost is one
metadata query per received Door/Placeable Appearance publication, no assets.
Verify native/received controls and real-host click/keyboard/history/save paths,
plus cancellation during acquisition. Invalid metadata fails visibly; stale
publication or tab cannot submit. This does not establish placed-scene acceptance.

Observed correction: the fixture Placeable table has 16,500 rows. Raising the
new option source's mistaken 16,384-row cap to the existing 65,536-row limit
exposed the actual whole-response limit: retained record storage exceeded 1 MiB
at page 52/129. Keep that limit. Use the existing three integer query arguments
`language, after, count`, where `after` is the last received ID and count is
1..512. Scan source IDs after that cursor until count valid options or table end;
a short page ends enumeration. This scans source rows once across requests and
does not infer policy from model names. Stage at most 65,536 options and 16 MiB
of catalog storage per displayed client selector; close each page before the next,
reset progress lease per completed page, and publish only the complete sorted
catalog. Invalid/nonprogressing pages, changed authority or exceeded budgets
fail without publishing a partial list. The bounded 16 MiB cold selector budget
is separate from each unchanged 1 MiB server response budget. No new wire version.

Paging exposed a native-return GC lifetime defect (Tier 1 fix):
`detail::make_value` allocates a returned native struct while its C++-held
`ScriptString` fields are not roots. Allocation can run major or emergency minor
collection. The Placeable capture fails on a later page with a dead `label`.
The focused `SmallsModules.NativeStructResultRootsStringsDuringReturnAllocation`
test reproduces collection of that string while wrapping the native result.
Before allocation, root the reflected heap-reference offsets for that native
struct; after copying, apply the existing write barrier for those references.
This is one native ABI return value (true singleton); its reference fields are
processed as a contiguous metadata batch. Cost is O(heap_ref_count) per native
struct return, scoped root-stack storage only, no profile policy or GC redesign.
Zero-reference native returns perform an empty root scope without adding roots.
Verify the failing regression, native-module tests and the real Placeable
enumeration/edit lifecycle.

Paged selector and native-return verification — 2026-11-25:
- Client, server and both affected test targets build successfully at `-j2`.
- The forced-collection native-return regression fails before the fix and passes
  afterward. All 56 native-module/configuration cases pass (25.936 seconds).
- All 10 Appearance binding/connected cases pass (10.168 seconds). The connected
  Placeable case enumerates beyond 16,384 rows, then selects, commits, undoes,
  redoes and compares exact native JSON. Door/Placeable controls also cover Enter
  and next-button edits; Creature covers cancel/reopen and stale click rejection.
- All 82 generic choice/authoring cases pass (4.165 seconds).
- Evidence: `tmp/server-client-verification/appearance-paged-options/`, including
  the pre-fix dead-label server log and failing regression XML.

These checks close the main selector's connected navigation/cancellation gap.
They do not establish graphical/Windows or placed-scene/peer/recovery acceptance.
Body parts, colors, accessories and Item properties remain the next implementation
work. No new wire format or compatibility adapter was introduced. The GC fix
reuses reflected reference offsets, scoped roots and existing write barriers;
no performance improvement is claimed.

## Creature color control — Tier 1 next transform

Input is the existing four received color rows (channel, label, value, palette)
for a humanoid Creature, plus one user-selected palette value. The profile owns
channel-to-field identities and `can_set_colors` policy; the installed UI owns
palette presentation. Values change per gesture; bindings are stable for the
manifest generation. Invalid channels, non-humanoid owners, stale publications
and values outside the profile palette domain reject without mutation.

Reuse the nine-column integer candidate records and existing capture/CAS/history
path. Add a color-candidate installed role (two integer parameters, channel and
value), resolve its source from the manifest, and generate one typed assignment
per owner in a batch of 0..16 owners. Server forward admission also applies color
policy so bypassing the widget cannot bypass validation. History retains exact
old values through the existing structural inverse policy. No new wire message.

The common case is one palette click and one assignment. On Linux/Windows CPU,
policy reads one Creature appearance and validates one channel/value; client
presentation scans at most four copied rows. No client native-object lookup on
the received path. Reuse existing palette markup/click handling, add publication
fencing to queued clicks, and keep local controls on their existing path. No
performance claim. Plan B is to leave the control disabled if the installed
profile omits its candidate source.

Done for this step: actual received palette click, stale-click rejection,
commit/undo/redo and exact native saved JSON in the connected Creature case;
existing local color-control and appearance tests still pass. Graphical and
placed/peer/recovery acceptance remain separate family gates. This removes the
need for a color wire opcode or a parallel local edit store.

Implemented and verified — 2026-11-25: received color rows now drive the existing
palette, with publication-fenced queued clicks and the ordinary pending command
result. `object.creature.set_color` acquires a profile candidate, validates its
channel/current value against the received row, and uses existing scalar
capture/CAS/history. The profile validates direct forward assignments as well as
candidate requests; retained inverses keep structural history policy.

The actual connected Creature palette test passes click/commit/undo/redo, stale
publication rejection and exact persisted JSON, with no local mutation epoch or
undo entry. All 16 selected local-control/binding/connected tests pass (15.100
seconds), seven primitive-policy cases pass, and all 82 shared choice/authoring
cases pass (3.999 seconds). Client, server and affected test targets build at
`-j2`; formatting, whitespace and the 130-command ledger check pass. Evidence:
`tmp/server-client-verification/appearance-colors/`.

Self-check: no new wire message, compatibility path, persistent store or native
client-object read in received palette handling. Installed bindings resolve the
profile source; schema identities and color domain stay in the profile. The
single-click callback is a UI event boundary; its server request uses the batch
candidate transform. No measured performance claim. Body/accessory controls and
Item properties remain next; graphical/Windows and placed/peer/recovery color
acceptance are not established by these standalone headless tests.

## Wings and tails — Tier 1 transform

Input: received wings/tail values and profile accessory tables, queried in pages
of at most 512 rows after an ID. Zero is the existing None option and may have
an empty model; other options follow the existing profile table validity rule
(label or model). Output uses
existing option columns and one generic integer candidate per selected owner
(0..16 owners). Candidate requests use accessory index/value; installed sources
keep profile names out of transport. Invalid owners, indices, values or pages
reject atomically. The profile reuses `can_set_accessories` for forward admission.

Reuse the existing selector and paging lifecycle. Each field has its own installed
option source and cached catalog. Changing fields cancels the owned in-flight
page before resetting the cursor; source/field/publication fences prevent late
wing rows populating tails. Cost is linear option capture and the existing sort
per completed cold catalog; no asset download or per-frame native-rule lookup.
No performance claim. The two source wrappers share one profile batch transform;
no wire version or compatibility decoder is needed.

Done: actual received wing and tail clicks, None, cancellation during a field
switch, stale publication rejection, commit/undo/redo and exact saved JSON in the
connected Creature test. Preserve main selector and local-control behavior. Scene,
peer/recovery and graphical acceptance remain separate family gates.

Implemented and verified — 2026-11-25: installed wing/tail option sources share
one bounded profile provider and the existing paged selector. Accessory commands
use profile-produced integer candidates and generic CAS/history. Direct forward
assignments validate through `can_set_accessories`; retained history remains
structural. The actual connected Creature test switches from an in-flight wing
request to tails, checks the cancelled request drains without publishing wing
rows, then edits wings/tails to a model and None with exact undo/redo and saved
JSON. Stale publication clicks are rejected.

The first connected run exposed an incorrect new assumption: existing accessory
table validity accepts a label without a model. The converter now matches that
policy, retaining None and label-only rows without inferring policy from names.
The failure also exposed diagnostics read in the same argument list as the call
populating them; options now check the result before formatting its error.
Received catalogs are cleared when their publication is retired, preventing an
old catalog from surviving failed or replaced acquisition. The test wait now
checks the demand phase, rather than mistaking a previous ready catalog for
successful accessory acquisition.

All 30 selected Appearance/local-control/connected cases pass (29.677 seconds),
seven primitive-policy cases pass, and all 82 shared choice/authoring cases pass
(4.022 seconds). Builds at `-j2`, formatting, whitespace and the 130-command
ledger check pass. Evidence, including the earlier failures:
`tmp/server-client-verification/appearance-accessories/`.

Self-check: current option and candidate records only; no new wire opcode or
compatibility layer. Installed UI bindings own source/column names, the profile
owns accessory fields and validity, and received controls avoid native client
objects/rules. No performance claim. Body parts and Item properties remain next;
placed-scene, independent-peer, crash-recovery, graphical and Windows accessory
acceptance remain open.

## Body-part lists — Tier 1 transform

Observed inputs: 20 stable profile body fields; the existing editor exposes only
parts available in the resolved assembly. Each part has uint8 model values and
at most 256 unique options, including a retained current value even when absent
from the catalog. Mirror is an option value/flag, not an implicit second write.
`can_set_body_parts` admits uint8 values for an available part; it does not require
the value to be a listed model. Preserve that existing authoring behavior.

Reuse the existing two managed lists and generic integer candidate batches.
A profile body-options source receives 0..16 owners with one part parameter and
returns owned id/label/detail rows, bounded to 256 per owner. A selected body
candidate receives part/value and returns one actual schema/field assignment.
No client-native rule lookup or asset transfer. Forward admission validates body
writes against current profile assembly policy, except coupled appearance
initialization, which retains the already enforced complete-candidate policy.
Retained history restores exact old values structurally.

Received lists intentionally suppress script callbacks. Capture their native row
identity/publication before SDK dispatch and route activation through the current
Appearance demand. Selecting a part acquires its options, closes the temporary
record interest, then publishes both existing lists atomically under one token;
selecting an option submits the ordinary candidate/CAS edit. Cancel, tab changes,
root/metadata replacement and late replies retire only the owned demand. Keep the
normal labels, option detail flags and current-value selection. No replacement UI.

Cost on Linux/Windows CPU: one bounded catalog walk per explicit part opening,
O(options) copied display storage, and one assignment per edit. Static part names
stay in the profile; no new wire type, compatibility path or speculative scheduler.
No performance claim. Done requires received list activation and option clicks,
invalid/stale rejection, commit/undo/redo, exact native JSON, and unchanged local
body controls. Placed-scene/peer/recovery and graphical acceptance remain family
requirements. Implement source/admission first, then the actual list lifecycle.

Source/admission step verified — 2026-11-25: `appearance_body_options` and
`appearance_body_candidates` use existing information records. Options preserve
the native Current/Armor/None/Mirror descriptions and ordering. Forward body-field
validation reuses `can_set_body_parts`; owners in a coupled appearance change
remain subject to the complete initialization candidate instead. Seven primitive
policy cases pass, including all available parts in the fixture, retained current
options, exact field identities, uint8 bounds, nonmutating capture, and existing
coupled initialization/history. All three connected Appearance lifecycles still
pass (11.776 seconds). The initial Smalls bit-expression syntax error was corrected
to use the existing `core.bit.and` intrinsic before the passing runs. Builds,
formatting and whitespace checks pass. Evidence:
`tmp/server-client-verification/appearance-body-providers/`.

Received body controls verified — 2026-11-25: the existing body-part and model
lists now route native activation through publication-fenced server candidates.
Opening a part loads its options; clicks and keyboard cycling submit generic
integer edits. Closing the popup and changing controls retire its owned request.
Color-field entry reuses the same popup-close path as the color-editor entry point.

The connected Creature case opens the actual head row, rejects the stale DOM row
after republication, clicks a model, commits, undoes/redoes, cycles the selection,
closes the popup, and checks exact saved native JSON. All 30 existing selected
Appearance cases pass after the final control change (28.362 seconds for the run,
which also exposed an incorrectly sorted synthetic manifest in the new test).
After correcting that fixture, the additional body-option converter case passes:
alternate column names/order, uint8 bounds, duplicate IDs, malformed text, stale
schema and unchanged output on rejection. Seven policy cases and 82 shared
choice/authoring cases pass (3.990 seconds for the latter). Client/test builds at
-j2, formatting, whitespace and the 130-command ledger check pass. Evidence,
including the fixture failure and its passing rerun:
`tmp/server-client-verification/appearance-body-controls/`.

Self-check: bounded batches and staged publication reuse current information
records, generic candidates and scalar CAS/history. No new wire command, protocol
compatibility path or client-native rule lookup. No performance claim. This test
explicitly reacquires the root after edits; placed-scene retention, independent
peers, recovery, graphical and Windows acceptance remain open. Item appearance
and Item properties are next; this does not complete the Appearance family.

## Item model options and native-storage boundary — Tier 1 next transform

Observed input: `nwn1.item.get_item_model_editor_options(Item, part, axis)` already
owns model/variation policy and returns at most 256 rows with value, packed_value,
label and detail. Composite controls display a model/variation index but commit
the packed value. `get_item_editor_parts` supplies available part IDs. The common
case is one selected Item/part; the record contract permits 0..16 selections.
Models/colors live in `ObjectItemVisualState` (19 uint16 model parts, six uint8
colors and 114 per-part uint8 colors); Item properties live separately in
`ObjectItemPropertyState`. Neither is a reflected propset assignment destination.

Expose the existing model-option rows through an installed toolset record source
with `{part, axis}` parameters, preserving ordering, labels and packed values.
Reject invalid owners, unavailable parts, malformed arguments and invalid axes;
reject more than 256 returned rows. Reuse the profile provider, record reflection
and bounded capture instead of adding wire structs or copying selection policy
into C++. Data is owned by the record capture; no native pointers cross it.
CPU cost is the existing bounded profile resource-availability enumeration per
popup open, plus O(rows) record storage. No model bytes are transferred and no
performance improvement is claimed. Done for this step requires native/provider
row equivalence, unchanged authored JSON, and explicit rejection cases.

This source alone does not enable editing. The next write-boundary work must
remove the split storage authority or bind it through the existing generic
assignment machinery with exact before/after history and serializer reachability.
Do not add Item-specific protocol operations or mirror values into a second
mutable store. Existing native JSON and legacy import must preserve values.
The Item model/color/reset controls and Item-property add/change/remove still
require their connected commit/undo/redo and persistence acceptance.


Item option-source evidence — 2026-11-25: installed
`appearance_item_model_options` exposes the existing profile model rows with
`part, axis` arguments. It rejects unavailable parts/axes and non-toolset access.
The cloth Item fixture verifies exact native/provider value, packed_value, label
and detail equality for its first available part and unchanged native JSON.
All eight primitive-policy cases pass. An initial test that enumerated every part
twice in one VM call exceeded the execution limit; the passing test checks one
explicit popup request. This is not evidence that a 16-owner heavy batch completes
within the VM budget, nor coverage of composite variation controls. Limits remain
unchanged; failed captures are rejected. Build at -j2, formatting and whitespace
checks pass. Evidence: `tmp/server-client-verification/appearance-item-options/`.

Ownership clarification from the existing
[Item cross-section](../item-native-profile-cross-section.md): native visual arrays
are explicitly the chosen source of truth; do not migrate them into propsets or
introduce mirrored mutable storage. The numeric native assignment boundary must
share workspace admission, exact inverses, per-slot conflicts, durable replay
and checkpoint materialization. The current native spatial assignment family
provides the prepare/publish precedent. Profiles still own index meaning,
available selections and materialization. The source step adds no wire structure
and does not enable Item editing; the native assignment integration and existing
control routing remain the next implementation work.

## Item visuals, Item properties, and family acceptance — Tier 1/2 evidence — 2026-11-25

**Frame & data boundary**: `ObjectItemVisualState` (6 `model_colors`, 19 `model_parts`,
114 `part_colors`) and `ObjectItemPropertyState` (ordered `Vector<ItemProperty>`
entries, `<= 1024`, UTF-8 tags `<= 256` without NUL) remain the single native source
of truth. Both bind directly through the existing generic `PropsetAssignmentBatch`
(`PropsetNativeStorage::item_visuals`, schema `core.item.ItemVisuals`) and
`PropsetRecordAssignmentBatch` (`PropsetNativeStorage::item_properties`, schema
`core.item.ItemProperties`, field `entries`, record schema `core.item.ItemProperty`).
Zero new wire/journal/history/grant protocol versions and zero mirrored propset
storage were added.

**Transforms & simplification**:
- Native atomic batch capture/prepare/publish in `ObjectItemVisualEdits.{hpp,cpp}`
  and `ObjectItemPropertyEdits.{hpp,cpp}` (revalidating live `expected` values
  at publish before mutating any owner; valid Items without an `ObjectItemPropertyState`
  row capture empty cleanly and materialize the component on non-empty publish).
- `workspace_checkpoints.cpp` patches exact `components.item_visuals` and
  `components.item_properties` JSON (mapping Smalls `prop_type` <-> JSON `"type"`),
  preserving unrelated document extensions.
- Profile NWN1 supplies `item_model_options`, `item_model_candidate`,
  `item_reset_candidate`, `item_color_candidate` (`nwn1/appearance_authoring.smalls`),
  and `item_available_properties`, `item_property_options`,
  `authored_item_property_{add,remove,set}_v1` (`nwn1/information_records.smalls`,
  all `<= 3` integer params fitting existing `RNVI`). Forward policy rejects forged
  non-empty tags on new rows while permitting removal of legacy tagged rows;
  structural undo restores exact legacy rows and tags.
- Client routes Item appearance controls (`toolset.item.appearance.*`,
  `object.item.{set_model_part,set_color}`) through `BrowserAppearances` and
  Item property controls (`toolset.item.properties.*`,
  `object.item.{add_property,remove_property,set_property_value}`) through
  `BrowserLists` (`BrowserRecordOrigin::lists`). Read-only external inspection
  remains locked unless `item_properties_editable` is published with an advertised
  server authoring manifest.

**Verification (Linux CPU, `-j2`, full `default` preset build)**:
- `rollnw_workspace_protocol_test`: 202/202 PASS.
- `rollnw_workspace_targets_test` (`NwnPrimitiveValidation.*:PropsetSnapshotNwnProfile.*:WorkspacePreparedCheckpoints.NativeItem*`):
  16/16 PASS — including `NativeItemVisualsRoundtripUndoReplayAndCheckpointJson`,
  `NativeItemPropertiesRoundtripUndoReplayAndCheckpointJson`,
  `ItemVisualCandidatesAndForwardPolicyRoundtripWithStructuralHistory`, and
  `ItemPropertyCandidatesAndForwardPolicyRoundtripWithStructuralHistory`.
- `rollnw_test` (`ObjectSpatialEdits.Item*:WorkbenchListDeclarations.*:WorkbenchAppearance*:ClientBrowserLists.*:ClientReceivedTextPanel.ItemAppearance*:ClientReceivedTextPanel.ItemProperties*:ClientReceivedTextPanel.PlacedItem*:ClientReceivedTextPanel.ReceivedCollections*`):
  38/38 PASS — covering standalone Item appearance & property UI controls,
  read-only lock preservation, stale key/publication rejection, legacy tag undo
  restoration, exact `.uti.json` persistence, and placed-CAF scene retention
  (`viewport.scene_generation()` unchanged across edits & undo, exact `.caf.json`
  by UUID).
- `rollnw_workspace_transport_test` (`WorkspaceStartup.TwoClientsEditItemVisualsAndPropertiesAndRecoverAfterHostCrash`):
  PASS (1184 ms) — independent two-client peers editing `ItemVisuals` and
  `ItemProperties`, stale write rejection, personal undo/redo isolation,
  `SIGKILL` before checkpoint, restart UUID recovery from WAL, and clean shutdown
  `.caf.json` verification.
- `python3 issues/server-editor-audit.py --check-ledger`: PASS (130 static command IDs).
- **Unverified**: Graphical GPU rendering and Windows runtime acceptance remain open
  under the desktop-freeze / Linux-host constraint. No latency/speedup claim is made.
