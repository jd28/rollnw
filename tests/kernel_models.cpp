#include <gtest/gtest.h>

#include <nw/kernel/ModelCache.hpp>
#include <nw/log.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <array>
#include <fstream>
#include <limits>

namespace nwk = nw::kernel;

TEST(KernelModels, Load)
{
    auto* model1 = nwk::models().load("c_orcus");
    EXPECT_TRUE(model1);
    auto* model2 = nwk::models().load("c_orcus");
    EXPECT_EQ(model1, model2);

    // [NOTE] There are two references to Orcus above.
    nwk::models().release("c_orcus");
    EXPECT_EQ(nwk::models().map_.size(), 1);
    nwk::models().release("c_orcus");
    EXPECT_EQ(nwk::models().map_.size(), 0);
}

namespace {
using namespace nw;
using namespace std::literals;
namespace fs = std::filesystem;

class KernelModelGenerations : public ::testing::Test {
protected:
    fs::path directory;
    std::unique_ptr<kernel::ModelCache> cache;

    static std::string model(std::string_view name, std::string_view parent = "NULL")
    {
        return "newmodel " + std::string{name} + "\nsetsupermodel " + std::string{name} + " " + std::string{parent}
        + "\nbeginmodelgeom " + std::string{name} + "\nnode dummy root\nparent NULL\nendnode\nendmodelgeom "
            + std::string{name} + "\ndonemodel " + std::string{name} + "\n";
    }
    void write(std::string_view filename, std::string_view bytes)
    {
        std::ofstream file{directory / filename, std::ios::binary};
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(file);
    }
    void publish()
    {
        std::string error;
        ASSERT_TRUE(kernel::resman().refresh_module_resources(error)) << error;
    }
    void SetUp() override
    {
        // Isolate the global resource service used by the normal model loader.
        kernel::services().shutdown();
        kernel::services().start();
        cache = std::make_unique<kernel::ModelCache>(kernel::global_allocator());
        directory = fs::temp_directory_path() / "rollnw-model-generations" / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(directory);
        fs::create_directories(directory);
        write("module.ifo.json", "{}");
        write("cache_source.mdl", model("first"));
        auto& resources = kernel::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.load_module(directory));
        resources.build_registry();
    }
    void TearDown() override
    {
        cache.reset();
        kernel::resman().unload_module();
        fs::remove_all(directory);
    }
};

TEST_F(KernelModelGenerations, PublicationReplacesNewLoadsWhileEveryPinnedVersionRemainsValid)
{
    auto* first = cache->load("cache_source");
    ASSERT_TRUE(first);
    ASSERT_EQ(first->model.name, "first");
    EXPECT_EQ(cache->load("cache_source"), first);
    EXPECT_TRUE(cache->map_.at("cache_source").retired_.empty());
    write("cache_source.mdl", model("second"));
    publish();
    auto* second = cache->load("cache_source");
    ASSERT_TRUE(second);
    EXPECT_NE(first, second);
    EXPECT_EQ(first->model.name, "first");
    EXPECT_EQ(second->model.name, "second");
    write("cache_source.mdl", model("third"));
    publish();
    auto* third = cache->load("cache_source");
    ASSERT_TRUE(third);
    EXPECT_NE(third, second);
    EXPECT_EQ(third->model.name, "third");
    EXPECT_EQ(cache->map_.at("cache_source").retired_.size(), 2u);
    // Name-only release can represent either old or new users. Retain all
    // versions while any pin remains, including out-of-acquisition-order release.
    const std::array release{"cache_source"sv, "cache_source"sv, "cache_source"sv};
    cache->release_models(release);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 1u);
    EXPECT_EQ(first->model.name, "first");
    EXPECT_EQ(second->model.name, "second");
    EXPECT_EQ(third->model.name, "third");
    cache->release("cache_source");
    EXPECT_TRUE(cache->map_.empty());
    cache->release_models(release);
    EXPECT_TRUE(cache->map_.empty());
}

TEST_F(KernelModelGenerations, FreshRootParseBindsChangedSupermodelsEvenWhenRootBytesAreUnchanged)
{
    write("cache_source.mdl", model("root", "cache_parent"));
    write("cache_parent.mdl", model("old_parent"));
    publish();
    auto* first = cache->load("cache_source");
    ASSERT_TRUE(first);
    ASSERT_TRUE(first->model.supermodel);
    EXPECT_EQ(first->model.supermodel->model.name, "old_parent");
    write("cache_parent.mdl", model("new_parent"));
    publish();
    auto* second = cache->load("cache_source");
    ASSERT_TRUE(second);
    ASSERT_TRUE(second->model.supermodel);
    EXPECT_EQ(second->model.supermodel->model.name, "new_parent");
    EXPECT_EQ(first->model.supermodel->model.name, "old_parent");
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 2u);
}

