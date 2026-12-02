# Replace vendored Taskflow with a minimal fixed worker pool

Closed, 2026-12-02: replaced `external/taskflow-4.1.0` with `nw::BatchWorkerPool` (`lib/nw/util/BatchWorkerPool.{hpp,cpp}`), migrated `SceneParticleUpdates` in `lib/nw/render/viewer/preview_scene.cpp`, removed `external/taskflow-4.1.0`, and added unit coverage in `tests/util_containers.cpp`.

## Observed usage

`external/taskflow-4.1.0` currently has a single call site across the entire
repository:

- `lib/nw/render/viewer/preview_scene.cpp` (`SceneParticleUpdates`, lines
  111–163), which runs one `tf::Taskflow::for_each_index` over 64-element
  particle-system batches on up to 4 worker threads.
- `lib/nw/nav/NavWorld.cpp` already uses a small `std::array<std::thread, 3>`
  loop instead of Taskflow.
- `lib/nw/server/` does not use Taskflow and runs serial-first on a single
  owner thread.

## Cost and tradeoffs

- Taskflow is a header-only dynamic task-graph runtime (`std::function`,
  `std::future`, work-stealing queues) designed for irregular multi-stage DAGs.
- Our actual parallel workloads (particle batches today; potentially batch
  Detour pathfinding, background nav tile rebuilds, per-peer packet encoding,
  or isolated per-area ticks later if Milestone 4 measurements justify them) are
  flat, homogeneous `parallel_for` batches.
- Carrying `external/taskflow-4.1.0` for one `for_each_index` call adds header
  compile cost, prevents zero-allocation worker-local scratch management
  (e.g., per-worker `dtNavMeshQuery` / zstd contexts) and explicit spin/sleep
  latency tuning, and produces recurring GCC 16 `-Wnull-dereference` warnings
  from `<functional>` inlined into `taskflow/core/executor.hpp`.

## Proposed work (when prioritized)

1. Implement a small (~50–80 line) fixed-size batch worker pool in `lib/nw/util/`
   (atomic chunk index, reusable worker threads, named threads for profilers,
   zero per-dispatch heap allocation).
2. Migrate `SceneParticleUpdates` in `lib/nw/render/viewer/preview_scene.cpp`
   to the shared pool and verify particle benchmarks and renderer tests show
   no regression.
3. Remove `external/taskflow-4.1.0` and its include path from
   `lib/nw/render/CMakeLists.txt`.

Low priority — no runtime bug today; track here so future server or renderer
parallelism does not expand Taskflow dependency unnecessarily.
