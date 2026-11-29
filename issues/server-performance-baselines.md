# Server Performance Baselines and Measurement Plan

Created 2026-11-28. Tier 1 (measurement harness & instrumentation plan; no runtime changes yet).
**Status: Open — queued post-merge to establish measured baselines before choosing latency/memory budgets or asynchronous optimizations.**

## Framing

Prioritize **editor responsiveness**, **checkpoint/lifecycle interference**, and **memory boundedness** over raw edits/sec throughput. High average throughput can mask synchronous pauses (SQLite `fsync`, large-area JSON checkpoint serialization, `refresh_module_resources`, or Smalls GC sweeps) that make interactive editing stutter.

`ASSUMPTION: the common workload is small edits to already loaded documents with a few connected editors (1–8) — this determines the first three benchmark experiments.`

`ASSUMPTION: synchronous checkpoints and owner-thread catalog refreshes are the primary tail-latency risks until measured otherwise — affects phase-boundary timestamp placement.`

Do **not** assign pass/fail latency targets yet. First measure these baselines with durability enabled on real hardware and real corpora, then set explicit budgets for interactive response, maximum pump interruption, startup, and recovery. Use those budgets as evidence for whether any optimization (or asynchronous redesign) is worth its complexity.

## Existing Benchmark Coverage vs. Gaps

Already present in [benchmarks/CMakeLists.txt](../benchmarks/CMakeLists.txt):
- `rollnw_server_protocol_benchmark` ([server_protocol.cpp](../benchmarks/server_protocol.cpp)): cold CPU wire codec microbenchmarks.
- `rollnw_server_blueprints_benchmark` ([server_blueprints.cpp](../benchmarks/server_blueprints.cpp), [profile_metadata.cpp](../benchmarks/profile_metadata.cpp)): blueprint and profile metadata microbenchmarks.

Unmeasured today:
- End-to-end edit acceptance, capture-to-visible latency, and peer visibility over loopback GNS.
- Owner-thread pump interruption during overlapping checkpoints and Family 4 lifecycle mutations.
- Sustained-session memory stability (RSS vs. accounted subsystem budgets, Smalls GC, SQLite WAL, `ObjectManager` live handles).
- Crash-recovery replay cost across representative and near-limit journal tails.
- Two isolated single-area checkpoint samples (76.4 ms and 103.7 ms on local btrfs/NVMe) exist in [server-checkpoint-scheduling.md](server-checkpoint-scheduling.md); they are single observations, not a latency distribution.

## Core Measurements

| Measurement | What to record | Why it matters here |
|---|---|---|
| Edit acceptance latency | Client capture (`RNWQ/RNWC`) RTT, submission (`RNWI`) → durable outcome RTT, and outcome → self-visible UI/view update; p50, p95, p99, max, sample count | Separates capture/transport overhead, durable admission cost, and local presentation update. |
| Peer visibility latency | Writer submission → observing client installs resulting delta/view; p50, p95, p99, max, sample count | Separates durable acceptance from collaborative responsiveness. |
| Pump interruption | Owner-thread pump duration and inter-pump gaps (especially during checkpoints and lifecycle ops) | Reveals whether persistence or catalog topology work stalls unrelated clients. |
| Checkpoint cost | Encoding, staging, atomic file writes, `fsync`/sync, and catalog publication times; documents and bytes processed; checkpoint lag (oldest uncheckpointed change age + outstanding journal bytes) | Pinpoints which checkpoint phase consumes owner-thread time and tracks recovery debt. |
| Publication barrier & lifecycle cost | `browser_publication_pending` hold duration (broadcast → final peer `revision_ack`), `refresh_module_resources` duration, catalog rebind time | Measures how slow consumers or catalog topology updates block subsequent checkpoints and lifecycle writes. |
| Open-to-usable latency | Cold startup, catalog readiness, first usable area view, first usable inspector/details view | Captures startup and navigation latency before editing can begin. |
| Memory usage | Idle, loaded, dirty, history-retained, transfer-active, and peak RSS; accounted bytes per subsystem (`CatalogViews`, `PropsetReplica`, `ObjectHistory`); SQLite WAL bytes; live `ObjectManager` handles; unacknowledged outcome count per stream (including bootstrap stream) | Tests whether configured budgets bound real memory and exposes leaks or WAL/receipt bloat. |
| Recovery cost | Startup replay time, operations and bytes replayed, final checkpoint time, peak RSS | Measures the operational cost of crash recovery under the journal durability model. |
| Capacity and backpressure | Sustainable accepted edits/sec, queue depth, queue age, rejection/retry/busy counts | Identifies overload onset and verifies the server stays responsive under pressure. |

