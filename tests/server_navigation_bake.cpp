#include <gtest/gtest.h>

#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace {
using namespace nw::server;
namespace fs = std::filesystem;

struct SimNavBake : testing::Test {
    fs::path project;
    nw::Module* module = nullptr;
    nw::Area* area = nullptr;
    std::vector<AreaNavAsset> assets;
    NavigationBakeStats stats;
    std::string error;

    void SetUp() override
    {
        project = nw::create_unique_tmp_path();
        module = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
        ASSERT_NE(module, nullptr);
        ASSERT_EQ(module->area_count(), 1u);
        area = module->get_area(0);
        ASSERT_NE(area, nullptr);
        ASSERT_FALSE(area->tiles.empty());
        ASSERT_EQ(nw::kernel::rules().navigation_clearances.size(), 5u);
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(project, ec);
    }

    nw::Area* append_area(const nw::Resref& name)
    {
        auto* other = nw::kernel::objects().make<nw::Area>();
        if (other) {
            other->resref = name;
            module->areas.as<nw::Vector<nw::Area*>>().push_back(other);
        }
        return other;
    }

    bool build()
    {
        return build_module_navigation(*module, project, assets, stats, error);
    }
};

TEST_F(SimNavBake, OnlyChangedGeometryIsRebaked)
{
    auto* second = append_area(nw::Resref{"second"});
    ASSERT_NE(second, nullptr);
    second->width = area->width;
    second->height = area->height;
    second->tileset = area->tileset;
    second->tiles = area->tiles;

    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.baked, 2u);
    ASSERT_EQ(assets.size(), 2u);
    ASSERT_NE(assets[0].path, assets[1].path);
    const auto first = assets[0];
    const auto old = assets[1];
    fs::last_write_time(first.path, fs::file_time_type::clock::now() - std::chrono::hours{24});
    const auto stamp = fs::last_write_time(first.path);

    area->tiles[0].mainlight1 ^= 1;
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    area->creatures.push_back(creature);
    ASSERT_TRUE(nw::kernel::objects().components().set_scale(creature->handle(), {2, 2, 2}));
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.baked, 0u);
    EXPECT_EQ(stats.reused, 2u);
    EXPECT_EQ(fs::last_write_time(first.path), stamp);

    for (auto& tile : second->tiles) {
        ++tile.height;
    }
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.baked, 1u);
    EXPECT_EQ(stats.reused, 1u);
    EXPECT_EQ(fs::last_write_time(first.path), stamp);
    EXPECT_EQ(assets[0].receipt, first.receipt);
    EXPECT_NE(assets[1].receipt, old.receipt);
    AreaNavigationState nav;
    EXPECT_FALSE(load_area_navigation(*second, old, nav));
    EXPECT_FALSE(nav.initialized);
    ASSERT_TRUE(load_area_navigation(*second, assets[1], nav));
    EXPECT_EQ(nav.surfaces.size(), 5u);

    auto& radius = nw::kernel::rules().navigation_clearances.front().radius;
    const auto previous = radius;
    radius -= 0.01f;
    AreaNavigationState stale;
    EXPECT_FALSE(load_area_navigation(*area, first, stale));
    EXPECT_TRUE(build()) << error;
    EXPECT_EQ(stats.baked, 2u);
    radius = previous;
}

TEST_F(SimNavBake, MixedAreaBatchesMatchIndividualBakesInAuthoredOrder)
{
    // More than one dispatch even on a machine with the maximum worker count.
    std::vector<nw::Area*> rows{area};
    for (int i = 0; i < 259; ++i) {
        auto* next = append_area(nw::Resref{"batch_" + std::to_string(i)});
        ASSERT_NE(next, nullptr);
        next->tileset = area->tileset;
        next->width = 1 + i % 3;
        next->height = 1;
        next->tiles.assign(next->width, area->tiles.front());
        for (auto& tile : next->tiles) {
            tile.height = i % 5;
        }
        rows.push_back(next);
    }
    assets.resize(rows.size());
    ASSERT_TRUE(bake_area_navigation(rows, {}, assets, stats, error)) << error;
    EXPECT_EQ(stats.baked, rows.size());
    size_t bytes = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
        AreaNavAsset single;
        NavigationBakeStats one;
        ASSERT_TRUE(bake_area_navigation({&rows[i], 1}, {}, {&single, 1}, one, error)) << error;
        EXPECT_EQ(assets[i].receipt, single.receipt) << i;
        EXPECT_TRUE(assets[i].bytes == single.bytes) << i;
        bytes += single.bytes.size();
    }
    EXPECT_EQ(stats.bytes, bytes);
}

