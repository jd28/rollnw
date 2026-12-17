# Server Simulation Subsystem — Data-Oriented Design Plan

Status: **Closed 2026-12-02** — Milestones 0–4 implemented and merged to `main` via PR #130 (`78814355d`); all 10 serial capacity scenarios passed the 60 Hz (`p99 <= 12 ms`) gate ([baselines](../server-simulation-baselines.md)). **Tier 2** (subsystem-scale).
Parent / related plans:
- [Connected live-world architecture](../rollnw-server-live-world-architecture.md)
- [Server-owned client workspace](../server-client-plan.md)
- [Ability use pipeline](../server-ability-use-pipeline.md)
- [Spatial queries](spatial-queries.md)
- [Blocked NWN1 combat subsystems](../nwn1-combat-blocked-subsystems.md)
- [Parallel area feasibility](../server-parallel-area-feasibility.md)
- [Server performance baselines](../server-performance-baselines.md)
- [Navigation radius classes & crowd](../nav-character-radius-and-crowd.md) / [Missing PERSPACE policy](../nav-missing-perspace-policy.md)

---

## 1. Framing

### Problem
`rollnw-server` (`tools/server/main.cpp`) currently runs only the authoritative authoring/browsing host (`pump_transport` + `maintain_workspace_checkpoints` + idle sleep). It has **no simulation clock, no gameplay tick loop, no multi-actor movement/action host, no area-scoped spatial index, no gameplay input protocol, and no live-state replication lane**. Meanwhile, single-actor play preview lives exclusively inside the client (`tools/client/preview_session.cpp`).

Server simulation must replace client-owned preview gameplay and drive **local single-player, co-op, isolated toolset previews, and dedicated PW module instances** through one authoritative, deterministic, batch-first tick pipeline inside `lib/nw/server` + `lib/nw/gameplay`.

### What Already Exists (Observed in Codebase)
| Subsystem | Files | Ready to Reuse | Gaps Blocking Server Simulation |
|---|---|---|---|
| **Server host & auth** | `lib/nw/server/world.hpp`, `transport_gns.hpp`, `broker_gns.hpp`, `tools/server/main.cpp` | `World` incarnation/service generation, `SessionState` grants (up to `world_session_limit = 1024`), GNS poll group (64 msgs/pump, 64 KiB max msg, 256 KiB/peer queue), broker admission. | No simulation loop in `main.cpp`. `main.cpp` caps `session_capacity` at 8. `transport_gns.cpp:2179` asserts `view_authority->sequence == workspace.commit_sequence()` when a workspace is attached — live simulation must decouple from durable authoring sequence. |
| **View & propset replication** | `view_subscriptions.hpp`, `view_protocol.hpp`, `view_transfer.hpp`, `propset_replication.hpp` | `ViewAuthority`, `AreaViewSnapshot`, `AreaMembershipDelta` (<=128), `AreaTileDelta` (<=2048), `PropsetManifest` (`RNPS v1`), `PropsetBaseline` (`RNPB v1`, <=128 rows/16 owners), `InventoryPageSnapshot`, streaming `RNWT` (8 slots). | `AreaSpatialDelta` (`RNWV` kind 16) is capped at **16 rows/cut**, **8 retained cuts**, reliable `RNWT` handshake per cut — built for authoring drags, not 20 Hz multi-actor locomotion. `ViewReadGrant` is full-area only (no per-object spatial/perception AOI filter). |
| **Gameplay actions** | `lib/nw/gameplay/actions.hpp/.cpp` | Trivially copyable `ActorActionState` table, batch `submit_actor_actions` / `prepare_actor_actions` / `complete_actor_actions` for `pickup`, `equip`, `unequip`, `drop`, `move_to`, `cancel`, `move_inventory`. | Missing `use_ability`, `attack`, `interact_door`, `use_placeable`, `trigger_transition`. No multi-actor owner or server input adapter. |
| **Navigation** | `lib/nw/nav/NavWorld.hpp`, `NavTileBuild.hpp` | Batch `register_nav_agents`, `release_nav_agents`, `move_nav_agents`, `find_nav_paths`, `validate_nav_positions`, `project_nav_rays`, `invalidate_nav_routes`; parallel tile payload rebuilds + serial Detour publish; door off-mesh links. | Query scratch is mutable inside `NavWorldState` (single-thread owner). Unresolved `PERSPACE` missing-row policy (`issues/nav-missing-perspace-policy.md`: 14,262/15,100 rows). No `DetourCrowd` avoidance. |
| **Combat, effects & events** | `lib/nw/kernel/EventSystem.hpp/.cpp`, `lib/nw/rules/combat_scheduler.hpp/.cpp`, `effects.hpp`, `Dice.cpp` | `kernel::ticks_per_second = 60`, `(tick, priority, sequence)` priority queue with negated initiative, `start_auto_attack`/`stop_auto_attack`/`resolve_attack`/`commit_attack`, `EffectSystem::apply_to()` expiry scheduling, `wants_event_dispatch()` filter. | **Process-global / TLS state:** `thread_local std::vector<AutoAttackState>` (linear scan) + heap `new AutoAttackEvent` per swing (`combat_scheduler.cpp:253,615`); `thread_local std::mt19937 prng(random_device{})` (`Dice.cpp:9`, non-deterministic seed); global `EventSystem` with raw `void*` callbacks. |
| **Smalls runtime & propsets** | `lib/nw/smalls/runtime.hpp`, `PropsetPool.hpp/.cpp`, `VirtualMachine.hpp`, `scripts/nwn1/ability.smalls`, `replication.smalls` | Chunked 2048-slot `PropsetPoolManager` with 24 B `PropsetHeader` already carrying `uint64_t dirty_bits` & `HDR_AGGREGATE_DIRTY`; `VirtualMachine` `gas_limit` (`default_gas_limit = 100000`); `nwn1/ability.smalls` pure `AbilityUse -> AbilityUseResult` dispatch; `nwn1/replication.smalls` `game`/`shared` views. | Single global `Runtime` (256 MiB arena, shared GC). No per-tick dirty-propset collector draining `dirty_bits` into replication. No C++ bridge driving `nwn1/ability.smalls`. No script timer/heartbeat scheduler. |
| **Objects & areas** | `ObjectManager.hpp`, `ObjectComponentSystem.hpp`, `Area.hpp`, `AreaMembership.hpp` | Dense component arrays (`ObjectSpatialState`, `ObjectVitalsState`, `ObjectVisualState`, `Inventory`); `AreaMembership` prepare/publish + `membership_revisions[9]`; slim `Creature` (almost all state already in components/propsets). | No per-area spatial index (`issues/spatial-queries.md`). `object_tag_map_` is module-global, not area-scoped. `Area` has no runtime instance ID separate from template `Resref`. `get_position()` mutates via `get_or_create_spatial()`. |

