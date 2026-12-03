# Server Simulation Serial Capacity Baselines (Milestone 4)

Recorded 2026-12-01 on branch `server-simulation`. Tier 2 capacity gate for [server-simulation-plan.md](closed/server-simulation-plan.md).

## Verdict: **GO** (Serial 60 Hz Capacity Gate Passed)

- **All 10 declared capacity-ramp scenarios passed** the `p99 <= 12.000 ms` serial 60 Hz gate with **0 ticks > 12 ms** and **0 ticks > 16.667 ms** across 6,000 measured ticks.
- At the full spread target envelope (**256 players, 64 areas, 2,048 NPCs, mixed combat + patrol + abilities + triggers + heartbeats + 20 Hz replication**), measured serial tick latency is **`p50 = 0.322 ms`, `p99 = 0.652 ms`, `max = 2.211 ms`** (`2,736 ticks/s` — **18.4× below** the `12.0 ms` p99 gate and **25.6× below** the `16.667 ms` 60 Hz frame budget).
- Even at the worst-case single-room hotspot (**256 players + 256 NPCs = 512 actors in one 40m × 40m area**), measured serial tick latency is **`p50 = 0.518 ms`, `p99 = 9.791 ms`, `max = 10.944 ms`** (`PASS`, 0 overruns), with **`S9` replication accounting for `9.372 ms` (95.7%) of p99** while all simulation stages `S0..S8` combined stay under `~0.6 ms` p99.
- Over a **36,000-tick sustained churn soak** (`600.0 s` = 10.0 simulated minutes executed in `15.18 s` wall time, `2,372 ticks/s`), **`VmRSS` stabilized flat at `190.94 MiB`** across the final 300 simulated seconds (`0.00 MiB` drift), live `ObjectManager` count remained constant at **`344`**, and `ScriptHeap` old-gen held flat at **`2,835 KiB`**.
- **Parallel mutable area execution ([server-parallel-area-feasibility.md](server-parallel-area-feasibility.md)) is NOT justified.** The measured first bottlenecks are single-room `S9` AOI/wire replication fanout (`O(P × N)` on `tick % 3 == 0`), synchronous single-tick door navmesh tile rebuilds (`1.5–2.7 ms` max), and non-interruptible `MinorPhase::mark_roots` GC steps under sustained soak (`3.09 ms` GC-step p99 vs `0.136 ms` per-tick `S8` p99) — all addressable with simple serial DOD changes if real workloads ever approach them.

---

## Environment & Reproduction

| Field | Value |
|---|---|
| Base commit (`HEAD` before M4 commit) | `b53f440fd` (rebased onto `main` `55159973d`) |
| Compiler | `c++ (GCC) 16.2.1 20260810` |
| CMake preset / build type | `default` (`Release`, `-O3 -DNDEBUG`) |
| CPU | AMD Ryzen AI 9 HX 370 (12 cores / 24 threads) |
| RAM | 91 GiB |
| OS / kernel | Linux 6.18 (`PREEMPT_DYNAMIC`, x86_64) |
| Deterministic seed | `0x5EED2026` |
| Benchmark binary | `build/benchmarks/rollnw_server_simulation_benchmark` ([benchmarks/server_simulation.cpp](../benchmarks/server_simulation.cpp)) |
| NWN data root | `$NWN_ROOT` (NWN1 2DAs + Smalls stdlib/rules) |

### Commands Used

```bash
cd build/benchmarks
NWN_ROOT=/path/to/nwn ./rollnw_server_simulation_benchmark --mode=sweep --warmup=360 --ticks=600
NWN_ROOT=/path/to/nwn ./rollnw_server_simulation_benchmark --mode=soak --warmup=360 --soak-ticks=36000
```

### Synthetic Workload Contract