TEST_F(SimNavBake, InvalidInputStillPublishesEarlierRowsForRetry)
{
    std::array<nw::Area*, 2> rows{area, nullptr};
    assets.resize(rows.size());
    ASSERT_FALSE(bake_area_navigation(rows, project, assets, stats, error));
    EXPECT_EQ(error, "Missing module area at index 1");
    EXPECT_EQ(stats.baked, 1u);
    EXPECT_TRUE(fs::is_regular_file(assets.front().path));
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.reused, 1u);
    EXPECT_EQ(stats.baked, 0u);
}

TEST_F(SimNavBake, PublishFailureKeepsCompletedAreasReusable)
{
    std::array<nw::Area*, 3> rows{area, append_area(nw::Resref{"blocked"}), append_area(nw::Resref{"last"})};
    for (size_t i = 1; i < rows.size(); ++i) {
        ASSERT_NE(rows[i], nullptr);
        rows[i]->width = area->width;
        rows[i]->height = area->height;
        rows[i]->tileset = area->tileset;
        rows[i]->tiles = area->tiles;
    }
    const auto blocked = project / ".rollnw/cache/navigation/area-blocked.rnav";
    ASSERT_TRUE(fs::create_directories(blocked));
    ASSERT_FALSE(build());
    EXPECT_NE(error.find("Cannot publish navigation for 'blocked'"), std::string::npos) << error;
    EXPECT_EQ(stats.baked, 2u);
    EXPECT_TRUE(fs::is_regular_file(assets.front().path));
    EXPECT_TRUE(fs::is_regular_file(assets.back().path));
    ASSERT_TRUE(fs::remove(blocked));
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.reused, 2u);
    EXPECT_EQ(stats.baked, 1u);
}

TEST_F(SimNavBake, MissingModelLeavesTheSameGapAsAVoidTile)
{
    ASSERT_NE(area->tileset, nullptr);
    ASSERT_GT(area->tiles.size(), 1u);
    auto* original = area->tileset;
    auto tileset = *original;
    area->tileset = &tileset;
    SCOPE_EXIT([&] { area->tileset = original; });
    const auto missing = static_cast<int32_t>(tileset.tiles.size());
    tileset.tiles.push_back({.model = "rnw_missing_tile"});
    area->tiles.front().id = missing;
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.baked, 1u);
    AreaNavigationInputs inputs;
    EXPECT_FALSE(gather_placement_inputs(*area, inputs));
    area->tiles.front().id = nw::kAreaTileVoidId;
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.reused, 1u);
    area->tiles.front().id = missing + 1;
    EXPECT_FALSE(build());
    for (auto& tile : area->tiles) {
        tile.id = missing;
    }
    EXPECT_FALSE(build());
}

TEST_F(SimNavBake, ReportsAllAreasIncludingCacheHitsAndEmptyRows)
{
    auto* other = append_area(nw::Resref{"empty"});
    ASSERT_NE(other, nullptr);
    other->width = other->height = 0;
    const auto progress = project / "ready.json.nav";
    for (auto expected : {"2 2 1", "2 2 0"}) {
        ASSERT_TRUE(build_module_navigation(*module, project, assets, stats, error, progress)) << error;
        std::ifstream stream(progress);
        std::string row;
        ASSERT_TRUE(std::getline(stream, row));
        EXPECT_EQ(row, expected);
        EXPECT_EQ(stats.without_geometry, 1u);
    }
}

TEST_F(SimNavBake, CorruptionIsRepairedOnlyByBuild)
{
    ASSERT_TRUE(build()) << error;
    const auto path = assets.front().path;
    ASSERT_TRUE(fs::is_regular_file(path));
    const auto length = fs::file_size(path);
    ASSERT_GT(length, 64u);
    AreaNavigationState nav;
    fs::resize_file(path, length - 1);
    EXPECT_FALSE(load_area_navigation(*area, assets.front(), nav));
    EXPECT_EQ(fs::file_size(path), length - 1);
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.baked, 1u);
    EXPECT_EQ(fs::file_size(path), length);
    {
        std::fstream data(path, std::ios::binary | std::ios::in | std::ios::out);
        data.seekg(-32, std::ios::end);
        char byte;
        ASSERT_TRUE(data.get(byte));
        data.seekp(-32, std::ios::end);
        ASSERT_TRUE(data.put(static_cast<char>(byte ^ 1)));
    }
    EXPECT_FALSE(load_area_navigation(*area, assets.front(), nav));
    EXPECT_FALSE(nav.initialized);
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(stats.baked, 1u);
    ASSERT_TRUE(load_area_navigation(*area, assets.front(), nav));
}