### Scope Boundary & Plan B
- **In scope:** Single-process authoritative simulation loop for one module instance (containing `1..N` runtime `AreaInstance` shards); bounded gameplay input ingestion; multi-actor movement/navigation/door transitions; per-area sorted-X spatial index; `nw::gameplay` action completion including `use_ability` and `attack`; deterministic combat/effect/timer scheduling; bounded Smalls script/event dispatch; dirty-set extraction and live state replication (replaceable spatial/animation stream + reliable lifecycle/propset deltas); headless simulation benchmark & determinism harness.
- **Explicitly out of scope for this subsystem plan:**
  - Parallel mutable area execution across threads (gated by [server-parallel-area-feasibility.md](../server-parallel-area-feasibility.md) *after* serial baselines exist).
  - Cross-process portal handoff & group character vault persistence (separate broker/group milestone; this plan preserves the clean `AreaInstance` + portable-state boundary so portals plug in cleanly without rewriting simulation).
  - `DetourCrowd` agent-to-agent steering (deferred until multi-actor workloads measure collision needs).
  - Full NWN1 spell/AI content authoring (only minimal representative handlers & synthetic AI drivers to prove and measure the pipeline).
  - Durable per-tick gameplay persistence (live simulation is in-memory + explicit cold checkpoints; never writes SQLite on the hot tick).
- **Plan B:**
  - If unified 60 Hz simulation + full Smalls combat/AI exceeds the p99 tick budget on the target 256-player workload on a single thread, keep serial authoritative commit and offload pure/frozen transforms first (nav tile rebuilds already parallel, path queries with private scratch, snapshot encoding/compression), and stagger AI/perception cadence (e.g., 5–10 Hz due-batches) rather than rushing into a parallel VM rewrite.
  - If extending `ViewAuthority` for live replaceable pose streams risks destabilizing editor `RNWT` continuity, keep editor `ViewAuthority` strictly for reliable baselines/membership/propsets and carry live 20 Hz actor poses on a dedicated, flat, unreliable/replaceable GNS channel (`RNSP`).

---

## 2. Real Data & Platform

### Real Platform Constraints
1. **Hardware (observed dev host):** Linux x86-64 Ryzen AI 9 HX 370 (12 physical cores / 24 threads, 24 MiB L3 across 2 CCDs), NVMe/btrfs. Local hosting/preview competes with the Vulkan client renderer on the same CPU/L3; dedicated servers run headless (`rollnw-server`, no SDL/Vulkan). Deployment target hardware is not yet fixed — **no core-pinning or CPU-specific affinity**.
2. **Process & kernel boundary:** `nw::kernel::services()` (`ObjectManager`, `EventSystem`, `EffectSystem`, `smalls::Runtime`) are process-global singletons owned by one simulation thread. `smalls::Runtime` allocates a 256 MiB arena.
3. **Observed baseline costs (measured on dev host):**
   - `BM_combat_resolve_and_commit`: **~126 µs** per attack (`issues/nwn1-combat-blocked-subsystems.md:491`).
   - `BM_combat_resolve_attack_cooldown_ticks`: **~6.9 µs** per query.
   - `BM_combat_auto_attack_cycle`: **~122 µs** per full scheduled swing.
   - Synchronous large-area JSON checkpoint: **34–104 ms** (`server-client-plan.md:151,491`) — confirms disk checkpoints can NEVER run synchronously on the simulation thread during live gameplay.
   - Existing hot/cold record sizes: `PropsetHeader` = **24 B** (static_assert), `SessionState` = **8 B**, `ObjectVitalsState` = **16 B**, `ObjectSpatialState` = **80 B**, `ActorActionState` = **~112 B** (`trivially_copyable`).
   - Network transport bounds: GNS max message **64 KiB**, **64 msgs/pump** (needs raising or looping within a time budget for 256 players!), **256 KiB** per-peer queue.

