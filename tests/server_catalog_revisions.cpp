#include <nw/server/browser_catalog.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/workspace_files.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <fstream>
#include <type_traits>

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;
namespace fs = std::filesystem;

BrowserMessage patch()
{
    BrowserMessage result;
    result.kind = BrowserMessageKind::resource_patch;
    result.world = 77;
    result.generation = 9;
    result.previous_revision = 1;
    result.content_revision = 2;
    result.patches = {{1, 12, "Updated", true}, {2, 20, "Label only", false}};
    return result;
}

TEST(CatalogRevisionProtocol, RoundTripsRevisionsWithoutChangingNativeViewLayout)
{
    std::array<BrowserMessage, 8> input;
    for (auto& row : input) {
        row.world = 77;
        row.generation = 9;
        row.content_revision = 5;
        row.request = 1;
    }
    input[0].kind = BrowserMessageKind::ready;
    input[0].request = 0;
    input[0].total = 8;
    input[1].kind = BrowserMessageKind::catalog_request;
    input[2].kind = BrowserMessageKind::resources_request;
    input[2].resources = {{2, 4}};
    input[3].kind = BrowserMessageKind::chunks;
    input[3].chunks = {{2, 4, std::string{"a\0", 2}}};
    input[4] = patch();
    input[5].kind = BrowserMessageKind::revision_ack;
    input[5].request = 0;
    input[6].kind = BrowserMessageKind::resource_retry;
    input[6].previous_revision = 3;
    input[7].kind = BrowserMessageKind::area_open;
    input[7].resource = 3;
    std::array<std::string, 8> encoded;
    ASSERT_TRUE(encode_browser_messages(input, encoded));
    std::array<std::string_view, 8> wires;
    for (size_t i = 0; i < input.size(); ++i) {
        wires[i] = encoded[i];
    }
    std::array<BrowserMessage, 8> output;
    ASSERT_TRUE(decode_browser_messages(wires, output));
    for (size_t i = 0; i < input.size(); ++i) {
        EXPECT_EQ(output[i].kind, input[i].kind);
        EXPECT_EQ(output[i].world, input[i].world);
        EXPECT_EQ(output[i].generation, input[i].generation);
        EXPECT_EQ(output[i].request, input[i].request);
        EXPECT_EQ(output[i].previous_revision, input[i].previous_revision);
        if (i != 7) { EXPECT_EQ(output[i].content_revision, input[i].content_revision); }
    }
    EXPECT_EQ(output[3].chunks.front().bytes, input[3].chunks.front().bytes);
    EXPECT_EQ(output[4].patches, input[4].patches);
    const auto view = Json::parse(encoded[7]);
    EXPECT_EQ(view.at("version"), browser_version);
    EXPECT_FALSE(view.contains("content_revision"));
    EXPECT_FALSE(view.contains("previous_revision"));
}

TEST(CatalogRevisionProtocol, MaximumEscapedPatchFitsOneFrame)
{
    auto input = patch();
    input.world = input.generation = UINT64_MAX;
    input.previous_revision = UINT64_MAX - 1;
    input.content_revision = UINT64_MAX;
    input.patches.clear();
    for (uint32_t i = 0; i < browser_patch_limit; ++i) {
        input.patches.push_back({browser_catalog_limit - i, browser_resource_limit, std::string(512, i % 2 ? '\\' : '"'), bool(i % 2)});
    }
    std::string encoded;
    ASSERT_TRUE(encode_browser_messages({&input, 1}, {&encoded, 1}));
    EXPECT_LE(encoded.size(), max_message_bytes);
    EXPECT_GT(encoded.size(), size_t{32768});
    BrowserMessage output;
    const std::string_view wire{encoded};
    ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&output, 1}));
    EXPECT_EQ(input.patches, output.patches);

    input.patches[0].name.clear();
    for (size_t i = 0; i < 256; ++i) {
        input.patches[0].name += "\xc3\xa9";
    }
    ASSERT_TRUE(encode_browser_messages({&input, 1}, {&encoded, 1}));
    EXPECT_NE(encoded.find("\xc3\xa9"), std::string::npos);
}

