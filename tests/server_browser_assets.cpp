#include "server_browser_assets_fixture.hpp"

namespace {

TEST_F(BrowserAssetAcquisition, NativeDirectoryAcquiresAndPublishesAtExistingPrecedence)
{
    const auto selected = add("models/chosen.mdl", model("selected"));
    const auto overridden = add("models/overridden.mdl", "module");
    const auto hak = add("models/in_hak.mdl", "module");
    const auto unopened = add("models/unopened.mdl", "unopened");
    write(root / "base/chosen.mdl", model("base"));
    write(root / "override/overridden.mdl", "override");
    write(root / "hak/test_hak/in_hak.mdl", "hak");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(resources->module_format(), ModuleResourceFormat::native_json);
    const auto generation = resources->generation();
    const std::array keys{Resource{"chosen"sv, ResourceType::mdl}, Resource{"overridden"sv, ResourceType::mdl}, Resource{"in_hak"sv, ResourceType::mdl}};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, keys, assets, error)) << error;
    ASSERT_EQ(assets.resources, (std::vector<uint32_t>{selected}));
    EXPECT_EQ(resources->demand(keys[0]).bytes.string_view(), model("base"));
    EXPECT_FALSE(publish_browser_assets(session, *resources, assets, error));
    EXPECT_EQ(resources->generation(), generation);
    download(assets);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    EXPECT_GT(resources->generation(), generation);
    EXPECT_EQ(resources->module_format(), ModuleResourceFormat::native_json);
    EXPECT_EQ(resources->demand(keys[0]).bytes.string_view(), model("selected"));
    EXPECT_EQ(resources->demand(keys[1]).bytes.string_view(), "override");
    EXPECT_EQ(resources->demand(keys[2]).bytes.string_view(), "hak");
    EXPECT_TRUE(session.published[selected - 1]);
    for (const auto id : {overridden, hak, unopened}) {
        EXPECT_FALSE(session.complete[id - 1]);
        EXPECT_FALSE(fs::exists(session.resources_path / catalog.resources[id - 1].path));
    }
}

TEST_F(BrowserAssetAcquisition, DownloadsBeforePublishingAndLoadsOnlyRequestedWinningModuleAssets)
{
    const Resource key{"chosen"sv, ResourceType::mdl};
    write(root / "base/chosen.mdl", model("base"));
    const auto selected = add("models/chosen.mdl", model("selected"));
    const auto unopened = add("models/unopened.mdl", model("unopened"));
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const auto generation = resources->generation();
    const auto objects = kernel::objects().object_count();
    const std::array keys{key, key};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, keys, assets, error)) << error;
    ASSERT_EQ(assets.resources, (std::vector<uint32_t>{selected}));
    EXPECT_FALSE(browser_assets_downloaded(session, assets, error));
    EXPECT_TRUE(error.empty());
    EXPECT_FALSE(publish_browser_assets(session, *resources, assets, error));
    EXPECT_EQ(resources->generation(), generation);
    download(assets);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_EQ(resources->demand(key).bytes.string_view(), model("base"));
    EXPECT_FALSE(session.published[selected - 1]);
    EXPECT_FALSE(session.complete[unopened - 1]);
    EXPECT_FALSE(fs::exists(session.resources_path / "models/unopened.mdl"));
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    EXPECT_GT(resources->generation(), generation);
    EXPECT_EQ(assets.resource_generation, resources->generation());
    EXPECT_TRUE(session.published[selected - 1]);
    nw::model::Mdl loaded{resources->demand(key)};
    ASSERT_TRUE(loaded.valid());
    EXPECT_EQ(loaded.model.name, "selected");
    EXPECT_EQ(kernel::objects().object_count(), objects);
    const auto published = resources->generation();
    ASSERT_TRUE(queue_browser_assets(session, *resources, keys, assets, error)) << error;
    EXPECT_TRUE(session.queued.empty());
    ASSERT_TRUE(browser_assets_downloaded(session, assets, error));
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    EXPECT_EQ(resources->generation(), published);
}

