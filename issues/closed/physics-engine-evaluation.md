# Physics engine evaluation: Jolt Physics vs. Box3D

> **Closed 2026-12-16.** Both candidates passed 70 parity tests. The project selected Jolt and removed the Box3D spike. Camera hull behavior remains separate. See the [camera follow-up](../camera-collision-and-physics-hulls.md).

## Original record

## Framing

`rollnw` needs a 3D physics/collision foundation that serves both:

1. **NWN compatibility today:** watertight camera-vs-building structural hulls, 3D line-of-sight and picking queries, dynamic door/placeable obstacle toggling, and trigger/sensor volumes across headless `nw-server` and desktop `rollnw-client`.
2. **Modern next-gen 3D worlds:** 3D character locomotion (slopes, stairs, jumping, moving platforms), dynamic rigid bodies, joints/ragdolls, projectiles, and freeform 3D environments beyond NWN tile walkmeshes.

Both server and client operate strictly in **right-handed Z-up** world coordinates (meters). Regardless of backend, all physics access belongs behind a flat, backend-neutral batch module (`lib/nw/physics`, mirroring how `lib/nw/nav` hides Recast/Detour behind `NavWorldState` and `std::span` batch transforms).

## Real data & test platform

- **Hardware / Toolchain:** AMD Ryzen AI 9 HX 370 (24 threads, x86_64 AVX2), Linux, GCC 16.2.1, CMake + Ninja, Release (`-O3 -DNDEBUG`).
- **Engines tested:**
  - **Jolt Physics** `v5.7.0` (`6c9f691`, MIT, C++17+, `mMaxTrianglesPerLeaf = 4`, `FavorRuntimePerformance`, `GetNarrowPhaseQueryNoLock()`, `OptimizeBroadPhase()` after batch body mutations).
  - **Box3D** `v0.1.0` (`c49bcc6`, MIT, C17, `weldVertices = true`, `identifyEdges = true`, default 4 substeps).
- **Real NWN geometry fixtures exported via `nw::nav`:**
  - `dockerdemo_4x4`: `tests/test_data/user/modules/DockerDemo.mod` area `start` (4×4 tiles, 40 m × 40 m): `272` tile WOK triangles, `304` extruded 6 m structural wall triangles along walkable/non-walkable edges, `1` obstacle body, `84` walkable samples.
  - `city_16x16`: 16×16 tiles (160 m × 160 m) assembled from real `tcm02_*`/`tno01_*` WOKs and `pwk`s in `nwn_base.key`: `19,576` tile WOK triangles, `23,120` extruded 6 m structural wall triangles, `256` individual placeable PWK bodies, `12,398` walkable samples.
- **Workloads (identical RNG-seeded inputs, Z-up gravity `{0, 0, -9.81}`):**
  1. Static world build + RSS delta + toggling 32 static obstacle bodies (simulating door open/close).
  2. 10,000 ray casts (5,000 horizontal 15 m LOS + 5,000 elevated picking rays) against `world_static | camera_structural | obstacle`.
  3. 10,000 swept-sphere casts (`radius = 0.30 m`, 8 m camera boom at 35° elevation) filtered to `camera_structural` only.
  4. 32 character capsules (`r = 0.35 m`, `h = 1.8 m`) moving across real NWN WOK + obstacles for 100 ticks @ 60 Hz (`CharacterVirtual::ExtendedUpdate` vs. `b3World_CollideMover`/`b3World_CastMover`/`b3SolvePlanes`).
  5. 256 dynamic rigid bodies (boxes/spheres/capsules) dropped onto the real NWN mesh for 300 ticks @ 60 Hz.
  6. 1,024-box dense 16-layer pile in a 10 m × 10 m pit (both with sleep enabled for 300 ticks and sleep disabled for 200 ticks, ~1,475 active contacts).

## Measured results

### 1. Build cost & footprint (clean Release static library)

| Metric | Jolt Physics `v5.7.0` | Box3D `v0.1.0` |
| :--- | :---: | :---: |
| Source files / LOC | 546 files / 116,341 LOC | 107 files / 74,281 LOC |
| Clean Release build (24 threads) | 8.81 s (137 steps) | 3.63 s (57 steps) |
| Static archive size | 4.2 MB (`libJolt.a`) | 2.1 MB (`libbox3d.a`) |
| GCC 16.2.1 warnings | 0 | 0 |