TEST_F(KernelModelGenerations, MissingOrMalformedReplacementsNeverReturnStaleBytesOrAcquirePins)
{
    auto* first = cache->load("cache_source");
    ASSERT_TRUE(first);
    for (const auto bytes : {""sv, "not a model"sv}) {
        write("cache_source.mdl", bytes);
        publish();
        EXPECT_EQ(cache->load("cache_source"), nullptr);
        EXPECT_EQ(first->model.name, "first");
        EXPECT_EQ(cache->map_.at("cache_source").refcount_, 1u);
        EXPECT_TRUE(cache->map_.at("cache_source").retired_.empty());
    }
    fs::remove(directory / "cache_source.mdl");
    publish();
    EXPECT_EQ(cache->load("cache_source"), nullptr);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 1u);
    write("cache_source.mdl", model("recovered"));
    publish();
    auto* recovered = cache->load("cache_source");
    ASSERT_TRUE(recovered);
    EXPECT_EQ(recovered->model.name, "recovered");
    EXPECT_EQ(first->model.name, "first");
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 2u);
}

TEST_F(KernelModelGenerations, BatchesReportIndependentRowsAndCapacityRejectionIsAtomic)
{
    const std::array names{"cache_source"sv, "zz_missing_source"sv, "cache_source"sv, ""sv};
    std::array<model::Mdl*, 4> output{};
    EXPECT_FALSE(cache->load_models(names, std::span{output}.first(3)));
    EXPECT_TRUE(cache->map_.empty());
    EXPECT_FALSE(cache->load_models(names, output));
    ASSERT_TRUE(output[0]);
    EXPECT_EQ(output[1], nullptr);
    EXPECT_EQ(output[2], output[0]);
    EXPECT_EQ(output[3], nullptr);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 2u);
    const auto previous = output;
    EXPECT_FALSE(cache->load_models(std::span{names}.first(3), output));
    EXPECT_EQ(output, previous);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 2u);
    cache->release_models(names);
    EXPECT_TRUE(cache->map_.empty());
    EXPECT_TRUE(cache->load_models({}, {}));
    const std::string overlong(Resref::maximum_size + 1, 'x');
    EXPECT_EQ(cache->load(overlong), nullptr);
    EXPECT_TRUE(cache->map_.empty());
}

TEST_F(KernelModelGenerations, PinExhaustionDoesNotWrapOrReplaceAnExistingBorrow)
{
    auto* first = cache->load("cache_source");
    ASSERT_TRUE(first);
    auto& payload = cache->map_.at("cache_source");
    payload.refcount_ = std::numeric_limits<uint32_t>::max();
    EXPECT_EQ(cache->load("cache_source"), nullptr);
    write("cache_source.mdl", model("replacement"));
    publish();
    EXPECT_EQ(cache->load("cache_source"), nullptr);
    EXPECT_EQ(payload.refcount_, std::numeric_limits<uint32_t>::max());
    EXPECT_EQ(payload.original_.get(), first);
    EXPECT_TRUE(payload.retired_.empty());
    payload.refcount_ = 1;
    cache->release("cache_source");
    EXPECT_TRUE(cache->map_.empty());
}

TEST_F(KernelModelGenerations, ServiceGenerationAlsoInvalidatesTheCurrentSource)
{
    auto* first = cache->load("cache_source");
    ASSERT_TRUE(first);
    // Exercise the saved-service-generation comparison without destroying the
    // allocator and resource services supporting these outstanding borrows.
    --cache->map_.at("cache_source").service_generation_;
    auto* second = cache->load("cache_source");
    ASSERT_TRUE(second);
    EXPECT_NE(first, second);
    EXPECT_EQ(first->model.name, "first");
    EXPECT_EQ(second->model.name, "first");
    EXPECT_EQ(cache->map_.at("cache_source").service_generation_, kernel::services().generation());
}
TEST_F(KernelModelGenerations, SharedAcquisitionsReuseCurrentSourcesAndRetireOnlyWhileOwned)
{
    const std::array names{"cache_source"sv, "cache_source"sv};
    std::array<std::shared_ptr<const model::Mdl>, 2> first;
    ASSERT_TRUE(cache->acquire_models(names, first));
    ASSERT_TRUE(first[0]);
    EXPECT_EQ(first[0], first[1]);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 0u);
    const auto old = std::weak_ptr{first[0]};
    write("cache_source.mdl", model("second"));
    publish();
    auto second = cache->acquire("cache_source");
    ASSERT_TRUE(second);
    EXPECT_NE(second, first[0]);
    EXPECT_EQ(first[0]->model.name, "first");
    EXPECT_EQ(second->model.name, "second");
    EXPECT_TRUE(cache->map_.at("cache_source").retired_.empty());
    first = {};
    EXPECT_TRUE(old.expired());
    const auto retained = std::weak_ptr{second};
    second.reset();
    EXPECT_FALSE(retained.expired()); // Current source remains cached for reuse.
    second = cache->acquire("cache_source");
    EXPECT_EQ(second, retained.lock());
    cache->clear();
    EXPECT_FALSE(retained.expired());
    EXPECT_EQ(second->model.name, "second");
    second.reset();
    EXPECT_TRUE(retained.expired());
}