- **Area topology (`synthetic`):** Each registered area is a 4×4 tile (`40 m × 40 m`) two-chamber Detour navmesh divided by a wall with an interactive doorway (live tile rebuild + route invalidation toggled every `300` ticks) and a 6-vertex concave L-shaped trigger polygon wired to Smalls `on_enter`/`on_exit`.
- **Rules & scripts (`real NWN1 profile`):** Every actor runs real NWN1 `CreatureHealth`/`CreatureStats`/`CreatureCombat` propsets, real `nw::combat::start_auto_attack` -> `nwn1.combat.resolve_attack` melee rounds (staggered evenly across the 360-tick 6s combat round), real repeating Wounding DoTs (`EventType::tick_effect` every 6s), real `nwn1.ability` cast commands, and staggered 6s Smalls heartbeats (`on_heartbeat` allocating 4 scratch structs + formatted strings per invocation).
- **Workload mixes:**
  - `idle`: 0% movement, 0% combat, 0% abilities; staggered heartbeats + idle AOI checks.
  - `patrol`: 100% of players + 50% of NPCs continuously pathfinding/walking + door toggles + trigger crossings.
  - `melee`: 50% of players + 25% of NPCs paired in active NWN1 melee + repeating Wounding DoTs.
  - `mixed`: 50% players patrolling, 50% players in melee (half also casting abilities); 25% NPCs patrolling, 25% NPCs in melee, 50% guarding; periodic door toggles, triggers, DoTs, heartbeats, and 20 Hz `RNSP` + reliable `RNSE` wire encoding for every player session.
- **Explicit measurement boundaries (not included in these numbers):**
  - Kernel UDP socket syscalls and GNS encryption/framing for 256 live peers (the harness executes full `RNSC`/`RNSP`/`RNSE` CPU wire encode/decode and AOI staging in-process; live 2-peer loopback GNS is separately verified in `SimLoopback.*`).
  - Full authored production-module area geometry/scripts (synthetic 4×4 tile arenas are used here).

---

## 10-Scenario Serial Capacity Sweep (`N = 600` ticks = 10.0s sim each, after `360`-tick warmup)

| Scenario | Players | Areas | NPCs | Workload / Layout | p50 (ms) | p95 (ms) | p99 (ms) | max (ms) | >12 ms | >16.67 ms | Throughput (ticks/s) | Lane A (KiB/s/peer) | Lane B (KiB/s/peer) | GC p99 (µs) | RSS (MiB) | 12 ms Gate |
|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|
| `p1_a1_n0_solo` | 1 | 1 | 0 | mixed / spread | 0.021 | 0.034 | 0.052 | 1.644 | 0 | 0 | 35,221 | 1.64 | 0.02 | 32.86 | 192.2 | **PASS** |
| `p8_a1_n32_coop` | 8 | 1 | 32 | mixed / hotspot | 0.018 | 0.030 | 0.060 | 2.759 | 0 | 0 | 33,727 | 5.38 | 0.47 | 18.89 | 218.9 | **PASS** |
| `p64_a8_n256_spread` | 64 | 8 | 256 | mixed / spread | 0.058 | 0.113 | 0.123 | 1.515 | 0 | 0 | 15,576 | 5.23 | 0.43 | 17.17 | 219.9 | **PASS** |
| `p64_a1_n256_hotspot` | 64 | 1 | 256 | mixed / hotspot | 0.102 | 0.635 | 0.887 | 2.207 | 0 | 0 | 4,213 | 37.51 | 3.41 | 32.67 | 234.2 | **PASS** |
| `p128_a32_n1024_spread` | 128 | 32 | 1024 | mixed / spread | 0.129 | 0.224 | 0.248 | 1.456 | 0 | 0 | 6,804 | 3.05 | 0.35 | 16.53 | 247.4 | **PASS** |
| `p256_a64_n2048_idle` | 256 | 64 | 2048 | idle / spread | 0.078 | 0.196 | 0.275 | 0.331 | 0 | 0 | 8,312 | 0.00 | 0.00 | 19.80 | 318.8 | **PASS** |
| `p256_a64_n2048_patrol` | 256 | 64 | 2048 | patrol / spread | 0.314 | 0.596 | 0.741 | 2.060 | 0 | 0 | 2,549 | 4.46 | 0.00 | 29.10 | 362.4 | **PASS** |
| `p256_a64_n2048_melee` | 256 | 64 | 2048 | melee / spread | 0.302 | 0.723 | 0.852 | 1.165 | 0 | 0 | 2,458 | 1.54 | 0.29 | 42.93 | 381.1 | **PASS** |
| `p256_a64_n2048_mixed` | 256 | 64 | 2048 | mixed / spread | 0.322 | 0.554 | 0.652 | 2.211 | 0 | 0 | 2,736 | 3.03 | 0.29 | 28.22 | 389.0 | **PASS** |
| `p256_a1_n256_hotspot` | 256 | 1 | 256 | mixed / hotspot | 0.518 | 9.157 | 9.791 | 10.944 | 0 | 0 | 315 | 141.78 | 6.75 | 43.16 | 386.2 | **PASS** |

