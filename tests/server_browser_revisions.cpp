#include "../tools/client/browser_session.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <fstream>

namespace {
using namespace nw::server;
using namespace nw::toolset;
namespace fs = std::filesystem;

class BrowserRevisions : public ::testing::Test {
protected:
    fs::path root;
    BrowserSession session;
    std::vector<CatalogResource> rows;

    void SetUp() override
    {
        root = fs::temp_directory_path() / "rollnw-browser-revisions" / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(root);
        start();
    }
    void TearDown() override
    {
        close_browser_session(session);
        fs::remove_all(root);
    }
    void start()
    {
        std::string error;
        ASSERT_TRUE(start_browser_session(session, root, error)) << error;
        session.dependencies.world = 7;
        session.phase = BrowserPhase::dependencies;
    }
    void initialize(uint32_t count = 5, uint32_t prefix = UINT32_MAX)
    {
        rows.clear();
        for (uint32_t id = 1; id <= count; ++id) {
            rows.push_back({id, 8, 10, std::to_string(id) + ".txt", "Original " + std::to_string(id), "binary", id == 1});
        }
        rows[1].path = "areas/example.caf.json";
        rows[1].format = "json";
        rows[2].path = "areas/example.caf.json.tiles";
        rows[2].format = "tiles";
        BrowserMessage ready{.kind = BrowserMessageKind::ready, .world = 7, .generation = 11, .total = count};
        ASSERT_TRUE(accept(ready));
        const auto limit = std::min(count, prefix);
        while (session.catalog.size() < limit) {
            auto request = next_browser_request(session);
            ASSERT_TRUE(request);
            const auto size = std::min<uint32_t>(browser_page_size, limit - request->offset);
            ASSERT_TRUE(accept(page(*request, size)));
        }
        if (limit == count) {
            session.phase = BrowserPhase::ready;
            session.queued.clear();
        }
        session.changed = false;
    }
    bool accept(const BrowserMessage& message)
    {
        return accept_browser_messages(session, {&message, 1});
    }
    BrowserMessage patch(std::vector<ResourcePatchRow> changes)
    {
        BrowserMessage result{.kind = BrowserMessageKind::resource_patch, .world = 7, .generation = 11};
        result.previous_revision = session.content_revision;
        result.content_revision = session.content_revision + 1;
        result.patches = std::move(changes);
        return result;
    }
    BrowserMessage page(const BrowserMessage& request, uint32_t count)
    {
        BrowserMessage result{.kind = BrowserMessageKind::catalog, .world = 7, .generation = 11, .request = request.request, .offset = request.offset, .total = static_cast<uint32_t>(rows.size())};
        result.content_revision = request.content_revision;
        if (request.offset > rows.size() || count > rows.size() - request.offset) {
            ADD_FAILURE() << "Invalid fixture catalog page";
            return result;
        }
        result.catalog.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            result.catalog.push_back(rows.at(request.offset + i));
        }
        return result;
    }
    BrowserMessage chunks(const BrowserMessage& request, std::span<const std::string> bytes)
    {
        BrowserMessage result{.kind = BrowserMessageKind::chunks, .world = 7, .generation = 11, .request = request.request};
        result.content_revision = request.content_revision;
        EXPECT_EQ(bytes.size(), request.resources.size());
        for (size_t i = 0; i < std::min(bytes.size(), request.resources.size()); ++i) {
            result.chunks.push_back({request.resources[i].id, request.resources[i].offset, bytes[i]});
        }
        return result;
    }
    BrowserMessage retry(const BrowserMessage& request)
    {
        BrowserMessage result{.kind = BrowserMessageKind::resource_retry, .world = 7, .generation = 11, .request = request.request};
        result.previous_revision = request.content_revision;
        result.content_revision = session.revision_update ? session.revision_update->content_revision : session.content_revision;
        return result;
    }
    fs::path file(uint32_t id)
    {
        return session.catalog[id - 1].format == "tiles" ? session.directory / "minimaps" / (std::to_string(id) + ".json")
                                                         : session.resources_path / session.catalog[id - 1].path;
    }
    void write(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output{path, std::ios::binary};
        output << bytes;
        output.close();
        ASSERT_TRUE(output.good());
    }
    std::string read(const fs::path& path)
    {
        std::ifstream input{path, std::ios::binary};
        return {std::istreambuf_iterator<char>{input}, {}};
    }
    void complete(uint32_t id, bool published = false)
    {
        write(file(id), "12345678");
        session.received[id - 1] = 8;
        session.complete[id - 1] = 1;
        session.published[id - 1] = published;
        session.references_checked[id - 1] = 1;
    }
    void partial(uint32_t id, std::string_view bytes)
    {
        write(session.directory / "incomplete" / std::to_string(id), bytes);
        session.received[id - 1] = static_cast<uint32_t>(bytes.size());
    }
    BrowserMessage request(std::span<const uint32_t> ids)
    {
        EXPECT_TRUE(request_browser_resources(session, ids));
        auto result = next_browser_request(session);
        EXPECT_TRUE(result);
        return result.value_or(BrowserMessage{});
    }
    void acknowledge()
    {
        const auto sequence = session.sequence;
        auto ack = next_browser_request(session);
        ASSERT_TRUE(ack);
        EXPECT_EQ(ack->kind, BrowserMessageKind::revision_ack);
        EXPECT_EQ(ack->request, 0u);
        EXPECT_EQ(ack->content_revision, session.content_revision);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_FALSE(session.pending);
    }
};

