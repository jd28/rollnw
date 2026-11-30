#include "../tools/client/browser_session.hpp"
#include "../tools/client/command_bus.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/browser_catalog.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/view_interest.hpp>
#include <nw/server/view_transfer.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <fstream>

namespace {
using namespace nw::server;
using namespace nw::toolset;
namespace fs = std::filesystem;

class ServerBrowser : public ::testing::Test {
protected:
    fs::path root;
    BrowserSession session;
    BrowserCatalog catalog;
    void SetUp() override
    {
        root = fs::temp_directory_path() / "rollnw-browser-unit" / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(root);
        fs::create_directories(root);
        catalog.world = 7;
        std::string error;
        ASSERT_TRUE(start_browser_session(session, root / "cache", error)) << error;
        session.dependencies.world = catalog.world;
        session.phase = BrowserPhase::dependencies;
    }
    void TearDown() override
    {
        close_browser_session(session);
        fs::remove_all(root);
    }
    void add(std::string path, std::string_view bytes, bool startup = true)
    {
        const auto source = root / ("source-" + std::to_string(catalog.resources.size()));
        std::ofstream file{source, std::ios::binary};
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        file.close();
        catalog.resources.push_back({static_cast<uint32_t>(catalog.resources.size() + 1), static_cast<uint32_t>(bytes.size()), 10, path, path, "binary", startup});
        catalog.sources.push_back({source, fs::last_write_time(source), nullptr, {}});
    }
    void discover()
    {
        const std::array ready{BrowserMessage{.kind = BrowserMessageKind::ready, .world = catalog.world, .generation = 1, .total = static_cast<uint32_t>(catalog.resources.size())}};
        ASSERT_TRUE(accept_browser_messages(session, ready));
        while (session.phase == BrowserPhase::catalog) {
            exchange();
        }
    }
    BrowserMessage reply()
    {
        auto request = next_browser_request(session);
        if (!request) {
            ADD_FAILURE() << "No request";
            return {};
        }
        std::array<BrowserMessage, 1> output;
        std::string error;
        EXPECT_TRUE(serve_browser_requests(catalog, std::span{&*request, 1}, output, error)) << error;
        std::array<std::string, 1> encoded;
        EXPECT_TRUE(encode_browser_messages(output, encoded));
        EXPECT_LE(encoded[0].size(), max_message_bytes);
        const std::array<std::string_view, 1> input{encoded[0]};
        EXPECT_TRUE(decode_browser_messages(input, output));
        return std::move(output[0]);
    }
    void exchange()
    {
        const std::array messages{reply()};
        ASSERT_TRUE(accept_browser_messages(session, messages)) << session.diagnostic;
    }
};

TEST_F(ServerBrowser, LargeResourcePublishesOnlyAfterCompleteOrderedChunks)
{
    std::string bytes(4291754, '\0');
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<char>(i % 256);
    }
    add("areas/large.caf.json", bytes);
    add("unopened.utc.json", "authored", false);
    discover();
    size_t chunks = 0;
    while (session.phase != BrowserPhase::finalize) {
        EXPECT_FALSE(fs::exists(session.resources_path / "areas/large.caf.json"));
        exchange();
        ++chunks;
    }
    EXPECT_GT(chunks, 1u);
    EXPECT_FALSE(fs::exists(session.resources_path / "unopened.utc.json"));
    std::ifstream file{session.resources_path / "areas/large.caf.json", std::ios::binary};
    const std::string actual{std::istreambuf_iterator<char>{file}, {}};
    EXPECT_EQ(actual, bytes);
    EXPECT_TRUE(fs::is_empty(session.directory / "incomplete"));
}

TEST_F(ServerBrowser, CatalogSurvivesPartialCacheAndFiltersWithoutDocumentDownloads)
{
    add("assets/support.txt", "support");
    add("creatures/one.utc.json", "one", false);
    add("dialogs/two.dlg.json", "two", false);
    discover();
    exchange();
    session.phase = BrowserPhase::ready;
    auto tree = browser_project_tree(session, "one");
    ASSERT_TRUE(tree.ok);
    ASSERT_EQ(tree.root.children.size(), 1u);
    EXPECT_EQ(tree.root.children[0].children[0].relative_path, "creatures/one.utc.json");
    EXPECT_FALSE(fs::exists(session.resources_path / "creatures/one.utc.json"));
}