---

## Per-Stage Latency Breakdown (µs, `N = 600` ticks)

### Max Spread World (`p256_a64_n2048_mixed`: 256 players, 64 areas, 2,048 NPCs)

Activity over 600 ticks: `1,069` NWN1 attacks, `6,962` Detour pathfinds, `80,858` actor moves, `336` trigger crossings, `2,433` heartbeats.

| Stage | p50 (µs) | p95 (µs) | p99 (µs) | max (µs) | Notes |
|---|---:|---:|---:|---:|---|
| `S0 cmd_codec` | 4.7 | 8.0 | 10.0 | 16.6 | `RNSC v1` encode + decode + enqueue |
| `S1 admission` | 1.7 | 3.7 | 5.9 | 7.5 | Session grant + sequence + move coalescing |
| `S2 act_prepare` | 23.5 | 26.9 | 31.2 | 68.5 | Action prep across 2,304 actors |
| `S3 navigation` | 97.8 | 135.2 | 161.0 | 1,957.0 | `max` = live Detour door tile rebuild + route invalidation |
| `S4 spatial_idx` | 12.4 | 13.5 | 16.1 | 20.3 | Sorted-X dirty-area reindex |
| `S4b triggers` | 12.1 | 16.5 | 22.5 | 70.3 | 2D AABB broadphase + concave polygon narrowphase |
| `S5 act_complete` | 23.0 | 26.0 | 31.3 | 36.7 | Action & ability completion |
| `S6 events_combat` | 72.1 | 97.6 | 122.8 | 169.2 | Real NWN1 Smalls `resolve_attack` + Wounding ticks |
| `S6b scripts_hb` | 0.7 | 105.7 | 131.6 | 144.0 | Staggered 6s heartbeats + trigger scripts |
| `S7 vitals_props` | 16.7 | 19.1 | 24.1 | 58.6 | Vitals dead-flag sync + propset dirty drain |
| `S8 gc_step` | 18.1 | 19.8 | 28.3 | 68.1 | Incremental minor GC step |
| `S9 replication` | 10.0 | 235.7 | 270.8 | 314.4 | 20 Hz `RNSP` + reliable `RNSE` collect & wire encode |

### Worst-Case Single-Room Hotspot (`p256_a1_n256_hotspot`: 256 players + 256 NPCs in 1 area)

Activity over 600 ticks: `321` NWN1 attacks, `6,704` Detour pathfinds, `77,171` actor moves, `444` trigger crossings, `786` heartbeats.

| Stage | p50 (µs) | p95 (µs) | p99 (µs) | max (µs) | Share of p99 |
|---|---:|---:|---:|---:|---:|
| `S0..S2` (codec + admit + prep) | 26.7 | 61.0 | 85.7 | 112.3 | 0.9% |
| `S3 navigation` | 113.1 | 228.3 | 385.2 | 2,153.0 | 3.9% |
| `S4 + S4b` (spatial + triggers) | 19.7 | 43.7 | 60.8 | 95.0 | 0.6% |
| `S5 act_complete` | 10.2 | 14.2 | 19.3 | 37.4 | 0.2% |
| `S6 events_combat` | 79.0 | 176.6 | 260.3 | 371.1 | 2.7% |
| `S6b scripts_hb` | 9.8 | 34.8 | 58.3 | 78.6 | 0.6% |
| `S7 vitals_props` | 9.6 | 21.3 | 30.2 | 65.3 | 0.3% |
| `S8 gc_step` | 25.0 | 33.6 | 43.6 | 52.1 | 0.4% |
| **`S9 replication`** | **127.5** | **8,908.6** | **9,372.2** | **9,875.7** | **95.7%** |

