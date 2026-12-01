#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/rules/Dice.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace {

enum class SpatialDist : uint8_t {
    uniform = 0,
    clustered = 1,
    collinear = 2,
};

constexpr float kAreaExtent = 160.0f;
constexpr size_t kQueriesPerIteration = 64;
constexpr size_t kReindexAreasPerBatch = 16;

double percentile_value(const std::vector<double>& samples, double p)
{
    if (samples.empty()) {
        return 0.0;
    }
    auto sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    const size_t idx = static_cast<size_t>(
                           std::ceil(static_cast<double>(sorted.size()) * p))
        - 1u;
    return sorted[std::min(idx, sorted.size() - 1u)];
}

double percentile_95(const std::vector<double>& samples)
{
    return percentile_value(samples, 0.95);
}

double percentile_99(const std::vector<double>& samples)
{
    return percentile_value(samples, 0.99);
}

struct ScopedBenchObjects {
    std::vector<nw::ObjectHandle> handles;

    nw::ObjectHandle spawn_area()
    {
        const auto h = nw::kernel::objects().make<nw::Area>()->handle();
        handles.push_back(h);
        return h;
    }

    nw::ObjectHandle spawn_creature()
    {
        const auto h = nw::kernel::objects().make<nw::Creature>()->handle();
        handles.push_back(h);
        return h;
    }

    ~ScopedBenchObjects()
    {
        auto& objects = nw::kernel::objects();
        for (auto it = handles.rbegin(); it != handles.rend(); ++it) {
            if (objects.valid(*it)) {
                objects.destroy(*it);
            }
        }
    }
};

nw::Location make_location(nw::ObjectID area, glm::vec3 pos) noexcept
{
    nw::Location loc;
    loc.area = area;
    loc.position = pos;
    loc.orientation = {1.0f, 0.0f, 0.0f};
    return loc;
}

float random_unit(nw::DiceRng& rng) noexcept
{
    return static_cast<float>(rng.next_u64() & 0xFFFFFFULL) / static_cast<float>(0x1000000ULL);
}

glm::vec3 sample_pos(nw::DiceRng& rng, SpatialDist dist) noexcept
{
    switch (dist) {
    case SpatialDist::uniform:
        return {
            random_unit(rng) * kAreaExtent,
            random_unit(rng) * kAreaExtent,
            0.0f,
        };
    case SpatialDist::clustered:
        // 80% inside one 10m melee tile [75, 85], 20% across 160m area.
        if (rng.next_bounded(5u) != 0u) {
            return {
                75.0f + random_unit(rng) * 10.0f,
                75.0f + random_unit(rng) * 10.0f,
                0.0f,
            };
        }
        return {
            random_unit(rng) * kAreaExtent,
            random_unit(rng) * kAreaExtent,
            0.0f,
        };
    case SpatialDist::collinear:
        return {
            80.0f,
            random_unit(rng) * kAreaExtent,
            0.0f,
        };
    }
    return {0.0f, 0.0f, 0.0f};
}

struct SpatialBenchFixture {
    ScopedBenchObjects scope;
    nw::ObjectID area_id = nw::object_invalid;
    std::vector<nw::SpatialRadiusQuery> queries;
};

SpatialBenchFixture make_query_fixture(uint32_t population, SpatialDist dist, float radius, uint64_t seed)
{
    SpatialBenchFixture f;
    auto& components = nw::kernel::objects().components();
    f.area_id = f.scope.spawn_area().id;

    nw::DiceRng rng = nw::DiceRng::from_seed(seed);
    for (uint32_t i = 0; i < population; ++i) {
        const auto h = f.scope.spawn_creature();
        components.set_location(h, make_location(f.area_id, sample_pos(rng, dist)));
    }
    nw::reindex_area_spatials(components, std::span{&f.area_id, 1});

    f.queries.reserve(kQueriesPerIteration);
    for (size_t q = 0; q < kQueriesPerIteration; ++q) {
        glm::vec3 center = sample_pos(rng, dist);
        if (dist == SpatialDist::clustered) {
            // Focus queries on the melee scrum (the realistic AoO hotspot).
            center = {75.0f + random_unit(rng) * 10.0f, 75.0f + random_unit(rng) * 10.0f, 0.0f};
        }
        f.queries.push_back(nw::SpatialRadiusQuery{
            .area = f.area_id,
            .center = center,
            .radius = radius,
            .type_mask = nw::spatial_type_mask_creatures,
        });
    }
    return f;
}