TEST_F(SimNavBake, LoadMatchesEveryFreshSurfaceWithoutRasterization)
{
    ASSERT_TRUE(build()) << error;
    AreaNavigationState nav;
    nw::nav::NavTiledWorldBuildStats loaded;
    ASSERT_TRUE(load_area_navigation(*area, assets.front(), nav, &loaded));
    EXPECT_EQ(loaded.tile_build_nanoseconds, 0u);
    EXPECT_EQ(loaded.rasterized_surface_triangle_count, 0u);
    EXPECT_GT(loaded.polygon_count, 0u);
    ASSERT_EQ(nav.surfaces.size(), 5u);
    nw::Vector<nw::nav::NavWorldState> reference;
    ASSERT_TRUE(nw::nav::build_clearance_surfaces(*nav.source, nav.obstacle_active, nav.config, nav.clearances, reference));
    for (size_t i = 0; i < reference.size(); ++i) {
        nw::Vector<nw::nav::NavDebugTriangle> a, b;
        nw::nav::collect_nav_debug_triangles(reference[i], a);
        nw::nav::collect_nav_debug_triangles(nav.surfaces[i], b);
        ASSERT_EQ(a.size(), b.size());
        for (size_t j = 0; j < a.size(); ++j) {
            EXPECT_EQ(a[j].a, b[j].a);
            EXPECT_EQ(a[j].b, b[j].b);
            EXPECT_EQ(a[j].c, b[j].c);
            EXPECT_EQ(a[j].state, b[j].state);
        }
    }
}

TEST_F(SimNavBake, DeferredLoadRequiresTheOriginalFileAndCanRetry)
{
    // Put the only tiled area behind a tileless entry. This makes a missing
    // asset distinguishable from an intentional area without navigation.
    for (size_t i = 0; i < sim_eager_nav_area_threshold; ++i) {
        auto* other = append_area(nw::Resref{"empty" + std::to_string(i)});
        ASSERT_NE(other, nullptr);
        other->width = other->height = 0;
        module->entry_area = other->resref;
    }
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(stats.baked, 1u);
    EXPECT_EQ(stats.without_geometry, sim_eager_nav_area_threshold);
    const auto path = assets.front().path;
    const auto moved = project / "held.rnav";
    fs::rename(path, moved);
    World world;
    SimRuntime sim;
    ASSERT_TRUE(initialize_world(world, 1901, 4));
    ASSERT_TRUE(initialize_sim_runtime(sim, world, RunMode::live_game, 42, 0));
    SimModuleBootstrapStats bootstrap;
    ASSERT_TRUE(populate_sim_runtime_from_module(sim, *module, error, &bootstrap, assets)) << error;
    EXPECT_EQ(bootstrap.areas_nav_deferred, sim_eager_nav_area_threshold);
    EXPECT_EQ(bootstrap.areas_with_nav, 0u);
    AreaInstanceId target;
    for (const auto& row : sim.world.areas) {
        if (row.area_handle == area->handle()) { target = row.instance_id; }
    }
    ASSERT_TRUE(target.valid());
    EXPECT_FALSE(ensure_sim_areas_nav_initialized(sim, {&target, 1}));
    EXPECT_FALSE(fs::exists(path));
    EXPECT_FALSE(sim.area_nav[target.slot].initialized);
    fs::rename(moved, path);
    SimAreaNavInitStats result;
    ASSERT_TRUE(ensure_sim_areas_nav_initialized(sim, {&target, 1}, &result));
    EXPECT_EQ(result.areas_initialized, 1u);
    EXPECT_EQ(sim.area_nav[target.slot].surfaces.size(), 5u);
    fs::remove(path);
    ASSERT_TRUE(ensure_sim_areas_nav_initialized(sim, {&target, 1}, &result));
    EXPECT_EQ(result.areas_initialized, 0u);
}
} // namespace
