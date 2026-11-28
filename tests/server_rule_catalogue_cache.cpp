#include "server_rule_catalogue_fixtures.hpp"

#include <nw/server/rule_catalogue_cache.hpp>

#include <gtest/gtest.h>

#include <array>

namespace {
using namespace rule_test;

class RuleCatalogueReceiver : public ::testing::Test {
protected:
    RuleCatalogueCache cache;
    std::string error;

    bool install_manifest(RuleCatalogueManifestView value)
    {
        const ViewSnapshot received = std::move(value);
        const ViewTransferKey key{ViewKind::rule_catalogue_manifest, std::get<RuleCatalogueManifestView>(received).context};
        return install_rule_catalogue_manifests({&key, 1}, {&received, 1}, {&cache, 1}, error);
    }
    bool install_pages(RuleCataloguePagesView value)
    {
        const auto selected = requests(value);
        const ViewTransferKey key{ViewKind::rule_catalogue_pages, value.context};
        const ViewSnapshot received = std::move(value);
        return install_rule_catalogue_pages(key, selected, received, cache, error);
    }
    RecordPage read(uint32_t page)
    {
        const RuleCatalogueRequest request{cache.manifest().context.world, cache.manifest().generation, 1, page};
        RecordPage output;
        EXPECT_TRUE(read_cached_rule_catalogue_pages(cache, {&request, 1}, {&output, 1}, error)) << error;
        return output;
    }
};

TEST_F(RuleCatalogueReceiver, AcquiresOnlyRequestedSlotsAndReusesIndependentOwnedPages)
{
    ASSERT_TRUE(install_manifest(manifest())) << error;
    EXPECT_FALSE(cache.complete(0));
    EXPECT_FALSE(cache.complete(1));
    EXPECT_FALSE(cache.complete(2));
    const auto empty_bytes = cache.retained_bytes();
    const RuleCatalogueRequest missing{7, 9, 1, 0};
    RecordPage unchanged;
    unchanged.schema = "preserved";
    EXPECT_FALSE(read_cached_rule_catalogue_pages(cache, {&missing, 1}, {&unchanged, 1}, error));
    EXPECT_EQ(unchanged.schema, "preserved");
    auto last = pages(2);
    ASSERT_TRUE(install_pages(last)) << error;
    EXPECT_FALSE(cache.complete(1));
    EXPECT_GT(cache.retained_bytes(), empty_bytes);
    const auto last_size = cache.retained_bytes();
    ASSERT_TRUE(install_pages(last)) << error;
    EXPECT_EQ(cache.retained_bytes(), last_size);
    auto first = pages();
    first.context.subscription = 14;
    ASSERT_TRUE(install_pages(first)) << error;
    auto second = pages(1);
    second.context.subscription = 15;
    ASSERT_TRUE(install_pages(second)) << error;
    EXPECT_TRUE(cache.complete(1));
    const auto row = read(0);
    EXPECT_EQ(row.total, 260u);
    EXPECT_EQ(row.first, 0u);
    EXPECT_EQ(row.count, 128u);
    EXPECT_EQ(row.columns[5].offset, 128u);
    EXPECT_EQ(row.columns[4].offset, 128u);
    EXPECT_EQ(row.integers, first.pages[0].integers);
    EXPECT_EQ(row.strings, first.pages[0].strings);
    first.pages[0].strings[0] = "changed source";
    EXPECT_EQ(read(0), row);
    auto other_reader = read(0);
    other_reader.strings[0] = "changed reader";
    EXPECT_EQ(read(0), row);
    EXPECT_EQ(read(2).count, 4u);

    // Another connection acquires its own pages and completeness state.
    RuleCatalogueCache independent;
    const ViewSnapshot metadata = manifest();
    const ViewTransferKey key{ViewKind::rule_catalogue_manifest, manifest().context};
    ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&metadata, 1}, {&independent, 1}, error)) << error;
    EXPECT_FALSE(independent.complete(1));
    reset_rule_catalogue_caches({&cache, 1});
    EXPECT_TRUE(cache.manifest().catalogues.empty());
    EXPECT_EQ(cache.retained_bytes(), 0u);
    EXPECT_EQ(row.strings[0], "café 0");
    EXPECT_EQ(independent.manifest(), manifest());
}