void run_query_benchmark(benchmark::State& state, uint32_t population, SpatialDist dist, float radius, uint64_t seed)
{
    auto fixture = make_query_fixture(population, dist, radius, seed);
    const auto& index = nw::kernel::objects().components().spatial_index();
    std::vector<nw::ObjectHandle> out_handles;
    out_handles.reserve(static_cast<size_t>(population) * 4u);
    std::vector<nw::SpatialQueryRange> out_ranges(fixture.queries.size());
    size_t total_hits = 0;

    for (auto _ : state) {
        bool ok = nw::query_spatial_radius_batch(index, fixture.queries, out_handles, out_ranges);
        benchmark::DoNotOptimize(ok);
        benchmark::DoNotOptimize(out_handles.data());
        total_hits = out_handles.size();
    }

    state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(kQueriesPerIteration));
    state.counters["hits_per_query"] = static_cast<double>(total_hits) / static_cast<double>(kQueriesPerIteration);
}

void BM_spatial_query_radius(benchmark::State& state)
{
    const uint32_t pop = static_cast<uint32_t>(state.range(0));
    run_query_benchmark(state, pop, SpatialDist::uniform, 5.0f, 0x1001ULL + pop);
}
BENCHMARK(BM_spatial_query_radius)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256)
    ->Arg(1024)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

void BM_spatial_query_radius_clustered(benchmark::State& state)
{
    const uint32_t pop = static_cast<uint32_t>(state.range(0));
    run_query_benchmark(state, pop, SpatialDist::clustered, 5.0f, 0x2001ULL + pop);
}
BENCHMARK(BM_spatial_query_radius_clustered)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256)
    ->Arg(1024)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

void BM_spatial_query_radius_collinear(benchmark::State& state)
{
    const uint32_t pop = static_cast<uint32_t>(state.range(0));
    run_query_benchmark(state, pop, SpatialDist::collinear, 5.0f, 0x3001ULL + pop);
}
BENCHMARK(BM_spatial_query_radius_collinear)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256)
    ->Arg(1024)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

void BM_spatial_query_radius_by_radius(benchmark::State& state)
{
    const float radius = static_cast<float>(state.range(0));
    run_query_benchmark(state, 256u, SpatialDist::uniform, radius, 0x4001ULL + static_cast<uint64_t>(state.range(0)));
}
BENCHMARK(BM_spatial_query_radius_by_radius)
    ->Arg(2)
    ->Arg(5)
    ->Arg(10)
    ->Arg(20)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

void run_reindex_benchmark(benchmark::State& state, uint32_t population, uint32_t move_percent, uint64_t seed)
{
    nw::DiceRng rng = nw::DiceRng::from_seed(seed);
    auto& components = nw::kernel::objects().components();

    ScopedBenchObjects scope;
    std::vector<nw::ObjectID> area_ids(kReindexAreasPerBatch);
    std::vector<std::vector<nw::SpatialEntry>> dirty_snapshots(kReindexAreasPerBatch);

    const uint32_t moved_count = std::max<uint32_t>(1u, (population * move_percent + 99u) / 100u);

    for (size_t a = 0; a < kReindexAreasPerBatch; ++a) {
        const auto area_id = scope.spawn_area().id;
        area_ids[a] = area_id;
        for (uint32_t i = 0; i < population; ++i) {
            const auto h = scope.spawn_creature();
            components.set_location(h, make_location(area_id, sample_pos(rng, SpatialDist::uniform)));
        }
    }
    nw::reindex_area_spatials(components, area_ids);

    // Snapshot a realistic per-tick churned state for each area (near-sorted for low churn,
    // broadly displaced for high churn).
    for (size_t a = 0; a < kReindexAreasPerBatch; ++a) {
        const auto* bucket = components.spatial_index().find_area(area_ids[a]);
        auto snap = bucket->entries;
        for (uint32_t m = 0; m < moved_count; ++m) {
            const size_t idx = (static_cast<size_t>(m) * snap.size()) / moved_count;
            if (move_percent <= 25u) {
                // Realistic per-tick step delta (~0.5m) keeping entries near-sorted.
                snap[idx].x = std::clamp(snap[idx].x + (random_unit(rng) - 0.5f) * 2.0f, 0.0f, kAreaExtent);
                snap[idx].y = std::clamp(snap[idx].y + (random_unit(rng) - 0.5f) * 2.0f, 0.0f, kAreaExtent);
            } else {
                const auto p = sample_pos(rng, SpatialDist::uniform);
                snap[idx].x = p.x;
                snap[idx].y = p.y;
            }
        }
        dirty_snapshots[a] = std::move(snap);
    }

    for (auto _ : state) {
        state.PauseTiming();
        for (size_t a = 0; a < kReindexAreasPerBatch; ++a) {
            auto* bucket = components.spatial_index().find_area(area_ids[a]);
            bucket->entries.assign(dirty_snapshots[a].begin(), dirty_snapshots[a].end());
            bucket->dirty = true;
            bucket->needs_sync = false;
            bucket->churn_count = moved_count;
        }
        state.ResumeTiming();

        size_t reindexed = nw::reindex_area_spatials(components, area_ids);
        benchmark::DoNotOptimize(reindexed);
    }

    state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(kReindexAreasPerBatch));
}

