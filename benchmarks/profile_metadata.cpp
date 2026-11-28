#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <benchmark/benchmark.h>

namespace {
using namespace nw;
using namespace nw::smalls;

void ProfileScalarAssignments(benchmark::State& state)
{
    auto& runtime = kernel::runtime();
    String error;
    for (auto _ : state) {
        std::vector<PropsetAssignmentDefinition> rows;
        if (!runtime.profile_propset_assignments(rows, error)) {
            state.SkipWithError(error.c_str());
            break;
        }
        benchmark::DoNotOptimize(rows.data());
        state.counters["fields"] = static_cast<double>(rows.size());
    }
}

void ProfileTextAssignments(benchmark::State& state)
{
    auto& runtime = kernel::runtime();
    String error;
    for (auto _ : state) {
        std::vector<TextAssignmentDefinition> rows;
        if (!runtime.profile_text_assignments(rows, error)) {
            state.SkipWithError(error.c_str());
            break;
        }
        benchmark::DoNotOptimize(rows.data());
        state.counters["fields"] = static_cast<double>(rows.size());
    }
}

void ProfileRecordCapture(benchmark::State& state)
{
    auto& runtime = kernel::runtime();
    std::vector<ProfileRecordSelection> selections;
    SCOPE_EXIT([&] {
        for (const auto& row : selections) {
            kernel::objects().destroy(row.object);
        }
    });
    const auto fixture = std::filesystem::path{ROLLNW_TEST_SOURCE_DIR}
        / "tests/test_data/user/development/cloth028.uti";
    for (int64_t i = 0; i < state.range(0); ++i) {
        auto* item = kernel::objects().load_file<Item>(fixture);
        if (!item) {
            state.SkipWithError("Could not load record capture fixture");
            return;
        }
        selections.push_back({item->handle(), "object_titles", PropsetClient::game, {0}});
    }
    String error;
    std::vector<ProfileRecordView> declarations;
    if (!runtime.profile_record_views(declarations, error)) {
        state.SkipWithError(error.c_str());
        return;
    }
    for (auto _ : state) {
        if (state.range(1) && !runtime.profile_record_views(declarations, error)) {
            state.SkipWithError(error.c_str());
            break;
        }
        Runtime::ScopedRoots roots{runtime, selections.size()};
        std::vector<ProfileRecordView> exports;
        std::vector<Value> sources;
        if (!runtime.profile_record_sources(selections, exports, sources, roots, error)) {
            state.SkipWithError(error.c_str());
            break;
        }
        benchmark::DoNotOptimize(sources.data());
    }
    state.counters["owners"] = static_cast<double>(selections.size());
    state.counters["refresh"] = static_cast<double>(state.range(1));
}

BENCHMARK(ProfileScalarAssignments);
BENCHMARK(ProfileTextAssignments);
void ProfileInspectorCapture(benchmark::State& state)
{
    auto& runtime = kernel::runtime();
    const auto base = std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    std::vector<ProfileRecordSelection> requests;
    SCOPE_EXIT([&] {
        for (const auto& row : requests) {
            kernel::objects().destroy(row.object);
        }
    });
    for (int64_t i = 0; i < state.range(1); ++i) {
        ObjectBase* object = nullptr;
        if (state.range(0) == 0) {
            object = kernel::objects().load_file<Item>(base / "cloth028.uti");
        } else if (state.range(0) == 1) {
            object = kernel::objects().load_file<Creature>(base / "drorry.utc");
        } else {
            auto* area = kernel::objects().make<Area>();
            Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
            if (!are.valid() || !git.valid() || !gic.valid()
                || !deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel())) {
                kernel::objects().destroy(area->handle());
            } else {
                object = area;
            }
        }
        if (!object) {
            state.SkipWithError("Inspector fixture failed to load");
            return;
        }
        requests.push_back({object->handle(), "authored_object_details_v2", PropsetClient::toolset, {0}});
    }
    String error;
    const auto capture = [&] {
        Runtime::ScopedRoots roots{runtime, requests.size()};
        std::vector<ProfileRecordView> exports;
        std::vector<Value> sources;
        if (!runtime.profile_record_sources(requests, exports, sources, roots, error)) { return false; }
        std::vector<RecordPageSelection> selections;
        std::vector<RecordPage> pages(requests.size());
        for (uint32_t i = 0; i < exports.size(); ++i) {
            selections.push_back({i, exports[i].fields});
        }
        const bool ok = capture_record_pages(runtime, sources, selections, pages, error);
        benchmark::DoNotOptimize(pages.data());
        return ok;
    };
    if (!capture()) {
        state.SkipWithError(error.c_str());
        return;
    }
    // Heap frees occur in GC; live objects plus reclaimed objects count allocations.
    const auto before = runtime.heap_.alloc_count() + runtime.gc()->stats().objects_freed;
    const auto minor_before = runtime.gc()->stats().minor_collections;
    const auto major_before = runtime.gc()->stats().major_collections;
    for (auto _ : state) {
        if (!capture()) {
            state.SkipWithError(error.c_str());
            break;
        }
    }
    const auto after = runtime.heap_.alloc_count() + runtime.gc()->stats().objects_freed;
    state.counters["heap_allocations"] = benchmark::Counter(static_cast<double>(after - before), benchmark::Counter::kAvgIterations);
    state.counters["minor_gc"] = benchmark::Counter(static_cast<double>(runtime.gc()->stats().minor_collections - minor_before), benchmark::Counter::kAvgIterations);
    state.counters["major_gc"] = benchmark::Counter(static_cast<double>(runtime.gc()->stats().major_collections - major_before), benchmark::Counter::kAvgIterations);
}
BENCHMARK(ProfileInspectorCapture)->Args({0, 1})->Args({0, 16})->Args({1, 1})->Args({1, 16})->Args({2, 1})->Args({2, 16});
// Second argument: 0 reuses compiled declarations, 1 refreshes before capture.
BENCHMARK(ProfileRecordCapture)->Args({1, 0})->Args({1, 1})->Args({16, 0})->Args({16, 1});
} // namespace