TEST_F(KernelModelGenerations, SharedAndLegacyUsersCanOverlapAcrossPublicationAndFinalNameRelease)
{
    auto first = cache->acquire("cache_source");
    auto* raw = cache->load("cache_source");
    ASSERT_TRUE(first);
    ASSERT_EQ(first.get(), raw);
    write("cache_source.mdl", model("second"));
    publish();
    auto second = cache->acquire("cache_source");
    ASSERT_TRUE(second);
    const auto old = std::weak_ptr{first};
    first.reset();
    EXPECT_FALSE(old.expired());
    ASSERT_EQ(cache->map_.at("cache_source").retired_.size(), 1u);
    EXPECT_EQ(cache->map_.at("cache_source").retired_[0].get(), raw);
    EXPECT_EQ(raw->model.name, "first");
    EXPECT_EQ(second->model.name, "second");
    cache->release("cache_source");
    EXPECT_TRUE(cache->map_.empty());
    EXPECT_TRUE(old.expired());
    EXPECT_EQ(second->model.name, "second");
}

TEST_F(KernelModelGenerations, SharedBatchesPreserveCapacityFailureAndReportFailedRowsWithoutPins)
{
    const std::array names{"cache_source"sv, "zz_missing_source"sv};
    std::array<std::shared_ptr<const model::Mdl>, 2> output;
    EXPECT_FALSE(cache->acquire_models(names, output));
    ASSERT_TRUE(output[0]);
    EXPECT_FALSE(output[1]);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 0u);
    const auto previous = output[0];
    EXPECT_FALSE(cache->acquire_models(std::span{names}.first(1), output));
    EXPECT_EQ(output[0], previous);
    write("cache_source.mdl", "invalid");
    publish();
    EXPECT_FALSE(cache->acquire("cache_source"));
    EXPECT_EQ(previous->model.name, "first");
    EXPECT_TRUE(cache->map_.at("cache_source").retired_.empty());
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 0u);
    EXPECT_TRUE(cache->acquire_models({}, {}));
}

TEST_F(KernelModelGenerations, ResidentBatchesKeepSuccessfulSourcesAfterLegacyUsersRelease)
{
    const std::array names{"cache_source"sv, "missing_preload"sv, "cache_source"sv, ""sv};
    EXPECT_FALSE(cache->retain_models(names));
    ASSERT_EQ(cache->map_.size(), 1u);
    EXPECT_TRUE(cache->map_.at("cache_source").resident_);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 0u);
    const auto source = std::weak_ptr{cache->map_.at("cache_source").original_};
    const auto* first = cache->load("cache_source");
    ASSERT_TRUE(first);
    cache->release("cache_source");
    EXPECT_FALSE(source.expired());
    EXPECT_EQ(cache->load("cache_source"), first);
    cache->release("cache_source");
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 0u);
    EXPECT_TRUE(cache->retain_models({}));
    cache->clear();
    EXPECT_TRUE(source.expired());
}

TEST_F(KernelModelGenerations, ResidencyDoesNotRetainSupersededVersionsAfterTheirLastPin)
{
    const std::array names{"cache_source"sv};
    ASSERT_TRUE(cache->retain_models(names));
    const auto old = std::weak_ptr{cache->map_.at("cache_source").original_};
    const auto* raw = cache->load("cache_source");
    write("cache_source.mdl", model("replacement"));
    publish();
    ASSERT_TRUE(cache->retain_models(names));
    EXPECT_EQ(raw->model.name, "first");
    ASSERT_EQ(cache->map_.at("cache_source").retired_.size(), 1u);
    EXPECT_EQ(cache->map_.at("cache_source").original_->model.name, "replacement");
    cache->release("cache_source");
    EXPECT_TRUE(old.expired());
    ASSERT_EQ(cache->map_.size(), 1u);
    EXPECT_TRUE(cache->map_.at("cache_source").retired_.empty());
    EXPECT_TRUE(cache->map_.at("cache_source").resident_);
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 0u);
    write("cache_source.mdl", "malformed");
    publish();
    EXPECT_FALSE(cache->retain_models(names));
    EXPECT_FALSE(cache->acquire("cache_source")); // No stale replacement fallback.
    EXPECT_EQ(cache->map_.at("cache_source").refcount_, 0u);
    write("cache_source.mdl", model("recovered"));
    publish();
    ASSERT_TRUE(cache->retain_models(names));
    EXPECT_EQ(cache->map_.at("cache_source").original_->model.name, "recovered");
    EXPECT_TRUE(cache->map_.at("cache_source").retired_.empty());
}
} // namespace