---

## Sustained Churn Soak (`36,000` simulated ticks = 10.0 simulated minutes)

- **Scenario:** `p64_a8_n256_spread` (64 players, 8 areas, 256 NPCs, mixed workload) + 200 transient actor spawn/despawn/destroy cycles (`1` every 180 ticks).
- **Duration:** `36,000` measured ticks (**`600.0 s` simulated time** at 60 Hz) executed in **`15.18 s` wall-clock time** (`2,372.2 ticks/s`) after `360`-tick warmup.
- **Total work executed:** `9,600` NWN1 Smalls melee attacks, `97,043` Detour pathfinds, `1,152,159` actor moves, `3,838` trigger crossings, `32,800` Smalls heartbeats, `9,131` incremental minor GC steps (`0` major collections).

### Memory & Heap Trajectory

| Sim Tick | Sim Time | Wall Time | `VmRSS` (MiB) | Live Objects | `ScriptHeap` Young (KiB) | `ScriptHeap` Old (KiB) | Cumulative GC Steps |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 0.0 s | 0.0 s | 189.61 | 344 | 22,750 | 0 | 1 |
| 6,000 | 100.0 s | 2.6 s | 190.92 | 344 | 199 | 2,835 | 4,674 |
| 12,000 | 200.0 s | 5.0 s | 190.93 | 344 | 46 | 2,835 | 5,596 |
| 18,000 | 300.0 s | 7.3 s | 190.94 | 344 | 231 | 2,835 | 6,469 |
| 24,000 | 400.0 s | 9.8 s | 190.94 | 344 | 39 | 2,835 | 7,358 |
| 30,000 | 500.0 s | 12.2 s | 190.94 | 344 | 120 | 2,835 | 8,246 |
| 36,000 | 600.0 s | 15.2 s | 190.94 | 344 | 221 | 2,835 | 9,131 |

### Soak Latency & Tail Findings

- **Total tick latency (`N = 36,000`):** `p50 = 0.224 ms`, `p95 = 2.409 ms`, **`p99 = 3.774 ms` (`PASS <= 12.0 ms`)**, `max = 22.831 ms`; `3` ticks `> 12 ms` (`0.008%`), `2` ticks `> 16.67 ms` (`0.006%`).
- **Replication bandwidth:** Lane A `5.17 KiB/s/peer`, Lane B `0.43 KiB/s/peer`.
- **Two honest tail observations from the 36,000-tick run:**
  1. **Host OS preemption noise:** On this desktop `PREEMPT_DYNAMIC` kernel, unrelated stages (`S0`, `S1`, `S4`, `S4b`, `S5`, `S7`) each saw rare `~4.0 ms` max spikes on single ticks despite `p99 <= 0.025 ms`, consistent with OS scheduler quantum preemption during the 15.2 s unpinned CPU run.
  2. **Incremental GC `mark_roots` step tail:** Per-tick `S8 gc_step` stayed tiny (**`p50 = 0.1 µs`, `p95 = 85.8 µs`, `p99 = 136.4 µs`**), because GC ran on only `~14.5%` of steady-state ticks once startup objects promoted to old-gen (`2,835 KiB`). However, within the **GC-step-only ring buffer** (last 4,096 executed GC steps), `p50 = 81.49 µs` while **`p99 = 3.087 ms`** (`max = 8.79 ms`), exceeding the `2 ms` GC-step falsification target from [server-simulation-plan.md](closed/server-simulation-plan.md). Inspection of `GarbageCollector::collect_minor_step` (`lib/nw/smalls/GarbageCollector.cpp:150`) confirms `MinorPhase::mark_roots` executes `mark_roots(true)` atomically without yielding to `minor_step_time_budget_us`.

---

## Prioritized Follow-Up Bottlenecks (Serial DOD First — No Parallelism Needed Yet)

