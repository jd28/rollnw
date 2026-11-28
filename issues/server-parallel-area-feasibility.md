> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="server-parallel-area-feasibility"></a>

<a id="legacy-retained-record-server-parallel-area-feasibility"></a>

### Retained record: server-parallel-area-feasibility

<a id="legacy-rollnw--server-parallel-area-feasibility"></a>

# rollnw | server: parallel area feasibility

Status: open, 2026-10-25. Bounded investigation, not an approved runtime rewrite.
Parent: [server architecture](rollnw-server-live-world-architecture.md#rollnw-server-live-world-architecture).

<a id="legacy-decision-to-make"></a>

## Decision to make

Can independent area instances execute enough real script/native work in parallel
to improve the measured simulation critical path at acceptable complexity and
memory cost? Establish a serial workload first. A serial system that meets the
declared workload does not need a parallel VM to complete the connected-server
milestone.

Area ownership is required regardless: it supports instancing, local transfers,
and clear mutation boundaries. This issue concerns concurrent execution inside
one module-instance process. Group character persistence and cross-server portals
have their own authority contract and are not worker-to-worker operations.

<a id="legacy-observed-constraints"></a>

## Observed constraints

- VirtualMachine execution resolves the process-global Runtime. Constructing
  several VM objects does not create isolated script environments.
- Runtime owns heap/GC roots, module caches, propsets and execution state.
  BytecodeModule mixes code with mutable bindings/globals. Runtime currently
  allocates a 256 MiB arena block; per-area Runtime cloning needs an explicit
  memory argument and cannot be the unmeasured default.
- Native getters can allocate script values or create missing spatial rows.
  Effects, destruction, propsets and callbacks use shared services.
- Combat scheduler state and dice RNG are thread-local today. Persistent actor
  state must follow the actor when jobs move between workers.
- NavWorld queries reuse search scratch. Nav tile payload building is already
  parallel, with serial publication; nested worker creation can oversubscribe.
- Module scripts contain mutable globals, callback registries and lazy caches.
  These retain module-instance semantics unless deliberately redesigned.

ASSUMPTION: multi-area script/native work becomes a material part of measured
tick latency — affects whether this prototype proceeds past its ownership audit.
No result currently establishes that assumption.

<a id="legacy-input-output-and-cost"></a>

## Input, output, and cost

Input is a fixed content revision, deterministic input log/seed, live actor/action
rows distributed across area instances, and actual selected Smalls/native calls.
Output is committed actor/effect/event state plus timings and memory measurements.
Use owned fixture copies; the investigation must not mutate user modules.

Run both evenly distributed and skewed loads, including one busy area and several
small areas. Volume and due-work frequency come from the serial harness, not
invented typical-NWN distributions. Invalid script/native operations fail the
experiment explicitly; missing coverage cannot be reported as full VM safety.

The target platform is a multicore CPU, with a serial owner, shared memory/cache
bandwidth, and potentially concurrent client rendering. Count capture/copy, task
submission, allocation/GC, private scratch, join, deterministic merge, and serial
global work. Bytecode execution alone is not the cost being optimized.

<a id="legacy-bounded-sequence"></a>

## Bounded sequence

1. Read the serial profile. Identify the expensive actual calls and their state.
   If scripting is negligible, record that result and optimize the measured
   transform instead. Do not manufacture a script bottleneck to justify workers.
2. Audit the selected native call graph and storage. Classify reads of frozen
   data, area-local writes, world writes, allocation/GC, callbacks and hidden
   initialization. Identify every global/TLS dependency before moving calls.
3. Propose the smallest ownership changes for two area instances. Estimate code
   touched, memory duplication, and compatibility cost. Stop here if a broad
   kernel/VM rewrite is needed for a tiny measured fraction of tick time.
4. Prototype selected meaningful script/native work in two areas, then vary
   worker and area counts. Include allocations, state mutation and callbacks;
   include rejected/ordered cross-area operations. An arithmetic-only script
   demonstration is insufficient evidence.
5. Compare full tick results, deterministic outputs and memory against serial.
   Document supported operations and remaining barriers; keep or reject the
   prototype as one coherent change.

Planning timebox: initially one engineering day for profile/ownership audit and
one for a bounded prototype if justified. This is a stop-and-review budget, not
a promise of a production parallel runtime in two days. An incomplete prototype
must report its concrete blocking dependency instead of continuing indefinitely.

<a id="legacy-proposed-batch-contract"></a>

## Proposed batch contract

Each area job receives its stable area/actor indices, tick, pinned immutable
input revision and disjoint output capacity. Persistent state belongs to the
area/actors; execution frames, roots and query scratch are worker-private.
Reads are linear over due actor rows where possible; unpredictable state is
partitioned before hot loops. Legacy native object borrows require explicit
exclusive area ownership and cannot escape the job.

No worker creates/destroys shared native objects, appends to shared vectors,
mutates shared module globals, or invokes an unaudited native function. Unsupported
work is scheduled on the coordinator before execution; do not replay an already
partially executed script as a transparent fallback.

Cross-area/world requests are flat value records with source, target, tick and
sequence. The coordinator validates and applies them in a defined stable order
at the documented boundary. Requests hold no pointers into worker scratch.
Output-full fails explicitly; there is no silent loss or unbounded growth.

Jobs retain their inputs until completion. Publication checks incarnation/area
revision; stale outputs reject. Local storage is reclaimed only after jobs drain.
The coordinator cannot advance a tick that still requires unfinished results.

<a id="legacy-evidence-and-acceptance-criteria"></a>

## Evidence and acceptance criteria

Set benchmark parameters and noise measurement before comparing implementations.
Proposed gates, not observed results:

- Identical canonical state/event hashes from the same inputs at worker counts
  1, 2 and 4, with scheduling perturbations. Include RNG, callback ordering,
  transfer requests and persistent module-global semantics. Exclude wall-clock
  diagnostics from the semantic hash.
- No ownership/race failures in applicable ThreadSanitizer runs and assertions.
  Unavailable sanitizer coverage or unaudited natives remain explicit gaps.
- On the motivating heavy multi-area workload, at least 20% improvement in p99
  total tick latency, outside measured run-to-run noise. Investigate p95/maximum
  and backlog as well; throughput alone does not satisfy the latency goal.
- No greater than 5% repeatable light/single-area latency regression outside the
  measured noise floor. Thresholds are provisional and must be fixed before the
  trial; do not change them after seeing a preferred result.
- Report resident memory and capture/worker/merge costs, including private VM/GC
  and nav scratch. No performance claim from omitted serial or allocation work.
- Repeat with a local renderer competing for CPU/memory before choosing default
  worker counts for local hosting. Dedicated-server results are a separate case.

If gates fail, preserve the ownership work needed for correctness, retain serial
script execution, and remove the unhelpful concurrent path. Pure measured worker
transforms can still be useful. Do not retain a second implementation merely
because time was spent building it.

<a id="legacy-open-questions-to-resolve-from-the-audit"></a>

## Open questions to resolve from the audit

- Which module-global script state is read-only after initialization, and which
  requires ordered world mutation? What callbacks can re-enter other areas?
- Can the measured native subset use private execution/GC state without copying
  the entire Runtime? Which compiled bindings/constants currently point into it?
- Where should existing thread-local combat state and RNG live to preserve actor
  behavior under migration, replay and serialization?
- Does mutable native pool allocation dominate enough to defeat area ownership,
  or can the selected workload defer structural changes to the owner boundary?
- Does one crowded area dominate the target workload? If so, which independent
  batched computations inside it justify workers or SIMD instead?

<a id="legacy-simplification-and-completion"></a>

## Simplification and completion

First remove unnecessary work and repeated decisions; cache only stable inputs.
Do due work less often when the same gameplay contract allows it. Reuse existing
Taskflow/nav machinery and bounded scratch. Do not add affinity tuning, a new
scheduler, a separate VM per area, or generalized distributed script execution.

Done means a documented go/no-go decision with reproducible artifacts, measured
cost, correctness coverage, and a small implementation scope if approved. This
issue itself contains no performance result and authorizes no capacity claim.