TEST(CatalogRevisionProtocol, RejectsInvalidNamesRowsAndRevisionTransitions)
{
    const auto rejected = [](BrowserMessage value) {
        std::string output = "old";
        EXPECT_FALSE(encode_browser_messages({&value, 1}, {&output, 1}));
        EXPECT_TRUE(output.empty());
    };
    for (const auto& name : {std::string{}, std::string(513, 'a'), std::string{"line\n"}, std::string{"\x7f"}, std::string{"\xc3\x28", 2}}) {
        auto value = patch();
        value.patches[0].name = name;
        rejected(std::move(value));
    }
    auto value = patch();
    value.patches[1].id = value.patches[0].id;
    rejected(value);
    value = patch();
    value.patches[0].id = 0;
    rejected(value);
    value = patch();
    value.patches.resize(browser_patch_limit + 1);
    rejected(value);
    value = patch();
    value.content_revision = 3;
    rejected(value);
    value = patch();
    value.request = 1;
    rejected(value);
    value = patch();
    value.previous_revision = UINT64_MAX;
    value.content_revision = 0;
    rejected(value);
    value = patch();
    value.kind = BrowserMessageKind::revision_ack;
    value.request = 1;
    rejected(value);
    value = patch();
    value.kind = BrowserMessageKind::resource_retry;
    value.request = 1;
    value.previous_revision = 3;
    rejected(value);
}

TEST(CatalogRevisionProtocol, RejectsForeignVersionAndExtraWireFields)
{
    const auto input = patch();
    std::string wire;
    ASSERT_TRUE(encode_browser_messages({&input, 1}, {&wire, 1}));
    const auto rejected = [](Json document) {
        const auto bytes = document.dump();
        const std::string_view view{bytes};
        BrowserMessage output = patch();
        EXPECT_FALSE(decode_browser_messages({&view, 1}, {&output, 1}));
        EXPECT_EQ(output.world, 0u);
    };
    auto document = Json::parse(wire);
    document["version"] = 3;
    rejected(document);
    document = Json::parse(wire);
    document["rows"][0]["path"] = "forbidden.nss";
    rejected(document);
    document = Json::parse(wire);
    document.erase("content_revision");
    rejected(document);
}

class CatalogRevisions : public ::testing::Test {
protected:
    fs::path directory;
    BrowserCatalog catalog;
    std::string error;

    void write(uint32_t id, std::string_view bytes)
    {
        std::ofstream output{catalog.sources[id - 1].path, std::ios::binary | std::ios::trunc};
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        output.close();
        ASSERT_TRUE(output.good());
    }
    void SetUp() override
    {
        directory = fs::temp_directory_path() / ("rollnw-catalog-revisions-" + server::detail::workspace_random_token());
        fs::create_directories(directory);
        catalog.world = 77;
        catalog.generation = 9;
        for (uint32_t id = 1; id <= 2; ++id) {
            const auto name = std::to_string(id) + ".nss";
            catalog.resources.push_back({id, 4, static_cast<uint32_t>(ResourceType::nss), name, name, "binary", false});
            catalog.sources.push_back({directory / name});
            write(id, "old!");
            catalog.sources.back().modified = fs::last_write_time(catalog.sources.back().path);
        }
        catalog.resources.push_back({3, 7, 0, "derived.tiles", "Derived", "tiles", false});
        CatalogSource derived;
        derived.derived = "tilemap";
        catalog.sources.push_back(std::move(derived));
    }
    void TearDown() override { fs::remove_all(directory); }
    std::string metadata() const
    {
        Json result = Json::array({catalog.world, catalog.generation, catalog.content_revision});
        for (size_t i = 0; i < catalog.resources.size(); ++i) {
            const auto& row = catalog.resources[i];
            result.push_back({row.id, row.size, row.type, row.path, row.name, row.format, row.startup,
                catalog.sources[i].modified.time_since_epoch().count(), catalog.sources[i].derived});
        }
        return result.dump();
    }
};

