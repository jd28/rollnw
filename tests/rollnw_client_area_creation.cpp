#include "area_creation.hpp"
#include "area_map.hpp"
#include "object_document.hpp"

#include <nw/formats/Image.hpp>
#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/kernel/TilesetRegistry.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#ifdef ROLLNW_TEST_CLIENT_EXECUTABLE
#include "browser_area_presentation.hpp"
#include "project.hpp"
#include "rml_smalls_bridge.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"
#include <nw/server/navigation_bake.hpp>
#include <nw/util/scope_exit.hpp>
#endif

namespace nw::toolset {
namespace {

#ifdef ROLLNW_TEST_CLIENT_EXECUTABLE
class KernelServiceScope {
public:
    KernelServiceScope() { kernel::services().start(); }
    ~KernelServiceScope()
    {
        kernel::services().shutdown();
        kernel::services().start();
    }
};
#endif

TEST(ClientAreaCreationTopology, CanonicalGroundUsesSetOrderAndTopology)
{
    Tileset tileset;
    tileset.default_terrain = 3;
    tileset.tiles.resize(4);
    tileset.tile_topologies.resize(4);
    tileset.grouped_tiles.resize(4, 0);
    for (auto& topology : tileset.tile_topologies) {
        topology.valid = true;
        topology.terrain.fill(3);
        topology.crosser.fill(-1);
    }
    tileset.grouped_tiles[0] = 1;
    tileset.tile_topologies[1].terrain[2] = 4;
    tileset.tile_topologies[2].crosser[0] = 0;
    tileset.tile_topologies[3].height.fill(2);

    AreaTile ground{.id = 99, .height = 7, .orientation = 2};
    ASSERT_TRUE(canonical_area_ground_tile(tileset, ground));
    EXPECT_EQ(ground.id, 3);
    EXPECT_EQ(ground.height, 0);
    EXPECT_EQ(ground.orientation, 0);

    tileset.tile_topologies[3].height[1] = 3;
    EXPECT_FALSE(canonical_area_ground_tile(tileset, ground));
}

TEST(ClientAreaCreationTopology, PreferredGroundUsesAuthoredShadowCasterThenFallback)
{
    Tileset tileset;
    tileset.default_terrain = 3;
    tileset.tiles.resize(3);
    tileset.tile_topologies.resize(3);
    tileset.grouped_tiles.resize(3, 0);
    for (auto& topology : tileset.tile_topologies) {
        topology.valid = true;
        topology.terrain.fill(3);
        topology.crosser.fill(-1);
    }
    tileset.tiles[0].model = "tno01_v80_04";
    tileset.tiles[1].model = "plc_palm02";
    tileset.tiles[2].model = "tno01_v80_04";

    AreaTile ground;
    ASSERT_TRUE(preferred_area_ground_tile(tileset, ground));
    EXPECT_EQ(ground.id, 1);
    std::vector<AreaTile> candidates;
    ASSERT_TRUE(collect_area_ground_tiles(tileset, candidates));
    ASSERT_EQ(candidates.size(), 3u);
    EXPECT_EQ(candidates[0].id, 1);
    EXPECT_EQ(candidates[1].id, 0);
    EXPECT_EQ(candidates[2].id, 2);

    tileset.tiles[1].model = "tno01_v80_04";
    ASSERT_TRUE(preferred_area_ground_tile(tileset, ground));
    EXPECT_EQ(ground.id, 0);
    ASSERT_TRUE(collect_area_ground_tiles(tileset, candidates));
    ASSERT_EQ(candidates.size(), 3u);
    EXPECT_EQ(candidates[0].id, 0);
    EXPECT_EQ(candidates[1].id, 1);
    EXPECT_EQ(candidates[2].id, 2);

    tileset.tiles[1].model = "plc_palm02";
    tileset.tile_topologies[2].height.fill(1);
    ASSERT_TRUE(collect_area_ground_tiles(tileset, candidates));
    ASSERT_EQ(candidates.size(), 2u);
    EXPECT_EQ(candidates[0].id, 1);
    EXPECT_EQ(candidates[1].id, 0);
}

TEST(ClientAreaCreationTopology, GroundGenerationIsVariedAndRepeatable)
{
    const std::array candidates{
        AreaTile{.id = 7},
        AreaTile{.id = 11},
        AreaTile{.id = 19},
    };
    std::array<AreaTile, 24> first{};
    std::array<AreaTile, 24> repeated{};
    ASSERT_TRUE(generate_area_ground_tiles(first, candidates, 0x12345678u));
    ASSERT_TRUE(generate_area_ground_tiles(
        repeated, candidates, 0x12345678u));

    bool has_preferred = false;
    bool has_other = false;
    for (size_t index = 0; index < first.size(); ++index) {
        EXPECT_EQ(first[index].id, repeated[index].id);
        EXPECT_EQ(first[index].orientation, repeated[index].orientation);
        EXPECT_GE(first[index].orientation, 0);
        EXPECT_LT(first[index].orientation, 4);
        has_preferred = has_preferred || first[index].id == candidates[0].id;
        has_other = has_other || first[index].id != candidates[0].id;
    }
    EXPECT_TRUE(has_preferred);
    EXPECT_TRUE(has_other);

    const std::array one_candidate{AreaTile{.id = 23}};
    std::array<AreaTile, 4> rotated{};
    ASSERT_TRUE(generate_area_ground_tiles(rotated, one_candidate, 9u));
    EXPECT_TRUE(std::ranges::all_of(rotated,
        [](const AreaTile& tile) { return tile.id == 23; }));
    EXPECT_TRUE(std::ranges::any_of(rotated, [&](const AreaTile& tile) {
        return tile.orientation != rotated.front().orientation;
    }));

    const std::array invalid_candidates{AreaTile{.id = -1}};
    std::array<AreaTile, 2> unchanged{
        AreaTile{.id = 31}, AreaTile{.id = 37}};
    EXPECT_FALSE(generate_area_ground_tiles(
        unchanged, invalid_candidates, 1u));
    EXPECT_EQ(unchanged[0].id, 31);
    EXPECT_EQ(unchanged[1].id, 37);

    std::span<AreaTile> empty_output;
    EXPECT_FALSE(generate_area_ground_tiles(
        empty_output, invalid_candidates, 1u));
    EXPECT_TRUE(generate_area_ground_tiles(empty_output, candidates, 1u));
}

class ClientAreaCreation : public testing::Test {
protected:
    std::filesystem::path project{"tmp/client_area_creation"};
    Resref tileset;