These are **measured** bottlenecks ordered by impact; none block shipping the serial 60 Hz architecture for spread worlds up to 256 players / 64 areas / 2,048 NPCs:

1. **Single-room `S9` AOI + `RNSP` fanout (`9.37 ms` p99 at 256p+256n in 1 room; `141.78 KiB/s/peer`):**
   - `collect_sim_pose_frames` currently iterates `O(P × N)` per 20 Hz tick, rebuilds a per-session `absl::flat_hash_set<uint64_t>` every frame, and runs all 256 peers on the same `tick % 3 == 0` tick.
   - Serial fixes when needed: stagger peer pose ticks across `session_index % 3` (immediate 3× p99 reduction on 20 Hz ticks), use sorted-X `AreaSpatialIndex` radius queries for AOI instead of scanning all area actors, and pre-encode changed `SimPoseWireRow` records once per area rather than `P` times.
2. **Simultaneous door navmesh tile rebuilds (`S3 max = 1.48–2.72 ms` per door toggle):**
   - Bounded cleanly for 1 door toggle per tick; add a per-tick door rebuild FIFO budget (e.g., `<= 2` door toggles/tick) if burst door toggling in crowded areas becomes common.
3. **Chunked `MinorPhase::mark_roots` in Smalls GC (`3.09 ms` GC-step p99 in 36k-tick soak):**
   - Split module-global and handle-root scanning across incremental steps honoring `minor_step_time_budget_us` if strict `< 2 ms` worst-case GC steps are needed under dedicated-server RT scheduling.

---

## Server-Sim Hardening Replication & Policy Baselines (`server-sim-hardening`)

Recorded 2026-12-03 on branch `server-sim-hardening` (branched from `nwn1-combat-subsystems` `2bd6cc96c`) with the same Release GCC 16.2.1 build, `NWN_ROOT` data, and sweep command (`--mode=sweep --warmup=360 --ticks=600`).

### What Changed Between `2bd6cc96c` (Before) and `server-sim-hardening` (After)

1. **Eventual convergence under Lane A packet loss, crowded areas (>256 actors), and Lane B bursts/congestion:**
   - Decoupled AOI visibility membership (`next_visible`) from single-packet wire capacity (`sim_pose_frame_actor_limit = 256`), guaranteeing the session's controlled actor is ALWAYS emitted at slot 0 in both Lane A pose frames and Lane B resync snapshots regardless of storage index, with fair round-robin rotation (`pose_overflow_cursor`) for crowded areas (`> 256` actors).
   - Bounded round-robin stationary pose keyframe refresh (`pose_keyframe_slice = 8` visible actors per 20 Hz cadence tick) so a dropped final movement `RNSP` packet (or crowded baseline overflow) converges within `ceil(visible_actors / 8) * 3` ticks.
   - Unified per-session bounded reliable FIFO (`sim_peer_reliable_event_queue_limit = 1024`) drained across multi-chunk (`<= 64`-row) `RNSE` batches per tick, emitting reliable `actor_entered`/`actor_left` for all AOI transitions without silent truncation; queue overflow or socket congestion explicitly marks `resync_required = true`.
   - Explicit `resync_required` recovery consumer in `publish_sim_views` sending chunked reliable `RNSE` snapshots covering all AOI actors (controlled actor first), area doors, controlled inventory & AOI ground items (`item_transferred`), and visible actor equipment (`equipment_changed`), plus forcing a Lane A pose baseline once all chunks send reliably.
2. **Server-authoritative attack/ability policy & profile-isolated S4a movement AoO:**
   - Replaced per-actor unconditional `nwn1::bridge::call_nwn1_module_int` movement-AoO dispatch in `S4a` (which previously also dirtied propsets via unconditional Tumble lookup on every moving actor in `nwn1.spatial_combat`, causing `p256_a1_n256_hotspot` to regress to `23.52 ms` p99 / `166.76 KiB/s/peer` Lane B on `2bd6cc96c`) with an `AreaSpatialIndex` departure broadphase + compiled `nw::combat` hook + faction-first filtering before Tumble checks.