TEST_F(ServerBrowser, TreeSortsNestedFoldersDisplayLabelsAndPathTies)
{
    const std::array rows{
        std::pair{"first.txt", "aardvark"},
        std::pair{"zFolder/item.txt", "Match"},
        std::pair{"aFolder/first.txt", "Zulu"},
        std::pair{"aFolder/z.txt", "match"},
        std::pair{"aFolder/nested/z.txt", "match"},
        std::pair{"aFolder/a.txt", "MATCH"},
        std::pair{"aFolder/last.txt", "alpha"},
        std::pair{"aFolder/nested/a.txt", "MATCH"},
    };
    for (const auto& [path, label] : rows) {
        add(path, "unopened", false);
        catalog.resources.back().name = label;
    }
    session.catalog = catalog.resources;
    session.phase = BrowserPhase::ready;
    const auto paths = [](const std::vector<ProjectTreeNode>& nodes) {
        std::vector<std::string> result;
        for (const auto& node : nodes) {
            result.push_back(node.relative_path.generic_string());
        }
        return result;
    };
    const auto tree = browser_project_tree(session, {});
    ASSERT_TRUE(tree.ok);
    ASSERT_EQ(tree.node_count, 11u);
    EXPECT_EQ(paths(tree.root.children), (std::vector<std::string>{"aFolder", "zFolder", "first.txt"}));
    ASSERT_EQ(tree.root.children.size(), 3u);
    const auto& children = tree.root.children[0].children;
    EXPECT_EQ(paths(children), (std::vector<std::string>{"aFolder/nested", "aFolder/last.txt", "aFolder/a.txt", "aFolder/z.txt", "aFolder/first.txt"}));
    ASSERT_EQ(children.size(), 5u);
    EXPECT_EQ(paths(children[0].children), (std::vector<std::string>{"aFolder/nested/a.txt", "aFolder/nested/z.txt"}));
    EXPECT_EQ(children[2].id, "aFolder/a.txt");
    EXPECT_EQ(children[2].label, "MATCH");
    EXPECT_EQ(children[2].path, session.resources_path / "aFolder/a.txt");

    const auto filtered = browser_project_tree(session, "mAtCh");
    ASSERT_TRUE(filtered.ok);
    ASSERT_EQ(filtered.root.children.size(), 2u);
    EXPECT_EQ(paths(filtered.root.children), (std::vector<std::string>{"aFolder", "zFolder"}));
    EXPECT_EQ(paths(filtered.root.children[0].children), (std::vector<std::string>{"aFolder/nested", "aFolder/a.txt", "aFolder/z.txt"}));
    EXPECT_TRUE(browser_project_tree(session, "not present").root.children.empty());
    EXPECT_TRUE(fs::is_empty(session.resources_path));
}

TEST_F(ServerBrowser, ReadyDownloadsDoNotInvalidateTheWorkspace)
{
    add("support.txt", "support");
    add("areas/one.caf.json.tiles", std::string(browser_chunk_size * 2 + 1, 't'), false);
    catalog.resources.back().format = "tiles";
    add("creatures/one.utc.json", "authored", false);
    discover();
    exchange();
    ASSERT_EQ(session.phase, BrowserPhase::finalize);
    session.phase = BrowserPhase::ready;
    session.changed = false;
    const std::array<uint32_t, 2> ids{2, 3};
    ASSERT_TRUE(request_browser_resources(session, ids));
    int replies = 0;
    while (!session.queued.empty() && replies < 10) {
        exchange();
        ++replies;
        EXPECT_FALSE(session.changed);
    }
    ASSERT_TRUE(session.queued.empty());
    EXPECT_GT(replies, 1);
    EXPECT_EQ(session.completed_maps, std::vector<uint32_t>{2});
    ASSERT_TRUE(request_browser_resources(session, ids));
    EXPECT_FALSE(next_browser_request(session));
    EXPECT_EQ(session.completed_maps, std::vector<uint32_t>{2});
}

TEST_F(ServerBrowser, SelectedResourcesPassQueuedMinimapsAfterThePendingBatch)
{
    add("support.txt", "support");
    std::vector<uint32_t> maps;
    for (int i = 0; i < 8; ++i) {
        add("areas/map" + std::to_string(i) + ".caf.json.tiles", std::string(browser_chunk_size * 3, 't'), false);
        catalog.resources.back().format = "tiles";
        maps.push_back(catalog.resources.back().id);
    }
    add("selected.txt", "selected", false);
    discover();
    exchange();
    session.phase = BrowserPhase::ready;
    ASSERT_TRUE(request_browser_resources(session, maps));
    const std::array pending{reply()};
    const std::array selected{catalog.resources.back().id};
    std::string error;
    EXPECT_FALSE(prepare_browser_resources(session, selected, error));
    ASSERT_TRUE(error.empty()) << error;
    ASSERT_TRUE(accept_browser_messages(session, pending));
    int replies = 0;
    while (!session.complete[selected[0] - 1] && replies < 50) {
        exchange();
        ++replies;
    }
    ASSERT_TRUE(session.complete[selected[0] - 1]);
    RecordProperty("replies_until_selection", replies);
    RecordProperty("minimaps_completed_before_selection", static_cast<int>(session.completed_maps.size()));
    EXPECT_EQ(replies, 1);
    EXPECT_TRUE(session.completed_maps.empty());
    while (!session.queued.empty()) {
        exchange();
    }
    EXPECT_EQ(session.completed_maps.size(), maps.size());
}

TEST_F(ServerBrowser, CatalogDefersScriptsAndAudioAndKeepsSupportAssetsAtStartup)
{
    const auto source = root / "module";
    fs::create_directories(source);
    for (const auto name : {"module.ifo", "texture.tga", "table.2da", "event.nss", "event.ncs", "journal.jrl", "sound.wav", "music.bmu"}) {
        std::ofstream{source / name} << "fixture bytes";
    }
    ASSERT_TRUE(nw::kernel::resman().load_module(source));
    std::string error;
    const bool built = build_browser_catalog(catalog, 7, error);
    nw::kernel::resman().unload_module();
    ASSERT_TRUE(built) << error;
    ASSERT_EQ(catalog.resources.size(), 8u);
    for (const auto& row : catalog.resources) {
        const bool deferred = row.format == "gff" || row.type == nw::ResourceType::nss || row.type == nw::ResourceType::ncs || row.type == nw::ResourceType::jrl
            || row.type == nw::ResourceType::wav || row.type == nw::ResourceType::bmu;
        EXPECT_EQ(row.startup, !deferred) << row.path;
        EXPECT_EQ(row.format, row.type == nw::ResourceType::ifo || row.type == nw::ResourceType::jrl ? "gff" : "binary") << row.path;
    }
}