TEST_F(BrowserAssetAcquisition, OverridesAndHaksWinWithoutDownloadingTheirModuleCopies)
{
    const auto overridden = add("models/overridden.mdl", "module");
    const auto hak = add("models/in_hak.mdl", "module");
    write(root / "override/overridden.mdl", "override");
    write(root / "hak/test_hak/in_hak.mdl", "hak");
    write(root / "base/only_base.mdl", "base");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const std::array keys{Resource{"overridden"sv, ResourceType::mdl}, Resource{"in_hak"sv, ResourceType::mdl}, Resource{"only_base"sv, ResourceType::mdl}};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, keys, assets, error)) << error;
    EXPECT_TRUE(assets.resources.empty());
    EXPECT_EQ(assets.module_bytes, 0u);
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(session.complete[overridden - 1]);
    EXPECT_FALSE(session.complete[hak - 1]);
    EXPECT_EQ(resources->demand(keys[0]).bytes.string_view(), "override");
    EXPECT_EQ(resources->demand(keys[1]).bytes.string_view(), "hak");
    EXPECT_EQ(resources->demand(keys[2]).bytes.string_view(), "base");
    const auto generation = resources->generation();
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    EXPECT_EQ(resources->generation(), generation);
}

TEST_F(BrowserAssetAcquisition, CatalogOrderWinsOverAnAlreadyPublishedDuplicate)
{
    const auto first = add("a/shared.mdl", model("first"));
    const auto later = add("z/shared.mdl", model("later"));
    mount();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(request_browser_resources(session, std::span{&later, 1}));
    exchange();
    ASSERT_TRUE(publish_browser_resources(session, *resources, error)) << error;
    const Resource key{"shared"sv, ResourceType::mdl};
    EXPECT_EQ(resources->demand(key).bytes.string_view(), model("later"));
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&key, 1}, assets, error)) << error;
    EXPECT_EQ(assets.resources, (std::vector<uint32_t>{first}));
    download(assets);
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    EXPECT_EQ(resources->demand(key).bytes.string_view(), model("first"));
}

TEST_F(BrowserAssetAcquisition, LargerThanFourMiBStaysUnpublishedUntilEveryChunkArrives)
{
    const std::string bytes(4291754, 'x');
    const auto id = add("assets/large.wav", bytes);
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const Resource key{"large"sv, ResourceType::wav};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&key, 1}, assets, error)) << error;
    const auto generation = resources->generation();
    size_t chunks = 0;
    while (!browser_assets_downloaded(session, assets, error)) {
        ASSERT_TRUE(error.empty()) << error;
        EXPECT_FALSE(fs::exists(session.resources_path / "assets/large.wav"));
        EXPECT_FALSE(resources->contains(key));
        EXPECT_EQ(resources->generation(), generation);
        exchange();
        ASSERT_FALSE(HasFatalFailure());
        ++chunks;
    }
    EXPECT_GT(chunks, 1u);
    EXPECT_FALSE(session.published[id - 1]);
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    EXPECT_EQ(resources->demand(key).bytes.string_view(), bytes);
}

TEST_F(BrowserAssetAcquisition, InvalidAdmissionPreservesOutputAndQueueAndAcceptsTheExistingSingleResourceLimit)
{
    add("one.wav", "one");
    add("two.wav", "two");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const Resource one{"one"sv, ResourceType::wav};
    BrowserAssets output;
    output.world = 987;
    const auto rejects = [&](std::span<const Resource> keys) {
        EXPECT_FALSE(queue_browser_assets(session, *resources, keys, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output.world, 987u);
        EXPECT_TRUE(session.queued.empty());
    };
    const std::vector<Resource> many(browser_asset_batch_limit + 1, one);
    rejects(many);
    const Resource invalid;
    rejects(std::span{&invalid, 1});
    const std::array missing{one, Resource{"missing"sv, ResourceType::wav}};
    rejects(missing);
    session.catalog[1].type = ResourceType::tga;
    rejects(std::span{&one, 1});
    session.catalog[1].type = ResourceType::wav;
    session.catalog[1].size = browser_resource_limit;
    const std::array oversized{one, Resource{"two"sv, ResourceType::wav}};
    rejects(oversized);
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&one, 1}, output, error)) << error;
    EXPECT_EQ(output.module_bytes, browser_resource_limit);
    EXPECT_EQ(session.queued.size(), 1u);
}