### 2. Runtime performance & parity

| Workload | Jolt Physics `v5.7.0` | Box3D `v0.1.0` | Notes |
| :--- | :---: | :---: | :--- |
| `dockerdemo_4x4` world build / RSS | 0.49 ms / +0.9 MB | 0.46 ms / +1.3 MB | Both sub-millisecond |
| `city_16x16` world build / RSS | 12.2–13.9 ms / +7.5 MB | 13.5–14.7 ms / +7.8 MB | Virtually identical |
| `city_16x16` toggle 32 obstacles | 0.025 ms | 0.021 ms | Jolt requires `OptimizeBroadPhase()` (or `Update()`) after static add/remove; omitting it degraded queries 4× (5.9 ms → 25.4 ms) |
| `dockerdemo_4x4` 10k rays | 5.40 ms (540 ns/ray; single-hit fast path 283 ns/ray) | 8.39 ms (839 ns/ray) | Exact hit parity: 9,415 hits, mean frac 0.4236 |
| `city_16x16` 10k rays | 5.90–6.81 ms (590–681 ns/ray; fast path 550 ns/ray) | 6.40–6.49 ms (640–649 ns/ray) | Exact hit parity: 9,879 hits, mean frac 0.3449 |
| `dockerdemo_4x4` 10k swept spheres (`r=0.30m`) | 3.29 ms (329 ns/cast) | 8.74 ms (874 ns/cast) | Jolt 2.7× faster |
| `city_16x16` 10k swept spheres (`r=0.30m`) | 6.55 ms (655 ns/cast) | 8.49–8.52 ms (850 ns/cast) | Jolt 1.3× faster; 8,231 vs 8,222 hits (~0.1% initial-overlap edge diff) |
| `city_16x16` 32 chars × 100 ticks | 15.80 ms (4.9 µs/char/tick) | 11.72 ms (3.7 µs/char/tick) | Both 32/32 valid; Jolt includes built-in stair-stepping & floor-sticking |
| `city_16x16` 256 dyn bodies × 300 ticks (1t / 4t) | 0.250 ms / 0.180 ms | 0.136 ms / 0.145 ms | Box3D 1.8× faster single-threaded |
| 1,024-box pile × 300 ticks (sleep ON, 1t / 4t / 8t) | 1.140 / 0.677 / 0.604 ms (0/1024 slept) | 0.116 / 0.163 / 0.131 ms (1024/1024 slept) | Box3D Soft Step settled the entire 16-layer stack cleanly (`z_min = 0.35 m`) |
| 1,024-box pile × 200 ticks (sleep OFF, 1,475 contacts, 1t / 4t / 8t) | 1.028 / 0.555 / 0.491 ms | 0.234 / 0.234 / 0.227 ms | Box3D 1t beat Jolt 8t by 2.1× on dense box stacking (wide-8 AVX2 Soft Step) |

## Feature & architecture comparison

| Dimension | Jolt Physics `v5.7.0` | Box3D `v0.1.0` |
| :--- | :--- | :--- |
| Maturity | Production AAA (`v5.7.0`, Horizon Forbidden West, Godot 4.4+ default); stable API | Alpha (`v0.1.0`, June 2026); API churn and pre-1.0 edge cases expected |
| Character movement | Built-in `CharacterVirtual` (stairs, slopes, floor-sticking, moving platforms, inner sensor body, char-vs-char) | Lower-level geometric capsule mover (`CollideMover`/`CastMover`/`SolvePlanes`); application builds stair/grounding/slope policy |
| Next-gen subsystems | Built-in `Ragdoll`, `SoftBody` (cloth/deformables), `VehicleConstraint`, `SaveState`/`RestoreState` (rollback/prediction) | Rigid bodies, 12 joint types, sensors, recording/replay; no soft bodies, no built-in ragdoll helper, no rollback state restore |
| Multi-area server worlds | Unlimited independent `PhysicsSystem` instances; lock-free concurrent read queries (`BodyLockInterface`) | Compile-time `B3_MAX_WORLDS` table (default `128`, `#ifndef` overridable); read-only queries thread-safe outside `Step`, plus `*_Static` queries |
| Z-up ergonomics | Axis-agnostic except `CapsuleShape`/`CylinderShape`/`HeightFieldShape` (~10-line static 90° X rotation wrapper inside `nw::physics`) | 100% axis-agnostic (`b3Capsule` takes arbitrary `center1`/`center2`, gravity is any `b3Vec3`) |
| Determinism & large worlds | Optional `DOUBLE_PRECISION` + `CROSS_PLATFORM_DETERMINISTIC` | Optional `BOX3D_DOUBLE_PRECISION`; deterministic single- and multi-threaded by default (`-ffp-contract=off`) |
| CMake / ABI integration | C++17+; consumer TUs must match `JPH_*` preprocessor defines (contained inside `lib/nw/physics/*.cpp`) | Pure C17; zero C++ ABI/RTTI/exception flag friction |