TEST_F(ServerBrowser, SelectedBlueprintFetchesItsItemClosureAndRejectsCycles)
{
    add("module.ifo", "metadata");
    add("creatures/one.utc.json", R"({"components":{"equipment":{"chest":"custom"}}})", false);
    add("items/custom.uti.json", R"({"components":{"inventory":[]}})", false);
    catalog.resources[1].type = nw::ResourceType::utc;
    catalog.resources[1].format = "json";
    catalog.resources[2].type = nw::ResourceType::uti;
    catalog.resources[2].format = "json";
    discover();
    exchange();
    session.phase = BrowserPhase::ready;
    const std::array ids{2u};
    std::string error;
    EXPECT_FALSE(prepare_browser_resources(session, ids, error));
    EXPECT_TRUE(error.empty());
    exchange();
    EXPECT_FALSE(prepare_browser_resources(session, ids, error));
    EXPECT_TRUE(error.empty());
    EXPECT_FALSE(session.complete[2]);
    exchange();
    EXPECT_TRUE(prepare_browser_resources(session, ids, error)) << error;
    EXPECT_TRUE(session.complete[2]);
    session.references[2].push_back(2);
    EXPECT_FALSE(prepare_browser_resources(session, ids, error));
    EXPECT_EQ(error, "Cyclic item blueprint references");
}

TEST_F(ServerBrowser, LegacyDocumentsRejectBeforeDownload)
{
    add("module.ifo.json", "metadata");
    add("shop.utm", "legacy", false);
    catalog.resources[1].type = nw::ResourceType::utm;
    catalog.resources[1].format = "gff";
    add("next.utc.json", "{}", false);
    catalog.resources[2].type = nw::ResourceType::utc;
    catalog.resources[2].format = "json";
    discover();
    exchange();
    session.phase = BrowserPhase::ready;
    std::string error;
    const std::array selected{2u};
    EXPECT_FALSE(prepare_browser_resources(session, selected, error));
    EXPECT_NE(error.find("Native JSON project resource required"), error.npos) << error;
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(session.complete[1]);
    const std::array mixed{2u, 3u};
    EXPECT_FALSE(request_browser_resources(session, mixed));
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(prepare_browser_resources(session, mixed, error));
    EXPECT_TRUE(session.queued.empty());
}

TEST_F(ServerBrowser, LegacyStartupRowsFailBeforeCacheWrites)
{
    add("module.ifo", "legacy");
    catalog.resources[0].type = nw::ResourceType::ifo;
    catalog.resources[0].format = "gff";
    const BrowserMessage ready{.kind = BrowserMessageKind::ready, .world = catalog.world, .generation = 1, .total = 1};
    ASSERT_TRUE(accept_browser_messages(session, {&ready, 1}));
    const auto response = reply();
    EXPECT_FALSE(accept_browser_messages(session, {&response, 1}));
    EXPECT_EQ(session.phase, BrowserPhase::failed);
    EXPECT_NE(session.diagnostic.find("native JSON project resources: module.ifo"), session.diagnostic.npos);
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(session.pending);
    EXPECT_TRUE(fs::is_empty(session.resources_path));
    EXPECT_TRUE(fs::is_empty(session.directory / "incomplete"));
}

TEST_F(ServerBrowser, InstalledLegacyReferencesRequireTheWinningHakOrBaseLayer)
{
    const auto cleanup = scope_exit([&] { nw::kernel::services().shutdown(); });
    fs::create_directories(root / "module");
    fs::create_directories(root / "base");
    fs::create_directories(root / "hak/fixture");
    fs::create_directories(root / "override");
    std::ofstream{root / "module/module.ifo.json"} << "{}";
    nw::GffBuilder item{"UTI"};
    item.build();
    ASSERT_TRUE(item.write_to(root / "base/client_asset.uti"));
    ASSERT_TRUE(item.write_to(root / "hak/fixture/client_asset.uti"));
    ASSERT_TRUE(item.write_to(root / "override/client_asset.uti"));
    auto& resources = nw::kernel::resman();
    resources.unfreeze();
    ASSERT_TRUE(resources.load_module(root / "module"));
    ASSERT_TRUE(resources.add_base_container(root, "base"));
    resources.build_registry();
    add("module.ifo.json", "metadata");
    add("creature.utc.json", R"({"components":{"equipment":{"chest":"client_asset"}}})", false);
    catalog.resources[1].type = nw::ResourceType::utc;
    catalog.resources[1].format = "json";
    discover();
    exchange();
    session.phase = BrowserPhase::ready;
    const std::array selected{2u};
    std::string error;
    ASSERT_FALSE(prepare_browser_resources(session, selected, error));
    ASSERT_TRUE(error.empty()) << error;
    exchange();
    ASSERT_TRUE(prepare_browser_resources(session, selected, error)) << error;
    EXPECT_TRUE(session.queued.empty());

    resources.unfreeze();
    ASSERT_EQ(resources.load_module_haks({"fixture"}, {root / "hak"}), 1u);
    resources.build_registry();
    session.references_checked[1] = 0;
    ASSERT_TRUE(prepare_browser_resources(session, selected, error)) << error;
    EXPECT_TRUE(session.queued.empty());

    resources.unfreeze();
    ASSERT_TRUE(resources.add_override_container(root, "override"));
    resources.build_registry();
    session.references_checked[1] = 0;
    EXPECT_FALSE(prepare_browser_resources(session, selected, error));
    EXPECT_NE(error.find("requires an installed HAK/base resource: client_asset.uti"), error.npos) << error;
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(session.references_checked[1]);
}