TEST_F(BrowserAssetAcquisition, ReconnectFailureAndRegistryReplacementInvalidatePlans)
{
    add("one.wav", "one");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const Resource key{"one"sv, ResourceType::wav};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&key, 1}, assets, error)) << error;
    download(assets);
    for (auto* value : {&assets.world, &assets.catalog_generation, &assets.service_generation}) {
        ++*value;
        EXPECT_FALSE(browser_assets_downloaded(session, assets, error));
        EXPECT_FALSE(error.empty());
        --*value;
    }
    auto old = assets;
    old.session_directory /= "different-client";
    EXPECT_FALSE(browser_assets_downloaded(session, old, error));
    ASSERT_TRUE(resources->refresh_module_resources(error));
    EXPECT_FALSE(publish_browser_assets(session, *resources, assets, error));
    EXPECT_FALSE(session.published[1]);
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&key, 1}, assets, error)) << error;
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    fail_browser_session(session, "Disconnected");
    EXPECT_FALSE(browser_assets_downloaded(session, assets, error));
    EXPECT_FALSE(publish_browser_assets(session, *resources, assets, error));
    EXPECT_EQ(resources->demand(key).bytes.string_view(), "one");
}

TEST_F(BrowserAssetAcquisition, PublicationFailureKeepsThePreviousRegistryAndCanBeRetried)
{
    add("one.wav", "one");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const Resource key{"one"sv, ResourceType::wav};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&key, 1}, assets, error)) << error;
    download(assets);
    const auto generation = resources->generation();
    const auto published = session.published;
    fs::rename(session.resources_path, session.directory / "moved");
    EXPECT_FALSE(publish_browser_assets(session, *resources, assets, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_EQ(session.published, published);
    EXPECT_FALSE(resources->contains(key));
    fs::rename(session.directory / "moved", session.resources_path);
    ASSERT_TRUE(publish_browser_assets(session, *resources, assets, error)) << error;
    EXPECT_EQ(resources->demand(key).bytes.string_view(), "one");
}

TEST_F(BrowserAssetAcquisition, CacheWriteFailureNeverPublishesThePendingAsset)
{
    const auto id = add("one.wav", "one");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const Resource key{"one"sv, ResourceType::wav};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&key, 1}, assets, error)) << error;
    fs::create_directory(session.directory / "incomplete" / std::to_string(id));
    const auto request = next_browser_request(session);
    ASSERT_TRUE(request.has_value());
    BrowserMessage reply;
    ASSERT_TRUE(serve_browser_requests(catalog, std::span{&*request, 1}, std::span{&reply, 1}, error));
    const auto generation = resources->generation();
    EXPECT_FALSE(accept_browser_messages(session, std::span{&reply, 1}));
    EXPECT_FALSE(browser_assets_downloaded(session, assets, error));
    EXPECT_FALSE(publish_browser_assets(session, *resources, assets, error));
    EXPECT_FALSE(session.complete[id - 1]);
    EXPECT_FALSE(session.published[id - 1]);
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_FALSE(resources->contains(key));
}

