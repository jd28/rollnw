> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-prepared-update-implementation-refinements-2026-11-11"></a>

### Prepared-update implementation refinements, 2026-11-11

Two observed API constraints require small changes before integration. Baseline
pretty-JSON can exceed the resulting checkpoint allowance before a valid shrinking
edit. Extend the existing metrics call with an explicit aggregate byte allowance,
default 64 MiB and bounded at 2 GiB, for cold baseline counting only. Counting keeps
no encoded output. The bounded raw-source/event/depth inputs constrain this cold
work; final prepared reservations still enforce 16 MiB/document and 64 MiB total.
Do not add a live-admission rejection solely because the pre-edit formatted image
exceeds the final-image allowance. Existing cold recovery semantics remain intact.

Prepared publication also needs a nonallocating current propset-pool generation
check. The existing empty `describe_propset_fields` route creates diagnostic
context and is inappropriate inside the allocation-free guard. Add a narrow
`Runtime::propset_generation() const noexcept` observer of the existing generation
(or zero when no pool exists); it allocates no identity and changes no policy.
Use it to reject stale prepared updates after same-service Runtime pool changes.
Verify via prepared-publication stale-state and allocation checks. Root owns this
small runtime observer; metrics agent owns the bounded allowance extension.

<a id="legacy-prepared-publication-allocation-verification-contract-2026-11-11"></a>

### Prepared-publication allocation verification contract, 2026-11-11

Verify the actual publication call with Linux test-only linker wrappers around
standard scalar/array and aligned C++ allocation operators, forwarding to the real
operators. Counting is enabled only for an explicit scope around publication;
setup, native preparation and result assertions remain outside it. Reuse an
existing suitable harness if found; otherwise keep the helper in test sources,
with no production instrumentation or allocator reimplementation. CMake enables
this only for the affected Linux test target; other platforms compile ordinary
correctness tests without claiming allocation verification. Root owns CMake and
builds, helper agent owns new test helper files, checkpoint-test agent owns test
calls. This measures C++ allocation calls in the wrapped linked code, not arbitrary
OS allocations or Windows behavior. Expected evidence is zero calls on both
existing-field swaps and absent-member insertion publication.

<a id="legacy-prepared-checkpoint-updates--verification-2026-11-11"></a>

## Prepared checkpoint updates — verification, 2026-11-11

**Implemented:** source updates now prepare selected semantic-field replacements
and detached map nodes before durable acceptance. Preparation validates native
expected values, preserves source/native state on failure or discard, and produces
trusted path/digest/checkpoint reservations. Cached source depths and baseline
metrics support exact selected-subtree accounting. Publication checks owner,
generations, profile and destinations before its first write, then swaps values,
inserts prepared nodes and publishes counters without allocating. Source moves,
reinitialization, prior publication and recovery overlays invalidate old tokens.
The runtime exposes its existing propset generation through a nonallocating observer.

Cold recovery shares field materialization while checking native after-values.
It retains the ability to replay an oversized intermediate image before a later
shrinking edit; final encoding remains the file-publication bound. Counting has a
separate bounded allowance up to 2 GiB and stores no encoded output. Live prepared
reservations remain <=16 MiB/document and <=64 MiB aggregate, conservatively
including raw baseline size. No storage or transfer limit was enlarged.

**Evidence:** four affected targets build with -j2. **182 distinct Linux headless
cases pass**, sequentially with <=25 cases/process and external 60-second limits:

| Cohort | Cases |
|---|---:|
| Existing recovery + prepared source updates | 25 |
| Storage, file/JSON helpers and error contexts | 67 |
| Stable typed operations | 14 |
| Persistent identities | 17 |
| Catalog area/preview loading | 34 |
| Transport and actual-host startup/recovery | 25 |

The 15 new prepared-update cases cover actual native-prepared effects, inert
discard, failed preparation preserving earlier tokens, exact insertion/replacement
reservations, sparse defaults, combined translations/StrRef, unknown metadata,
signed zero, wrong owners, moves/reinitialization, stale/consumed tokens and profile
changes. They reject final-byte, structural-event and actual prepared depth
violations before native/source writes. The depth fixture reaches graph depth 64
and JSON object depth 254; materializing its null text field exceeds depth 256.

A compact source below 1 MiB whose nested translation metadata formats above 64 MiB
passes live shrinking preparation and cold two-record source replay, producing the
same small expected checkpoint. The test measures the oversized state without
allocating its encoded string. Existing actual-host recovery/readiness and
restart/reconciliation tests still pass after the shared-overlay refactor.

Linux 64-bit linker wrappers forward eight standard C++ allocation entry points to
real operators. An explicit allocation positive control proves counting is active;
the complete guarded publication of both existing-field replacements and missing
members records **zero instrumented C++ allocation calls**. This does not claim
coverage of malloc/custom pools or shared-library-internal allocations. No production
allocation hook was added.

An initial build caught a nontrivial string passed to ERRARE; it was corrected to
string_view before the successful build. Final results and archived failure logs
are under `tmp/server-client-verification/prepared-checkpoints/`; the verification
manifest records exact cohorts, source/binary/fixture hashes and final audit,
profile-boundary, formatting and whitespace checks. Retained requirements/history
remain byte-identical to `04f0ccdee` with the previously recorded SHA-256. The
129-command audit still measures registration coverage rather than all direct writes.

**Self-check / limits:** this completes the prepared-source prerequisite and its
stated data, bound, ownership and publication contracts. Costs remain one initial
source analysis plus copies/measurement of selected whole fields; no latency or
per-element complexity claim is made. Peer grants/admission, duplicate reconciliation
before live preparation, durable/native/source publication composition, dirty-root
retention, checkpoint scheduling/rebasing and shutdown capture remain open. No GUI,
GPU, Windows, installation, power-loss or complete collaborative-editor claim is
made. No user-project or NWN_HOME data was written. The full plan remains active.