TEST_F(ServerBrowser, WrongOffsetsAndGenerationsNeverPublishPartialFiles)
{
    add("one.bin", std::string(80000, 'x'));
    discover();
    auto message = reply();
    message.chunks[0].offset = 1;
    EXPECT_FALSE(accept_browser_messages(session, std::span{&message, 1}));
    EXPECT_FALSE(fs::exists(session.resources_path / "one.bin"));
    EXPECT_EQ(session.phase, BrowserPhase::failed);
}

TEST_F(ServerBrowser, StaleGenerationRejectsBeforeWriting)
{
    add("one.bin", "x");
    discover();
    auto message = reply();
    ++message.generation;
    EXPECT_FALSE(accept_browser_messages(session, std::span{&message, 1}));
    EXPECT_TRUE(fs::is_empty(session.resources_path));
}

TEST_F(ServerBrowser, InterruptedTransfersCannotBeReusedByAnotherSession)
{
    add("large.bin", std::string(80000, 'x'));
    discover();
    exchange();
    EXPECT_FALSE(fs::exists(session.resources_path / "large.bin"));
    const auto old = session.directory;
    fail_browser_session(session, "Connection interrupted");
    close_browser_session(session);
    EXPECT_FALSE(fs::exists(old));
    std::string error;
    ASSERT_TRUE(start_browser_session(session, root / "cache", error));
    EXPECT_NE(session.directory, old);
    EXPECT_TRUE(session.catalog.empty());
    EXPECT_TRUE(fs::is_empty(session.resources_path));
}

TEST_F(ServerBrowser, MissingAndInvalidDependenciesFailBeforeCatalogRequests)
{
    const auto install = nw::kernel::config().install_path();
    const auto user = nw::kernel::config().user_path();
    nw::kernel::config().set_paths(install, root / "user");
    fs::create_directories(root / "user/hak");
    fs::create_directories(root / "user/tlk");
    std::string error;
    EXPECT_TRUE(validate_browser_dependencies({7, {}, {}}, error));
    EXPECT_FALSE(validate_browser_dependencies({7, {"missing"}, {}}, error));
    EXPECT_FALSE(error.empty());
    std::ofstream{root / "user/hak/broken.hak"} << "invalid archive";
    EXPECT_FALSE(validate_browser_dependencies({7, {"broken"}, {}}, error));
    EXPECT_FALSE(validate_browser_dependencies({7, {}, "missing"}, error));
    std::ofstream{root / "user/tlk/broken.tlk"} << "invalid TLK";
    EXPECT_FALSE(validate_browser_dependencies({7, {}, "broken"}, error));
    nw::kernel::config().set_paths(install, user);
    EXPECT_FALSE(next_browser_request(session));
    EXPECT_TRUE(fs::is_empty(session.resources_path));
}

TEST_F(ServerBrowser, CacheFailurePreservesCompletedResources)
{
    add("one.txt", "one");
    add("two.txt", "two", false);
    discover();
    exchange();
    session.phase = BrowserPhase::ready;
    const std::array ids{2u};
    ASSERT_TRUE(request_browser_resources(session, ids));
    auto message = reply();
    fs::remove_all(session.directory / "incomplete");
    std::ofstream{session.directory / "incomplete"} << "unavailable";
    EXPECT_FALSE(accept_browser_messages(session, std::span{&message, 1}));
    EXPECT_EQ(fs::file_size(session.resources_path / "one.txt"), 3u);
    EXPECT_FALSE(fs::exists(session.resources_path / "two.txt"));
}

TEST_F(ServerBrowser, SessionDirectoriesAreIndependentAndRemovedExplicitly)
{
    BrowserSession second;
    std::string error;
    ASSERT_TRUE(start_browser_session(second, root / "cache", error));
    EXPECT_NE(second.directory, session.directory);
    const auto old = second.directory;
    close_browser_session(second);
    EXPECT_FALSE(fs::exists(old));
    EXPECT_TRUE(fs::exists(session.directory));
    BrowserSession invalid;
    std::ofstream{root / "file"} << "x";
    EXPECT_FALSE(start_browser_session(invalid, root / "file", error));
    EXPECT_FALSE(error.empty());
}

TEST_F(ServerBrowser, UnknownAndChangedSourceRequestsAreRejected)
{
    add("one.txt", "one");
    discover();
    auto request = next_browser_request(session);
    ASSERT_TRUE(request);
    request->resources[0].id = 2;
    std::array<BrowserMessage, 1> out;
    std::string error;
    EXPECT_FALSE(serve_browser_requests(catalog, std::span{&*request, 1}, out, error));
    request->resources[0].id = 1;
    std::ofstream{catalog.sources[0].path} << "different";
    EXPECT_FALSE(serve_browser_requests(catalog, std::span{&*request, 1}, out, error));
}

TEST(ServerBrowserProtocol, RejectsTraversalOversizedAndMalformedPayloads)
{
    for (const auto path : {"../x", "/absolute", "a/../b", "C:/x", "a\\b", "a//b", "a/", "x/.", "x/.."}) {
        EXPECT_FALSE(valid_catalog_path(path)) << path;
    }
    BrowserMessage reply{.kind = BrowserMessageKind::catalog, .world = 1, .generation = 1, .request = 1, .total = 1, .catalog = {{1, browser_resource_limit + 1, 10, "one.txt", "one", "binary", true}}};
    std::array<std::string, 1> encoded;
    EXPECT_FALSE(encode_browser_messages(std::span{&reply, 1}, encoded));
    reply.catalog[0].size = 1;
    ASSERT_TRUE(encode_browser_messages(std::span{&reply, 1}, encoded));
    auto json = nlohmann::json::parse(encoded[0]);
    json["rows"][0]["id"] = 2;
    encoded[0] = json.dump();
    const std::array<std::string_view, 1> input{encoded[0]};
    std::array<BrowserMessage, 1> out;
    EXPECT_FALSE(decode_browser_messages(input, out));
    EXPECT_EQ(out[0].world, 0u);
}