TEST_F(BrowserAssetAcquisition, ChangedCompletedFilesRejectBeforeRegistryPublication)
{
    add("one.wav", "one");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const Resource key{"one"sv, ResourceType::wav};
    BrowserAssets assets;
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&key, 1}, assets, error)) << error;
    download(assets);
    const auto generation = resources->generation();
    write(session.resources_path / "one.wav", "truncated");
    EXPECT_FALSE(publish_browser_assets(session, *resources, assets, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_FALSE(session.published[1]);
    EXPECT_FALSE(resources->contains(key));
}
TEST_F(BrowserAssetAcquisition, IndexedLookupAndReadsRespectPrecedenceWithoutPublishing)
{
    const auto module = add("module.wav", "module");
    add("local.wav", "module");
    write(root / "base/module.wav", "old");
    write(root / "override/local.wav", "override");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    BrowserAssetIndex index;
    ASSERT_TRUE(index_browser_assets(session, *resources, index, error)) << error;
    const std::array keys{Resource{"module"sv, ResourceType::wav}, Resource{"local"sv, ResourceType::wav}, Resource{"missing"sv, ResourceType::wav}};
    std::array<BrowserAssetLocation, 3> locations;
    ASSERT_TRUE(locate_browser_assets(session, *resources, index, keys, locations, error)) << error;
    EXPECT_EQ(locations[0].catalog, module);
    EXPECT_TRUE(locations[0].available);
    EXPECT_EQ(locations[1].catalog, 0u);
    EXPECT_TRUE(locations[1].available);
    EXPECT_FALSE(locations[2].available);
    const auto requested = std::span{keys}.first(2);
    std::array<ResourceData, 2> output;
    output[0].name = keys[2];
    EXPECT_FALSE(read_browser_assets(session, *resources, index, requested, output, error));
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(output[0].name, keys[2]);
    BrowserAssets batch;
    ASSERT_TRUE(queue_browser_assets(session, *resources, index, requested, batch, error)) << error;
    download(batch);
    const auto generation = resources->generation();
    ASSERT_TRUE(read_browser_assets(session, *resources, index, requested, output, error)) << error;
    EXPECT_EQ(output[0].bytes.string_view(), "module");
    EXPECT_EQ(output[1].bytes.string_view(), "override");
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_FALSE(session.published[module - 1]);
    EXPECT_EQ(resources->demand(keys[0]).bytes.string_view(), "old");
    write(session.resources_path / "module.wav", "changed");
    EXPECT_FALSE(read_browser_assets(session, *resources, index, requested, output, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output[0].bytes.string_view(), "module");
    ++index.scope.service_generation;
    EXPECT_FALSE(locate_browser_assets(session, *resources, index, keys, locations, error));
    EXPECT_EQ(locations[0].catalog, module);
    EXPECT_FALSE(error.empty());
}

TEST_F(BrowserAssetAcquisition, IndexedReadsRejectCapacityAndMissingKeysWithoutReplacingOutput)
{
    add("empty.wav", "");
    mount();
    BrowserAssetIndex index;
    ASSERT_TRUE(index_browser_assets(session, *resources, index, error));
    const Resource empty{"empty"sv, ResourceType::wav}, missing{"missing"sv, ResourceType::wav};
    ResourceData output;
    output.name = missing;
    EXPECT_FALSE(read_browser_assets(session, *resources, index, std::span{&empty, 1}, {}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(read_browser_assets(session, *resources, index, std::span{&missing, 1}, std::span{&output, 1}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output.name, missing);
    BrowserAssets batch;
    ASSERT_TRUE(queue_browser_assets(session, *resources, index, std::span{&empty, 1}, batch, error));
    download(batch);
    ASSERT_TRUE(read_browser_assets(session, *resources, index, std::span{&empty, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output.name, empty);
    EXPECT_EQ(output.bytes.size(), 0u);
    fs::remove(session.resources_path / "empty.wav");
    EXPECT_FALSE(read_browser_assets(session, *resources, index, std::span{&empty, 1}, std::span{&output, 1}, error));
    EXPECT_FALSE(error.empty());
}
} // namespace