TEST_F(CatalogRevisions, PublishesSelectedMetadataAndPreservesNamespaceAndDerivedBytes)
{
    const auto before = metadata();
    const auto* rows = catalog.resources.data();
    const std::array input{ResourcePatchRow{1, 9, "New source", true}, ResourcePatchRow{3, 7, "New label", false}};
    PreparedCatalogUpdates prepared;
    ASSERT_TRUE(prepare_catalog_updates(catalog, input, prepared, error)) << error;
    EXPECT_EQ(metadata(), before);
    ASSERT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.receiver(), &catalog);
    EXPECT_EQ(prepared.patch().previous_revision, 1u);
    EXPECT_EQ(prepared.patch().content_revision, 2u);
    EXPECT_FALSE(prepared.wire().empty());
    write(1, "new bytes"); // External durable publication is the caller's boundary.
    ASSERT_TRUE(publish_catalog_updates(catalog, std::move(prepared), error)) << error;
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(catalog.world, 77u);
    EXPECT_EQ(catalog.generation, 9u);
    EXPECT_EQ(catalog.content_revision, 2u);
    EXPECT_EQ(catalog.resources.data(), rows);
    EXPECT_EQ(catalog.resources[0].size, 9u);
    EXPECT_EQ(catalog.resources[0].name, "New source");
    EXPECT_EQ(catalog.resources[1].name, "2.nss");
    EXPECT_EQ(catalog.resources[2].name, "New label");
    EXPECT_EQ(catalog.sources[2].derived, "tilemap");
    EXPECT_EQ(server::detail::read_workspace_file(catalog.sources[0].path, 32), "new bytes");
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(prepared), error));
}

TEST_F(CatalogRevisions, DerivedReplacementPublishesAtomicallyWithFilesAndOwnsItsBytes)
{
    const auto before = metadata();
    const std::array input{ResourcePatchRow{3, 8, "New map", true}, ResourcePatchRow{1, 3, "File", true}};
    std::string bytes = "newtiles";
    const CatalogDerivedUpdate replacement{3, bytes};
    PreparedCatalogUpdates prepared;
    ASSERT_TRUE(prepare_catalog_updates(catalog, input, prepared, error, {&replacement, 1})) << error;
    bytes.assign("released");
    EXPECT_EQ(metadata(), before);
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(prepared), error));
    EXPECT_EQ(metadata(), before);
    EXPECT_TRUE(prepared.ready());
    write(1, "new");
    ASSERT_TRUE(publish_catalog_updates(catalog, std::move(prepared), error)) << error;
    EXPECT_EQ(catalog.sources[2].derived, "newtiles");
    EXPECT_EQ(catalog.resources[2].size, 8u);
    EXPECT_EQ(catalog.content_revision, 2u);
    BrowserMessage request;
    request.kind = BrowserMessageKind::resources_request;
    request.world = catalog.world;
    request.generation = catalog.generation;
    request.content_revision = catalog.content_revision;
    request.request = 1;
    request.resources = {{3, 0}};
    BrowserMessage reply;
    ASSERT_TRUE(serve_browser_requests(catalog, {&request, 1}, {&reply, 1}, error)) << error;
    ASSERT_EQ(reply.chunks.size(), 1u);
    EXPECT_EQ(reply.chunks[0].bytes, "newtiles");
}