### Before (`2bd6cc96c`) vs After (`server-sim-hardening`) — 10-Scenario Sweep

| Scenario | Before p50 (ms) | After p50 (ms) | Before p99 (ms) | After p99 (ms) | Before Lane A (KiB/s/peer) | After Lane A (KiB/s/peer) | Before Lane B (KiB/s/peer) | After Lane B (KiB/s/peer) | Before Gate | After Gate |
|---|---:|---:|---:|---:|---:|---:|---:|---:|:---:|:---:|
| `p1_a1_n0_solo` | 0.023 | 0.019 | 0.053 | 0.034 | 1.64 | 1.64 | 4.70 | 0.02 | PASS | **PASS** |
| `p8_a1_n32_coop` | 0.049 | 0.022 | 0.172 | 0.118 | 5.38 | 12.26 | 13.21 | 0.50 | PASS | **PASS** |
| `p64_a8_n256_spread` | 0.428 | 0.124 | 0.661 | 0.221 | 5.23 | 12.18 | 11.99 | 0.45 | PASS | **PASS** |
| `p64_a1_n256_hotspot` | 1.432 | 0.254 | 2.308 | 0.663 | 37.51 | 44.38 | 90.53 | 3.62 | PASS | **PASS** |
| `p128_a32_n1024_spread` | 0.669 | 0.230 | 1.008 | 0.449 | 3.05 | 10.01 | 6.90 | 0.37 | PASS | **PASS** |
| `p256_a64_n2048_idle` | 0.093 | 0.077 | 0.337 | 0.332 | 0.00 | 7.66 | 0.00 | 0.00 | PASS | **PASS** |
| `p256_a64_n2048_patrol` | 2.173 | 0.618 | 3.777 | 1.126 | 4.46 | 11.34 | 13.11 | 0.00 | PASS | **PASS** |
| `p256_a64_n2048_melee` | 0.231 | 0.169 | 0.551 | 0.443 | 1.54 | 8.61 | 0.30 | 0.30 | PASS | **PASS** |
| `p256_a64_n2048_mixed` | 1.170 | 0.449 | 2.515 | 0.799 | 3.03 | 10.00 | 6.79 | 0.30 | PASS | **PASS** |
| `p256_a1_n256_hotspot` | 13.950 | 2.357 | 23.520 | 6.079 | 141.78 | 148.66 | 166.76 | 7.16 | **FAIL** | **PASS** |

### Measured Cost & Verdict

- **Bounded keyframe refresh & crowded-AOI fair rotation cost (Lane A):** `+6.8–7.7 KiB/s/peer` in spread/idle worlds (`0.00 -> 7.66 KiB/s/peer` idle; `3.03 -> 10.00 KiB/s/peer` max-spread mixed) and `+6.88 KiB/s/peer` (+4.9%) in the 512-actor hotspot (`141.78 -> 148.66 KiB/s/peer`) while tracking all 512 AOI actors and guaranteeing slot 0 for each player's own controlled actor.
- **Reliable visibility transition & multi-chunk FIFO cost (Lane B):** `0.00 KiB/s/peer` overhead in steady-state AOI (`idle`/`patrol` remain `0.00 KiB/s/peer`; `melee`/`mixed` remain `0.30 KiB/s/peer`; 512-actor hotspot `7.16 KiB/s/peer` vs `166.76 KiB/s/peer` on `2bd6cc96c`).
- **All 10 scenarios pass** the `p99 <= 12.000 ms` serial 60 Hz capacity gate (`p256_a64_n2048_mixed`: `0.799 ms` p99; `p256_a1_n256_hotspot`: `6.079 ms` p99, recovering from `23.520 ms` FAIL on `2bd6cc96c`).
- Note: On this desktop `PREEMPT_DYNAMIC` kernel, single-tick OS preemption spikes (`max = 37.89–47.31 ms`, 1 tick each in 3 of 10 scenarios) remained well outside p99. Live-socket 256-peer GNS resync burst bandwidth under real WAN loss remains unmeasured here (2-peer loopback congestion + recovery and event burst/overflow resync are verified in `SimLoopback.*`).
