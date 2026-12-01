#include "test_kernel_restore.hpp"

#include <gtest/gtest.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/util/platform.hpp>
#include <nw/resources/Container.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>

using namespace std::literals;
namespace nwk = nw::kernel;

TEST(Kernel2daCache, Get)
{
    auto mod = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    EXPECT_TRUE(mod);

    auto s1 = nwk::twodas().get("placeables");
    EXPECT_TRUE(s1);
    auto s2 = nwk::twodas().get("placeables");
    EXPECT_EQ(s1, s2);
    auto s3 = nwk::twodas().get("dontexist");
    EXPECT_FALSE(s3);
    auto s4 = nwk::twodas().get(nw::Resource{"test"sv, nw::ResourceType::png});
    EXPECT_FALSE(s4);
}

namespace {
using namespace nw;

class NativeTableSources : public ::testing::Test {
protected:
    ConfigOptions original;
    const std::filesystem::path directory = nw::create_unique_tmp_path();
    std::unique_ptr<nwk::TwoDACache> cache;
    std::vector<nwk::TwoDASourceDescription> output;
    std::string error;
    const std::string base_bytes = "2DA V2.0\n\nVALUE\n0 7\n";
    const std::string active_bytes = "2DA V2.0\n\nVALUE\n0 9\n";

    void write(StringView relative, StringView bytes)
    {
        const auto path = directory / relative;
        std::filesystem::create_directories(path.parent_path());
        std::ofstream{path, std::ios::binary} << bytes;
    }
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = nwk::config().options();
        nwk::services().shutdown();
        nwk::config().initialize({});
        nwk::services().start(nwk::ServiceMode::language);
        write("base/prov_native.2da", base_bytes);
        write("active/prov_native.2da", active_bytes);
        write("active/prov_invalid.2da", "invalid input");
        write("active/prov_empty.2da", "2DA V2.0\n\nVALUE\n");
        auto& resources = nwk::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.add_base_container(directory, "base"));
        ASSERT_TRUE(resources.add_override_container(directory, "active"));
        resources.build_registry();
        cache = std::make_unique<nwk::TwoDACache>(nwk::global_allocator());
    }
    void TearDown() override
    {
        cache.reset();
        nwk::services().shutdown();
        std::filesystem::remove_all(directory);
        nwk::config().initialize(original);
    }
    bool inspect(StringView name = "prov_native")
    {
        const Resource resource{name, ResourceType::twoda};
        return cache->describe_sources(std::span{&resource, 1}, output, error);
    }
};

TEST_F(NativeTableSources, PreservesActualCachedInputAfterDiskChangesAndDeletion)
{
    const auto* table = cache->get("prov_native");
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(table->get<int>(0, "VALUE"), 9);
    ASSERT_TRUE(inspect()) << error;
    ASSERT_EQ(output.size(), 1);
    EXPECT_EQ(output[0].source, content_receipt(active_bytes));
    EXPECT_NE(output[0].source, content_receipt(base_bytes));
    EXPECT_TRUE(output[0].valid);
    const auto previous = output;
    write("active/prov_native.2da", "2DA V2.0\n\nVALUE\n0 3\n");
    EXPECT_EQ(cache->get("prov_native"), table);
    EXPECT_EQ(table->get<int>(0, "VALUE"), 9);
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(output, previous);
    std::filesystem::remove(directory / "active/prov_native.2da");
    const auto stats = cache->stats();
    ASSERT_TRUE(inspect()) << error;
    EXPECT_EQ(output, previous);
    EXPECT_EQ(cache->stats(), stats);
    EXPECT_EQ(cache->get("prov_native"), table);
}