TEST_F(BrowserRevisions, LabelUpdatesPreserveNamespaceCompletedAssetsAndMinimaps)
{
    initialize();
    complete(2);
    complete(3);
    complete(4, true);
    session.completed_maps = {3};
    const auto image = session.directory / "minimaps" / "example.png";
    write(image, "derived image");
    const auto update = patch({{2, 8, "Renamed area", false}, {3, 8, "Renamed area", false}});
    ASSERT_TRUE(accept(update)) << session.diagnostic;
    EXPECT_EQ(session.content_revision, 2u);
    EXPECT_EQ(session.generation, 11u);
    EXPECT_EQ(session.phase, BrowserPhase::ready);
    EXPECT_EQ(session.catalog[1].name, "Renamed area");
    EXPECT_EQ(session.catalog[2].name, "Renamed area");
    EXPECT_EQ(read(file(2)), "12345678");
    EXPECT_EQ(read(file(3)), "12345678");
    EXPECT_EQ(read(file(4)), "12345678");
    EXPECT_EQ(read(image), "derived image");
    EXPECT_EQ(session.completed_maps, (std::vector<uint32_t>{3}));
    EXPECT_TRUE(session.complete[1] && session.complete[2] && session.published[3]);
    acknowledge();
    EXPECT_FALSE(next_browser_request(session));
}

TEST_F(BrowserRevisions, TileContentUpdatesInvalidateSourceWithoutWorkspaceRefreshOrAutomaticDownload)
{
    initialize();
    complete(3);
    session.completed_maps = {3};
    const auto image = session.directory / "minimaps" / "prior.png";
    write(image, "complete image");
    session.changed = false;
    ASSERT_TRUE(accept(patch({{3, 2, session.catalog[2].name, true}}))) << session.diagnostic;
    EXPECT_FALSE(session.changed);
    EXPECT_FALSE(session.complete[2]);
    EXPECT_FALSE(fs::exists(file(3)));
    EXPECT_TRUE(session.completed_maps.empty());
    EXPECT_EQ(read(image), "complete image");
    EXPECT_TRUE(session.queued.empty());
    acknowledge();
    EXPECT_FALSE(next_browser_request(session));
    ASSERT_TRUE(accept(patch({{3, 2, "Changed label", false}}))) << session.diagnostic;
    EXPECT_TRUE(session.changed);
}

TEST_F(BrowserRevisions, ContentOnlyRevisionsLeaveTheActivePropertyEditorMounted)
{
    initialize();
    complete(2);
    ASSERT_TRUE(accept(patch({{2, 12, session.catalog[1].name, true},
        {4, 9, session.catalog[3].name, true}})))
        << session.diagnostic;
    EXPECT_FALSE(session.changed);
    EXPECT_EQ(session.catalog[1].size, 12u);
    EXPECT_EQ(session.catalog[3].size, 9u);
    EXPECT_FALSE(session.complete[1]);
    EXPECT_FALSE(fs::exists(file(2)));
    acknowledge();
    ASSERT_TRUE(accept(patch({{2, 12, "Renamed area", false}}))) << session.diagnostic;
    EXPECT_TRUE(session.changed);
}