TEST(ServerBrowserCommands, ShellRemainsAvailableWhileAuthoredAndScriptEffectsReject)
{
    CommandBus bus;
    int calls = 0;
    auto handler = [&](const CommandInvocation&, CommandContext&) { ++calls; return CommandResult{CommandStatus::success}; };
    ASSERT_TRUE(bus.register_command({.id = "shell", .title = "Shell"}, handler));
    ASSERT_TRUE(bus.register_command({.id = "edit", .title = "Edit", .flags = CommandFlags::authoring}, handler));
    ASSERT_TRUE(bus.register_command({.id = "script", .title = "Script", .flags = CommandFlags::script}, handler));
    bus.set_read_only(true);
    EXPECT_EQ(bus.execute("shell", {}, {}).status, CommandStatus::success);
    EXPECT_EQ(bus.execute("edit", {}, {}).status, CommandStatus::rejected);
    EXPECT_EQ(bus.execute("script", {}, {}).status, CommandStatus::rejected);
    EXPECT_EQ(calls, 1);
}

TEST(ServerBrowserProtocol, BrowserVersionOneRejectsUnknownContracts)
{
    EXPECT_EQ(browser_version, 1u);
    for (const auto kind : {BrowserMessageKind::ready, BrowserMessageKind::view_capabilities,
             BrowserMessageKind::area_open}) {
        BrowserMessage source{.kind = kind, .world = 7, .generation = 1, .request = kind == BrowserMessageKind::ready ? 0u : 1u, .total = 1, .capabilities = read_area_views, .resource = 1};
        std::string encoded;
        ASSERT_TRUE(encode_browser_messages({&source, 1}, {&encoded, 1}));
        const auto original = nlohmann::json::parse(encoded);
        EXPECT_EQ(original["version"], 1);
        for (const auto version : {0u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, UINT32_MAX}) {
            auto invalid = original;
            invalid["version"] = version;
            const auto bytes = invalid.dump();
            const std::string_view wire = bytes;
            BrowserMessage output = source;
            EXPECT_FALSE(decode_browser_messages({&wire, 1}, {&output, 1}));
            EXPECT_EQ(output.world, 0);
        }
    }
}

TEST(ServerBrowserProtocol, CapabilityInterestRevisionIsRequiredBoundedAndIndependentOfGrants)
{
    BrowserMessage source{.kind = BrowserMessageKind::view_capabilities, .world = 7, .generation = 1, .request = 1};
    std::string bytes;
    for (const uint32_t revision : {0u, 15u, 17u, 65535u}) {
        source.interest_revision = revision;
        ASSERT_TRUE(encode_browser_messages({&source, 1}, {&bytes, 1}));
        const std::string_view wire = bytes;
        BrowserMessage decoded;
        ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&decoded, 1}));
        EXPECT_EQ(decoded.interest_revision, revision);
        EXPECT_EQ(decoded.capabilities, 0u);
    }
    const auto original = nlohmann::json::parse(bytes);
    for (const auto& value : {nlohmann::json(-1), nlohmann::json(65536u), nlohmann::json("17"), nlohmann::json(17.5), nlohmann::json(true)}) {
        auto invalid = original;
        invalid["interest_revision"] = value;
        const auto encoded = invalid.dump();
        const std::string_view wire = encoded;
        BrowserMessage decoded = source;
        EXPECT_FALSE(decode_browser_messages({&wire, 1}, {&decoded, 1}));
        EXPECT_EQ(decoded.world, 0u); // Existing browser codec failure contract clears output.
    }
    auto missing = original;
    missing.erase("interest_revision");
    const auto encoded = missing.dump();
    const std::string_view wire = encoded;
    BrowserMessage decoded;
    EXPECT_FALSE(decode_browser_messages({&wire, 1}, {&decoded, 1}));
    source.interest_revision = 65536;
    EXPECT_FALSE(encode_browser_messages({&source, 1}, {&bytes, 1}));
    EXPECT_TRUE(bytes.empty());
}

TEST(ServerBrowserProtocol, StandaloneCatalogMessagesCarryOnlyBoundedIdentity)
{
    for (auto kind : {BrowserMessageKind::object_open, BrowserMessageKind::object_failed}) {
        BrowserMessage source{.kind = kind, .world = 7, .generation = 2, .request = 3, .resource = 4};
        source.status = kind == BrowserMessageKind::object_failed ? 3 : 0;
        std::string encoded;
        ASSERT_TRUE(encode_browser_messages({&source, 1}, {&encoded, 1}));
        const std::string_view wire = encoded;
        BrowserMessage decoded;
        ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&decoded, 1}));
        EXPECT_EQ(decoded.kind, kind);
        EXPECT_EQ(decoded.world, 7u);
        EXPECT_EQ(decoded.resource, 4u);
        EXPECT_EQ(decoded.status, source.status);
        const auto original = nlohmann::json::parse(encoded);
        for (int mode = 0; mode < 6; ++mode) {
            auto bad = original;
            if (mode == 0) { bad["resource"] = 0; }
            if (mode == 1) { bad["resource"] = browser_catalog_limit + 1; }
            if (mode == 2) { bad["request"] = "0"; }
            if (mode == 3) { bad["path"] = "arbitrary.uti"; }
            if (mode == 4) { bad["object"] = "1"; }
            if (mode == 5) { bad["toolset"] = true; }
            const auto invalid = bad.dump();
            const std::string_view bytes = invalid;
            EXPECT_FALSE(decode_browser_messages({&bytes, 1}, {&decoded, 1})) << mode;
            EXPECT_EQ(decoded.world, 0u);
        }
    }
}