### Tick Rate & Frame Budget
- **Canonical engine tick rate (observed):** `nw::kernel::ticks_per_second = 60` (`16.667 ms` step). Action clip durations, `Effect::duration` expiry, `Const.combat_round_ticks = 360` (6 s), and `preview_session.cpp` all use 60 Hz.
- *Conflict with older architecture doc:* `rollnw-server-live-world-architecture.md` proposed 100 Hz (`10 ms` step, p99 <= `8 ms`), noting 60 Hz audit as an open decision.
- **Proposed budget (pending Open Decision #1):**
  - Default to **60 Hz** (`16.667 ms` logical step); target **p99 tick work <= 12.0 ms** (leaving >= 4.6 ms OS/network headroom) on declared serial workload.
  - At **~126 µs per `resolve_attack`**, a single 12 ms tick budget can execute at most **~95 attack resolutions** if combat took 100% of the tick — which is plenty for NWN1's 6-second round pacing (e.g., 256 actors × 3 attacks / 360 ticks = **~2.1 attacks/tick average**, ~265 µs/tick), **provided** attacks are staggered across ticks rather than all firing on tick 0!
  - **Replication delivery rate:** decoupled **20 Hz** (every 3rd 60 Hz tick, or configurable divider) for replaceable spatial/locomotion snapshots; immediate/end-of-tick flush for reliable gameplay outcomes & membership changes.

### Real Inputs, Volumes, Ranges, and Volatility
- `ASSUMPTION: Target single-instance envelope is up to 256 active players, up to 64 active area instances, and up to 2,048 active NPCs (16–256 actors per area, matching issues/spatial-queries.md & rollnw-server-live-world-architecture.md) — affects initial fixed-capacity pool sizes, dirty-bitset sizing, and GNS pump drain limits.`
- `ASSUMPTION: Most per-tick volume is continuous movement (~50–256 moving actors/tick) and periodic spatial queries (~2 m melee/AoO checks); combat resolutions (~2–10/tick average, bursty up to ~32), ability casts, item transfers, and door toggles are sparser; area lifecycle & character login/checkpoint are cold — affects hot/cold splitting and dirty-tracking.`
- `ASSUMPTION: Per-player input arrives at 20–60 Hz (1–4 small command packets/tick/player, ~32–128 B each; ~256–1024 msgs/tick worst case at 256 players) — affects raising the current 64-msg/pump cap in pump_transport or adding a bounded gameplay-input drain loop.`
- `ASSUMPTION: Representative NPC AI scripts do not exist yet; synthetic AI workloads (idle, patrol, melee combat, AoE caster) must be explicitly labeled synthetic and run at staggered due-intervals (e.g., 5–10 Hz perception/replan, 60 Hz locomotion) — affects Milestone 4 capacity claims.`

| Data Class | Shape & Observed/Target Range | Frequency of Change | Access Pattern & Branch Behavior |
|---|---|---|---|
| **Inbound gameplay commands** | Flat `SimCommand` tagged union (~48 B), bounded ring/staging buffer (<= 2,048/tick) | Every tick (volatile) | Linear read; partitioned by `SimCommandKind` before execution (low branch entropy). |
| **Hot actor locomotion & sweep rows** | Dense per-area SoA/flat arrays: `AreaActorPose` (32 B: `x, y, z, yaw, speed, flags, actor_idx`), `AreaSpatialEntry` (24 B: `x, y, z, ObjectHandle, actor_idx, type_mask`) | Every tick for moving actors; linear insertion-sort reindex | Linear scan for movement & reindex; binary search + tight L1 slice for 2 m queries (predictable branches). |
| **Actor action & route state** | Dense per-area `ActorActionState` (~112 B) + `AreaRouteState` (corner range, `nav_agent`, `pending_door`, flags) | Active/moving actors only (partitioned active-index list) | Indexed linear pass over `active_action_indices`; idle actors untouched. |
| **Combat & timer state** | Dense per-area `CombatScheduleRow` (replaces TLS `AutoAttackState` + heap `new` events) + tick wheel / min-heap `SimTimerQueue` | Event-driven (due ticks only) | Due-list pop + linear dispatch; predictable except per-profile script branches. |
| **Propsets & vitals** | Existing `PropsetPoolManager` chunked arrays (`24 B PropsetHeader` + struct); `ObjectVitalsState` (16 B) | On combat hit, effect apply/expire, equip, script mutation | Indexed via `object_id / 2048`; dirty-scanned only for touched `(area, owner)` handles, **never** full-pool scan of all objects. |
| **Cold authoring / persistence / visuals** | `ObjectVisualState`, `Inventory`, `LocalData`, `AreaTile`, `WorkspaceStore` | Rare (spawn, equip, door toggle, cold checkpoint) | Never touched by the 60 Hz movement/spatial hot loop. |

### Hot / Cold Memory Layout & Legacy Pointer Justification
- **New hot simulation state uses dense indices, NOT pointers:**
  - Every live area is addressed by a dense `AreaSlot` (`uint16_t`, max 256) with generational `AreaInstanceId` (`uint32_t` slot + generation).
  - Every simulated actor inside an area has a dense `AreaActorIndex` (`uint32_t`, dense swap-remove with reverse `ObjectHandle -> (AreaSlot, AreaActorIndex)` table).
  - Hot arrays inside `AreaSimState` are split by access frequency:
    1. `poses` (`AreaActorPose`, 32 B) + `spatial_x` (`AreaSpatialEntry`, 24 B) — touched every tick.
    2. `actions` (`ActorActionState`, ~112 B) + `routes` (`AreaRouteState`, 48 B) — touched for active actors only.
    3. `combat` (`AreaCombatState`, 48 B) — touched when in combat.
    4. `dirty_pose_bits` / `dirty_propset_owners` / `dirty_events` — written on mutation, drained at replication cut.
- **Written justification for legacy pointers/handles on the hot path (AGENTS.md Tier 2 deliverable):**
  - `nw::ObjectManager` (`ObjectBase*`, `Creature*`), `nw::Area` (`Vector<Creature*>`), `nw::EffectSystem` (`Effect*`), and `nw::smalls::Runtime` (`PropsetHeader*` inside `PropsetPoolManager`) expose pointer/handle APIs that cannot be replaced without rewriting the entire core engine and toolset.
  - Policy: simulation tables store `ObjectHandle` (8 B generational handle) and dense indices; legacy pointers are borrowed **strictly on the simulation owner thread within a single stage call**, never stored across ticks, never passed to worker threads, and never retained across a Smalls VM call that could destroy an object.

---

## 3. Transform Pipeline (DAG)

Every simulation tick executes an explicit, deterministic, **batch-first (plural)** DAG on the simulation owner thread. A single-actor / single-area instance is a batch of count 1.

```mermaid
flowchart TD
    S0["0. Advance Clock & Check Run State\n(singleton SimClock)"]
    S1["1. Ingest & Admit Commands\n(transport -> SimCommandBatch)"]
    S2["2. Apply Area & Lifecycle Mutations\n(spawns, despawns, transfers, doors)"]
    S3["3. Prepare Actor Actions\n(nw::gameplay::prepare_actor_actions)"]
    S4["4. Pathfind & Move Actors\n(nw::nav batch paths + move_nav_agents)"]
    S5["5. Reindex Area Spatials\n(dirty-area insertion sort on X)"]
    S6["6. Complete Actions & Abilities\n(complete_actor_actions + nwn1.ability)"]
    S7["7. Process Due Combat, Effects & Timers\n(EventSystem / AutoAttack / Expiry)"]
    S8["8. Dispatch Bounded Smalls Events\n(triggers, heartbeats, AI due-batches + GC budget)"]
    S9["9. Collect Dirty Sets & Publish Views\n(20 Hz replaceable poses + reliable deltas/propsets)"]

    S0 --> S1 --> S2 --> S3 --> S4 --> S5 --> S6 --> S7 --> S8 --> S9
```

### Why This Exact Stage Order?
- **Lifecycle before actions (`S2 -> S3`):** Newly spawned/transferred actors exist and despawned actors are gone before action preparation runs; no mid-stage structural invalidation.
- **Movement before spatial reindex (`S4 -> S5`):** Spatial positions mutate in `S4`; `S5` sorts each dirty area once (`O(n)` on nearly sorted data) so `S6`, `S7`, and `S8` all observe consistent, current-tick positions without stale neighbors.
- **Reindex before completion/combat/abilities (`S5 -> S6 -> S7`):** Pickup reach checks, AoE ability target collection (`affected: array!(object)`), firing-into-melee, Cleave, and future AoO all query the already-sorted `AreaSpatialIndex` with zero mid-query mutation.
- **Dirty collection last (`S9`):** Mutations from `S2` (spawns/doors), `S4` (movement), `S6` (items/abilities), `S7` (HP/effects), and `S8` (scripts) coalesce into **one** per-area dirty set per tick, eliminating redundant encoding/sending.

### Stage-by-Stage Batch Transform Contracts

| Stage | Plural Transform | Input Layout | Output Layout | Owner & Lifetime | Valid Ranges & Out-of-Range / Error Policy |
|---|---|---|---|---|---|
| **0. Clock** *(true singleton: one clock per module instance)* | `advance_sim_clock(SimClock&, uint64_t wall_ns, SimTickPlan&)` | Monotonic `wall_ns`, `paused` flag, `max_catchup_ticks` (default 4) | `SimTickPlan { uint64_t first_tick; uint32_t tick_count; uint32_t dropped_overrun_ticks; bool paused; }` | Simulation owner; value output for current pump | Negative/reversed `wall_ns` -> clamp delta to 0 and log diagnostic. While `paused`: `tick_count = 0`, never accumulates elapsed wall time. Sustained overrun (> `max_catchup_ticks`) -> clamp `tick_count = max_catchup_ticks`, increment `overrun_ticks` counter, never discard logical ticks silently (report lateness). |
| **1. Input Ingestion** | `admit_sim_commands(const World&, const SimSessionBindings&, std::span<const RawSimCommand>, std::span<SimCommand>, std::span<SimCommandReceipt>)` | Bounded decoded wire/local rows (`<= 2048`/tick): `{ session_idx, grant_gen, seq, actor_handle, kind, payload }` | Accepted flat `SimCommand` rows partitioned by `(area_slot, kind)` + parallel `SimCommandReceipt` (`ok`, `paused`, `forbidden`, `stale_grant`, `invalid_input`, `capacity`, `duplicate`) | Transport hands owned buffer; simulation owns admitted batch for this tick only | Reject non-finite coordinates, unknown `kind`, `session_idx >= sessions.size()`, `grant_gen` mismatch, actor not controlled by session, commands while paused (`Status::paused`), or queue overflow (`Status::capacity`). Never mutate world state on reject. |
| **2. Lifecycle Boundary** | `apply_area_lifecycle(SimWorld&, std::span<const AreaLifecycleOp>, std::span<Status>)` | Spawn, despawn, local area-to-area transfer, door state toggle ops | Mutated `AreaMembership`, `AreaSimState` dense actor tables, nav agent register/release, dirty `AreaMembershipCut` & door obstacle flags | Coordinator owner; runs exclusively at tick boundary | Validate destination area/capacity/walkability (`validate_nav_positions`) **before** detaching from source. Reject occupied area retirement. Invalid/stale handle -> reject row, leave source untouched. |
| **3. Action Prepare** | `prepare_area_actions(AreaSimState&, std::span<const SimCommand>, AreaActionScratch&)` | Partitioned actor commands (`move_to`, `pickup`, `equip`, `unequip`, `drop`, `cancel`, `move_inventory`, `attack`, `use_ability`, `interact_door`) | Updated `ActorActionState` rows + `ActionMovement` requests + immediate admission results | Area owner; scratch reused per tick (no per-tick heap alloc) | Reuses `nw::gameplay::submit_actor_actions` & `prepare_actor_actions`. Out-of-range `actor_index`, invalid slot (`<0` or `>=18`), non-finite destination, or unknown target -> `ActionStatus::invalid_input` / `rejected`, existing valid action preserved on malformed submit. |
| **4. Movement & Nav** | `step_area_navigation(AreaSimState&, std::span<const ActionMovement>, std::span<const DirectMoveInput>, float dt, std::span<ActionMovementStatus>)` | Per-actor path requests, direct movement axes (clamped `|axis| <= 1.0`), active routes, door obstacle rebuild queue | Updated `AreaActorPose` + synced `ObjectSpatialState` (`position`, `orientation`, `velocity`), `ActionMovementStatus` (`moving`/`arrived`/`failed`), `dirty_pose_bits` set | Area owner owns `NavWorldState` (per active radius class) & `NavRouteArena` | Non-finite axis/target -> reject/stop actor. Path request budget per area per tick (e.g. `max_paths_per_area_tick = 32`, overflow deferred FIFO to next tick with explicit metric, never unbounded stall). `NavStatus::output_full` / `blocked` / `off_mesh` -> stop route cleanly, report `ActionMovementStatus::failed`. Door state change rebuilds affected tiles via existing parallel payload builder + serial publish, then calls `invalidate_nav_routes`. |
| **5. Spatial Reindex** | `reindex_area_spatials(std::span<AreaSimState*>)` | Dirty areas (`spatial_dirty == true`) whose actors moved, spawned, or despawned in `S2`/`S4` | Sorted `AreaSpatialEntry` array ordered deterministically by `(x, handle.to_ull())` | Area owner; derived state, never serialized | Rebuilds cleanly on area load/restore. Insertion sort for incremental churn; `std::sort` fallback if churn > 25% of population. Queries (`query_area_radius`, `query_area_cone`) are read-only, use `find_spatial()` (never `get_or_create_spatial()`), reject `radius < 0` or non-finite origin -> empty result + `Status::invalid_input`. |
| **6. Actions & Abilities** | `complete_area_actions(AreaSimState&, std::span<const ActionMovementStatus>, std::span<ActorActionResult>, SimEventBuffer&)` | `ActorActionState`, `NavWorldState`, `AreaSpatialIndex`, movement statuses | Committed item transfers/equips (`complete_actor_actions`), resolved abilities (`nwn1.ability.resolve_use` -> `EffectSystem::apply_to` + slot consumption), emitted gameplay events | Area owner; profile handlers are pure data-in/data-out (`AbilityUse -> AbilityUseResult`) | Interrupted/moved-out-of-range/dead caster -> cancel cleanly before slot spend. Script gas exhaustion or profile error -> `ActionStatus::profile_failed`, no partial effect commit. |
| **7. Combat, Effects & Timers** | `step_sim_combat_and_effects(SimWorld&, uint64_t tick, SimEventBuffer&)` | Due rows from indexed `AreaCombatTable` + `EventSystem` (`apply_effect`, `remove_effect`, recurring DoT ticks, initiative-ordered attacks) | Damage applied via `commit_attack`, effects applied/removed via `EffectSystem`, next cooldown scheduled, `dirty_propset_owners` / `dirty_vitals` marked | Simulation owner (area-indexed tables, replacing TLS `auto_attack_states` & `prng`) | Dead/despawned/out-of-area target -> auto-stop combat sequence explicitly (no attacking corpses). Deterministic per-area/instance PRNG (`uint64_t` seed + stream state) replaces `thread_local std::mt19937`. |
| **8. Smalls Script & AI Dispatch** | `dispatch_sim_scripts(SimWorld&, uint64_t tick, uint64_t tick_gas_budget, SimEventBuffer&)` | Trigger enter/exit, area/creature staggered heartbeats, due AI decision indices, script-scheduled callbacks | Script-issued flat requests (move, attack, cast, effect, local var) queued for current/next boundary; bounded incremental GC step | Global `smalls::Runtime` (owner thread only) | Per-call `gas_limit` (default `100,000`) AND per-tick total gas budget (configurable; overflow defers remaining non-critical AI/heartbeats to next tick and increments `script_budget_deferred` counter). Failed script logs & isolates to that invocation; never corrupts VM stack or aborts server tick. |
| **9. Dirty Publication & Replication** | `publish_sim_views(SimWorld&, ViewAuthority&, Transport&, uint64_t tick, uint64_t now_ms)` | Coalesced `dirty_pose_bits`, `dirty_membership_cuts`, `dirty_vitals`, `PropsetPoolManager` `dirty_bits`, `SimEventBuffer` | **Lane A (20 Hz replaceable, unreliable/latest-only):** per-peer AOI-filtered `SimPoseFrame` (compact actor pos/yaw/locomotion/action-phase + vitals delta). **Lane B (reliable, immediate):** `AreaMembershipDelta`, door/tile deltas, inventory/equipment deltas, propset baselines/deltas (`RNPB`), combat/ability event log rows. | Simulation owner captures frozen dirty batches; `Transport` owns wire buffers & per-peer pacing | Enforce per-peer byte/queue budgets (`<= 64 KiB`/msg, `<= 256 KiB` peer queue). Slow peer on Lane A -> drop stale pose frame and send latest on next 20 Hz tick (zero buildup). Slow peer on Lane B -> bounded queue, emit resync or disconnect on lease expiry (reusing existing `ViewSubscriptions` policy). Clear `PropsetHeader::dirty_bits` only for published fields after capture. |

### Key Flat-Struct Protocol Sketches (Wire & Internal)

```cpp
// Compact 32-byte hot pose row (2 rows per 64B cache line)
struct AreaActorPose {
    glm::vec3 position{0.0f};    // 12 B
    float yaw = 0.0f;            //  4 B (radians)
    float speed = 0.0f;          //  4 B (m/s, for client locomotion blending)
    uint32_t actor_index = 0;    //  4 B (dense index in AreaSimState)
    uint16_t locomotion = 0;     //  2 B (idle/walk/run/strafe/turn/combat/cast)
    uint16_t flags = 0;          //  2 B (dirty, moving, dead, grounded, etc.)
    uint32_t _pad = 0;           //  4 B
};
static_assert(sizeof(AreaActorPose) == 32);

// Compact 24-byte spatial sweep entry (sorted by (x, object.to_ull()))
struct AreaSpatialEntry {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint32_t actor_index = UINT32_MAX; // UINT32_MAX for non-actor static objects
    ObjectHandle object{};             // 8 B (id + version + type)
};
static_assert(sizeof(AreaSpatialEntry) == 24);

// Bounded gameplay command (Client -> Server, RNSC v1)
enum class SimCommandKind : uint8_t {
    none = 0,
    move_axis,      // held direct movement + camera yaw (coalescible)
    move_to,        // click-to-move destination
    cancel_action,
    pickup_item,
    drop_item,
    equip_item,
    unequip_item,
    move_inventory,
    attack_target,
    stop_attack,
    use_ability,    // { domain, ability, source, tier, modifier, target, point }
    interact_door,  // { door_handle or dense door_index }
    interact_placeable,
};

struct SimCommand {
    uint64_t sequence = 0;
    uint32_t session_index = UINT32_MAX;
    uint32_t area_slot = UINT32_MAX;
    ObjectHandle actor{};
    ObjectHandle target{};
    glm::vec3 point{0.0f};        // destination, direct axis (x,y,yaw), or AoE origin
    int32_t param0 = -1;          // slot / domain / door_index
    int32_t param1 = -1;          // ability / inventory cell packed
    int32_t param2 = -1;          // source / tier / modifier packed
    SimCommandKind kind = SimCommandKind::none;
    uint8_t flags = 0;
};
```

---

## 4. Simplification Pass

Walking the 8 simplification questions against every sub-problem in the pipeline:

1. **Can we NOT do this at all?**
   - **Eliminated:** Per-tick SQLite/JSON persistence during live play (live state is in-memory; checkpoints are cold/scheduled).
   - **Eliminated:** Multi-threaded mutable area execution and per-area `Runtime` cloning (`256 MiB` each!) before serial measurement proves it is needed.
   - **Eliminated:** `DetourCrowd` agent-to-agent steering and dynamic RVO avoidance in v1 (no measured multi-agent collision requirement yet).
   - **Eliminated:** Custom third object/actor registry — reuse `ObjectManager` handles, `AreaMembership`, `ObjectComponentSystem`, and `PropsetPoolManager`.
   - **Eliminated:** Separate client-side `preview_session.cpp` gameplay logic — once Milestone 2 lands, local preview runs the **exact same** `lib/nw/server` simulation loop (either in-process headless or child loopback server).
   - **Eliminated:** Full-pool propset scanning every tick — track a bounded `dirty_propset_owners` vector when mutations occur and inspect `PropsetHeader::dirty_bits` only for touched owners.

2. **Can we do this ONLY ONCE (precompute, cache, amortize)?**
   - Navmesh tile builds (`NavAreaBuildSource` + `NavTileTriangleRanges`) are built once per area geometry revision and reused across radius classes; door toggles rebuild only the 1–2 overlapping 10 m tiles.
   - `CombatPolicyCache` resolved `CompiledFunction*` pointers and `AttackDataOffsetCache` field offsets are resolved once per `service_generation` (already implemented in `combat_scheduler.cpp`).
   - Actor animation clip timings (`pickup_ticks`, `hand_timings`) are resolved once on actor spawn/appearance change, never per tick.

3. **Can we do this FEWER TIMES?**
   - **Replication at 20 Hz** instead of 60 Hz (3× reduction in encode/packet/bandwidth work for replaceable poses; client interpolates).
   - **Spatial reindex once per dirty area per tick** (not per `set_position()` call), skipping stationary areas entirely.
   - **Staggered AI / perception / heartbeat cadence:** AI perception and replanning run on explicit due-intervals (e.g., 5–10 Hz, staggered by `actor_index % stride`) instead of 60 Hz, while locomotion and combat timers still run at 60 Hz.
   - **Pathfinding rate limit:** cap `find_nav_paths` to `<= 32` requests per area per tick; excess repath requests wait 1 tick in a bounded FIFO instead of spiking p99 latency during a mass aggro burst.
   - **Area-level combat stagger:** when spawning/engaging a group, jitter initial cooldown or respect initiative ticks so 64 NPCs don't all hit the 126 µs `resolve_attack` path on the exact same tick.

4. **Can we APPROXIMATE so nobody notices?**
   - **Spatial query:** 1D sorted-X sweep + squared-distance check + Z reject (no 3D BVH/octree needed for effectively single-level NWN areas).
   - **Replaceable pose wire encoding:** quantize yaw to `int16_t` (0.0001 rad precision) and speed to `uint16_t` if bandwidth measurements warrant it; start with exact `float` (28–32 B/actor) and quantize only if measured bytes exceed budget.
   - **No simulation-rule approximation:** combat rolls, saves, DCs, and ability outcomes use the real Smalls profile rules unmodified.

5. **Can we use a SMALL LOOKUP TABLE?**
   - Dense `AreaSlot` (`uint16_t`) -> `AreaSimState*` table (max 256 areas = 2 KiB).
   - Dense `SessionIndex` (`uint32_t`, max 1024) -> `ControlledActorBinding { ObjectHandle actor; uint16_t area_slot; uint32_t actor_index; }` (16 KiB).
   - `PropsetHeader::dirty_bits` (`uint64_t` bitmask already built into every 24 B propset header) maps directly to replicated propset fields without hash lookups.

6. **Can we use a LARGE LOOKUP TABLE?**
   - Existing `PropsetPoolManager` chunked arrays (`2048` entries/chunk indexed by `object_id / 2048`) and `ObjectArray` chunk vectors already provide `O(1)` lookup by `ObjectID`.

7. **Can we use a SMALL BUFFER / FIFO to decouple producer from consumer?**
   - Inbound gameplay commands: bounded per-peer command ring (`<= 16` pending commands/peer) drained into a contiguous `SimCommand` tick batch (`<= 2048`/tick), decoupling GNS poll bursts from fixed-step ticks.
   - Coalescing direct-movement input: latest `move_axis` per session overwrites prior unread `move_axis` before the tick runs (zero stale movement backlog).
   - Pathfinding FIFO per area: decouples path-request bursts from Detour query time.
   - Cold checkpoints & group handoffs: explicit bounded async/off-tick queue so 34–104 ms disk serialization never stalls a 16.67 ms simulation tick.

8. **Can we CONSTRAIN THE PROBLEM FURTHER so a simpler machine suffices?**
   - **Single mutation owner per process** (deterministic serial tick order) until the Milestone 4 serial workload benchmark proves a bottleneck.
   - **Explicit RunMode separation:** a `rollnw-server` process operates in one explicit mode per world (`edit_workspace`, `live_game`, `preview_game`) so live simulation never drags along authoring undo/SQLite journals (`workspace.commit_sequence()`), and editing never ticks gameplay.
   - **One active action per actor** (existing `ActorActionState` replacement semantics) — no speculative multi-action queue until gameplay requires tactical queueing.

---

## 5. Staged Milestones & Verification

Every milestone is an independently reviewable, headless-testable slice. **No performance claim is made until measured** — all throughput/latency expectations below are explicitly labeled `HYPOTHESIS (unverified)` until verified by the corresponding benchmark target.

### Milestone 0 — Deterministic Simulation Core & Clock Shell (`lib/nw/server` + `lib/nw/rules`)
- **Work:**
  - Introduce `SimClock` (60 Hz default, pause/resume, bounded catchup, overrun counters) and `SimWorld` / `AreaSimState` containers (dense `AreaSlot`, `AreaInstanceId`, `AreaActorPose`, `AreaRouteState`, `SessionControlBinding`).
  - Move `AutoAttackState` out of `thread_local std::vector` (`combat_scheduler.cpp:253`) into an explicit service/world-owned indexed table, and replace per-swing `new AutoAttackEvent` heap allocations with pooled/typed event storage.
  - Add deterministic seedable PRNG (`SimRng` / `nw::seed_dice_rng(uint64_t)` or instance-owned PRNG passed to `roll_dice`) to eliminate non-deterministic `random_device` TLS RNG during simulation and replay.
  - Decouple `RunMode` (`edit_workspace` vs `live_game` / `preview_game`) in `tools/server/main.cpp` and `transport_gns.cpp` so live simulation can run without `WorkspaceStore` sequence coupling.
- **Done criteria:**
  - Headless unit tests pass: fixed-step clock advance/pause/resume/catchup bounds; identical canonical state hash across two runs with the same seed and input log; existing combat & workspace test suites (`rollnw_test`, `rollnw_workspace_transport_test`) remain 100% green.
- **Falsification evidence:** Non-deterministic state hash between identical seeded runs, or any regression in `BM_combat_auto_attack_cycle` (> 6% PR threshold).

### Milestone 1 — Per-Area Spatial Index & Multi-Actor Movement/Navigation (`lib/nw/gameplay` + `lib/nw/nav`)
- **Work:**
  - Implement Phase 0 (linear-scan oracle + `benchmarks/spatial.cpp`) and Phase 1 (per-area sorted-X `AreaSpatialEntry` sweep-and-prune with dirty-area per-tick reindex) from [issues/spatial-queries.md](spatial-queries.md), driven from `AreaMembership` + `set_position()` choke points and read-only `find_spatial()`.
  - Generalize `tools/client/preview_session.cpp`'s single-actor movement/door/route loop into batch-first `step_area_navigation` operating on `AreaSimState` (N actors per area, bounded per-tick path budget, door toggle tile rebuilds + `invalidate_nav_routes`).
  - Expose read-only spatial neighbor queries to Smalls (`core.area.creatures_within` / `objects_within`) so combat rules (firing-into-melee, Cleave) and abilities can consume them.
- **Done criteria:**
  - Differential oracle tests (`tests/spatial_queries.cpp`) pass across `sparse`/`normal`/`crowded`/`stress` × `uniform`/`clustered`/`collinear` + churn stress + adversarial NaN/zero-radius cases.
  - Multi-actor headless movement test: 64 actors pathfinding, walking, opening/crossing doors, and repathing on door toggle in one area with zero off-mesh escapes or invalid handles.
  - `benchmarks/spatial.cpp` registered and baseline numbers recorded.
- **Falsification evidence:** `normal`/`clustered` radius query exceeds `resolve_attack` (~126 µs), or `collinear` / `crowded` exceeds tick budget — which directly authorizes Phase 3 (tile grid fallback behind the same API).

### Milestone 2 — Gameplay Input Protocol, Live Replication Lane & Action/Ability Completion
- **Work:**
  - Add bounded gameplay command wire codec (`RNSC v1`, `SimCommand`) and server admission (`admit_sim_commands`) with per-session actor control grants, input coalescing for `move_axis`, and raised/looped GNS pump drain budget for gameplay mode.
  - Wire `ActionKind::use_ability` and `ActionKind::attack` into `lib/nw/gameplay/actions.hpp/.cpp` and bridge to existing `lib/nw/smalls/scripts/nwn1/ability.smalls` (`make_spell_use` / `resolve_use`) + `AreaSpatialIndex` for AoE target collection.
  - Implement live dirty-set collection (`publish_sim_views`):
    - **Lane A (20 Hz replaceable):** flat AOI-filtered `SimPoseFrame` (`RNSP v1`) carrying changed actor poses, locomotion, action phase, and vitals (unreliable/latest-wins over GNS `k_nSteamNetworkingSend_UnreliableNoNagle`, zero head-of-line blocking).
    - **Lane B (reliable):** reuse `AreaMembershipDelta`, `AreaTileDelta`, `InventoryPageSnapshot`, and `PropsetBaseline`/`PropsetDelta` driven by `PropsetHeader::dirty_bits` + explicit gameplay event notifications (damage/combat log/VFX).
  - Add end-to-end headless loopback test: 2 clients connect to `rollnw-server --mode live`, move, pick up/equip items, open a door, attack an NPC, cast a stub single-target & AoE ability, and observe matching authoritative state.
- **Done criteria:**
  - Two-peer loopback gameplay test passes deterministically; slow-consumer test proves Lane A drops stale pose frames without stalling other peers and Lane B enforces bounded queues/resync; unauthorized/stale/forged/paused commands reject without mutating state.
  - Client preview mode (`tools/client/preview_session.cpp`) can be backed by this same server simulation path (deprecating duplicated gameplay logic).
- **Falsification evidence:** Lane A bandwidth/encode time saturates 256 KiB/peer queue under 64 moving actors at 20 Hz, or `PropsetHeader::dirty_bits` misses mutations made through native/script paths (requiring audit of `mark_field_mutation`).

### Milestone 3 — Bounded Script/Event Dispatch, Triggers & Recurring Effects
- **Work:**
  - Add area/object trigger polygon enter/exit detection (using `ObjectGeometryState::points` + `AreaSpatialIndex` broadphase), staggered creature/area heartbeats (`on_heartbeat`, `on_enter`, `on_exit`), and repeating effect ticks (unblocking Wounding/Poison/Disease from [nwn1-combat-blocked-subsystems.md](../nwn1-combat-blocked-subsystems.md)).
  - Enforce per-call and per-tick Smalls `gas_limit` budgets + scheduled incremental GC step at end of tick (`S8`), recording GC pause histograms.
  - Scope tag/object queries cleanly for multi-instance areas (`AreaInstanceId` vs template `Resref`).
- **Done criteria:**
  - Runaway infinite-loop script terminates at `gas_limit` without crashing or starving other actors; trigger enter/exit fires once per crossing; multi-instance area test proves two instances of the same area template have completely isolated actors, doors, triggers, and local tag lookups.
- **Falsification evidence:** Smalls GC pauses exceed 2 ms p99 under sustained 10-minute churn, or script dispatch overhead dominates tick time over actual rule logic.

### Milestone 4 — Serial Performance & Capacity Gate (`benchmarks/server_simulation.cpp`)
- **Work:**
  - Build headless deterministic workload driver exercising the real pipeline (`S0..S9` + real NWN1 Smalls combat/ability/effect rules + Detour navigation + sorted-X spatial index + GNS loopback replication) across declared ramps from [rollnw-server-live-world-architecture.md](../rollnw-server-live-world-architecture.md):
    - Players: `1`, `8` (co-op), `64`, `128`, `256`
    - Areas: `1`, `8`, `32`, `64` (spread vs crowded hotspot)
    - NPCs: `0`, `256`, `1024`, `2048` (synthetic idle / patrol / melee combat / mixed)
  - Measure per-stage wall time (p50/p95/p99/max), tick lateness/backlog, Smalls VM & GC time, nav path/move time, spatial reindex/query time, replication encode/bytes, and resident RSS over a 10-minute sustained run.
- **Done criteria:**
  - Recorded baseline report with full environment metadata (`HEAD`, compiler, CPU, RAM, seed, synthetic workload parameters) — **completed in [server-simulation-baselines.md](../server-simulation-baselines.md)**.
  - Clear go/no-go decision on whether serial execution meets the declared target envelope (`p99 <= 12 ms` at 60 Hz, or chosen cadence) or which exact measured stage justifies targeted optimization / [server-parallel-area-feasibility.md](../server-parallel-area-feasibility.md) — **GO: all 10 scenarios pass `p99 <= 12 ms` (`p256_a64_n2048_mixed` = `0.652 ms` p99; `p256_a1_n256_hotspot` = `9.791 ms` p99 dominated 95.7% by `S9` replication); parallel mutable areas not justified**.
- **HYPOTHESIS (verified 2026-12-01 in [server-simulation-baselines.md](../server-simulation-baselines.md)):** Serial 60 Hz execution with staggered AI/heartbeats, capped 32 pathfinds/area/tick, and 20 Hz AOI-filtered pose replication fits 64–256 players in spread areas well within 12 ms p99 (`0.123–0.652 ms` measured), and a 256-player single-area hotspot exposes `S9` replication fanout (`9.372 ms` p99, `141.78 KiB/s/peer`) as the exact first real bottleneck.

---

## 6. Resolved Decisions (2026-11-30)

All six architecture and policy decisions are approved for implementation:

1. **Simulation Tick Rate — 60 Hz canonical:**
   - Keep `nw::kernel::ticks_per_second = 60` (`16.667 ms` logical step, target `p99 <= 12 ms` on declared serial workload). Revisit 100 Hz only if measured gameplay feel requires migrating all tick units.
2. **Live Pose Replication — Dedicated Unreliable Channel (`RNSP v1`) + Reliable `ViewAuthority`:**
   - Add a dedicated, flat, 20 Hz **unreliable/latest-wins** AOI-filtered GNS lane (`RNSP v1`) for replaceable actor poses, locomotion, action phase, and vitals. Reuse `ViewAuthority` (`RNWT` / `RNPS` / `RNPB`) for reliable area snapshots, membership, inventory, and propset baselines/deltas.
3. **Missing `PERSPACE` Radius Policy (`issues/nav-missing-perspace-policy.md`):**
   - Allow an explicit **profile-declared fallback radius** (with explicit out-of-range clamp/reject when invalid or undeclared) so NWN1 appearances lacking finite `PERSPACE` (14,262 of 15,100 rows) do not silently fail live spawns.
4. **Toolset `F9` Preview Integration — In-Process `SimWorld` First:**
   - Unify `ToolsetPreviewSession` by calling `SimWorld` in-process first (zero startup latency for single-player preview), while keeping the `--mode preview` loopback seam clean for co-op preview later.
5. **Combat Scheduling Scope — Real-Time-With-Pause First:**
   - Ship real-time-with-pause first while preserving the `pacing_ticks = 0` profile seam; defer turn-based scheduling state until a consumer exists.
6. **GNS Transport Limits for Live Mode:**
   - Keep `<= 8` sessions for `edit_workspace` mode, raise `live_game` configurable session capacity up to `256` (within existing `world_session_limit = 1024`), and replace the fixed `64` messages/pump cap with a bounded per-tick drain loop for gameplay mode.

---

## 7. Tier 2 Self-Check Summary

- [x] Framing, real data (inspected actual headers/implementations & measured baselines), and cost model stated; every unobserved volume/distribution explicitly labeled `ASSUMPTION: ... — affects ...`.
- [x] Common case (60 Hz movement/spatial + staggered combat/AI + 20 Hz pose stream) is straight-line; rare/cold paths (spawns, portals, checkpoints, errors, resyncs) sit outside hot loops.
- [x] Simplification pass executed across all 8 questions; removed/deferred work explicitly listed.
- [x] No speculative generality: no parallel VM, no `DetourCrowd`, no turn-based scheduler, no multi-action FIFO, no custom RPC/ECS framework.
- [x] Explicit out-of-range/error policies defined at every pipeline boundary (`S0..S9`).
- [x] All transforms are plural/batch (`SimClock` explicitly documented as a true singleton).
- [x] Legacy pointer/handle borrows carry written justification; new hot simulation state uses dense indices.
- [x] Zero unmeasured performance claims; existing benchmarks cited accurately, unverified expectations labeled `HYPOTHESIS (unverified)` with Milestone 4 measurement gate.
- [x] Existing open issues referenced (`spatial-queries.md`, `server-ability-use-pipeline.md`, `nwn1-combat-blocked-subsystems.md`, `server-parallel-area-feasibility.md`, `nav-missing-perspace-policy.md`, `server-performance-baselines.md`); no inline TODOs.