TEST_F(NativeTableSources, DistinguishesMissingInvalidAndValidEmptyInputs)
{
    EXPECT_EQ(cache->get("prov_missing"), nullptr);
    EXPECT_EQ(cache->get("prov_invalid"), nullptr);
    ASSERT_NE(cache->get("prov_empty"), nullptr);
    std::array<Resource, 3> selected{{{"prov_missing"sv, ResourceType::twoda},
        {"prov_invalid"sv, ResourceType::twoda}, {"prov_empty"sv, ResourceType::twoda}}};
    ASSERT_TRUE(cache->describe_sources(selected, output, error)) << error;
    ASSERT_EQ(output.size(), 3);
    EXPECT_EQ(output[0].resource, "prov_empty");
    EXPECT_TRUE(output[0].valid);
    EXPECT_EQ(output[1].resource, "prov_invalid");
    EXPECT_FALSE(output[1].valid);
    EXPECT_EQ(output[1].source, content_receipt("invalid input"));
    EXPECT_EQ(output[2].resource, "prov_missing");
    EXPECT_FALSE(output[2].valid);
    EXPECT_EQ(output[2].source, content_receipt(""));
    const auto previous = output;
    EXPECT_EQ(cache->get("prov_missing"), nullptr);
    EXPECT_EQ(cache->get("prov_invalid"), nullptr);
    std::ranges::reverse(selected);
    ASSERT_TRUE(cache->describe_sources(selected, output, error)) << error;
    EXPECT_EQ(output, previous);
}

TEST_F(NativeTableSources, RejectsConflictingRetriesEvenWhenLaterInputLoads)
{
    EXPECT_EQ(cache->get("prov_invalid"), nullptr);
    ASSERT_TRUE(inspect("prov_invalid")) << error;
    const auto previous = output;
    write("active/prov_invalid.2da", "another invalid input");
    EXPECT_EQ(cache->get("prov_invalid"), nullptr);
    EXPECT_FALSE(inspect("prov_invalid"));
    EXPECT_NE(error.find("changed between demands"), std::string::npos);
    EXPECT_NE(error.find("prov_invalid"), std::string::npos);
    EXPECT_EQ(output, previous);
    write("active/prov_invalid.2da", active_bytes);
    ASSERT_NE(cache->get("prov_invalid"), nullptr);
    EXPECT_FALSE(inspect("prov_invalid"));
    EXPECT_EQ(output, previous);
    // An unrelated, consistent resource still has usable input evidence.
    ASSERT_NE(cache->get("prov_native"), nullptr);
    ASSERT_TRUE(inspect()) << error;
}

TEST_F(NativeTableSources, RejectsMissingThenAvailableInputWithoutRegistryRefresh)
{
    std::filesystem::remove(directory / "active/prov_invalid.2da");
    EXPECT_EQ(cache->get("prov_invalid"), nullptr);
    ASSERT_TRUE(inspect("prov_invalid")) << error;
    EXPECT_EQ(output[0].source.bytes, 0);
    const auto previous = output;
    write("active/prov_invalid.2da", active_bytes);
    ASSERT_NE(cache->get("prov_invalid"), nullptr);
    EXPECT_FALSE(inspect("prov_invalid"));
    EXPECT_EQ(output, previous);
}

TEST_F(NativeTableSources, RejectsRegistryChangesAndClearWithoutChangingOrdinaryLoads)
{
    const auto* table = cache->get("prov_native");
    ASSERT_NE(table, nullptr);
    ASSERT_TRUE(inspect()) << error;
    const auto previous = output;
    auto& resources = nwk::resman();
    resources.unfreeze();
    resources.build_registry();
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("stale resource generation"), std::string::npos);
    EXPECT_EQ(output, previous);
    EXPECT_EQ(cache->get("prov_native"), table);
    cache->clear();
    ASSERT_NE(cache->get("prov_native"), nullptr);
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("fresh cache after clear"), std::string::npos);
    EXPECT_EQ(output, previous);
    cache = std::make_unique<nwk::TwoDACache>(nwk::global_allocator());
    cache->clear(); // No prior observations: nothing could have escaped.
    ASSERT_NE(cache->get("prov_native"), nullptr);
    ASSERT_TRUE(inspect()) << error;
}

TEST_F(NativeTableSources, FailedLoadsAlsoFenceInspectionAfterClear)
{
    EXPECT_EQ(cache->get("prov_missing"), nullptr);
    ASSERT_TRUE(inspect("prov_missing"));
    const auto previous = output;
    cache->clear();
    EXPECT_EQ(cache->get("prov_missing"), nullptr);
    EXPECT_FALSE(inspect("prov_missing"));
    EXPECT_NE(error.find("fresh cache after clear"), std::string::npos);
    EXPECT_EQ(output, previous);
}