    void SetUp() override
    {
        project /= ::testing::UnitTest::GetInstance()
                       ->current_test_info()
                       ->name();
        ASSERT_NE(kernel::load_module(
                      "test_data/user/modules/DockerDemo.mod", false),
            nullptr);
        kernel::tilesets().load_all();
        for (const auto& [resref, value] : kernel::tilesets().tileset_map_) {
            AreaTile ground;
            if (canonical_area_ground_tile(value, ground)) {
                tileset = Resref{resref};
                break;
            }
        }
        ASSERT_FALSE(tileset.empty());

        std::filesystem::remove_all(project);
        std::filesystem::create_directories(project / "shared/areas");
        std::ofstream{project / "shared/module.ifo.json"} << "{}";
        auto& resources = kernel::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.load_module(project / "shared"));
        resources.build_registry();
    }

    NewAreaRequest request(std::string resref = "created_area") const
    {
        return {
            .directory = "shared/areas",
            .resref = std::move(resref),
            .name = "  Created Area  ",
            .tileset = tileset,
            .width = 3,
            .height = 2,
        };
    }
};

TEST_F(ClientAreaCreation, PreparesPublishesAndReloadsCompleteCaf)
{
    const std::array requests{request()};
    auto prepared = prepare_new_areas(project, requests);
    ASSERT_TRUE(prepared.ok()) << prepared.error;
    ASSERT_EQ(prepared.rows.size(), 1u);
    const auto& row = prepared.rows[0];
    EXPECT_EQ(row.request.resref, "created_area");
    EXPECT_EQ(row.request.name, "Created Area");
    EXPECT_EQ(row.relative_path.generic_string(),
        "shared/areas/created_area.caf.json");
    EXPECT_FALSE(std::filesystem::exists(row.target));

    const auto json = nlohmann::json::parse(row.bytes);
    EXPECT_EQ(json.at("$type"), "CAF");
    EXPECT_EQ(json.at("$version"), Area::json_archive_version);
    EXPECT_EQ(json.at("width"), 3);
    EXPECT_EQ(json.at("height"), 2);
    EXPECT_EQ(json.at("shadow_opacity"), 50);
    EXPECT_EQ(json.at("weather").at("day_night_cycle"), 1);
    EXPECT_EQ(json.at("weather").at("is_night"), 0);
    EXPECT_EQ(json.at("weather").at("sun_shadows"), 1);
    EXPECT_EQ(json.at("weather").at("moon_shadows"), 1);
    EXPECT_EQ(json.at("weather").at("color_moon_diffuse"), 0x00c86464u);
    EXPECT_EQ(json.at("weather").at("color_moon_fog"), 0x00643232u);
    EXPECT_EQ(json.at("weather").at("color_sun_ambient"), 0x00643232u);
    EXPECT_EQ(json.at("weather").at("color_sun_diffuse"), 0x00ffffffu);
    EXPECT_EQ(json.at("weather").at("color_sun_fog"), 0x00917e68u);
    ASSERT_EQ(json.at("tiles").size(), 6u);
    const auto* created_tileset = kernel::tilesets().get(tileset.view());
    ASSERT_NE(created_tileset, nullptr);
    std::vector<AreaTile> candidates;
    ASSERT_TRUE(collect_area_ground_tiles(*created_tileset, candidates));
    std::vector<int32_t> generated_ids;
    for (const auto& tile : json.at("tiles")) {
        const int32_t id = tile.at("id");
        const int32_t orientation = tile.at("orientation");
        EXPECT_NE(std::ranges::find(candidates, id,
                      &AreaTile::id),
            candidates.end());
        EXPECT_GE(orientation, 0);
        EXPECT_LT(orientation, 4);
        if (std::ranges::find(generated_ids, id) == generated_ids.end()) {
            generated_ids.push_back(id);
        }
    }
    if (candidates.size() > 1) { EXPECT_GT(generated_ids.size(), 1u); }
    EXPECT_NE(std::ranges::find(generated_ids, candidates.front().id),
        generated_ids.end());

    const auto publication = publish_new_areas(prepared);
    ASSERT_EQ(publication.rows.size(), 1u);
    ASSERT_TRUE(publication.rows[0].saved) << publication.rows[0].error;
    ASSERT_TRUE(publication.rows[0].published) << publication.rows[0].error;
    EXPECT_EQ(publication.maps.written, 1u);
    EXPECT_EQ(publication.maps.failed, 0u);
    EXPECT_TRUE(std::filesystem::is_regular_file(row.target));
    EXPECT_TRUE(kernel::resman().contains(row.resource));

    Image map{project_area_map_path(project, "created_area")};
    ASSERT_TRUE(map.valid());
    EXPECT_EQ(map.width(), 96u);
    EXPECT_EQ(map.height(), 64u);

    ObjectDocument owner;
    auto* reloaded = kernel::objects().make_area(row.resource.resref);
    ASSERT_NE(reloaded, nullptr);
    ASSERT_TRUE(owner.adopt(reloaded->handle()));
    EXPECT_EQ(reloaded->width, 3);
    EXPECT_EQ(reloaded->height, 2);
    EXPECT_EQ(reloaded->tiles.size(), 6u);
    EXPECT_EQ(reloaded->name.get(LanguageID::english), "Created Area");
    EXPECT_EQ(reloaded->tileset_resref, tileset);
    EXPECT_EQ(reloaded->shadow_opacity, 50);
    EXPECT_EQ(reloaded->weather.day_night_cycle, 1);
    EXPECT_EQ(reloaded->weather.is_night, 0);
    EXPECT_EQ(reloaded->weather.sun_shadows, 1);
    EXPECT_EQ(reloaded->weather.moon_shadows, 1);
    EXPECT_EQ(reloaded->weather.color_moon_diffuse, 0x00c86464u);
    EXPECT_EQ(reloaded->weather.color_moon_fog, 0x00643232u);
    EXPECT_EQ(reloaded->weather.color_sun_ambient, 0x00643232u);
    EXPECT_EQ(reloaded->weather.color_sun_diffuse, 0x00ffffffu);
    EXPECT_EQ(reloaded->weather.color_sun_fog, 0x00917e68u);
}

TEST_F(ClientAreaCreation, InvalidBatchRejectsWithoutWriting)
{
    auto invalid = request("invalid_area");
    invalid.width = kMinimumNewAreaDimension - 1;
    const std::array invalid_requests{invalid};
    auto prepared = prepare_new_areas(project, invalid_requests);
    EXPECT_FALSE(prepared.ok());
    EXPECT_TRUE(prepared.rows.empty());
    EXPECT_FALSE(std::filesystem::exists(
        project / "shared/areas/invalid_area.caf.json"));

    const std::array duplicate_requests{
        request("duplicate_area"), request("DUPLICATE_AREA")};
    prepared = prepare_new_areas(project, duplicate_requests);
    EXPECT_FALSE(prepared.ok());
    EXPECT_TRUE(prepared.rows.empty());
    EXPECT_FALSE(std::filesystem::exists(
        project / "shared/areas/duplicate_area.caf.json"));

    auto outside = request("outside_area");
    outside.directory = project.parent_path();
    const std::array outside_requests{outside};
    prepared = prepare_new_areas(project, outside_requests);
    EXPECT_FALSE(prepared.ok());
    EXPECT_TRUE(prepared.rows.empty());
}

TEST_F(ClientAreaCreation, ExistingResourceRejectsBeforePublication)
{
    const std::array requests{request("existing_area")};
    auto prepared = prepare_new_areas(project, requests);
    ASSERT_TRUE(prepared.ok()) << prepared.error;
    const auto publication = publish_new_areas(prepared);
    ASSERT_EQ(publication.rows.size(), 1u);
    ASSERT_TRUE(publication.rows[0].published);

    auto duplicate = prepare_new_areas(project, requests);
    EXPECT_FALSE(duplicate.ok());
    EXPECT_TRUE(duplicate.rows.empty());
}

TEST_F(ClientAreaCreation, MapFailurePreservesPublishedCaf)
{
    std::filesystem::create_directories(project / ".rollnw/cache");
    std::ofstream{project / ".rollnw/cache/area_maps"} << "blocked";

    const std::array requests{request("map_failure")};
    const auto prepared = prepare_new_areas(project, requests);
    ASSERT_TRUE(prepared.ok()) << prepared.error;
    const auto publication = publish_new_areas(prepared);

    ASSERT_EQ(publication.rows.size(), 1u);
    EXPECT_TRUE(publication.rows[0].saved) << publication.rows[0].error;
    EXPECT_TRUE(publication.rows[0].published) << publication.rows[0].error;
    EXPECT_EQ(publication.maps.written, 0u);
    EXPECT_EQ(publication.maps.failed, 1u);
    EXPECT_FALSE(publication.maps.first_error.empty());
    EXPECT_TRUE(std::filesystem::is_regular_file(
        project / "shared/areas/map_failure.caf.json"));
    EXPECT_TRUE(kernel::resman().contains(
        Resource{Resref{"map_failure"}, ResourceType::caf}));
}

#ifdef ROLLNW_TEST_CLIENT_EXECUTABLE
namespace {
bool wait_for_area_server(ToolsetBackend& backend)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (std::chrono::steady_clock::now() < deadline) {
        backend.poll_server_workspace();
        if (backend.server_metadata().phase == BrowserMetadataPhase::ready && !backend.workspace_loading()) { return true; }
        if (backend.server_session().phase == BrowserPhase::failed || backend.server_metadata().phase == BrowserMetadataPhase::failed) { return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return false;
}

template <typename Pred>
bool wait_for_area_condition(ToolsetBackend& backend, Pred&& predicate)
{
    BrowserAreaPresentation presentation;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (std::chrono::steady_clock::now() < deadline) {
        backend.poll_server_workspace();
        // The application releases changed native documents after each poll,
        // once any F9 preview using them has stopped.
        auto& session = backend.server_session();
        if (session.phase == BrowserPhase::failed) {
            ADD_FAILURE() << session.diagnostic;
            return false;
        }
        if (session.revision_update) {
            std::string error;
            if (!sync_browser_preview_documents(session, presentation, error) || session.revision_update) {
                ADD_FAILURE() << error << session.diagnostic;
                return false;
            }
        }
        if (predicate()) { return true; }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return predicate();
}
} // namespace

TEST(ClientAreaCreationCommands, FormCreatesOpensAndIndexesArea)
{
    KernelServiceScope services;
    const std::filesystem::path project = std::filesystem::absolute("tmp/client_area_creation_command");
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;

    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(&bridge, nullptr, &workspace);
    const auto cleanup = scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"demo", project.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_area_server(backend)) << backend.workspace_target().activity;

    auto form = backend.execute_command("area.new", {}, {});
    ASSERT_TRUE(form.prompt) << form.message;
    ASSERT_EQ(form.prompt->fields.size(), 6u);
    EXPECT_EQ(form.prompt->fields[1].value, "areas");
    EXPECT_EQ(form.prompt->fields[4].value, "4");
    EXPECT_EQ(form.prompt->fields[5].value, "4");
    ASSERT_FALSE(form.prompt->fields[3].value.empty());
    const auto& tileset_choices = form.prompt->fields[3].choices;
    const auto rural = std::ranges::find_if(tileset_choices,
        [](const CommandPromptChoice& choice) { return choice.value == "ttr01"; });
    ASSERT_NE(rural, tileset_choices.end());
    EXPECT_EQ(rural->label, kernel::strings().get(1606u));
    EXPECT_FALSE(rural->label.starts_with("Bad Strref"));

    const std::vector<std::string_view> values{
        "command_area",
        "shared/areas",
        "Command Area",
        form.prompt->fields[3].value,
        "3",
        "2",
    };
    const auto created = backend.execute_command("area.create", values, {});
    ASSERT_EQ(created.status, CommandStatus::pending) << created.message;
    ASSERT_TRUE(wait_for_area_condition(backend, [&] {
        return std::filesystem::is_regular_file(project / "shared/areas/command_area.caf.json")
            && workspace.active_tab() && workspace.active_tab_id() == "area"
            && workspace.active_tab()->detail == "areas/command_area.caf.json";
    }));
    const auto areas = backend.list_areas("Command Area");
    ASSERT_EQ(areas.size(), 1u);
    EXPECT_EQ(areas[0].resref, "command_area");

    // Exercise the Play/Direct startup path, which instantiates the IFO
    // membership list rather than discovering CAFs from the browser catalog.
    backend.disconnect_workspace();
    auto* module = kernel::load_module(project);
    ASSERT_NE(module, nullptr);
    std::vector<server::AreaNavAsset> assets;
    server::NavigationBakeStats stats;
    std::string error;
    ASSERT_TRUE(server::build_module_navigation(*module, project, assets, stats, error)) << error;
    ASSERT_EQ(module->area_count(), 2u);
    EXPECT_EQ(module->entry_area.view(), "start");
    EXPECT_EQ(module->get_area(0)->resref.view(), "start");
    EXPECT_EQ(module->get_area(1)->resref.view(), "command_area");
    EXPECT_EQ(assets.size(), 2u);
}

TEST(ClientAreaCreationCommands, DeleteRequiresConfirmationAndClearsActiveArea)
{
    KernelServiceScope services;
    const std::filesystem::path project = std::filesystem::absolute("tmp/client_area_deletion_command");
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;

    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(&bridge, nullptr, &workspace);
    const auto cleanup = scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"demo", project.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_area_server(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.has_command("area.delete"));

    const auto form = backend.execute_command("area.new", {}, {});
    ASSERT_TRUE(form.prompt) << form.message;
    const std::vector<std::string_view> values{
        "deleted_area",
        "shared/areas",
        "Deleted Area",
        form.prompt->fields[3].value,
        "3",
        "2",
    };
    const auto created = backend.execute_command("area.create", values, {});
    ASSERT_EQ(created.status, CommandStatus::pending) << created.message;
    const auto area_path = project / "shared/areas/deleted_area.caf.json";
    ASSERT_TRUE(wait_for_area_condition(backend, [&] {
        return std::filesystem::is_regular_file(area_path)
            && workspace.active_tab() && workspace.active_tab_id() == "area"
            && workspace.active_tab()->detail == "areas/deleted_area.caf.json";
    }));

    ASSERT_TRUE(workspace.set_active_tab("home"));
    const auto inactive = backend.execute_command("area.delete", {}, {});
    EXPECT_FALSE(inactive.ok());
    EXPECT_TRUE(std::filesystem::is_regular_file(area_path));
    ASSERT_TRUE(workspace.set_active_tab("area"));

    const auto pending = backend.execute_command("area.delete", {}, {});
    ASSERT_TRUE(pending.prompt) << pending.message;
    ASSERT_EQ(pending.prompt->actions.size(), 2u);
    EXPECT_TRUE(std::filesystem::is_regular_file(area_path));

    const std::vector<std::string_view> stale_args{"--confirm", "areas/another.caf.json"};
    const auto stale = backend.execute_command("area.delete", stale_args, {});
    EXPECT_FALSE(stale.ok());
    EXPECT_TRUE(std::filesystem::is_regular_file(area_path));

    std::vector<std::string_view> confirm_args;
    for (const auto& arg : pending.prompt->actions[0].args) {
        confirm_args.push_back(arg);
    }
    const auto deleted = backend.execute_command(pending.prompt->actions[0].command_id, confirm_args, {});
    ASSERT_EQ(deleted.status, CommandStatus::pending) << deleted.message;
    ASSERT_TRUE(wait_for_area_condition(backend, [&] {
        return !std::filesystem::exists(area_path) && workspace.active_tab_id() == "home"
            && backend.list_areas("Deleted Area").empty();
    }));
    ASSERT_NE(workspace.find_tab("area"), nullptr);
    EXPECT_TRUE(workspace.find_tab("area")->detail.empty());
    EXPECT_FALSE(workspace.find_tab("area")->dirty);

    backend.disconnect_workspace();
    auto* module = kernel::load_module(project);
    ASSERT_NE(module, nullptr);
    ASSERT_EQ(module->area_count(), 1u);
    EXPECT_EQ(module->get_area(0)->resref.view(), "start");
}
#endif

} // namespace
} // namespace nw::toolset