TEST(ServerBrowserProtocol, CatalogAreaUpdateOptInIsRequiredBoolean)
{
    for (bool enabled : {false, true}) {
        BrowserMessage source{.kind = BrowserMessageKind::area_open, .world = 7, .generation = 1, .request = 1, .resource = 2, .spatial_updates = enabled};
        std::string encoded;
        ASSERT_TRUE(encode_browser_messages({&source, 1}, {&encoded, 1}));
        const auto original = nlohmann::json::parse(encoded);
        EXPECT_EQ(original["spatial_updates"], enabled);
        const std::string_view wire = encoded;
        BrowserMessage decoded;
        ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&decoded, 1}));
        EXPECT_EQ(decoded.spatial_updates, enabled);
        for (const auto& value : {nlohmann::json{nullptr}, nlohmann::json(0), nlohmann::json("true")}) {
            auto invalid = original;
            invalid["spatial_updates"] = value;
            const auto bytes = invalid.dump();
            const std::string_view input = bytes;
            EXPECT_FALSE(decode_browser_messages({&input, 1}, {&decoded, 1}));
        }
        auto missing = original;
        missing.erase("spatial_updates");
        const auto bytes = missing.dump();
        const std::string_view input = bytes;
        EXPECT_FALSE(decode_browser_messages({&input, 1}, {&decoded, 1}));
    }
}

TEST(ServerBrowserProtocol, ProjectionDiscoveryAndCatalogOpenAreExplicitAndStrict)
{
    for (auto kind : {BrowserMessageKind::view_capabilities_request, BrowserMessageKind::view_capabilities,
             BrowserMessageKind::area_open, BrowserMessageKind::area_failed}) {
        BrowserMessage request;
        request.kind = kind;
        request.world = UINT64_MAX;
        request.generation = 9;
        request.request = 17;
        request.resource = 42;
        request.capabilities = 381;
        request.toolset = true;
        request.status = 5;
        std::string bytes;
        ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
        std::string_view input = bytes;
        BrowserMessage decoded;
        ASSERT_TRUE(decode_browser_messages(std::span{&input, 1}, std::span{&decoded, 1}));
        EXPECT_EQ(decoded.kind, kind);
        EXPECT_EQ(decoded.world, UINT64_MAX);
        EXPECT_EQ(decoded.request, 17u);
        auto malformed = nlohmann::json::parse(bytes);
        malformed["unexpected"] = 1;
        bytes = malformed.dump();
        input = bytes;
        EXPECT_FALSE(decode_browser_messages(std::span{&input, 1}, std::span{&decoded, 1}));
        if (kind == BrowserMessageKind::area_open) {
            request.resource = 0;
            EXPECT_FALSE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
            request.resource = 42;
            request.request = UINT64_MAX;
            EXPECT_FALSE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
        } else if (kind == BrowserMessageKind::view_capabilities) {
            request.capabilities = 8061;
            EXPECT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
            const auto capabilities = nlohmann::json::parse(bytes);
            for (const uint32_t bit : {2u, 128u}) {
                auto retired = capabilities;
                retired["capabilities"] = bit;
                const auto retired_bytes = retired.dump();
                const std::string_view retired_wire = retired_bytes;
                EXPECT_FALSE(decode_browser_messages({&retired_wire, 1}, {&decoded, 1}));
                request.capabilities = bit;
                EXPECT_FALSE(encode_browser_messages({&request, 1}, {&bytes, 1}));
            }
            request.capabilities = 8192;
            EXPECT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
            request.capabilities = 16384;
            EXPECT_FALSE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
            request.capabilities = 8061;
            request.transfer_window = view_transfer_stream_window_bytes;
            ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
            input = bytes;
            ASSERT_TRUE(decode_browser_messages(std::span{&input, 1}, std::span{&decoded, 1}));
            EXPECT_EQ(decoded.transfer_window, view_transfer_stream_window_bytes);
            request.transfer_window = workspace_frame_decoded_limit + 1;
            EXPECT_FALSE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
            request.transfer_window = view_transfer_stream_window_bytes + workspace_frame_decoded_limit;
            EXPECT_FALSE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
        } else if (kind == BrowserMessageKind::view_capabilities_request) {
            request.transfer_window = view_transfer_stream_window_bytes;
            ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
            input = bytes;
            ASSERT_TRUE(decode_browser_messages(std::span{&input, 1}, std::span{&decoded, 1}));
            EXPECT_EQ(decoded.transfer_window, view_transfer_stream_window_bytes);
            request.transfer_window = workspace_frame_decoded_limit - 1;
            EXPECT_FALSE(encode_browser_messages(std::span{&request, 1}, std::span{&bytes, 1}));
        }
    }
}
} // namespace

