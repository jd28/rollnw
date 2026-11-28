# Server branch CI runtime budget

Open, 2026-11-22. Parent: [server-client plan](server-client-plan.md).
User concern: added test coverage may exhaust CI job timeouts. No current full-CI
measurement establishes available headroom; focused local passes are insufficient.

## Observed configuration

- `.github/workflows/ci.yml`: matrix build/test jobs have a 90-minute total job
  timeout. Linux enables ROLLNW_BUILD_SERVER. Clang test job has 60 minutes;
  ASan/UBSan job has 90 minutes. These budgets include configuration, dependency
  preparation, compilation and test execution.
- Main and Clang jobs invoke `ctest --parallel 2`. Main engine tests run in eight
  GoogleTest shards to amortize kernel startup (`tests/CMakeLists.txt`). Focused
  server contracts are registered as additional CTest processes.
- Eleven test source files occur in both `rollnw_test` and
  `rollnw_workspace_targets_test`: kernel_strings, kernel_twoda_cache,
  objects_abilities, objects_text, server_authored_text_records,
  server_propset_assignments, smalls_config_sources, smalls_data_sources,
  smalls_propset_edits, smalls_script_sources, smalls_text_values (all `.cpp`).
  This is confirmed duplicate compile/run work, not a measured timeout cause.
- Existing local CTest cost data includes old per-case registrations; it does not
  represent the current CI job and must not be presented as a current baseline.

## Acceptance work

1. Measure clean and warm compilation plus test execution in the actual CPU CI
   configuration, separately for main/Clang/sanitizers. Record runner hardware,
   cache state, case counts, full terminal status and slowest executable/shard.
   Do not launch GUI/GPU suites locally while the user's prohibition remains.
2. Identify duplicate coverage actually executed within each job. Retain focused
   developer targets, but remove redundant CI execution where another target in
   the same job proves the same behavior. Preserve alternate compiler/sanitizer
   coverage. Check unique cases are not accidentally filtered out.
3. Reuse existing lifecycle/compatibility tests as implementations migrate;
   consolidate superseded prototype tests. Prefer small boundary tests over extra
   full server restarts when their assertions do not need a process boundary.
4. Re-measure before selecting per-suite timeout/shard changes. Do not simply
   increase job limits or claim safety from test count or local subset timings.

This work adds no new test machinery yet. Runtime and CI headroom remain unverified.


Local compilation observation (not a CI estimate): latest completed Ninja entries
on this Linux Release build using /usr/bin/c++ and the existing ccache wrapper
recorded 44.308 seconds for server_profile_displays.cpp.o and 10.301 seconds for
objects_abilities.cpp.o. These individual action durations do not establish clean
build cost, cache misses, runner performance or whole-job headroom. They reinforce
measuring compilation separately from test execution. The class lifecycle cases
were updated in place for record storage; no parallel replacement suite was added.

Local incremental-build observation: removing unused gameplay declarations from
the widely included ObjectComponentSystem header queued 448 actions across the
client, main tests and focused workspace tests at -j2; that build completed.
The following 35 focused checks all passed. This demonstrates header fan-out in
the local build, not added test count or a measured CI timeout/headroom result.

## Single-owner contract sources (Tier 1)

Problem/input: eleven identical test sources currently register 234 cases in both
main and focused workspace executables. These static source lists change only
when tests are added; the normal server-enabled CTest run needs each contract
once. Linux/Windows CPU compilation and process startup are the relevant costs;
no elapsed-time improvement is claimed without measurement.

Transform: one CMake source list goes to the focused workspace executable when
ROLLNW_BUILD_SERVER is enabled, otherwise to rollnw_test. Existing target-owned
compile definitions/linkage stay intact. This removes duplicate compile/run work
without test-name filters or a new runtime mechanism. All cases must remain in
the combined executable inventory; a missing case or unresolved link fails the
change. No test bodies, budgets or parallelism change. Verify before/after case
sets, both configuration branches, build and focused CPU execution. Full CI
headroom still requires runner measurements.

Verification: `tmp/server-client-verification/ci-test-ownership/` records the
before/after GoogleTest inventories: main 3757 -> 3523; focused workspace 1034 ->
1034; overlap 234 -> 0; unique union unchanged. Both targets build at -j2.
The affected batch ran 234 cases in 66.092 seconds locally: 233 passed, one
stale expectation failed. That text-read test expected an unannotated TextRef to
be read-only, contrary to editable-by-default schema policy; it also failed in
isolation. Updated its name/expectation, rebuilt, and all 11 text-read cases pass.
No production code or coverage was removed to address the failure.