TEST_F(CatalogRevisions, RejectsInvalidDerivedReplacementsWithoutChangingPreparedOutput)
{
    const auto before = metadata();
    const ResourcePatchRow label{3, 7, "Label", false};
    PreparedCatalogUpdates prepared;
    ASSERT_TRUE(prepare_catalog_updates(catalog, {&label, 1}, prepared, error));
    const std::string original_wire{prepared.wire()};
    const auto rejects = [&](std::span<const ResourcePatchRow> patches, std::span<const CatalogDerivedUpdate> derived) {
        EXPECT_FALSE(prepare_catalog_updates(catalog, patches, prepared, error, derived));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(prepared.wire(), original_wire);
        EXPECT_EQ(metadata(), before);
    };
    const ResourcePatchRow update{3, 8, "Map", true};
    CatalogDerivedUpdate replacement{3, "newtiles"};
    rejects({&label, 1}, {&replacement, 1});
    replacement.id = 2;
    rejects({&update, 1}, {&replacement, 1});
    replacement = {3, "short"};
    rejects({&update, 1}, {&replacement, 1});
    replacement = {3, {}};
    rejects({&update, 1}, {&replacement, 1});
    replacement = {1, "newtiles"};
    const ResourcePatchRow file{1, 8, "File", true};
    rejects({&file, 1}, {&replacement, 1});
    const std::array rows{update, ResourcePatchRow{2, 4, "Other", false}};
    const std::array duplicates{CatalogDerivedUpdate{3, "newtiles"}, CatalogDerivedUpdate{3, "newtiles"}};
    rejects(rows, duplicates);
    std::string oversized(catalog_read_bytes_limit + 1, 'x');
    const ResourcePatchRow large{3, static_cast<uint32_t>(oversized.size()), "Large", true};
    replacement = {3, oversized};
    rejects({&large, 1}, {&replacement, 1});
}

TEST_F(CatalogRevisions, LateFilesystemFailurePreservesEntireCatalogAndToken)
{
    const auto before = metadata();
    const std::array input{ResourcePatchRow{1, 3, "First", true}, ResourcePatchRow{2, 6, "Second", true}};
    PreparedCatalogUpdates prepared;
    ASSERT_TRUE(prepare_catalog_updates(catalog, input, prepared, error)) << error;
    write(1, "one");
    write(2, "wrong");
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(prepared), error));
    EXPECT_EQ(metadata(), before);
    EXPECT_TRUE(prepared.ready());
    EXPECT_NE(error.find("resource=2"), std::string::npos) << error;
    write(2, "second");
    ASSERT_TRUE(publish_catalog_updates(catalog, std::move(prepared), error)) << error;
    EXPECT_EQ(catalog.content_revision, 2u);
}

TEST_F(CatalogRevisions, FailedPreparationPreservesPriorOutput)
{
    const ResourcePatchRow valid{1, 3, "Prepared", true};
    PreparedCatalogUpdates prepared;
    ASSERT_TRUE(prepare_catalog_updates(catalog, {&valid, 1}, prepared, error)) << error;
    const std::string retained{prepared.wire()};
    for (const auto& invalid : {ResourcePatchRow{4, 1, "Unknown", true}, ResourcePatchRow{3, 2, "Synthetic", true},
             ResourcePatchRow{1, 5, "Changed label size", false}}) {
        EXPECT_FALSE(prepare_catalog_updates(catalog, {&invalid, 1}, prepared, error));
        EXPECT_TRUE(prepared.ready());
        EXPECT_EQ(prepared.wire(), retained);
    }
    const auto before = metadata();
    write(1, "different");
    EXPECT_FALSE(prepare_catalog_updates(catalog, {&valid, 1}, prepared, error));
    EXPECT_EQ(metadata(), before);
    EXPECT_EQ(prepared.wire(), retained);
}

TEST_F(CatalogRevisions, MissingPublishedFileAndChangedMetadataDoNotPartiallyPublish)
{
    const std::array input{ResourcePatchRow{1, 3, "First", true}, ResourcePatchRow{2, 3, "Second", true}};
    PreparedCatalogUpdates prepared;
    ASSERT_TRUE(prepare_catalog_updates(catalog, input, prepared, error));
    const auto before = metadata();
    write(1, "one");
    fs::remove(catalog.sources[1].path);
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(prepared), error));
    EXPECT_EQ(metadata(), before);
    EXPECT_TRUE(prepared.ready());
    write(2, "two");
    catalog.resources[1].path = "replaced.nss";
    const auto changed = metadata();
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(prepared), error));
    EXPECT_EQ(metadata(), changed);
}

