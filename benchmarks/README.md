# Benchmarks

To see which benchmarks run for a pull request, print the filter from
the repository root.

```sh
python3 benchmarks/benchmark_profile.py --profile bench-pr --format filter
```

This prints a Google Benchmark filter. Use the [profile definitions](benchmark_profiles.json)
to check which workloads it includes, then [compare two runs](#compare-baseline-vs-contender).

## Domains

- `cpp`: native C++ engine/rules hot paths (including `spatial.cpp` for area spatial index queries).
- `smalls`: Smalls VM/runtime/compiler and Smalls combat policy paths.
- `nwscript`: NWScript lexer/parser/resolver pipeline.
- `parity`: explicit C++ vs Smalls migration pairs.
- `server` (when `nw-server` is enabled): standalone `rollnw_server_protocol_benchmark`, `rollnw_server_blueprints_benchmark`, and `rollnw_server_simulation_benchmark` (`--mode=sweep` / `--mode=soak`; see [server-simulation-baselines.md](../issues/server-simulation-baselines.md)).

Benchmark metadata and profile membership are defined in `benchmarks/benchmark_profiles.json`.

## Profiles

- `bench-pr`: fast hard-gate profile on pinned CI machine.
- `bench-nightly`: broader coverage with more advisory checks.

## Compare baseline vs contender

```bash
python3 benchmarks/compare_benchmarks.py \
  baseline.json contender.json \
  --config benchmarks/benchmark_profiles.json \
  --profile bench-pr \
  --warn-threshold 8 \
  --min-baseline-ns 50 \
  --out-json compare.json
```

The comparator supports:

- per-domain/group/benchmark thresholds,
- advisory-only benchmarks,
- migration pair scoreboard (`smalls/cpp` ratios).

## Governance

- New performance-sensitive features should add at least one benchmark and metadata entry.
- C++ -> Smalls migrations should add or update a parity pair in `pairs`.
- Keep noisy benchmarks (currently GC and module load) advisory until variance stabilizes.
