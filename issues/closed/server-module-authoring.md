# Durable server-owned Module authoring

> **Closed 2026-12-16.** Home rename, undo and redo, two-client conflicts, clean shutdown and crash replay passed against a real host. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Status: connected Home rename/undo/redo/shutdown and Module crash-replay acceptance pass, 2026-11-14.
Tier 2. Two-client disjoint edits, conflict rejection and personal undo also pass.
GPU/Windows acceptance remains separate. Part of the
existing full editing coverage, not a new local editing path.

## Observed problem and data

Home already displays Module records over a real module subscription. The NWN
profile declares module_name/module_description as read sources but omits write
assignments; authored_text._assignment also omits their intrinsic storage tags.
TextBindings and ObjectText already support both native destinations. The missing
work is not another field codec.

Current durable authoring accepts registered, catalog-owned Area/blueprint roots.
Workspace graph handle/profile checks exclude Module; identity validation accepts
Area or standalone roots; needed_sources selects only catalog allocations of those
types. Transport capture admission accepts live Area/Object subscriptions, not
Module subscriptions. Catalog root eviction assumes ownership of allocated roots.
The live Module instead belongs to the kernel and outlives Home subscriptions.

Input: one kernel-owned Module per server world, its exact module.ifo.json catalog
row/source digest, and batches of existing localized-text/StrRef assignments.
Output: admitted field changes, compact durable operations, subscriber refreshes,
undo/redo, and source-preserving native IFO checkpoints. Module area references
remain references to separately owned documents, never recursively owned children.
No UUID is needed for this document-root target: use the existing path binding.

## Design and cost

Reuse the existing typed field protocol, field CAS, history, compact WAL, native
checkpoint serialization and profile-owned assignment declaration. Do not add a
module-specific edit message, whole-module client download or local-save fallback.

Represent the module's source proof in the existing indexed catalog/root metadata,
with explicit ownership independent of allocation counts. The kernel retains
native lifetime; catalog eviction and teardown must never destroy its Module.
Keep byte accounting, source digest validation and dirty retention intact. A
borrowed source is not permission to omit durable source verification.

The Module is a true singleton per world. Registering its source is consequently a
singleton lifecycle operation; capture/assignment/history/checkpoint transforms
continue to use the existing batch interfaces with count=1. The fixed root slot
and one source proof add bounded metadata, charged under existing root/source
budgets. No runtime latency claim; measure the actual rename/undo/checkpoint path
once implemented. Linux owner-thread CPU execution, existing bounded queues and
no graphics are the initial verification platform.

## Batch contract

| Boundary | Input/output | Ownership/lifetime | Rejection |
| --- | --- | --- | --- |
| Source registration | Exact Module handle + IFO catalog ID/path/digest → indexed borrowed-root binding | Kernel owns Module; source metadata lives with server world | Wrong type, alias, duplicate source, missing digest, exhausted existing budgets |
| Graph/identity | Batch of document roots → one-node Module graph and path-based target | Existing owned graph/identity arrays | Area-reference traversal, wrong serialization profile, stale handle/world/path |
| Admission | Live Module subscription + declared text slots → existing field grants | Peer scope and exact installed sequence | Foreign/stale module, missing read scope, undeclared destination, stale capture |
| Commit/replay | Existing typed operations → field CAS + WAL + history + refresh | Existing store/authoring owner | Conflict, invalid domain, uncertain durability fences host |
| Checkpoint | Dirty Module binding + exact source → preserved IFO JSON | Release source consumers before shutdown | Unknown source/schema/changed digest, incomplete publication; never silently lose edits |

## Implementation order

1. Add Module-root support to graph, identity and checkpoint transforms with tests
   proving the graph has only the Module and preserves area references and unrelated
   IFO fields. Audit runtime ObjectManager serialization dispatch explicitly.
2. Register the startup Module's exact native catalog source before readiness and
   replay recovery before advertising it. Extend catalog ownership/retention and
   teardown tests; ordinary Home open/close must not destroy/unload the Module.