TEST_F(NativeTableSources, ValidatesSelectionBatchesAtomicallyWithoutLoading)
{
    ASSERT_NE(cache->get("prov_native"), nullptr);
    ASSERT_TRUE(inspect());
    const auto previous = output;
    const auto stats = cache->stats();
    const std::array<Resource, 2> missing{{{"prov_native"sv, ResourceType::twoda}, {"prov_empty"sv, ResourceType::twoda}}};
    EXPECT_FALSE(cache->describe_sources(missing, output, error));
    EXPECT_NE(error.find("prov_empty"), std::string::npos);
    EXPECT_NE(error.find("not been requested"), std::string::npos);
    EXPECT_EQ(output, previous);
    EXPECT_EQ(cache->stats(), stats);
    const std::array<Resource, 2> duplicate{{{"prov_native"sv, ResourceType::twoda}, {"PROV_NATIVE"sv, ResourceType::twoda}}};
    EXPECT_FALSE(cache->describe_sources(duplicate, output, error));
    EXPECT_NE(error.find("Duplicate"), std::string::npos);
    EXPECT_NE(error.find("prov_native"), std::string::npos);
    EXPECT_EQ(output, previous);
    std::vector<Resource> too_many(nwk::twoda_sources_limit + 1, missing[0]);
    EXPECT_FALSE(cache->describe_sources(too_many, output, error));
    EXPECT_NE(error.find("4096"), std::string::npos);
    EXPECT_EQ(output, previous);
    for (const auto& invalid : std::array<Resource, 4>{{{"prov_native"sv, ResourceType::png},
             {""sv, ResourceType::twoda}, {String(4096, 'n'), ResourceType::twoda},
             {StringView{"bad\0name", 8}, ResourceType::twoda}}}) {
        EXPECT_FALSE(cache->describe_sources(std::span{&invalid, 1}, output, error));
        EXPECT_LT(error.size(), 4096);
        EXPECT_EQ(output, previous);
    }
    ASSERT_TRUE(cache->describe_sources({}, output, error)) << error;
    EXPECT_TRUE(output.empty());
    EXPECT_TRUE(error.empty());
}

TEST_F(NativeTableSources, BoundsRecordedInputsWithoutPreventingLaterLoads)
{
    std::vector<Resource> selected;
    for (size_t i = 0; i < nwk::twoda_sources_limit; ++i) {
        selected.emplace_back("missing" + std::to_string(i), ResourceType::twoda);
        EXPECT_EQ(cache->get(selected.back()), nullptr);
    }
    ASSERT_TRUE(cache->describe_sources(selected, output, error)) << error;
    EXPECT_EQ(output.size(), nwk::twoda_sources_limit);
    const auto previous = output;
    EXPECT_EQ(cache->get(selected.front()), nullptr); // Existing failed record at capacity.
    ASSERT_TRUE(cache->describe_sources(selected, output, error)) << error;
    ASSERT_NE(cache->get("prov_native"), nullptr); // Overflow only disables inspection.
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("exceeded 4096 recorded inputs"), std::string::npos);
    EXPECT_NE(error.find("prov_native"), std::string::npos);
    EXPECT_EQ(output, previous);
    cache->clear();
    EXPECT_FALSE(cache->describe_sources({}, output, error));
    EXPECT_EQ(output, previous);
}

TEST_F(NativeTableSources, BoundsOwnedNamesIndependentlyOfRecordCount)
{
    std::vector<Resource> selected;
    for (size_t i = 0; i < 3500; ++i) {
        auto name = "missing" + std::to_string(i);
        name.resize(256, 'x');
        selected.emplace_back(name, ResourceType::twoda);
        EXPECT_EQ(cache->get(selected.back()), nullptr);
    }
    ASSERT_TRUE(cache->describe_sources(std::span{selected}.first(1), output, error)) << error;
    const auto previous = output;
    EXPECT_FALSE(cache->describe_sources(selected, output, error));
    EXPECT_NE(error.find("1 MiB"), std::string::npos);
    EXPECT_EQ(output, previous);
}