TEST_F(BrowserRevisions, ChangedUnacquiredDocumentsDoNotDownloadAutomatically)
{
    initialize();
    ASSERT_TRUE(accept(patch({{2, 2, "Changed area", true}}))) << session.diagnostic;
    EXPECT_EQ(session.catalog[1].size, 2u);
    EXPECT_FALSE(fs::exists(file(2)));
    EXPECT_TRUE(session.queued.empty());
    acknowledge();
    EXPECT_FALSE(next_browser_request(session));
}

TEST_F(BrowserRevisions, MixedPartialBatchRestartsChangedMemberAndPreservesUnchangedOffsets)
{
    initialize();
    partial(2, "abcde");
    partial(4, "ab");
    const std::array<uint32_t, 2> ids{2, 4};
    const auto old = request(ids);
    ASSERT_TRUE(accept(patch({{2, 2, "Shrunk area", true}}))) << session.diagnostic;
    EXPECT_FALSE(fs::exists(session.directory / "incomplete" / "2"));
    EXPECT_EQ(read(session.directory / "incomplete" / "4"), "ab");
    EXPECT_EQ(session.received[1], 0u);
    EXPECT_EQ(session.received[3], 2u);
    acknowledge();
    EXPECT_FALSE(next_browser_request(session)); // Exact retired reply still outstanding.
    const std::array<std::string, 2> stale{"fgh", "cdefgh"};
    ASSERT_TRUE(accept(chunks(old, stale))) << session.diagnostic;
    const auto fresh = next_browser_request(session);
    ASSERT_TRUE(fresh);
    ASSERT_EQ(fresh->resources.size(), 2u);
    EXPECT_EQ(fresh->content_revision, 2u);
    EXPECT_EQ(fresh->resources[0].offset, 0u);
    EXPECT_EQ(fresh->resources[1].offset, 2u);
    const std::array<std::string, 2> current{"NN", "cdefgh"};
    ASSERT_TRUE(accept(chunks(*fresh, current))) << session.diagnostic;
    EXPECT_EQ(read(file(2)), "NN");
    EXPECT_EQ(read(file(4)), "abcdefgh");
}

TEST_F(BrowserRevisions, PrefixPaginationAppliesKnownRowsAndRetriesTheSameOffset)
{
    initialize(30, 24);
    const auto old = next_browser_request(session);
    ASSERT_TRUE(old);
    ASSERT_EQ(old->offset, 24u);
    const auto stale = page(*old, 6);
    ASSERT_TRUE(accept(patch({{2, 8, "Prefix name", false}, {29, 12, "Suffix name", true}}))) << session.diagnostic;
    EXPECT_EQ(session.catalog.size(), 24u);
    EXPECT_EQ(session.catalog[1].name, "Prefix name");
    acknowledge();
    ASSERT_TRUE(accept(stale)) << session.diagnostic;
    const auto fresh = next_browser_request(session);
    ASSERT_TRUE(fresh);
    EXPECT_EQ(fresh->offset, 24u);
    EXPECT_EQ(fresh->content_revision, 2u);
    rows[28].name = "Suffix name";
    rows[28].size = 12;
    ASSERT_TRUE(accept(page(*fresh, 6))) << session.diagnostic;
    EXPECT_EQ(session.catalog.size(), 30u);
    EXPECT_EQ(session.catalog[1].name, "Prefix name");
    EXPECT_EQ(session.catalog[28].name, "Suffix name");
    EXPECT_EQ(session.catalog[28].size, 12u);
    EXPECT_EQ(session.phase, BrowserPhase::assets);
    EXPECT_EQ(session.generation, 11u);
}