3. Admit writes only through the peer's live Module subscription and its current
   installed cut. Integrate needed_sources, dirty checkpoint publication and
   sequence invalidation using the same durable path as existing documents.
4. Declare module_name/module_description in the NWN profile and publish their
   authored selectors. Do this only after steps 1–3 protect the full path.
5. Complete the already-written real-server Home text-control acceptance test:
   received title/text → capture → blur → durable outcome → refreshed title →
   server undo/redo → clean shutdown → parsed IFO value. No mock reply or native
   client mutation. Add two-client disjoint field/conflict and crash-replay checks.

## Verification and unresolved checks

`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` is now the connected
acceptance gate. Initial run reached real received Details and failed because no
module_name assignment is published. The previous assertion that the client has
no native Module was incorrect: resource bootstrap has one, but it is not editing
authority. External records, server capture and empty local undo/dirty state are
the authority checks.

The separate layout test passes unchanged with loopback permission. Its previous
server exit was sandbox EPERM, proven from the server log; never change transport
to work around that environment restriction.

Before implementing: confirm exact IFO serialization dispatch and its preservation
of scripts, HAK/TLK declarations and area references; confirm startup recovery can
bind the preloaded kernel Module without loading/destroying a duplicate. These are
implementation checks, not reasons to add another identity or persistence system.
Keep the complete goal active until this and the other editing families are proven.


Further source inspection: checkpoints patch frozen source JSON instead of fully
serializing native objects. `text_destination` has no Module name/description case;
add root-level `name`/`description` destinations there. IFO JSON lacks the generic
`object` member required by workspace snapshot traversal; handle the one-node
Module shape explicitly while preserving its `areas` reference array. Do not
invent an ObjectBase envelope or rewrite existing IFO schema for this feature.

## Implementation evidence

Two independent clients against one actual host now pass
`TwoModuleClientsKeepDisjointEditsAndPersonalUndoIndependent`. Both capture the
same initial Module fields. Client A changes the name; after reinstalling current
views, client B commits its previously captured, disjoint description. A's undo
and redo preserve B's description, as verified by B's received captures. B's stale
name overwrite is rejected, and clean shutdown preserves exactly both accepted
changes in native IFO JSON. No manual grants, native object mutations, or shared
authoring stream are used. Evidence:
`tmp/server-client-verification/module-two-client-acceptance/`.
The planned Linux CPU Module text-authoring gates are satisfied; graphical and
Windows runtime checks remain unverified, and other Module editing families are
not implied by these name/description results.

Latest verification: all 14 text-binding tests pass with exact expected reflected
declarations, including missing/empty hooks and alias replacement. No runtime
schema policy changed (`tmp/server-client-verification/reflected-text-bindings/`).

The real-host `ModuleTextBatchRecoversAfterHostCrashWithoutRewritingOtherFields`
test commits name and description together, confirms the source file remains at
its old bytes after SIGKILL, restarts the server, captures both recovered values,
and compares complete final IFO JSON against the two intended field changes.
It passes, as does `ActualBrowsingHostDoesNotCreateEditorMetadata`.
Evidence: `tmp/server-client-verification/module-crash-recovery-sorted/`.
This exposed and fixed unsorted automatically generated text grants: admission
uses a sorted bounded copy while capture responses retain request order. Existing
uniqueness checks still reject duplicate selectors. Cost is one bounded selector
copy/sort per capture; no latency claim. Two-client disjoint/conflicting Module
edits and per-stream undo remain the next acceptance gate.

Current integration result: startup now registers the Module source even before
the lazy journal exists. First edits adopt that source through the existing
authoring path; Module writes require a live installed Module subscription.
Module text operations use existing declarations and durable descriptors. Native
Module runtime propsets remain rejected because IFO serialization omits them.
Recovery can bind the existing kernel Module for replay and releases only its
catalog metadata before refreshing resources; dedicated crash acceptance is still
required. Home now reopens an installed view after server invalidation.