## Assessment & recommendation

**Performance is not a bottleneck for either engine.** On a full 16×16 NWN city area (`42,696+` triangles + `256` obstacle bodies), both engines build the world in ~13 ms (~7.5 MB RSS), run single camera swept-spheres in **0.65–0.85 µs**, run raycasts in **0.55–0.65 µs**, and step 256 dynamic bodies in **< 0.25 ms/tick**.

- **Jolt Physics `v5.7.0` wins on production readiness and next-gen completeness:** slightly faster spatial queries on NWN meshes (1.3–2.7× faster swept spheres), built-in `CharacterVirtual`, ragdolls, soft bodies, vehicles, state save/restore for networked prediction/rollback, unlimited per-area worlds, and zero alpha API-churn risk.
- **Box3D `v0.1.0` wins on simplicity, build speed, C17 DOD ergonomics, and dense rigid-body stacking throughput** (2.4× faster clean build, 2× smaller `.a`, 2.1× faster dense 1,024-box stacking even single-threaded vs. Jolt 8-threaded, native Z-up capsules). Its primary risk is pre-1.0 alpha maturity and missing higher-level subsystems (`CharacterVirtual` equivalent, soft bodies, rollback state save/restore).

**Recommended path:**

1. Design `lib/nw/physics` behind a **flat, Z-up, backend-neutral batch contract** (same boundary discipline as `lib/nw/nav`):
   - Dense `uint32_t` world/body/shape/character handles; explicit collision layers (`world_static`, `camera_structural`, `door`, `placeable`, `character`, `projectile`, `trigger`).
   - Plural batch transforms (`cast_rays`, `cast_spheres`, `overlap_shapes`, `toggle_bodies`, `move_characters`, `step_worlds`) with explicit out-of-range rejection and zero backend headers in public `lib/nw/physics/*.hpp`.
2. **Start with Jolt Physics `v5.7.0`** as the initial backend in `external/JoltPhysics` (safe production foundation for server simulation, `CharacterVirtual`, camera swept-spheres, and future next-gen features), while keeping the `nw::physics` boundary clean enough that swapping or adding Box3D once it reaches `v1.0` requires touching only the backend `.cpp` implementation.
3. For NWN camera-vs-building collision, remember that **neither engine fixes hollow/mixed-winding visual tile meshes** — pair `nw::physics` with watertight extruded non-walkable structural hulls on the `camera_structural` layer (verified in this spike at ~0.65 µs per camera cast on a 16×16 city area).

## Decision (recorded after Slice 1 + Slice 2 parity verification)

- **Selected engine:** **Jolt Physics `v5.7.0`** as the single active backend behind the backend-neutral `lib/nw/physics` contract.
- **Rationale:** Both Jolt `v5.7.0` and Box3D `v0.1.0` passed full Slice 1 + Slice 2 parity (`70/70` physics/camera/client tests), confirming the `nw::physics` boundary is cleanly engine-agnostic. Jolt is selected for production because it provides built-in `CharacterVirtual`, ragdolls/constraints, heightfields, CCD, and native double-sided mesh casts (`EBackFaceMode::CollideWithBackFaces`) needed for next-gen 3D targets (desktop + ARM64 tablet) without maintaining alpha workarounds.
- **Cleanup:** Removed the vendored `external/box3d-0.1.0/` spike and `PhysicsWorldBox3D.cpp` so only one backend is built and maintained. Public headers in `lib/nw/physics/` remain strictly backend-neutral so revisiting another backend later remains isolated to `PhysicsWorld*.cpp`.