TEST_F(CatalogRevisions, StaleRequestsRetryBeforeReadingFilesOrCheckingOffsets)
{
    catalog.content_revision = 2;
    fs::remove(catalog.sources[0].path);
    BrowserMessage input{.kind = BrowserMessageKind::resources_request, .world = 77, .generation = 9, .request = 14};
    input.resources = {{1, 5000}};
    BrowserMessage output;
    ASSERT_TRUE(serve_browser_requests(catalog, {&input, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.kind, BrowserMessageKind::resource_retry);
    EXPECT_EQ(output.request, input.request);
    EXPECT_EQ(output.previous_revision, 1u);
    EXPECT_EQ(output.content_revision, 2u);
    input.kind = BrowserMessageKind::catalog_request;
    input.offset = 90000;
    ASSERT_TRUE(serve_browser_requests(catalog, {&input, 1}, {&output, 1}, error));
    EXPECT_EQ(output.kind, BrowserMessageKind::resource_retry);
    input.content_revision = 3;
    EXPECT_FALSE(serve_browser_requests(catalog, {&input, 1}, {&output, 1}, error));
    input.content_revision = 2;
    input.offset = 0;
    ASSERT_TRUE(serve_browser_requests(catalog, {&input, 1}, {&output, 1}, error));
    EXPECT_EQ(output.kind, BrowserMessageKind::catalog);
    EXPECT_EQ(output.content_revision, 2u);
}

TEST_F(CatalogRevisions, RejectsWrongReceiverMovedAwayAndBackAndSameAddressReset)
{
    static_assert(std::is_aggregate_v<BrowserCatalog>);
    static_assert(sizeof(server::detail::BrowserCatalogEpoch) == sizeof(uint64_t));
    const ResourcePatchRow input{3, 7, "Label", false};
    PreparedCatalogUpdates prepared;
    ASSERT_TRUE(prepare_catalog_updates(catalog, {&input, 1}, prepared, error));
    auto copy = catalog;
    EXPECT_FALSE(publish_catalog_updates(copy, std::move(prepared), error));
    EXPECT_TRUE(prepared.ready());
    const auto* storage = catalog.resources.data();
    auto moved = std::move(catalog);
    catalog = std::move(moved);
    EXPECT_EQ(catalog.resources.data(), storage);
    const auto unchanged = metadata();
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(prepared), error));
    EXPECT_EQ(metadata(), unchanged);

    ASSERT_TRUE(prepare_catalog_updates(catalog, {&input, 1}, prepared, error));
    auto saved = catalog;
    catalog = {};
    catalog = std::move(saved);
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(prepared), error));
    EXPECT_EQ(metadata(), unchanged);
}

TEST_F(CatalogRevisions, OnlyOnePreparedEpochCanPublish)
{
    const ResourcePatchRow input{3, 7, "Label", false};
    PreparedCatalogUpdates first, second;
    ASSERT_TRUE(prepare_catalog_updates(catalog, {&input, 1}, first, error));
    ASSERT_TRUE(prepare_catalog_updates(catalog, {&input, 1}, second, error));
    ASSERT_TRUE(publish_catalog_updates(catalog, std::move(first), error));
    const auto published = metadata();
    EXPECT_FALSE(publish_catalog_updates(catalog, std::move(second), error));
    EXPECT_EQ(metadata(), published);
    catalog.content_revision = UINT64_MAX;
    EXPECT_FALSE(prepare_catalog_updates(catalog, {&input, 1}, first, error));
    catalog.content_revision = 2;
    catalog.lifetime.value = 0;
    EXPECT_FALSE(prepare_catalog_updates(catalog, {&input, 1}, first, error));
}

} // namespace