`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` passes with a real
local server: received name, actual text-control blur, durable result, refreshed
Home title, server undo/redo, empty local undo/dirty state, and final native IFO
name after owned-server shutdown. The layout host test also passes. Evidence:
`tmp/server-client-verification/module-home-refresh/`. The harness now starts
authoring on selection, matching the existing application loop; no mocked replies
or local native mutation were added.

Earlier integration regressions: 12 authored-record, 22 operation and one Module checkpoint
test pass (`module-authoring-regressions/` under the evidence parent). The 14-case
text-binding suite initially had three failing cases: missing/empty hook expectations,
hook-copy expected declarations, and plain-string declaration counts. Their
synthetic schemas contain default-assignable TextRef fields omitted from expected
results; these are now resolved as recorded above. Builds and formatting pass;
GPU, Windows and two-client Module conflict/undo tests remain unverified.

The entries below record the incremental implementation evidence; statements about
missing integration describe those earlier checkpoints, not current status.

- Module graph support is implemented: instance-only, exactly one root node,
  with no traversal of either unloaded area references or loaded area pointers.
  IFO snapshots retain their native shape and unrelated metadata; malformed
  format/version and embedded area objects are rejected. Blueprint-profile Module
  requests preserve prior output on rejection.
- Linux CPU build of `rollnw_workspace_targets_test` passed at -j2; all 25
  fixture-based `WorkspaceGraphs` tests passed, including the new Module case.
  Evidence: `tmp/server-client-verification/module-graphs-final/`. The optional
  real CAF corpus test was not verified (no `ROLLNW_WORKSPACE_CORPUS` configured).
  Formatting and `git diff --check` pass. No performance claim or GPU check.
- Path-based Module identities and root-level name/description checkpoint patches
  are implemented. Module sources require `.ifo.json` and the instance profile;
  no UUID bootstrap or area traversal occurs. Durable operation validation now
  admits Module document roots with nil UUIDs, retaining rejection of UUID-based
  Module targets. The existing wire layout is unchanged.
- Linux CPU verification: 19 identity tests, 37 existing checkpoint tests, the
  new Module checkpoint test, and 22 operation tests pass. The Module case covers
  binary operation round-trip, name/description translations, description StrRef,
  preservation of the complete unrelated IFO source, and invalid Module UUIDs.
  Evidence: `tmp/server-client-verification/module-identities/`,
  `module-checkpoints-final/`, and `module-checkpoint-wire/` under that same parent.
  Build at -j2, formatting and `git diff --check` pass.
- Remaining integration: register the borrowed kernel Module source, enforce
  live subscription admission, retain/recover/checkpoint it through authoring,
  then expose profile selectors. Audit rejection of runtime Module propsets:
  native IFO serialization does not emit them. `serial_id_to_obj_type` remains
  blueprint-only; Module source checks are explicit. Connected Home editing is
  still unavailable, and these unit checks do not prove restart or UI acceptance.

- Catalog source registration is now implemented as a cold singleton operation:
  `register_catalog_module` validates the existing Module scope and native IFO
  source, records its exact digest and charges the existing root/source budgets.
  `CatalogViewAllocation::owns_root` separates lifetime ownership from accounting;
  owned Area/blueprint loaders set it, while Module registration leaves it false.
  Retention preserves this flag, and eviction ignores borrowed roots even when
  their byte/node charges are nonzero. No new registry or wire layout is added.
- The lifecycle test verifies missing Module registration and duplicate source
  rejection, exact digest/charges, and both retained and clean release without
  destroying the Module. All 42 catalog and 58 subscription tests pass on Linux
  CPU; build at -j2 passes. Evidence:
  `tmp/server-client-verification/module-catalog-retention/`.
- Startup has not yet called this registration API: recovery's empty-catalog
  precondition and dirty-document loading must first admit the preloaded borrowed
  Module. Next integrate those together, then authoring source adoption and live
  Module subscription admission. Do not expose edit selectors before that path
  and the connected Home acceptance test work.