TEST_F(BrowserRevisions, PublishedConsumerKeepsOldBytesAndMetadataUntilExplicitRelease)
{
    initialize();
    complete(2, true);
    complete(4, true);
    const auto path = file(2);
    std::ifstream consumer{path, std::ios::binary};
    ASSERT_TRUE(consumer.good());
    ASSERT_TRUE(accept(patch({{2, 2, "New name", true}}))) << session.diagnostic;
    EXPECT_EQ(session.invalidation_resources, (std::vector<uint32_t>{2}));
    EXPECT_NE(session.diagnostic.find("consumers"), std::string::npos);
    EXPECT_EQ(session.content_revision, 1u);
    EXPECT_EQ(session.catalog[1].name, "Original 2");
    EXPECT_EQ(session.catalog[1].size, 8u);
    EXPECT_EQ(read(path), "12345678");
    EXPECT_TRUE(session.complete[1] && session.published[1]);
    EXPECT_FALSE(next_browser_request(session));
    const uint32_t wrong = 4, released = 2;
    std::string error;
    EXPECT_FALSE(complete_browser_invalidations(session, {&wrong, 1}, error));
    EXPECT_EQ(read(path), "12345678");
    consumer.close();
    ASSERT_TRUE(complete_browser_invalidations(session, {&released, 1}, error)) << error;
    EXPECT_FALSE(fs::exists(path));
    EXPECT_EQ(session.content_revision, 2u);
    EXPECT_EQ(session.catalog[1].name, "New name");
    EXPECT_FALSE(session.complete[1] || session.published[1]);
    EXPECT_EQ(read(file(4)), "12345678");
    EXPECT_TRUE(session.published[3]);
    EXPECT_TRUE(session.diagnostic.empty());
    acknowledge();
    EXPECT_FALSE(next_browser_request(session));
}

TEST_F(BrowserRevisions, LateInvalidPatchRowsLeaveCatalogAndFilesUnchanged)
{
    initialize();
    complete(2, true);
    const auto path = file(2);
    auto bad = patch({{2, 2, "Would change", true}, {0, 8, "Invalid", false}});
    EXPECT_FALSE(accept(bad));
    EXPECT_EQ(session.phase, BrowserPhase::failed);
    EXPECT_EQ(session.content_revision, 1u);
    EXPECT_EQ(session.catalog[1].name, "Original 2");
    EXPECT_EQ(session.catalog[1].size, 8u);
    EXPECT_EQ(read(path), "12345678");
    EXPECT_TRUE(session.complete[1] && session.published[1]);
}

TEST_F(BrowserRevisions, ReplyQueuedBeforePatchCompletesThenSameSizeContentInvalidates)
{
    initialize();
    complete(4, true);
    const uint32_t id = 2;
    const auto old = request({&id, 1});
    const std::array<std::string, 1> bytes{"abcdefgh"};
    ASSERT_TRUE(accept(chunks(old, bytes)));
    ASSERT_EQ(read(file(2)), "abcdefgh");
    ASSERT_TRUE(accept(patch({{2, 8, "Same size", true}}))) << session.diagnostic;
    EXPECT_FALSE(fs::exists(file(2)));
    EXPECT_FALSE(session.complete[1]);
    EXPECT_FALSE(session.references_checked[1]);
    EXPECT_EQ(read(file(4)), "12345678");
    EXPECT_TRUE(session.queued.empty());
    acknowledge();
}

TEST_F(BrowserRevisions, RetryTerminatesRetiredRequestBeforeAnotherCheckpoint)
{
    initialize();
    const uint32_t id = 2;
    const auto old = request({&id, 1});
    ASSERT_TRUE(accept(patch({{2, 8, "First revision", false}})));
    acknowledge();
    EXPECT_FALSE(next_browser_request(session));
    ASSERT_TRUE(accept(retry(old))) << session.diagnostic;
    ASSERT_TRUE(accept(patch({{3, 8, "Second revision", false}}))) << session.diagnostic;
    acknowledge();
    const auto current = next_browser_request(session);
    ASSERT_TRUE(current);
    EXPECT_EQ(current->content_revision, 3u);
    EXPECT_EQ(current->resources.front().id, 2u);
    EXPECT_EQ(session.generation, 11u);
}