TEST(ServerBrowserProtocol, ModuleOpenCarriesOnlyLanguageAndRejectsUnknownScopeFields)
{
    BrowserMessage value{.kind = BrowserMessageKind::module_open, .world = 7, .generation = 2, .request = 1, .language = 1};
    std::string bytes;
    ASSERT_TRUE(encode_browser_messages(std::span{&value, 1}, std::span{&bytes, 1}));
    const std::string_view wire = bytes;
    BrowserMessage decoded;
    ASSERT_TRUE(decode_browser_messages(std::span{&wire, 1}, std::span{&decoded, 1}));
    EXPECT_EQ(decoded.kind, value.kind);
    EXPECT_EQ(decoded.language, 1u);
    auto j = nlohmann::json::parse(bytes);
    EXPECT_FALSE(j.contains("resource"));
    j["resource"] = 1;
    auto bad = j.dump();
    const std::string_view input = bad;
    EXPECT_FALSE(decode_browser_messages(std::span{&input, 1}, std::span{&decoded, 1}));
    value.language = UINT32_MAX;
    EXPECT_FALSE(encode_browser_messages(std::span{&value, 1}, std::span{&bytes, 1}));
    value.kind = BrowserMessageKind::module_failed;
    value.status = 3;
    ASSERT_TRUE(encode_browser_messages(std::span{&value, 1}, std::span{&bytes, 1}));
    const std::string_view failure = bytes;
    ASSERT_TRUE(decode_browser_messages(std::span{&failure, 1}, std::span{&decoded, 1}));
    EXPECT_EQ(decoded.status, 3u);
}

TEST_F(ServerBrowser, FailedResourceReadsIdentifyRequestResourceAndExtent)
{
    add("areas/forest.caf.json", "12345", false);
    BrowserMessage request;
    request.kind = BrowserMessageKind::resources_request;
    request.world = catalog.world;
    request.generation = catalog.generation;
    request.request = 51;
    request.resources = {{1, 6}};
    BrowserMessage output;
    std::string error;
    EXPECT_FALSE(serve_browser_requests(catalog, {&request, 1}, {&output, 1}, error));
    EXPECT_NE(error.find("request=51"), error.npos) << error;
    EXPECT_NE(error.find("resource id=1 offset=6"), error.npos);
    EXPECT_NE(error.find("areas/forest.caf.json"), error.npos);
    EXPECT_NE(error.find("size=5"), error.npos);
    request.resources[0].offset = 1;
    ASSERT_TRUE(serve_browser_requests(catalog, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(output.chunks[0].bytes, "2345");
}

TEST_F(ServerBrowser, LegacyDocumentsAreListedWithoutDecodingOrTransfer)
{
    const auto source = root / "module";
    fs::create_directories(source);
    std::ofstream{source / "broken.are"} << "invalid GFF area";
    std::ofstream{source / "module.ifo.json"} << "{}";
    ASSERT_TRUE(nw::kernel::resman().load_module(source));
    std::string error;
    ASSERT_TRUE(build_browser_catalog(catalog, 7, error)) << error;
    const auto row = std::ranges::find(catalog.resources, "broken.are", &CatalogResource::path);
    ASSERT_NE(row, catalog.resources.end());
    EXPECT_EQ(row->format, "gff");
    EXPECT_FALSE(row->startup);
    EXPECT_EQ(catalog.resources.size(), 2u); // No legacy minimap decode.
    std::array<std::string, 1> output{"keep"};
    EXPECT_FALSE(read_catalog_resources(catalog, std::span{&row->id, 1}, output, error));
    EXPECT_NE(error.find("Native JSON project resource required"), error.npos) << error;
    EXPECT_NE(error.find("broken.are"), error.npos);
    EXPECT_EQ(output[0], "keep");
    nw::kernel::resman().unload_module();
}

TEST_F(ServerBrowser, ThirdPartyParseErrorsKeepTheCatalogResourceFrame)
{
    const auto source = root / "module";
    fs::create_directories(source);
    std::ofstream{source / "malformed.caf.json"} << "{broken";
    std::ofstream{source / "module.ifo.json"} << "{}";
    ASSERT_TRUE(nw::kernel::resman().load_module(source));
    std::string error;
    const bool built = build_browser_catalog(catalog, 7, error);
    nw::kernel::resman().unload_module();
    EXPECT_FALSE(built);
    EXPECT_NE(error.find("parse_error"), error.npos) << error;
    EXPECT_NE(error.find("malformed"), error.npos);
    EXPECT_NE(error.find("map resource="), error.npos);
    EXPECT_TRUE(catalog.resources.empty());
}

TEST(ServerBrowserProtocol, TileOptInRequiresExplicitBooleanAndSpatialUpdates)
{
    BrowserMessage source{.kind = BrowserMessageKind::area_open, .world = 7, .generation = 1, .request = 1, .resource = 2, .spatial_updates = true, .tile_updates = true};
    std::string encoded;
    ASSERT_TRUE(encode_browser_messages({&source, 1}, {&encoded, 1}));
    const auto original = nlohmann::json::parse(encoded);
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = original;
        if (mode == 0) { invalid.erase("tile_updates"); }
        if (mode == 1) { invalid["tile_updates"] = 1; }
        if (mode == 2) { invalid["tile_updates"] = "true"; }
        if (mode == 3) { invalid["spatial_updates"] = false; }
        const auto bytes = invalid.dump();
        const std::string_view wire = bytes;
        BrowserMessage result;
        EXPECT_FALSE(decode_browser_messages({&wire, 1}, {&result, 1}));
    }
    const std::string_view wire = encoded;
    BrowserMessage result;
    ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&result, 1}));
    EXPECT_TRUE(result.tile_updates);
}

