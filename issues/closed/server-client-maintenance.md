# Server-client structure cleanup

> **Closed 2026-12-16.** The plan split, source reorganization and batch admission cleanup passed the recorded checks. The live plan retains the historical verifier limitation. The [verifier baseline mismatch](#archive-verifier-baseline-mismatch) remains open in the live plan. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Status: original structure cleanup and named batch-admission follow-up complete. Acceptance failures are tracked separately. Requested 2026-11-14. Tier 2; behavior-preserving restructuring.

## Contract

Inputs are the existing 40,778-line plan (including the latest verified host
case), its heading anchors and incoming links, and the existing client/server
translation units. Outputs are a short current roadmap, linked topic documents,
an explicitly historical evidence archive, and cohesive sibling C++ files.
Historical status is not an assertion that every requirement was completed.
Preserve all requirements, measurements, unresolved questions and 129 command
ledger entries. Preserve native/wire behavior, ownership, error handling and
batch limits during source moves. No new runtime abstraction or parallel editor.

Linux CPU builds run at -j2; no GUI/GPU execution. Documentation processing is
linear in text/link count. Source moves change compilation boundaries, not runtime
data layouts or algorithms; no runtime performance claim. The dominant risk is
losing helper visibility or changing anonymous-namespace lookup/ODR behavior.

## Work order

1. Split the eleven retained top-level sections into named topic documents.
   Move dated execution history into bounded, linked archive pages; leave current
   decisions and outstanding gates in the roadmap. Preserve section text and
   record hashes/anchor mappings. Repoint the audit and incoming links.
2. Split `tools/client/object_edits.cpp` (6,799 lines) by actual edit families,
   with shared helpers exposed only in a private implementation header when
   call-site inspection proves sharing necessary.
3. Split `tools/client/toolset_backend.cpp` (4,485 lines) and
   `lib/nw/server/view_protocol.cpp` (3,234 lines) by command/wire responsibilities.
   Update every CMake source list, including tests compiling source files directly.
   Target <=1,500 lines; document any specific exception rather than silently
   introducing fragment includes or arbitrary numbered source files.
4. Identify formatting drift with the repository clang-format configuration;
   format the affected files and verify formatting without unrelated style churn.

Before each C++ split, inspect definitions and callers, record the chosen seams,
and identify shared helpers. Keep function bodies unchanged in the first move.
Prefer removing repeated implementation over introducing a general framework.
Use existing client/server sibling-file conventions and explicit CMake lists.

## Verification

- Reconstruct the original plan from recorded sections before link rewriting;
  compare byte hash, then verify relocated anchors and repo-relative links.
- Run `python3 issues/server-editor-audit.py --check-ledger` (baseline: 129 IDs).
- Build affected production/test targets and run existing behavior tests for
  moved functions. Respect <=25 tests/process and recorded bounded CPU runners.
- Verify clang-format and `git diff --check`; preserve unrelated dirty work.
- Do not declare the full server-client implementation complete for this cleanup.

## Progress

- [x] Plan/index/archive split and link/ledger verification.
- [x] Object edit family split.
- [x] Backend command split.
- [x] Wire codec split.
- [x] Formatting and focused build/regression verification.
- [x] Named batch-admission follow-up (the only additional cleanup item).

## Batch-transform naming follow-up

Audit span-based transforms in the touched client/server code for plural names,
starting with `admit_text` and `admit_spatial` in
`lib/nw/server/object_assignments.cpp`. Rename these to `admit_texts` and
`admit_spatial_targets`, updating declarations, definitions and callers together. Apply
the same rule to similar batch transforms. A true singleton may retain a singular
name only with a one-line explanation of why batch semantics do not apply; taking
a span is not a singleton exception.

This is a mechanical Tier 1 follow-up: input is function declarations and call
sites; output is consistent naming with identical signatures, batch behavior,
validation, ownership and wire/storage contracts. Cost is source-review and
recompilation time; no runtime improvement is claimed. Reuse the existing batch
paths without adding singular wrappers or compatibility aliases. Verify with a
call-site search, affected builds/tests, clang-format and `git diff --check`.
Keep this bounded naming pass separate from unfinished authoring features.

Result: the admission-family search found these two singular batch helper names;
both and their callers are renamed. The neighboring span validator is now
`validate_seed_rows`. Other admission helpers already use `requests`, `owners`,
and `spawns`. No singleton exception or compatibility wrapper was introduced.
All 40 ObjectAssignments and 22 WorkspaceOperations tests pass; build at -j2,
clang-format and `git diff --check` pass. Evidence:
`tmp/server-client-verification/batch-naming/`. This is a bounded admission-path
audit, not a claim that every historical function in the repository was reviewed.

## Observed source seams and move contract

The local edit entry points partition into variable, encounter/sound collection,
inventory, spatial membership/transform, appearance, item visual/property, spell,
and common scalar/commit operations. Shared result/patch/VM-read helpers retain
one implementation behind a private header; public signatures are unchanged.
The existing mutation counters retain one definition and lifetime. No object,
transaction or undo payload layouts change.

Backend registration is one 3,390-line function, not 90 independently movable
functions. Extract editor callbacks, shell/navigation, property/variable commands,
and object commands into ordered private registration methods. Keep the original
registration order, flags, handlers and duplicate-registration guard. Replace the
shared registration lambdas with private methods, rather than duplicate them.

Wire codecs partition into area, details/inventory, control/interest, propsets,
records/catalogues, and durable operations. The private codec header holds fixed
primitive readers/writers, overload declarations and batch templates; public
validation and encode/decode entry points retain their contracts. This adds
translation units and private cross-unit symbols, not a new runtime abstraction.

Common case: existing batches traverse identical function bodies and data. Schema
and command declarations are stable; object values, selections and messages vary.
Existing caps and error paths are preserved; no new clamping or accepted wire
values. Linux builds at -j2 check declaration visibility and linkage; existing
focused tests check behavior. Windows runtime and graphical behavior are unverified
by this mechanical move. No runtime speedup is claimed.


## Results (2026-11-14)

- The plan is now a 77-line index. All 40,778 original lines reconstruct exactly
  from 55 linked documents; 821 relocated anchors and all relative Markdown file
  targets verify. Eleven natural retained topics are separate. Prototype/demo
  records and dated execution history are explicitly historical. An old link to
  removed `edit_workspace.cpp` is labeled as a retired prototype instead of linking
  to a missing file. No project data or databases were removed.
- The audit reads `server-editor-coverage.md` and recognizes the new registration
  files: all 129 IDs pass. The backend's 107 static IDs retain registration order.
- `object_edits.cpp`: 6,799 → 1,230 lines, with seven responsibility-based siblings.
  `toolset_backend.cpp`: 4,485 → 1,125 lines, with four command-registration siblings.
  `view_protocol.cpp`: 3,234 → 544 lines, with six codec siblings. Largest resulting
  translation unit is 1,480 lines; private headers are at most 586 lines.
- Object-edit and wire function bodies compare unchanged after removing comments
  and whitespace. Shared helper declarations and wire template constants move to
  private headers; constants are inline to preserve one valid cross-unit definition.
  Backend registration lambdas become private methods, retaining order and flags.
- Actual current-tree formatting drift was 13 files, rather than the reported
  seven. All 170 changed/new C++ files now match clang-format. `git diff --check`
  passes. No unrelated authored data was touched.
- Linux `rollnw-client`, `rollnw_test` and `rollnw_workspace_protocol_test` builds
  pass at -j2. All 178 wire cases pass after updating one diagnostic assertion to
  the reader's new private-header location; its byte-offset and atomic-output
  assertions remain intact.
- Across 304 unique focused tests, 291 pass and 13 client failures reproduce with
  the exact pre-split sources. See [the inspector regression record](server-inspector-validation-regressions.md).
  Thus this is behavior-preserving cleanup evidence, not a fully green editor
  acceptance run. Graphical and Windows runtime acceptance were not performed.

The move adds translation units/private cross-unit symbols and changes diagnostic
source locations. It adds no runtime data layout, protocol version, allocation
policy or editor feature. No runtime performance improvement is asserted. The
remaining acceptance failures belong to the live roadmap, not the history archive.

## Archive verifier baseline mismatch

Observed 2026-11-18 while reconciling the current index. The 432-line index was
preserved in `server-client-evidence/2026-11-18-progress-index.md` with reversible
relative-link relocation; the new current index is 118 lines. All 47 local links
in those two files resolve, the 129-command ledger passes, and whitespace checks
pass. This is a documentation-only reconciliation, not new editor acceptance.

`python3 issues/server-client-evidence/verify.py` fails at the SHA-256 check for
`history/001-server-owned-client-workspace-authoritative-plan.md`. That file is
identical to HEAD, so this is pre-existing. Inspection of all manifest segments
shows all 43 history files match their recorded hashes if one final newline is
restored in memory. Several retained topics match with two; three active topics
(coverage, protocol migration, identity) have later substantive additions. Do not
rewrite recorded hashes to bless current files or remove those later additions.
The verifier needs a deliberate immutable-snapshot versus maintained-topic
contract before it can again prove the original relocation. No history files or
manifest hashes were changed by this reconciliation. Original requirements and
measured results remain retained; the failing verifier is explicitly unverified.

### Coordinator file-size exception (2026-11-18)

`lib/nw/server/workspace_authoring.cpp` is 1,554 lines after sharing membership
admission between deletion, duplication and compensation. This is an explicit
exception to the roughly 1,500-line target: its private State owns source adoption,
receipt lookup, dirty-document lifetime and the exclusive prepare/commit/publish
interval. Keeping that transaction together avoids exposing State internals or
splitting ownership transfer across compilation boundaries merely to save 54 lines.
The reusable copy preparation and subtree measurement already live in separate
modules. This exception does not authorize an additional independent editing path
or unlimited growth in the coordinator.

### Relocation evidence recheck (2026-11-22)

Current investigation distinguishes preservation from maintained-topic content:
53 of the 55 manifest segments can match their recorded file hash by taking the
recorded relocated length from the current file and restoring at most two final
newlines in memory. Coverage and identity do not match that procedure. This is a
diagnostic observation, not permission to trim maintained content or to claim
full original reconstruction. Neither of those two segments matches the expected
hash in HEAD or its preceding two revisions. The pre-split plan at
`b912e1e2a^:issues/server-client-plan.md` also does not match the manifest's whole
original digest, so it cannot silently serve as the original snapshot.

`git check-ignore -v` additionally shows relocations.jsonl and anchors.json are
ignored by `/issues/**` (.gitignore); unlike the historical Markdown files, they
are not tracked. A reproducible archive check therefore needs both audit data
files explicitly retained in version control, and an immutable source whose
bytes match the existing recorded digests. No hashes, history files, or current
topic additions were changed by this investigation. The verifier remains failing;
fixing it requires recovering the actual source snapshot or documenting a new,
separately evidenced preservation contract, not blessing the current files with
new hashes. Runtime/editor implementation is unaffected.

## Unreleased baseline protocol cleanup — 2026-11-25

Tier 1. The shared baseline codec currently selects RNPB v2 for numeric fields
and v3 for resource fields, and accepts both. These are unshipped iterations;
use v3 for all baselines, reject every other version, and remove the content scan
and historical primitive/version checks. Plan B is to fix both endpoints together,
not reintroduce fallback decoding. Manifest and other codec cleanup remains open.

Input: caller-owned batches of baseline rows, at most 128 fields and 16 owners,
with integer/real/boolean/resource buffers and the existing bounded page ranges.
Output: owned v3 byte strings or fully validated owned baseline batches. Existing
batch wrappers preserve every destination on failure. Values may be absent, empty,
or paged; no observed traffic distribution is assumed. Schema generations are
stable per connection; values change with subscriptions/edits. Only baseline wire
encoding changes; no project files or durable journal bytes are rewritten.

Platform: Linux/Windows CPU, bounded network frames and separate client/server
processes. Reuse the existing Reader/Writer and batch wrappers in
view_protocol_propsets.cpp; no new abstraction or pointer-heavy path. Cost remains
linear in field/value count with existing owned-buffer limits and identical payload
sizes. Removing two content scans is not a measured latency claim. Simplification:
remove work and constrain the input to one version; no version negotiation.

Modify view_protocol_propsets.cpp, propset_replication.hpp and the existing
server_propset_protocol.cpp cases. Keep primitive/range/string checks, wire budget,
and atomic publication. Done: focused protocol suite passes numeric, resource,
empty and malformed payloads; all noncurrent 16-bit versions are rejected with
outputs unchanged, including an invalid member of a batch. Build at -j2; no GUI.

Verification: focused protocol target rebuilt successfully at -j2; all 202 cases
pass (458 ms reported test time). Existing numeric/resource/empty-page roundtrips
and malformed payload checks pass. Extended one existing case with old versions
1/2 and representative unknown low/high-byte versions, checking whole-batch output
preservation. No extra executable or exhaustive version sweep. Formatting and
`git diff --check` pass. Evidence:
`tmp/server-client-verification/baseline-current-protocol/`. Initial test compile
failed on mixed initializer-list integer types; corrected to a typed std::array.
No latency comparison, Windows run or graphical acceptance claimed. Self-check:
existing batch ownership/limits retained; no new state, fallback or abstraction.

## Unreleased manifest protocol cleanup — 2026-11-25

Tier 1. RNPS currently scans manifest content to choose among eleven layouts.
Use only v11, always writing record schemas, schema-field record IDs, views with
presentation/record metadata, and resource preparations (including empty tables).
Inputs remain owned sorted metadata batches: <=256 schemas/views, <=4096 fields,
existing wire/owned byte budgets and column/parameter bounds. The same codec serves
both peers; metadata changes per service/schema generation, not per frame.
ASSUMPTION: no released consumer requires these development layouts — user policy.

Reuse Reader/Writer and existing encode/decode wrappers, preserving transactional
batch publication. Reject other versions before reading body tables. Simplification:
remove version-selection scans and conditional historical sections; do not build
negotiation or another abstraction. Linux/Windows CPU cost remains linear in
metadata bytes, with a few additional empty counts for sparse manifests; no measured
latency claim. No pointer-heavy path introduced and no persisted journal changed.

Modify manifest helpers/declarations and protocol comments, update existing golden
layout/invalid-offset cases to the one current layout, retain bounds and roundtrip
coverage. Done: focused protocol suite passes current sparse/full manifests and
rejects old headers without modifying output. Build -j2; no GUI. Remaining wire
families and journal migration review stay open, not implicitly completed here.

Verification: -j2 build and all 202 focused protocol cases pass (655 ms reported
test time). Updated byte offsets explicitly exercise schema/field counts, tags,
UTF-8, view membership, audiences and record column counts in v11. Current sparse,
presentation-only, record-only, expanded-record and resource manifests roundtrip;
truncated, malformed and old-header cases preserve outputs. The basic field-only
golden fixture grows from 67 to 83 bytes for explicit tables/record ID. No new test
executable/case added. Evidence: `tmp/server-client-verification/manifest-current-protocol/`.
Formatting and diff whitespace checks pass. Self-check: removed historical state
and scans, retained bounds/ownership and shared batch implementation; no new
compatibility layer. No Windows/GUI or full connected rebuild acceptance claimed.
Per the user's finish order, further protocol consolidation waits until Sound Add,
Appearance/Item properties, Inventory/Store and Area/Blueprint lifecycle finish.