TEST_F(BrowserRevisions, UnknownOrRepeatedRetiredRepliesAreRejected)
{
    for (const bool repeated : {false, true}) {
        SCOPED_TRACE(repeated);
        initialize();
        const uint32_t id = 2;
        const auto old = request({&id, 1});
        ASSERT_TRUE(accept(patch({{2, 8, "New", false}})));
        auto response = retry(old);
        if (repeated) {
            ASSERT_TRUE(accept(response));
        } else {
            response.request += 100;
        }
        EXPECT_FALSE(accept(response));
        EXPECT_EQ(session.phase, BrowserPhase::failed);
        close_browser_session(session);
        start();
    }
}

TEST_F(BrowserRevisions, CurrentRetryPreservesDemandAndOffsetsButFutureRevisionRejects)
{
    initialize();
    partial(4, "ab");
    const uint32_t id = 4;
    const auto first = request({&id, 1});
    ASSERT_TRUE(accept(retry(first)));
    const auto second = next_browser_request(session);
    ASSERT_TRUE(second);
    EXPECT_GT(second->request, first.request);
    EXPECT_EQ(second->resources.front().offset, 2u);
    auto future = retry(*second);
    ++future.content_revision;
    EXPECT_FALSE(accept(future));
    EXPECT_EQ(read(session.directory / "incomplete" / "4"), "ab");
}

TEST_F(BrowserRevisions, CacheInvalidationFailurePreservesOldMetadataAndUnchangedPublishedAsset)
{
    initialize();
    complete(2);
    complete(4, true);
    write(session.directory / "incomplete" / "2" / "blocked", "x");
    EXPECT_FALSE(accept(patch({{2, 2, "Unavailable", true}})));
    EXPECT_EQ(session.phase, BrowserPhase::failed);
    EXPECT_EQ(session.content_revision, 1u);
    EXPECT_EQ(session.catalog[1].name, "Original 2");
    EXPECT_EQ(read(file(2)), "12345678");
    EXPECT_EQ(read(file(4)), "12345678");
    EXPECT_TRUE(session.published[3]);
}

TEST_F(BrowserRevisions, MalformedRevisionMetadataAndInactiveCacheStatesCannotInvalidateFiles)
{
    for (unsigned failure = 0; failure < 9; ++failure) {
        SCOPED_TRACE(failure);
        initialize();
        complete(2);
        const auto path = file(2);
        auto update = patch({{2, 8, "Changed", true}});
        switch (failure) {
        case 0:
            update.patches[0].name.clear();
            break;
        case 1:
            update.patches[0].name = "\xff";
            break;
        case 2:
            update.patches[0].name = "bad\nname";
            break;
        case 3:
            update.patches.push_back(update.patches.front());
            break;
        case 4:
            ++update.content_revision;
            break;
        case 5:
            update.previous_revision = 0;
            break;
        case 6:
            update.patches[0].content_changed = false;
            update.patches[0].size = 2;
            break;
        case 7:
            session.published.pop_back();
            break;
        case 8:
            session.phase = BrowserPhase::failed;
            break;
        }
        EXPECT_FALSE(accept(update));
        EXPECT_EQ(session.content_revision, 1u);
        EXPECT_EQ(session.catalog[1].name, "Original 2");
        EXPECT_EQ(read(path), "12345678");
        close_browser_session(session);
        start();
    }
}

TEST_F(BrowserRevisions, StartupRevisionRequeuesOnlyRequiredSupportAssets)
{
    initialize();
    complete(1);
    complete(2);
    session.phase = BrowserPhase::finalize;
    ASSERT_TRUE(accept(patch({{1, 3, "Support", true}, {2, 3, "Area", true}}))) << session.diagnostic;
    EXPECT_EQ(session.phase, BrowserPhase::assets);
    EXPECT_EQ(session.queued, (std::deque<uint32_t>{1}));
    acknowledge();
    const auto current = next_browser_request(session);
    ASSERT_TRUE(current);
    ASSERT_EQ(current->resources.size(), 1u);
    EXPECT_EQ(current->resources[0].id, 1u);
    EXPECT_EQ(current->resources[0].offset, 0u);
    const std::array<std::string, 1> bytes{"new"};
    ASSERT_TRUE(accept(chunks(*current, bytes))) << session.diagnostic;
    EXPECT_EQ(session.phase, BrowserPhase::finalize);
    EXPECT_FALSE(fs::exists(file(2)));
}
} // namespace