TEST(ServerBrowserProtocol, MembershipOptInRequiresExplicitBooleanAndCombinedUpdates)
{
    BrowserMessage source{.kind = BrowserMessageKind::area_open, .world = 7, .generation = 1, .request = 1, .resource = 2, .spatial_updates = true, .tile_updates = true, .membership_updates = true};
    std::string encoded;
    ASSERT_TRUE(encode_browser_messages({&source, 1}, {&encoded, 1}));
    const auto original = nlohmann::json::parse(encoded);
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = original;
        if (mode == 0) { invalid.erase("membership_updates"); }
        if (mode == 1) { invalid["membership_updates"] = 1; }
        if (mode == 2) { invalid["membership_updates"] = "true"; }
        if (mode == 3) { invalid["spatial_updates"] = false; }
        if (mode == 4) { invalid["tile_updates"] = false; }
        const auto bytes = invalid.dump();
        const std::string_view wire = bytes;
        BrowserMessage result;
        EXPECT_FALSE(decode_browser_messages({&wire, 1}, {&result, 1}));
    }
    const std::string_view wire = encoded;
    BrowserMessage result;
    ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&result, 1}));
    EXPECT_TRUE(result.membership_updates);
}

TEST(ServerBrowserProtocol, CombinedMembershipOptInUsesBrowserVersionOne)
{
    BrowserMessage source{.kind = BrowserMessageKind::area_open, .world = 7, .generation = 1, .request = 1, .resource = 2, .spatial_updates = true, .tile_updates = true, .membership_updates = true};
    std::string encoded;
    ASSERT_TRUE(encode_browser_messages({&source, 1}, {&encoded, 1}));
    const auto original = nlohmann::json::parse(encoded);
    EXPECT_EQ(original["version"], browser_version);
    EXPECT_FALSE(original.contains("membership_version"));
    const std::string_view wire = encoded;
    BrowserMessage result;
    ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&result, 1}));
    EXPECT_TRUE(result.membership_updates);
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = original;
        if (mode == 0) { invalid["membership_version"] = 2; }
        if (mode == 1) { invalid["tile_updates"] = false; }
        if (mode == 2) { invalid["kind"] = "object_open"; }
        if (mode == 3) { invalid["version"] = 9; }
        const auto bytes = invalid.dump();
        const std::string_view malformed = bytes;
        EXPECT_FALSE(decode_browser_messages({&malformed, 1}, {&result, 1})) << mode;
    }
}

TEST(ServerBrowserProtocol, ResourcePatchTopologyAddedRemovedAndDeletedFormatRoundTrip)
{
    BrowserMessage patch{
        .kind = BrowserMessageKind::resource_patch,
        .world = 7,
        .generation = 2,
        .content_revision = 4,
        .previous_revision = 3,
        .patches = {{1, 128, "Updated Area", true}},
        .added = {
            {5, 256, nw::ResourceType::caf, "areas/new_area.caf.json", "New Area", "json", false},
            {6, 64, nw::ResourceType::caf, "areas/new_area.caf.json.tiles", "New Area", "tiles", false},
        },
        .removed = {2, 3},
    };
    std::string encoded;
    ASSERT_TRUE(encode_browser_messages({&patch, 1}, {&encoded, 1}));
    const std::string_view wire = encoded;
    BrowserMessage decoded;
    ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&decoded, 1}));
    EXPECT_EQ(decoded.kind, BrowserMessageKind::resource_patch);
    EXPECT_EQ(decoded.patches.size(), 1u);
    ASSERT_EQ(decoded.added.size(), 2u);
    EXPECT_EQ(decoded.added[0].id, 5u);
    EXPECT_EQ(decoded.added[0].path, "areas/new_area.caf.json");
    EXPECT_EQ(decoded.added[1].id, 6u);
    EXPECT_EQ(decoded.added[1].format, "tiles");
    EXPECT_EQ(decoded.removed, (std::vector<uint32_t>{2, 3}));

    // Catalog snapshot may carry "deleted" tombstones (size==0, startup==false),
    // but non-zero size or startup==true for "deleted" must reject.
    BrowserMessage catalog_msg{
        .kind = BrowserMessageKind::catalog,
        .world = 7,
        .generation = 2,
        .request = 1,
        .total = 1,
        .catalog = {{1, 0, nw::ResourceType::caf, "areas/gone.caf.json", "Gone", "deleted", false}},
    };
    ASSERT_TRUE(encode_browser_messages({&catalog_msg, 1}, {&encoded, 1}));
    const std::string_view cat_wire = encoded;
    ASSERT_TRUE(decode_browser_messages({&cat_wire, 1}, {&decoded, 1}));
    ASSERT_EQ(decoded.catalog.size(), 1u);
    EXPECT_EQ(decoded.catalog[0].format, "deleted");
    EXPECT_EQ(decoded.catalog[0].size, 0u);

    catalog_msg.catalog[0].size = 1;
    EXPECT_FALSE(encode_browser_messages({&catalog_msg, 1}, {&encoded, 1}));
    catalog_msg.catalog[0].size = 0;
    catalog_msg.catalog[0].startup = true;
    EXPECT_FALSE(encode_browser_messages({&catalog_msg, 1}, {&encoded, 1}));

    // Empty patch (no patches, no added, no removed) must reject.
    BrowserMessage empty_patch{
        .kind = BrowserMessageKind::resource_patch,
        .world = 7,
        .generation = 2,
        .content_revision = 5,
        .previous_revision = 4,
    };
    EXPECT_FALSE(encode_browser_messages({&empty_patch, 1}, {&encoded, 1}));

    // Duplicate removed ID or non-contiguous added IDs must reject.
    auto bad_removed = patch;
    bad_removed.removed = {2, 2};
    EXPECT_FALSE(encode_browser_messages({&bad_removed, 1}, {&encoded, 1}));
    auto bad_added = patch;
    bad_added.added[1].id = 8;
    EXPECT_FALSE(encode_browser_messages({&bad_added, 1}, {&encoded, 1}));
}