TEST_F(RuleCatalogueReceiver, RejectsChangedPagesDuplicateKeysStaleAndUnrequestedRepliesAtomically)
{
    ASSERT_TRUE(install_manifest(manifest())) << error;
    ASSERT_TRUE(install_pages(pages())) << error;
    const auto before = read(0);
    const auto bytes = cache.retained_bytes();
    auto bad = pages();
    bad.pages[0].reals[0] = -0.0f;
    EXPECT_FALSE(install_pages(bad)); // Bit-exact immutable values, including signed zero.
    EXPECT_EQ(read(0), before);
    bad = pages(1);
    bad.pages[0].integers[0] = before.integers[0];
    EXPECT_FALSE(install_pages(bad));
    EXPECT_NE(error.find("Repeated rule key"), error.npos) << error;
    EXPECT_EQ(cache.retained_bytes(), bytes);
    bad = pages(1);
    bad.context.subscription = 11;
    EXPECT_FALSE(install_pages(bad));
    bad = pages(1);
    bad.context.sequence = 0;
    EXPECT_FALSE(install_pages(bad));
    bad = pages(1);
    bad.generation = 8;
    EXPECT_FALSE(install_pages(bad));
    const auto good = pages(1);
    ViewSnapshot received = good;
    auto key = ViewTransferKey{ViewKind::rule_catalogue_pages, good.context};
    ++key.context.subscription;
    EXPECT_FALSE(install_rule_catalogue_pages(key, requests(good), received, cache, error));
    key = {ViewKind::rule_catalogue_pages, good.context};
    auto selected = requests(good);
    ++selected[0].page;
    EXPECT_FALSE(install_rule_catalogue_pages(key, selected, received, cache, error));
    received = manifest();
    EXPECT_FALSE(install_rule_catalogue_pages(key, requests(good), received, cache, error));
    EXPECT_EQ(cache.retained_bytes(), bytes);
    EXPECT_EQ(read(0), before);
    EXPECT_FALSE(cache.complete(1));

    auto batch = pages(1);
    batch.pages.push_back(pages(2).pages[0]);
    batch.pages[1].integers[0] = before.integers[0];
    EXPECT_FALSE(install_pages(batch));
    const RuleCatalogueRequest absent{7, 9, 1, 1};
    RecordPage output = before;
    EXPECT_FALSE(read_cached_rule_catalogue_pages(cache, {&absent, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
    ASSERT_TRUE(install_pages(good)) << error;
}

TEST_F(RuleCatalogueReceiver, ManifestRefreshPreservesGenerationAndReplacementInvalidatesOldValues)
{
    ASSERT_TRUE(install_manifest(manifest())) << error;
    ASSERT_TRUE(install_pages(pages())) << error;
    const auto before = read(0);
    const auto bytes = cache.retained_bytes();
    ASSERT_TRUE(install_manifest(manifest())) << error;
    EXPECT_EQ(cache.retained_bytes(), bytes);
    auto fresh = manifest();
    fresh.context.subscription = 12;
    ASSERT_TRUE(install_manifest(fresh)) << error;
    EXPECT_EQ(read(0), before);
    EXPECT_EQ(cache.retained_bytes(), bytes);
    EXPECT_FALSE(install_pages(pages(1))); // Old parent manifest.
    auto second = pages(1);
    second.context.subscription = 13;
    second.manifest_subscription = 12;
    ASSERT_TRUE(install_pages(second)) << error;
    auto changed = fresh;
    changed.context.subscription = 14;
    changed.catalogues[0].total = 259;
    EXPECT_FALSE(install_manifest(changed));
    EXPECT_EQ(read(0), before);
    ++changed.generation;
    ASSERT_TRUE(install_manifest(changed)) << error;
    EXPECT_FALSE(cache.complete(1));
    const RuleCatalogueRequest stale{7, 9, 1, 0};
    RecordPage output = before;
    EXPECT_FALSE(read_cached_rule_catalogue_pages(cache, {&stale, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
    EXPECT_FALSE(install_manifest(fresh));
    auto restart = changed;
    restart.context.world = 8;
    ++restart.context.subscription;
    EXPECT_FALSE(install_manifest(restart));
    reset_rule_catalogue_caches({&cache, 1});
    ASSERT_TRUE(install_manifest(restart)) << error;
    EXPECT_EQ(cache.manifest().context.world, 8u);
}

TEST_F(RuleCatalogueReceiver, ManifestBatchFailurePreservesAllConnectionsAndEmptyCataloguesNeedTheirPage)
{
    std::array<RuleCatalogueCache, 2> caches;
    const auto metadata = manifest();
    const std::array keys{ViewTransferKey{ViewKind::rule_catalogue_manifest, metadata.context},
        ViewTransferKey{ViewKind::rule_catalogue_manifest, metadata.context}};
    std::array<ViewSnapshot, 2> views{metadata, metadata};
    ASSERT_TRUE(install_rule_catalogue_manifests(keys, views, caches, error)) << error;
    auto changed = metadata;
    ++changed.generation;
    ++changed.context.subscription;
    auto changed_keys = keys;
    for (auto& key : changed_keys) {
        key.context = changed.context;
    }
    views[0] = changed;
    changed.catalogues[0].columns[0].offset = 1;
    views[1] = changed;
    EXPECT_FALSE(install_rule_catalogue_manifests(changed_keys, views, caches, error));
    EXPECT_EQ(caches[0].manifest(), metadata);
    EXPECT_EQ(caches[1].manifest(), metadata);
    auto empty = metadata;
    empty.catalogues[0].total = 0;
    ASSERT_TRUE(install_manifest(empty)) << error;
    EXPECT_FALSE(cache.complete(1));
    auto empty_page = pages();
    empty_page.pages = {{1, 0}};
    ASSERT_TRUE(install_pages(empty_page)) << error;
    EXPECT_TRUE(cache.complete(1));
    EXPECT_EQ(read(0).count, 0u);
}

TEST_F(RuleCatalogueReceiver, RetainedAndReadBudgetsRejectWithoutDiscardingAcquiredPages)
{
    auto metadata = manifest();
    metadata.catalogues[0].total = 4096;
    ASSERT_TRUE(install_manifest(metadata)) << error;
    auto value = pages();
    for (size_t i = 0; i < 128; ++i) {
        value.pages[0].strings[i].assign(5000, 'x');
    }
    uint32_t installed = 0;
    for (uint32_t p = 0; p < 32; ++p) {
        value.context.subscription = 11 + p;
        value.pages[0].page = p;
        for (size_t i = 0; i < 128; ++i) {
            value.pages[0].integers[i] = int32_t(p * 128 + i);
        }
        const auto before = cache.retained_bytes();
        if (!install_pages(value)) {
            EXPECT_NE(error.find("storage limit"), error.npos) << error;
            EXPECT_EQ(cache.retained_bytes(), before);
            break;
        }
        ++installed;
    }
    EXPECT_GT(installed, 1u);
    EXPECT_LT(installed, 32u);
    EXPECT_LE(cache.retained_bytes(), rule_catalogue_cache_bytes_limit);
    EXPECT_FALSE(cache.complete(1));
    const auto first = read(0);
    EXPECT_EQ(first.strings[0].size(), 5000u);
    const std::array requests{RuleCatalogueRequest{7, 9, 1, 0}, RuleCatalogueRequest{7, 9, 1, 1}};
    std::array<RecordPage, 2> output{first, first};
    const auto saved = output;
    EXPECT_FALSE(read_cached_rule_catalogue_pages(cache, requests, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_NE(error.find("storage limit"), error.npos) << error;
}

TEST_F(RuleCatalogueReceiver, MaximumManifestSlotsAndBatchStagingRemainBounded)
{
    auto metadata = manifest();
    auto row = metadata.catalogues[0];
    row.total = record_snapshot_rows_limit;
    row.columns.clear();
    for (size_t i = 0; i < record_snapshot_fields_limit; ++i) {
        row.columns.push_back({std::string(250, 'n') + std::to_string(i), std::string(256, 't'), std::string(256, 'e')});
    }
    metadata.catalogues.clear();
    for (uint32_t i = 0; i < rule_catalogues_limit; ++i) {
        row.name = "catalogue" + std::to_string(100 + i);
        metadata.catalogues.push_back(row);
    }
    ASSERT_TRUE(install_manifest(metadata)) << error;
    EXPECT_FALSE(cache.complete(16));
    EXPECT_FALSE(cache.complete(17));
    EXPECT_GT(cache.retained_bytes(), 1024 * 1024u);
    EXPECT_LE(cache.retained_bytes(), rule_catalogue_cache_bytes_limit);
    std::array<RuleCatalogueCache, 16> caches;
    std::array<ViewSnapshot, 16> received;
    std::array<ViewTransferKey, 16> keys;
    received.fill(metadata);
    keys.fill({ViewKind::rule_catalogue_manifest, metadata.context});
    EXPECT_FALSE(install_rule_catalogue_manifests(keys, received, caches, error));
    EXPECT_NE(error.find("storage limit"), error.npos) << error;
    for (const auto& state : caches) {
        EXPECT_EQ(state.retained_bytes(), 0u);
        EXPECT_EQ(state.manifest().generation, 0u);
    }
}
} // namespace