void BM_spatial_reindex(benchmark::State& state)
{
    const uint32_t pop = static_cast<uint32_t>(state.range(0));
    run_reindex_benchmark(state, pop, 10u, 0x5001ULL + pop);
}
BENCHMARK(BM_spatial_reindex)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256)
    ->Arg(1024)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

void BM_spatial_reindex_after_churn(benchmark::State& state)
{
    const uint32_t pct = static_cast<uint32_t>(state.range(0));
    run_reindex_benchmark(state, 256u, pct, 0x6001ULL + pct);
}
BENCHMARK(BM_spatial_reindex_after_churn)
    ->Arg(1)
    ->Arg(10)
    ->Arg(50)
    ->Arg(100)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

void BM_spatial_membership_change(benchmark::State& state)
{
    const uint32_t pop = static_cast<uint32_t>(state.range(0));
    const uint32_t batch = std::max<uint32_t>(1u, pop / 16u);

    auto& components = nw::kernel::objects().components();
    ScopedBenchObjects scope;
    const nw::ObjectID area_a = scope.spawn_area().id;
    const nw::ObjectID area_b = scope.spawn_area().id;
    const std::array<nw::ObjectID, 2> both_areas{area_a, area_b};

    nw::DiceRng rng = nw::DiceRng::from_seed(0x7001ULL + pop);
    std::vector<nw::ObjectHandle> handles;
    handles.reserve(pop);
    for (uint32_t i = 0; i < pop; ++i) {
        const auto h = scope.spawn_creature();
        handles.push_back(h);
        components.set_location(h, make_location(area_a, sample_pos(rng, SpatialDist::uniform)));
    }
    nw::reindex_area_spatials(components, both_areas);

    bool to_b = true;
    for (auto _ : state) {
        const nw::ObjectID dst = to_b ? area_b : area_a;
        for (uint32_t i = 0; i < batch; ++i) {
            components.set_area(handles[i], dst);
        }
        size_t reindexed = nw::reindex_area_spatials(components, both_areas);
        benchmark::DoNotOptimize(reindexed);
        to_b = !to_b;
    }

    state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(batch));
}
BENCHMARK(BM_spatial_membership_change)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256)
    ->Arg(1024)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

void BM_spatial_linear_scan_baseline(benchmark::State& state)
{
    const uint32_t pop = static_cast<uint32_t>(state.range(0));
    auto fixture = make_query_fixture(pop, SpatialDist::uniform, 5.0f, 0x1001ULL + pop);
    const auto& components = nw::kernel::objects().components();
    std::vector<nw::ObjectHandle> out_handles;
    out_handles.reserve(static_cast<size_t>(pop) * 4u);
    std::vector<nw::SpatialQueryRange> out_ranges(fixture.queries.size());

    for (auto _ : state) {
        bool ok = nw::query_spatial_radius_linear_oracle(
            components, fixture.queries, out_handles, out_ranges);
        benchmark::DoNotOptimize(ok);
        benchmark::DoNotOptimize(out_handles.data());
    }

    state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(kQueriesPerIteration));
}
BENCHMARK(BM_spatial_linear_scan_baseline)
    ->Arg(16)
    ->Arg(64)
    ->Arg(256)
    ->Arg(1024)
    ->ComputeStatistics("p95", percentile_95)
    ->ComputeStatistics("p99", percentile_99);

} // namespace