CMake/Ninja checks confirm all eleven files belong only to the main executable
with server/renderer OFF and only to the focused executable with server/renderer
ON. Renderer ON forces the owned-server build, so setting only server OFF did
not exercise the fallback; the corrected check disabled both. Original settings
were restored. The OFF branch was configured and its compile rules inspected,
not rebuilt or executed. The inventory comparison predates the intentional
text-read test rename; no test was added or deleted. No CI savings estimate is
inferred from this local batch duration. Full clean/warm runner timing remains
open, and compile duplication beyond these eleven sources is not yet audited.

## Full workspace-contract run (2026-11-22)

The actual CTest workspace target completed in 252.74 seconds locally: 1,034
cases, 1,021 passed, two optional corpus cases skipped, eleven failures. Evidence:
`/tmp/workspace-contracts-full.log`. This is one Linux Release executable on the
Ryzen AI 9 HX 370, not whole CI or clean-build headroom.

Tier 1 follow-up: seven membership/history failures compare a propset binding
generation to the independent kernel service generation. Correct both prepare
and publish checks to use Runtime::propset_generation, preserving stale-token
rejection without new state/allocations or protocol changes. The common path is
the same constant-time generation comparison. Reuse existing membership/history
cases, including stale-publication guards, and rerun the full target to expose
cross-suite state effects. Three schema inventory checks need current counts and
must distinguish the explicit spellbook record assignment from scalar metadata;
the declaration-cap fixture must use unique destinations rather than 4,096
aliases of object_name. No extra tests or relaxed production validators.

Focused repair verification: both history guards now use the propset-generation
source recorded by the bindings. The first build exposed the missing runtime
header, which is now included. The first focused run passed the membership and
text-cap cases and exposed two further stale inventory totals after the earlier
fatal assertions were fixed (15 text assignment destinations, 16 compiled
schemas). The corrected 12-case run passes with XML evidence at
`tmp/server-client-verification/ci-test-ownership/full-suite-fixes.xml`.
Full CTest rerun remains required for cross-suite generation coverage.

The next complete CTest run took 275.30 seconds: 1,029 passed, two optional
corpus cases skipped, three membership encoding failures. These revealed a third
cross-generation comparison: workspace_history compared area service identity to
history propset identity. It now compares area service identity with the current
kernel service generation; current_text_bindings and declaration checks already
validate the history propset epoch independently. Evidence retained in
`/tmp/workspace-contracts-full-fixed.log`. The rebuilt complete object-history and
workspace-history suites pass (69 cases), with XML in
`tmp/server-client-verification/ci-test-ownership/history-epochs.xml`. Full-suite
acceptance remains pending its final rerun; do not count the partial fixes as a
passing whole-executable result.

Final whole-target verification: CTest exited 0 in **253.56 seconds** with
**1,032 passed, two optional corpus cases skipped, zero failures** (1,034
registered cases). Evidence is preserved in
`tmp/server-client-verification/ci-test-ownership/workspace-ctest-final.log`,
`workspace-cases-final.log`, and `workspace-ctest-final.json`. This completes
cross-suite verification of all three generation-check corrections. No new test
cases, increased timeout or weakened stale-token check was required. The full
local target is now green; other CI targets, clean/warm compilation and actual
hosted runner headroom remain unmeasured.

Application integration follow-up (Tier 1): client/server/transport rebuild passes.
Existing real-host creation/crash cases (two) and placement-peer cases (two) pass
in `history-epochs-host/`. Two restoration startup cases fail because their
synthetic profile omits the now-required insertion policy. Add that policy only
to the membership fixture: accept Item roots into an Area without tile changes,
reject any other fixture shape. No server fallback, new cases or protocol changes.
Reuse all four membership startup cases, including late-failure preservation, to
verify the profile fixture and restoration barrier together.

All four membership startup cases now pass in
`tmp/server-client-verification/membership-startup-profile-policy/`; batch and
runner exit 0. Together with the four creation/peer cases above, eight real-host
integration cases pass after the history-generation fixes. The restoration cases
verify removal/restoration across two boots, UUID resolution for a subsequent
field edit, persisted removal, and unchanged source/committed tail after a late
invalid insertion index. The change is fixture-only; missing production profile
insertion policy still rejects. Build (-j2), format and diff checks pass.
