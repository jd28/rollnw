# Local issues

Active issues live directly in this directory. Completed issues and their
supporting history live in [closed/](closed/README.md).

Close an issue when its stated work has completion evidence or explicit user
acceptance. Record the reason and verification limits, then move it to closed/
and update local links. Preserve the original contracts, regression evidence and
checkpoint history. Related work that remains unresolved stays active.

## Platform work

- [Shader toolchain migration: DXC to Slang](closed/shader-toolchain-slang-migration.md) — closed 2026-11-25; Phases A–C landed on `main` and Slang 2026.22.1 now compiles the shared HLSL corpus to both SPIR-V 1.6 (Vulkan) and MSL (Metal 3).
- [macOS/iPadOS port and nw::gfx Metal backend](macos-ios-metal-port-plan.md) — Phase 1 complete on macOS Apple Silicon (native Metal 3 backend, `mudl`, and `rollnw-client` verified live on Apple M5); Phase 2 (`rollnw-server`, `macos-15` CI, packaging, and notarized Developer ID signing) landed on `main` (PR #132) and verified on CI (live Apple Silicon local-server smoke check still open); Phase 3 (iPadOS touch-adapted toolset) remains open.
- [Metal indirect draw count via `MTLIndirectCommandBuffer`](metal-indirect-draw-count-icb.md) — deferred device-private GPU-written count buffer support for `cmd_draw_indexed_indirect_count` on Metal.
- [macOS Developer ID signing and notarization](closed/macos-signing-and-notarization.md) — closed 2026-12-05; `macos-tools-sign` dry-run passed on `macos-15` (Hardened Runtime + Apple notarization `Accepted`) and `smalls-lsp-darwin-arm64` signing wired in `vscode-extension.yml`.

## Server work

- [Server-owned client workspace](server-client-plan.md) — current status and roadmap index, with linked requirements, editing coverage and historical evidence.
- [Server simulation plan](closed/server-simulation-plan.md) — closed 2026-12-02 (PR #130); Milestones 0–4 landed on `main`.
- [Server simulation serial baselines](server-simulation-baselines.md) — Milestone 4 measured serial capacity gate results across 1–256 players, 1–64 areas, 0–2,048 NPCs, and a 36,000-tick sustained churn soak (`GO`: 10/10 scenarios pass `<= 12 ms` p99 at 60 Hz).
- [Server performance baselines](server-performance-baselines.md) — measurement plan, phase breakdown, workloads, and three starter experiments to establish latency, checkpoint-interference, recovery, and memory baselines before setting budgets.
- [Server inspector validation regressions](closed/server-inspector-validation-regressions.md) — closed after the Details fixes and the connected Module layout and rename checks passed.

## Gameplay work

- [Persistent effects in the Watch](persistent-effects.md) — Mage Armor, effect lifetime and visible attachments.
- [Functional gameplay UI](functional-gameplay-ui.md) — playtest screens that still need game design and presentation work.
- [Shared containers and remains](live-loot.md) — inventory transfers, NPC loot and corpse decay in play.
- [Live patrol combat](live-patrol-combat.md) — playable quest, server-timed melee contact and remaining inventory work.

- [Ability use pipeline](server-ability-use-pipeline.md) — the Watch supports creature and ground targets.
- [Fireball](fireball-ground-targeting.md) — blast preview, enemy selection and remaining cover checks.
- [Gameplay audio](gameplay-audio.md) — spatial spell sounds, authored ambience, occlusion and mixing.
- [Controlled-character movement prediction](live-client-movement-prediction.md) — make direct movement and the follow camera respond immediately while the server resolves movement.

## Renderer work

- [Isolate invalid particle effects](renderer-particle-failure-isolation.md) — keep unrelated gear changes, loot bag spawning and corpse removal working when an effect fails validation.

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
- [Spatial queries](closed/spatial-queries.md) — closed 2026-12-02 (PR #130); per-area sorted-X `AreaSpatialIndex`, Smalls `core.area` queries, differential oracle tests, and `benchmarks/spatial.cpp` landed on `main`.
- [Blocked combat subsystems](nwn1-combat-blocked-subsystems.md) — what is left of the combat ledger,
  grouped by shared blocker: the `iprp_onhittype` data, spatial/movement events for attacks of
  opportunity, a cast pipeline, and per-combat acted-yet state. Initiative is built as of 2026-11-21 —
  the roll, its three feats read against `feat.2da`'s `SUCCESSOR` column, and a signed `priority` on
  `EventHandle` that orders a tick's attacks. Also carries the `feat.2da` backlog and the modifier
  types with no dispatch.
- [NWN1 combat rules completion plan](closed/nwn1-combat-rules-completion.md) — closed 2026-11-19;
  everything the engine layer can express is implemented and regression-tested.

## Smalls runtime

- [`load_config!` early-call corruption](closed/smalls-load-config-early-call-corruption.md) — closed 2026-12-02; fixed in `ResourceManager`.
- [Temporary struct field access](smalls-temporary-struct-field-access.md) — observed returned-appearance field failure; local-variable workaround in use.
- [Implicit user-prelude constants](smalls-user-prelude-constants.md) — resolution succeeds but bytecode compilation rejects a prelude constant.

## Resource formats

- [TLK save boundaries](tlk-save-boundaries.md) — temporary saves, recovery after write failure and voice metadata still need fixes.

## Engine / memory

- [Replace vendored Taskflow with a minimal fixed worker pool](closed/replace-taskflow-worker-pool.md) — closed 2026-12-02; replaced `external/taskflow-4.1.0` with `nw::BatchWorkerPool`.