### Server-Side Edit Phase Breakdown

For every edit admission, record monotonic phase timings separately:
1. **Admission / preparation** — split into:
   - C++ structural, schema, identity, and CAS checks.
   - Smalls profile validation hooks (`profile_validate_*`) and Smalls GC collection count / max pause.
2. **SQLite commit** — durable journal append + transaction commit (`fsync` enabled).
3. **Native publication** — in-memory object/propset/membership/tile application and history retention.
4. **Outgoing publication** — outcome reply encoding/send and peer view delta / invalidation fanout.

## Benchmark Workloads

1. **Warm, single editor**: repeated scalar edits, localized/plain text changes, and tile edits in an already loaded area.
2. **Two editors**: disjoint edits, conflicting edits (CAS rejection path), and one editor observing while the other writes.
3. **Eight editors**: exercises the current connection bound (`8` peers), including a deliberately slow consumer to measure `browser_publication_pending` barrier hold and per-peer backpressure.
4. **Checkpoint overlap**: paced (open-loop / fixed-interval) edits to one document while another document checkpoints, avoiding coordinated omission so queued edits and service-vs-wait time are both visible.
5. **Large operations**: record-array replacement (e.g., spellbook), subtree insertion/removal, area/blueprint lifecycle create/delete, and retained undo/redo.
6. **Sustained editing**: fill and retire the 128-entry history window, open/close/evict many documents, disconnect/reconnect peers, and verify RSS, WAL size, and live handle counts stabilize.
7. **Recovery**: cold restart with small, representative, and near-limit uncheckpointed journal tails.

### Input Corpora

- **Real baseline**: the 609-area `the_awakening` corpus (passed via optional CLI path so tests/CI without the corpus skip cleanly).
- **Synthetic boundary inputs** (explicitly labeled `synthetic`): constructed areas/blueprints exercising configured document, batch, record-page, history, and 4 MiB / 16 MiB / 256 MiB limits that average-sized areas do not hit.

## Reporting Contract

Every recorded benchmark result must include:
- Git revision (`HEAD`), compiler + version, CMake build type/preset (`Release` / `default`).
- CPU model, RAM, OS/kernel, filesystem and storage device (e.g., NVMe/btrfs).
- SQLite durability/synchronous settings (**durability enabled for all headline numbers**).
- Client count, corpus identifier (`real` vs. `synthetic`), document/batch sizes, and warm vs. cold cache state.
- Sample count `N` alongside every p50 / p95 / p99 / max distribution.

## Starter Experiments (Phase 1)

Implement only these three experiments first, using a headless C++ harness target under `benchmarks/` over real loopback GNS sockets:

1. **Warm edit latency with and without a concurrent checkpoint**: paced scalar/tile edits on a loaded area; report capture RTT, submit-to-outcome RTT, server phase breakdown, pump gap max, and checkpoint phase timings.
2. **Cold startup and first-area latency on the real corpus**: cold process start → catalog ready → first area view installed → first inspector details installed, with peak RSS and accounted subsystem bytes.
3. **Sustained edit/undo/navigation run**: continuous edits, undo/redo, area switching, and peer disconnect/reconnect measuring RSS trajectory, live `ObjectManager` handles, queue age, WAL size, unacknowledged outcomes, Smalls GC pauses, and checkpoint lag.

## Instrumentation Cost & Boundaries

- Use monotonic timestamps (`std::chrono::steady_clock` / `network_time_ms`) at existing phase boundaries, integer counters, and fixed-bucket histograms.
- **No synchronous per-edit logging** inside timed paths.
- Keep instrumentation zero-overhead or compiled/toggled cleanly so normal production ticks pay no dynamic allocation.
- Defer CPU sampling profilers (`perf`) and allocation tracing until Phase 1 baselines identify the dominant cost.

## Done Criteria

- Phase 1 harness builds cleanly under `cmake --build --preset default -j2` and runs all three starter experiments headlessly on synthetic inputs (and optionally on `the_awakening` via `--corpus`).
- At least one full baseline report (with full environment metadata and sample counts) is recorded under `issues/server-performance-baselines.md` (or a dated evidence file).
- Explicit interactive, pump-gap, startup, recovery, and memory budgets are chosen from measured numbers before any optimization work begins.