TEST_F(NativeTableSources, LargeInputAndOwnedOutputSurviveCacheAndServiceDestruction)
{
    std::string bytes = active_bytes;
    bytes.append(5 * 1024 * 1024, ' ');
    write("active/prov_native.2da", bytes);
    ASSERT_NE(cache->get("prov_native"), nullptr);
    ASSERT_TRUE(inspect()) << error;
    ASSERT_EQ(output.size(), 1);
    const auto expected = content_receipt(bytes);
    cache.reset();
    nwk::services().shutdown();
    EXPECT_EQ(output[0].resource, "prov_native");
    EXPECT_EQ(output[0].source, expected);
    EXPECT_TRUE(output[0].valid);
}

struct ThrowingTableContainer : Container {
    ThrowingTableContainer()
        : Container(nwk::global_allocator())
    {
    }
    const String label = "throwing_table";
    Resource resource{"prov_throw"sv, ResourceType::twoda};
    ContainerKey key;
    mutable size_t demand_count = 0;
    ResourceData demand(const ContainerKey*, size_t = SIZE_MAX) const override
    {
        ++demand_count;
        throw std::runtime_error("table test I/O failure");
    }
    const String& name() const override { return label; }
    const String& path() const override { return label; }
    size_t size() const override { return 1; }
    bool valid() const noexcept override { return true; }
    void visit(std::function<void(Resource, const ContainerKey*)> visitor) const override { visitor(resource, &key); }
};

TEST_F(NativeTableSources, ThrowingLoadsFenceEvidenceAndInspectionDoesNotDemand)
{
    ThrowingTableContainer container;
    auto& resources = nwk::resman();
    resources.unfreeze();
    ASSERT_TRUE(resources.add_custom_container(&container, false));
    resources.build_registry();
    ASSERT_NE(cache->get("prov_native"), nullptr);
    ASSERT_TRUE(inspect()) << error;
    const auto previous = output;
    EXPECT_FALSE(inspect("prov_throw"));
    EXPECT_EQ(container.demand_count, 0);
    EXPECT_EQ(output, previous);
    EXPECT_THROW(cache->get("prov_throw"), std::runtime_error);
    EXPECT_EQ(container.demand_count, 1);
    EXPECT_FALSE(inspect());
    EXPECT_NE(error.find("throwing load"), std::string::npos);
    EXPECT_NE(error.find("prov_throw"), std::string::npos);
    EXPECT_EQ(output, previous);
    ASSERT_NE(cache->get("prov_empty"), nullptr);
    EXPECT_FALSE(inspect("prov_empty"));
    EXPECT_EQ(output, previous);
}

TEST(NativeTableProfileSources, DescribesAlreadyLoadedItemPropertyInputs)
{
    ASSERT_NE(nwk::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto& cache = nwk::twodas();
    std::vector<Resource> selected{{"itempropdef"sv, ResourceType::twoda}, {"itemprops"sv, ResourceType::twoda},
        {"iprp_costtable"sv, ResourceType::twoda}, {"iprp_paramtable"sv, ResourceType::twoda}};
    std::vector<nwk::TwoDASourceDescription> output;
    std::string error;
    ASSERT_TRUE(cache.describe_sources(selected, output, error)) << error;
    for (const auto& [name, column] : std::array<std::pair<StringView, StringView>, 3>{{{"itempropdef", "SubTypeResRef"}, {"iprp_costtable", "Name"}, {"iprp_paramtable", "TableResRef"}}}) {
        const auto* table = cache.get(name); // Proven already loaded above.
        ASSERT_NE(table, nullptr);
        for (size_t row = 0; row < table->rows(); ++row) {
            if (const auto ref = table->get<StringView>(row, column)) {
                selected.emplace_back(*ref, ResourceType::twoda);
            }
        }
    }
    std::ranges::sort(selected, [](const auto& a, const auto& b) { return a < b; });
    selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
    const auto stats = cache.stats();
    ASSERT_TRUE(cache.describe_sources(selected, output, error)) << error;
    EXPECT_EQ(cache.stats(), stats);
    size_t bytes = 0, metadata_bytes = output.size() * sizeof(nwk::TwoDASourceDescription);
    for (const auto& row : output) {
        EXPECT_TRUE(row.valid) << row.resource;
        bytes += row.source.bytes;
        metadata_bytes += row.resource.size();
    }
    RecordProperty("resource_count", output.size());
    RecordProperty("source_bytes", bytes);
    RecordProperty("owned_metadata_payload_bytes", metadata_bytes);
}

} // namespace
