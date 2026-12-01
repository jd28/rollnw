# Local issues

Active issues live directly in this directory. Completed issues and their
supporting history live in [closed/](closed/README.md).

Close an issue when its stated work has completion evidence or explicit user
acceptance. Record the reason and verification limits, then move it to closed/
and update local links. Preserve the original contracts, regression evidence and
checkpoint history. Related work that remains unresolved stays active.

## Platform work

- [Shader toolchain migration: DXC to Slang](closed/shader-toolchain-slang-migration.md) — closed 2026-11-25; Phases A–C landed on `main` and Slang 2026.22.1 now compiles the shared HLSL corpus to both SPIR-V 1.6 (Vulkan) and MSL (Metal 3).
- [macOS/iPadOS port and nw::gfx Metal backend](macos-ios-metal-port-plan.md) — Phase 1 complete on macOS Apple Silicon (native Metal 3 backend, `mudl`, and `rollnw-client` verified live on Apple M5); Phase 2 (macOS `rollnw-server`, gated on `server` branch) and Phase 3 (iPadOS touch-adapted toolset) remain open.
- [Metal indirect draw count via `MTLIndirectCommandBuffer`](metal-indirect-draw-count-icb.md) — deferred device-private GPU-written count buffer support for `cmd_draw_indexed_indirect_count` on Metal.
- [macOS Developer ID signing and notarization](macos-signing-and-notarization.md) — `macos-tools-sign` job wired in CI; waiting on Apple Developer Program activation to populate `macos-signing` secrets, dry-run `sign_macos`, and enable `MACOS_SIGNING_ENABLED`.

## Server work

- [Server-owned client workspace](server-client-plan.md) — current status and roadmap index, with linked requirements, editing coverage and historical evidence.
- [Server simulation plan](server-simulation-plan.md) — Tier 2 live/preview server simulation architecture (`SimClock`, `SimWorld`, spatial index, batch nav, `RNSC`/`RNSP`/`RNSE`, bounded scripts/triggers/GC, Milestones 0–4).
- [Server simulation serial baselines](server-simulation-baselines.md) — Milestone 4 measured serial capacity gate results across 1–256 players, 1–64 areas, 0–2,048 NPCs, and a 36,000-tick sustained churn soak (`GO`: 10/10 scenarios pass `<= 12 ms` p99 at 60 Hz).
- [Server performance baselines](server-performance-baselines.md) — measurement plan, phase breakdown, workloads, and three starter experiments to establish latency, checkpoint-interference, recovery, and memory baselines before setting budgets.
- [Server inspector validation regressions](server-inspector-validation-regressions.md) — eleven Details failures corrected; layout passes with loopback permission; connected Module authoring remains incomplete.

## Gameplay work

- [Ability use pipeline](server-ability-use-pipeline.md) — design plus first slice; profile-agnostic "use ability" action, handler dispatch with no ambient context, and the spatial-query boundary that blocks point/area targeting and telegraphs.

## Renderer work

Start with [renderer status and next work](rendering-performance-overhaul.md)
and [workload requirements](render-perf-workload-contract.md). The status page
owns the current priority and unresolved backlog; it replaces the old collection
of open performance experiments as a work queue.

The [performance evidence archive](render-perf-evidence/README.md) retains completed,
rejected and deferred investigations. Archived status does not imply a problem
was solved. Their historical plans/checklists do not authorize new work; remaining
risks and deferred opportunities are explicit on the current status page.

## Combat / rules work

- [Getting game content out of the test data](test-data-game-content-removal.md) — `tests/test_data/` is
  163 MB and carries complete game TLKs, models, haks and rule tables. Synthetic fixtures are also the
  stronger test for data-driven code; migration tiers plus `probe_nwn_install()` + `GTEST_SKIP()` for
  what cannot be synthesised.
- [Spatial queries](spatial-queries.md) — plan for "what is near this point", the capability attacks of
  opportunity, reach, Cleave, Mobility and firing-into-melee all wait on. Recommends a per-area array
  sorted by `position.x` (sweep and prune, as NWN did) over a 10 m tile grid, because combat radii are
  ~2 m. Carries a declared workload contract, eight registered benchmarks, and a stress plan whose
  differential oracle is the retained phase-0 linear scan.
- [Blocked combat subsystems](nwn1-combat-blocked-subsystems.md) — what is left of the combat ledger,
  grouped by shared blocker: the `iprp_onhittype` data, spatial/movement events for attacks of
  opportunity, a cast pipeline, and per-combat acted-yet state. Initiative is built as of 2026-11-21 —
  the roll, its three feats read against `feat.2da`'s `SUCCESSOR` column, and a signed `priority` on
  `EventHandle` that orders a tick's attacks. Also carries the `feat.2da` backlog and the modifier
  types with no dispatch.
- [NWN1 combat rules completion plan](closed/nwn1-combat-rules-completion.md) — closed 2026-11-19;
  everything the engine layer can express is implemented and regression-tested.

## Smalls runtime

- [`load_config!` early-call corruption](smalls-load-config-early-call-corruption.md) — fixed in `ResourceManager`; root cause confirmed and closed, not just avoided.
- [Temporary struct field access](smalls-temporary-struct-field-access.md) — observed returned-appearance field failure; local-variable workaround in use.
- [Implicit user-prelude constants](smalls-user-prelude-constants.md) — resolution succeeds but bytecode compilation rejects a prelude constant.

## Resource formats

- [TLK save boundaries](tlk-save-boundaries.md) — highest new entry and temporary-directory destination failures.

## Engine / memory

- [Replace vendored Taskflow with a minimal fixed worker pool](replace-taskflow-worker-pool.md) — `external/taskflow-4.1.0` has a single `for_each_index` call site (`SceneParticleUpdates`); replace with a small zero-allocation batch worker pool rather than expanding Taskflow into server or renderer hot paths.
