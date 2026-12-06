#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/profiles/nwn1/profile_support.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/catalog_blueprints.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include "test_nwn_root.hpp"

#include <benchmark/benchmark.h>
#include <nlohmann/json.hpp>

#include <fstream>

namespace {
using namespace nw;
using namespace nw::server;
namespace fs = std::filesystem;

// One process-owned fixture; benchmarks run sequentially on the kernel thread.
BrowserCatalog catalog;

void measure(benchmark::State& state, bool acquire)
{
    const uint32_t id = uint32_t(state.range(0));
    CatalogBlueprintSources sources;
    std::string error;
    if (!read_catalog_blueprints(catalog, {&id, 1}, sources, error)) {
        state.SkipWithError(error.c_str());
        return;
    }
    CatalogBlueprints owner{catalog.world, catalog.generation, kernel::services().generation(), kernel::resman().generation()};
    ObjectHandle root;
    for (auto _ : state) {
        if ((acquire && !read_catalog_blueprints(catalog, {&id, 1}, sources, error))
            || !load_catalog_blueprints(owner, sources, {&root, 1}, error)
            || !release_catalog_blueprints(owner, {&id, 1}, error)) {
            state.SkipWithError(error.c_str());
            break;
        }
        benchmark::DoNotOptimize(root);
    }
    state.counters["root_bytes"] = catalog.resources[id - 1].size;
}

void BlueprintAcquireLoad(benchmark::State& state) { measure(state, true); }
void BlueprintPreparedLoad(benchmark::State& state) { measure(state, false); }
// 1: native Item JSON; 2: synthetic 128 references to one Item.
BENCHMARK(BlueprintAcquireLoad)->Arg(1)->Arg(2);
BENCHMARK(BlueprintPreparedLoad)->Arg(1)->Arg(2);
} // namespace

int main(int argc, char** argv)
{
    const fs::path source{ROLLNW_TEST_SOURCE_DIR};
    nw::init_logger(argc, argv);
    if (!nw::test::configure_dedicated_server(source / "tests/test_data/user")) { return 1; }
    nwn1::register_profile_support();
    ConfigOptions options;
    options.profile = "nwn1";
    kernel::config().initialize(std::move(options));
    kernel::services().create();
    kernel::runtime().add_module_path(source / "lib/nw/smalls/scripts/core");
    kernel::runtime().add_module_path(source / "lib/nw/smalls/scripts/nwn1");
    kernel::services().start();

    const auto directory = fs::temp_directory_path() / ("rollnw-blueprint-benchmark-" + server::detail::workspace_random_token());
    std::unique_ptr<StaticDirectory> mounted;
    SCOPE_EXIT([&] {
        catalog = {};
        kernel::services().shutdown();
        mounted.reset();
        fs::remove_all(directory);
    });
    fs::create_directories(directory / "dependencies");
    const auto fixture = source / "tests/test_data/user/development/cloth028.uti";
    auto* item = kernel::objects().load_file<Item>(fixture);
    if (!item) { return 1; }
    nlohmann::json leaf;
    const bool serialized = serialize(item, leaf, SerializationProfile::blueprint);
    kernel::objects().destroy(item->handle());
    if (!serialized) { return 1; }
    const auto bytes = leaf.dump();
    auto nested = leaf;
    auto& inventory = nested["components"]["inventory"] = nlohmann::json::array();
    for (uint32_t i = 0; i < 128; ++i) {
        inventory.push_back({{"item", "bp_leaf"}, {"position", {0, 0}}});
    }
    std::ofstream{directory / "dependencies/bp_leaf.uti.json", std::ios::binary} << bytes;
    catalog.world = 7;
    const std::array<std::string, 2> contents{bytes, nested.dump()};
    for (uint32_t i = 0; i < contents.size(); ++i) {
        const auto name = "root" + std::to_string(i) + ".uti.json";
        const auto file = directory / name;
        std::ofstream{file, std::ios::binary} << contents[i];
        catalog.resources.push_back({i + 1, uint32_t(contents[i].size()), ResourceType::uti, name, name, "json", false});
        catalog.sources.push_back({file, fs::last_write_time(file)});
    }
    mounted = std::make_unique<StaticDirectory>(directory / "dependencies");
    kernel::resman().unfreeze();
    if (!kernel::resman().add_custom_container(mounted.get(), false)) { return 1; }
    kernel::resman().build_registry();
    ::benchmark::Initialize(&argc, argv);
    if (::benchmark::ReportUnrecognizedArguments(argc, argv)) { return 1; }
    ::benchmark::RunSpecifiedBenchmarks();
    ::benchmark::Shutdown();
    return 0;
}
