#include "server_browser_assets_fixture.hpp"

#include "../tools/client/nwn_tile_assets.hpp"

#include <nw/kernel/TilesetRegistry.hpp>
#include <nw/server/view_data.hpp>
#include <nw/util/scope_exit.hpp>

namespace {
class NwnTileAcquisition : public BrowserAssetAcquisition {
protected:
    NwnTileAssets assets;

    static std::string tileset(std::initializer_list<std::string_view> models, std::string_view height = "5")
    {
        std::string result = "[GENERAL]\nTransition=" + std::string{height}
            + "\n[TILES]\nCount=" + std::to_string(models.size()) + "\n";
        size_t index = 0;
        for (const auto name : models) {
            result += "[TILE" + std::to_string(index++) + "]\nModel=" + std::string{name} + "\n";
        }
        return result;
    }
    void begin(std::initializer_list<NwnTileAssetInput> views)
    {
        ASSERT_TRUE(begin_nwn_tile_assets(session, *resources, std::span{views.begin(), views.size()}, assets, error)) << error;
    }
    void run()
    {
        for (size_t steps = 0; steps < 10000
            && (assets.phase == NwnTileAssetPhase::tilesets || assets.phase == NwnTileAssetPhase::models);
            ++steps) {
            advance_nwn_tile_assets(session, *resources, assets);
            if (!session.queued.empty()) { exchange(); }
            if (HasFatalFailure()) { return; }
        }
    }
    void finish()
    {
        run();
        ASSERT_EQ(assets.phase, NwnTileAssetPhase::ready) << assets.diagnostic;
    }
};

TEST_F(NwnTileAcquisition, ModuleSetWinsOverBaseAndCachedTilesetWithoutPublishingUnusedTiles)
{
    write(root / "base/view_tiles.set", tileset({"stale"}));
    const auto set = add("view_tiles.set", tileset({"Selected", "unused", "selected", ""}, "7.5"));
    const auto selected = add("selected.mdl", model("selected"));
    const auto unused = add("unused.mdl", model("unused"));
    const auto document = add("unrelated.are.json", "{}");
    mount();
    ASSERT_FALSE(HasFatalFailure());
    // A native registry consumer can still hold the old SET while a replacement
    // is being acquired. Discovery must use winning bytes, not this cached row.
    auto old = resources->demand(Resource{"view_tiles"sv, ResourceType::set});
    Tileset stale;
    ASSERT_TRUE(decode_tilesets(std::span{&old, 1}, std::span{&stale, 1}, error));
    auto& registry = kernel::tilesets().tileset_map_;
    ASSERT_TRUE(registry.emplace("view_tiles", std::move(stale)).second);
    auto cleanup = scope_exit([&] { registry.erase("view_tiles"); });
    const auto registered = registry.size();
    const auto generation = resources->generation();
    const auto objects = kernel::objects().object_count();
    const std::array first{AreaTile{.id = 2}, AreaTile{.id = -1}, AreaTile{.id = 0}, AreaTile{.id = 3}};
    const std::array second{AreaTile{.id = 0}};
    begin({{"VIEW_TILES", first}, {"view_tiles", second}});
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(publish_nwn_tile_assets(session, *resources, assets, error));
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(assets.tilesets.size(), 1u);
    EXPECT_EQ(assets.model_names, (std::vector<std::string>{"selected"}));
    ASSERT_EQ(assets.areas.size(), 2u);
    EXPECT_EQ(assets.areas[0].models, (std::vector<uint32_t>{0, NwnTileAssets::absent, 0, NwnTileAssets::absent}));
    EXPECT_EQ(assets.areas[1].models, (std::vector<uint32_t>{0}));
    EXPECT_FLOAT_EQ(assets.areas[0].tile_height, 7.5f);
    EXPECT_TRUE(assets.areas[0].tile_ids.empty());
    EXPECT_TRUE(assets.areas[1].tile_ids.empty());
    EXPECT_EQ(assets.model_assets.models.size(), 1u);
    EXPECT_TRUE(session.complete[set - 1]);
    EXPECT_TRUE(session.complete[selected - 1]);
    EXPECT_FALSE(session.complete[unused - 1]);
    EXPECT_FALSE(session.complete[document - 1]);
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(registry.size(), registered);
    EXPECT_EQ(kernel::tilesets().get("view_tiles")->tiles[0].model, "stale");
    EXPECT_FALSE(session.published[set - 1]);
    ASSERT_TRUE(publish_nwn_tile_assets(session, *resources, assets, error)) << error;
    EXPECT_GT(resources->generation(), generation);
    nw::model::Mdl loaded{resources->demand(Resource{"selected"sv, ResourceType::mdl})};
    EXPECT_TRUE(loaded.valid());
    EXPECT_EQ(loaded.model.name, "selected");
    const auto published = resources->generation();
    ASSERT_TRUE(publish_nwn_tile_assets(session, *resources, assets, error)) << error;
    EXPECT_EQ(resources->generation(), published);
}

TEST_F(NwnTileAcquisition, InstalledSetsAndModelsPreventDownloadingModuleCopies)
{
    const auto overridden = add("overridden.set", "invalid module SET");
    const auto in_hak = add("in_hak.set", "invalid module SET");
    const auto mdl = add("local.mdl", "invalid module MDL");
    write(root / "override/overridden.set", tileset({"local"}));
    write(root / "hak/test_hak/in_hak.set", tileset({"local"}));
    write(root / "hak/test_hak/local.mdl", model("local"));
    write(root / "base/in_base.set", tileset({"base"}));
    write(root / "base/base.mdl", model("base"));
    mount();
    const auto generation = resources->generation();
    const std::array cells{AreaTile{}};
    begin({{"overridden", cells}, {"in_hak", cells}, {"in_base", cells}});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(session.complete[overridden - 1]);
    EXPECT_FALSE(session.complete[in_hak - 1]);
    EXPECT_FALSE(session.complete[mdl - 1]);
    EXPECT_EQ(assets.model_names, (std::vector<std::string>{"local", "base"}));
    EXPECT_TRUE(session.queued.empty());
    ASSERT_TRUE(publish_nwn_tile_assets(session, *resources, assets, error)) << error;
    EXPECT_EQ(resources->generation(), generation);
}

TEST_F(NwnTileAcquisition, OwnsSelectionsAndSharesModelsAcrossDifferentSets)
{
    add("first.set", tileset({"shared", "extra"}));
    add("second.set", tileset({"SHARED"}, "10"));
    write(root / "hak/test_hak/shared.mdl", model("shared"));
    const auto extra = add("extra.mdl", model("extra"));
    mount();
    {
        std::string first = "first", second = "second";
        std::vector<AreaTile> cells{{.id = 0}, {.id = 1}};
        begin({{first, cells}, {second, std::span{cells}.first(1)}});
    }
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(assets.model_names, (std::vector<std::string>{"shared", "extra"}));
    EXPECT_EQ(assets.areas[0].models, (std::vector<uint32_t>{0, 1}));
    EXPECT_EQ(assets.areas[1].models, (std::vector<uint32_t>{0}));
    EXPECT_FLOAT_EQ(assets.areas[1].tile_height, 10.0f);
    EXPECT_EQ(assets.model_assets.models.size(), 2u);
    EXPECT_TRUE(session.complete[extra - 1]);
}

TEST_F(NwnTileAcquisition, EmptyAndVoidSelectionsNeedNoModelGraph)
{
    write(root / "base/empty.set", tileset({"", "absent_unselected"}));
    mount();
    begin({});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(assets.areas.empty());
    EXPECT_TRUE(assets.model_assets.assets.empty());
    const std::array cells{AreaTile{.id = -1}, AreaTile{.id = 0}};
    begin({{"empty", cells}, {"empty", {}}});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(assets.areas[0].models, (std::vector<uint32_t>(2, NwnTileAssets::absent)));
    EXPECT_TRUE(assets.areas[1].models.empty());
    EXPECT_TRUE(assets.model_assets.assets.empty());
}

TEST_F(NwnTileAcquisition, AdmissionRejectsInvalidInputsWithoutReplacingOutputOrQueuing)
{
    write(root / "base/valid.set", tileset({"unused"}));
    mount();
    assets.diagnostic = "retained";
    const std::array invalid{AreaTile{.id = -2}};
    std::vector<AreaTile> too_many(server::view_cells_limit + 1);
    const std::string long_name(Resref::maximum_size + 1, 'a');
    const std::array inputs{NwnTileAssetInput{"missing", {}}, NwnTileAssetInput{"", {}},
        NwnTileAssetInput{long_name, {}}, NwnTileAssetInput{"valid", invalid}, NwnTileAssetInput{"valid", too_many}};
    for (const auto& input : inputs) {
        EXPECT_FALSE(begin_nwn_tile_assets(session, *resources, std::span{&input, 1}, assets, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(assets.diagnostic, "retained");
        EXPECT_TRUE(session.queued.empty());
    }
    const std::vector<NwnTileAssetInput> batch(server::view_batch_limit + 1, {"valid", {}});
    EXPECT_FALSE(begin_nwn_tile_assets(session, *resources, batch, assets, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(assets.diagnostic, "retained");
    // Existing wire limits are accepted, not an invented smaller metadata cap.
    too_many.resize(server::view_cells_limit);
    for (auto& tile : too_many) {
        tile.id = -1;
    }
    std::vector<NwnTileAssetInput> maximum(server::view_batch_limit, {"valid", too_many});
    ASSERT_TRUE(begin_nwn_tile_assets(session, *resources, maximum, assets, error)) << error;
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(assets.areas.size(), server::view_batch_limit);
    EXPECT_EQ(assets.areas.back().models.size(), server::view_cells_limit);
    EXPECT_TRUE(assets.model_names.empty());
}

TEST_F(NwnTileAcquisition, InvalidSelectedIdsHeightsAndMissingModelsFailBeforePublication)
{
    write(root / "base/ids.set", tileset({"missing"}));
    write(root / "base/zero.set", tileset({""}, "0"));
    write(root / "base/negative.set", tileset({""}, "-5"));
    write(root / "base/nan.set", tileset({""}, "nan"));
    write(root / "base/inf.set", tileset({""}, "inf"));
    write(root / "base/bad.set", "[TILES]\nCount=1\n");
    mount();
    const auto generation = resources->generation();
    const std::array first{AreaTile{.id = 0}}, outside{AreaTile{.id = 1}};
    const std::array inputs{NwnTileAssetInput{"ids", outside}, NwnTileAssetInput{"ids", first},
        NwnTileAssetInput{"zero", first}, NwnTileAssetInput{"negative", first},
        NwnTileAssetInput{"nan", first}, NwnTileAssetInput{"inf", first}, NwnTileAssetInput{"bad", first}};
    for (const auto& input : inputs) {
        SCOPED_TRACE(input.tileset);
        begin({input});
        run();
        EXPECT_EQ(assets.phase, NwnTileAssetPhase::failed);
        EXPECT_FALSE(assets.diagnostic.empty());
        EXPECT_FALSE(publish_nwn_tile_assets(session, *resources, assets, error));
        EXPECT_EQ(resources->generation(), generation);
    }
}

TEST_F(NwnTileAcquisition, StaleScopesFailInSetModelAndReadyPhases)
{
    write(root / "base/valid.set", tileset({"local"}));
    write(root / "base/local.mdl", model("local"));
    mount();
    const std::array cells{AreaTile{}};
    for (const auto phase : {NwnTileAssetPhase::tilesets, NwnTileAssetPhase::models, NwnTileAssetPhase::ready}) {
        for (size_t field = 0; field < 4; ++field) {
            begin({{"valid", cells}});
            for (size_t step = 0; step < 20 && assets.phase != phase; ++step) {
                advance_nwn_tile_assets(session, *resources, assets);
            }
            ASSERT_EQ(assets.phase, phase) << assets.diagnostic;
            auto& scope = phase == NwnTileAssetPhase::tilesets ? assets.index.scope : assets.model_assets.index.scope;
            const std::array fields{&scope.world, &scope.catalog_generation, &scope.service_generation, &scope.resource_generation};
            ++*fields[field];
            EXPECT_EQ(advance_nwn_tile_assets(session, *resources, assets), NwnTileAssetPhase::failed);
            EXPECT_FALSE(assets.diagnostic.empty());
            EXPECT_FALSE(publish_nwn_tile_assets(session, *resources, assets, error));
        }
    }
}

TEST_F(NwnTileAcquisition, InterruptedAndChangedCacheFilesCannotBePublished)
{
    const auto set = add("remote.set", tileset({"local"}));
    mount();
    const auto generation = resources->generation();
    const std::array cells{AreaTile{}};
    begin({{"remote", cells}});
    EXPECT_EQ(advance_nwn_tile_assets(session, *resources, assets), NwnTileAssetPhase::tilesets);
    EXPECT_FALSE(session.complete[set - 1]);
    EXPECT_FALSE(publish_nwn_tile_assets(session, *resources, assets, error));
    session.phase = BrowserPhase::failed;
    EXPECT_EQ(advance_nwn_tile_assets(session, *resources, assets), NwnTileAssetPhase::failed);
    EXPECT_FALSE(assets.diagnostic.empty());
    session.phase = BrowserPhase::ready;
    exchange();
    ASSERT_TRUE(session.complete[set - 1]);
    write(session.resources_path / "remote.set", "truncated");
    begin({{"remote", cells}});
    EXPECT_EQ(advance_nwn_tile_assets(session, *resources, assets), NwnTileAssetPhase::failed);
    EXPECT_FALSE(assets.diagnostic.empty());
    EXPECT_FALSE(publish_nwn_tile_assets(session, *resources, assets, error));
    EXPECT_EQ(resources->generation(), generation);
}
} // namespace
