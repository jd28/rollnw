#include "server_browser_assets_fixture.hpp"

#include "../tools/client/nwn_area_assets.hpp"

#include <nw/kernel/Rules.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/util/scope_exit.hpp>

#include <nlohmann/json.hpp>
#include <nowide/cstdlib.hpp>

#include <chrono>

namespace {
ObjectHandle area_handle(ObjectType type, uint32_t id)
{
    return ObjectHandle::from_ull((uint64_t(type) << 56) | (uint64_t{1} << 32) | id);
}
class NwnAreaAcquisition : public BrowserAssetAcquisition {
protected:
    NwnAreaAssets assets;
    AreaViewSnapshot snapshot;
    AppearanceInfo original;
    bool appearance_saved = false;
    size_t requests = 0;
    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        ASSERT_GT(kernel::rules().appearances.entries.size(), 6u);
        original = kernel::rules().appearances.entries[6];
        appearance_saved = true;
        auto& appearance = kernel::rules().appearances.entries[6];
        appearance.label = "Human";
        appearance.model = Resref{"h"};
        appearance.model_type = AppearanceModelType::parts;
        appearance.has_arms = false;
        snapshot.context = {7, 9, 2};
        snapshot.view.area = area_handle(ObjectType::area, 1);
        snapshot.view.width = snapshot.view.height = 1;
        snapshot.view.tileset = "area_tiles";
        snapshot.view.tiles.push_back({});
        add("area_tiles.set", "[GENERAL]\nTransition=5\n[TILES]\nCount=2\n[TILE0]\nModel=shared\n[TILE1]\nModel=unused_tile\n");
        add("shared.mdl", model("shared"));
    }
    void TearDown() override
    {
        if (appearance_saved) { kernel::rules().appearances.entries[6] = original; }
        BrowserAssetAcquisition::TearDown();
    }
    uint32_t object(ObjectType type, std::initializer_list<ViewModel> models = {})
    {
        auto& view = snapshot.view;
        const auto index = static_cast<uint32_t>(view.objects.size());
        ViewObject object;
        object.object = area_handle(type, index + 2);
        object.models = {static_cast<uint32_t>(view.models.size()), static_cast<uint32_t>(models.size())};
        object.appearance = type == ObjectType::creature ? 6 : -1;
        view.objects.push_back(object);
        view.models.insert(view.models.end(), models.begin(), models.end());
        return index;
    }
    void begin(ObjectVisualRenderMode mode = ObjectVisualRenderMode::toolset)
    {
        // Use actual encoding/decoding, not a native object or filesystem mirror.
        std::string bytes;
        ASSERT_TRUE(encode_area_views(std::span{&snapshot, 1}, std::span{&bytes, 1}, error)) << error;
        const std::string_view wire = bytes;
        AreaViewSnapshot decoded;
        ASSERT_TRUE(decode_area_views(std::span{&wire, 1}, std::span{&decoded, 1}, error)) << error;
        ASSERT_TRUE(begin_nwn_area_assets(session, *resources, std::span{&decoded, 1}, mode, assets, error)) << error;
        EXPECT_TRUE(session.queued.empty());
    }
    void finish()
    {
        for (size_t step = 0; step < 10000; ++step) {
            const auto phase = advance_nwn_area_assets(session, *resources, assets);
            ASSERT_NE(phase, NwnTileAssetPhase::failed) << assets.tiles.diagnostic;
            if (phase == NwnTileAssetPhase::ready) { return; }
            if (!session.queued.empty()) {
                ++requests;
                exchange();
            }
            if (HasFatalFailure()) { return; }
        }
        FAIL() << "Area asset acquisition did not finish";
    }
    bool acquired(std::string_view name, ResourceType::type type = ResourceType::mdl)
    {
        return assets.tiles.model_assets.lookup.contains({std::string{name}, type});
    }
};

TEST_F(NwnAreaAcquisition, ObjectSubsetOmitsTilesAndUnselectedModelsAndHelpers)
{
    add("unused_object.mdl", "malformed unselected model");
    add("chosen_object.mdl", model("chosen_object"));
    add("gi_sound_rndm.mdl", model("gi_sound_rndm"));
    object(ObjectType::placeable, {{.model = "unused_object"}});
    object(ObjectType::waypoint, {{.model = "chosen_object"}});
    const auto ignored_sound = object(ObjectType::sound);
    const auto selected_sound = object(ObjectType::sound);
    snapshot.view.toolset.objects = {{.object = ignored_sound, .sound = 0}, {.object = selected_sound, .sound = 1}};
    snapshot.view.toolset.sounds = {{}, {.distance_max = 5, .positional = true, .random_position = true}};
    mount();
    const std::array<uint32_t, 2> selected{1, selected_sound};
    ASSERT_TRUE(begin_nwn_area_object_assets(session, *resources, snapshot, selected,
        ObjectVisualRenderMode::toolset, assets, error))
        << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(assets.areas[0].objects, (std::vector<uint32_t>{1, selected_sound}));
    EXPECT_EQ(assets.areas[0].models, (std::vector<uint32_t>{1}));
    EXPECT_EQ(assets.areas[0].helper_objects, (std::vector<uint32_t>{selected_sound}));
    EXPECT_TRUE(assets.tiles.areas.empty());
    EXPECT_TRUE(assets.tiles.tilesets.empty());
    EXPECT_TRUE(acquired("chosen_object"));
    EXPECT_TRUE(acquired("gi_sound_rndm"));
    EXPECT_FALSE(acquired("unused_object"));
    EXPECT_FALSE(acquired("shared"));
    EXPECT_FALSE(acquired("area_tiles", ResourceType::set));
    EXPECT_FALSE(acquired("gi_sound"));
}

TEST_F(NwnAreaAcquisition, InvalidObjectSelectionsPreservePriorAcquisition)
{
    object(ObjectType::waypoint);
    object(ObjectType::waypoint);
    mount();
    const uint32_t selected = 1;
    ASSERT_TRUE(begin_nwn_area_object_assets(session, *resources, snapshot, {&selected, 1},
        ObjectVisualRenderMode::toolset, assets, error))
        << error;
    const std::array<std::vector<uint32_t>, 4> invalid{{{}, {0, 0}, {1, 0}, {2}}};
    for (const auto& rows : invalid) {
        EXPECT_FALSE(begin_nwn_area_object_assets(session, *resources, snapshot, rows,
            ObjectVisualRenderMode::toolset, assets, error));
        EXPECT_FALSE(error.empty());
        ASSERT_EQ(assets.areas.size(), 1);
        EXPECT_EQ(assets.areas[0].objects, (std::vector<uint32_t>{1}));
    }
}

TEST_F(NwnAreaAcquisition, MixedDecodedAreaUsesOneGraphAndOnlySelectedWinningResources)
{
    add("pmh0.mdl", model("pmh0"));
    for (const auto name : {"body", "cloak", "wing", "gi_sound_rndm"}) {
        add(std::string{name} + ".mdl", model(name));
    }
    for (const auto name : {"unused_hand", "unused_root", "unused_cloak", "hidden", "unused_static", "unused_tile"}) {
        add(std::string{name} + ".mdl", "unused malformed source");
    }
    add("unused_palette.plt", "unused palette");
    const auto shadowed = add("waypoint.mdl", "shadowed malformed model");
    write(root / "hak/test_hak/waypoint.mdl", model("waypoint"));
    object(ObjectType::creature, {{.model = "body", .plt_texture = "unused_palette", .kind = ObjectVisualModelKind::creature_model_part}, {.model = "unused_hand", .kind = ObjectVisualModelKind::item_model, .slot = 4}, {.model = "cloak", .kind = ObjectVisualModelKind::creature_model_part, .slot = 6}, {.model = "unused_cloak", .kind = ObjectVisualModelKind::creature_model_part, .slot = 6}, {.model = "wing", .kind = ObjectVisualModelKind::creature_attachment, .part = 1}, {.model = "unused_root"}, {.model = "hidden", .kind = ObjectVisualModelKind::item_model, .slot = 0, .flags = ObjectVisualModelFlags::hidden_in_toolset}, {.model = "missing", .kind = ObjectVisualModelKind::creature_model_part}});
    object(ObjectType::placeable, {{.model = "shared"}, {.model = "unused_static"}});
    object(ObjectType::item, {{.model = "shared", .kind = ObjectVisualModelKind::item_model}});
    object(ObjectType::waypoint, {{.model = "waypoint"}});
    const auto sound = object(ObjectType::sound);
    snapshot.view.toolset.objects.push_back({.object = sound, .sound = 0});
    snapshot.view.toolset.sounds.push_back({.distance_max = 5, .positional = true, .random_position = true});
    object(ObjectType::store); // Missing optional marker falls back procedurally.
    mount();
    const auto count = kernel::objects().object_count();
    const auto generation = resources->generation();
    begin();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(publish_nwn_area_assets(session, *resources, assets, error));
    snapshot.view.models.clear(); // Acquisition owns its selected names and policy.
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.areas.size(), 1u);
    EXPECT_EQ(assets.areas[0].models, (std::vector<uint32_t>{0, 2, 4, 8, 10, 11}));
    EXPECT_EQ(assets.areas[0].unavailable_models, (std::vector<uint32_t>{7}));
    EXPECT_EQ(assets.areas[0].creature_objects, (std::vector<uint32_t>{0}));
    EXPECT_EQ(assets.areas[0].creatures[0].model, "pmh0");
    EXPECT_EQ(assets.areas[0].helper_objects, (std::vector<uint32_t>{4, 5}));
    EXPECT_EQ(assets.areas[0].helper_available, (std::vector<uint8_t>{1, 0}));
    EXPECT_FLOAT_EQ(assets.areas[0].helpers[0].scale, 0.25f);
    EXPECT_EQ(assets.tiles.model_assets.models.size(), 7u);
    EXPECT_FALSE(session.complete[shadowed - 1]);
    for (const auto name : {"unused_hand", "unused_root", "unused_cloak", "hidden", "unused_static", "unused_tile"}) {
        EXPECT_FALSE(acquired(name));
    }
    EXPECT_FALSE(acquired("unused_palette", ResourceType::plt));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(resources->generation(), generation);
    ASSERT_TRUE(publish_nwn_area_assets(session, *resources, assets, error)) << error;
    EXPECT_GT(resources->generation(), generation);
    RecordProperty("unique_model_sources", std::to_string(assets.tiles.model_assets.models.size()));
    RecordProperty("resource_requests", std::to_string(requests));
}

TEST_F(NwnAreaAcquisition, SpawnMarkersAcquireCpuSourcesWithoutTheirTextures)
{
    auto source = std::string{ResourceData::from_file("test_data/user/development/test_mtr_material.mdl").bytes.string_view()};
    size_t pos = 0;
    while ((pos = source.find("test_mtr_material", pos)) != std::string::npos) {
        source.replace(pos, 17, "spawnpoint");
        pos += 10;
    }
    pos = source.find("bitmap null");
    ASSERT_NE(pos, std::string::npos);
    source.replace(pos, 11, "bitmap unused_texture");
    add("spawnpoint.mdl", source);
    const auto texture = add("unused_texture.tga", "not needed for CPU triangles");
    const auto encounter = object(ObjectType::encounter);
    snapshot.view.toolset.objects.push_back({.object = encounter, .spawns = {0, 1}});
    snapshot.view.toolset.spawns.push_back({{1, 2, 3}, 0});
    mount();
    begin();
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.areas[0].helpers.size(), 1u);
    EXPECT_FALSE(assets.areas[0].helpers[0].render);
    EXPECT_TRUE(acquired("spawnpoint"));
    EXPECT_FALSE(acquired("unused_texture", ResourceType::tga));
    EXPECT_FALSE(session.complete[texture - 1]);
}

TEST_F(NwnAreaAcquisition, GameModeOmitsHelpersAndRespectsGroundItemVisibility)
{
    for (const auto name : {"game_hidden", "toolset_hidden", "gi_store"}) {
        add(std::string{name} + ".mdl", model(name));
    }
    object(ObjectType::item, {{.model = "shared", .kind = ObjectVisualModelKind::item_model}, {.model = "game_hidden", .kind = ObjectVisualModelKind::item_model, .flags = ObjectVisualModelFlags::hidden_in_game}, {.model = "toolset_hidden", .kind = ObjectVisualModelKind::item_model, .flags = ObjectVisualModelFlags::hidden_in_toolset}});
    object(ObjectType::store);
    mount();
    begin(ObjectVisualRenderMode::game);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(assets.areas[0].models, (std::vector<uint32_t>{0, 2}));
    EXPECT_TRUE(assets.areas[0].helpers.empty());
    EXPECT_FALSE(acquired("gi_store"));
    EXPECT_FALSE(acquired("game_hidden"));
    EXPECT_TRUE(acquired("toolset_hidden"));
}

TEST_F(NwnAreaAcquisition, EmptyFirstCloakConsumesSelectionWithoutLoadingTheNext)
{
    add("pmh0.mdl", model("pmh0"));
    add("unused_cloak.mdl", "not a model");
    object(ObjectType::creature, {{.kind = ObjectVisualModelKind::creature_model_part, .slot = 6}, {.model = "unused_cloak", .kind = ObjectVisualModelKind::creature_model_part, .slot = 6}});
    mount();
    begin();
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(assets.areas[0].models.empty());
    EXPECT_FALSE(acquired("unused_cloak"));
}

TEST_F(NwnAreaAcquisition, LargeRowBatchAndMultipleAreasCoalesceTheirSharedRoot)
{
    auto& view = snapshot.view;
    object(ObjectType::item);
    view.models.resize(view_models_limit, {.model = "shared", .kind = ObjectVisualModelKind::item_model});
    view.objects[0].models.count = static_cast<uint32_t>(view.models.size());
    auto second = snapshot;
    second.context.subscription++;
    second.view.area = area_handle(ObjectType::area, 50);
    second.view.objects[0].object = area_handle(ObjectType::item, 51);
    mount();
    const std::array input{snapshot, second};
    ASSERT_TRUE(begin_nwn_area_assets(session, *resources, input, ObjectVisualRenderMode::game, assets, error)) << error;
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.areas.size(), 2u);
    EXPECT_EQ(assets.areas[0].models.size(), view_models_limit);
    EXPECT_EQ(assets.areas[1].models.size(), view_models_limit);
    EXPECT_EQ(assets.tiles.tilesets.size(), 1u);
    EXPECT_EQ(assets.tiles.model_assets.models.size(), 1u);
    EXPECT_EQ(requests, 2u); // One SET, one model, across both areas.
}

TEST_F(NwnAreaAcquisition, InvalidInputsAndMissingRequiredAssetsPreservePriorJob)
{
    object(ObjectType::placeable, {{.model = "shared"}});
    mount();
    begin();
    ASSERT_FALSE(HasFatalFailure());
    for (int failure = 0; failure < 7; ++failure) {
        auto bad = snapshot;
        if (failure == 0) { ++bad.context.world; }
        if (failure == 1) { bad.view.objects[0].models.first = 1; }
        if (failure == 2) { bad.view.models[0].flags = UINT32_MAX; }
        if (failure == 3) { bad.view.objects[0].position.x = INFINITY; }
        if (failure == 4) { bad.view.tileset = "missing_set"; }
        if (failure == 5) {
            bad.view.objects[0].object.type = ObjectType::creature;
            bad.view.objects[0].appearance = 6;
        }
        if (failure == 6) { bad.view.models[0].model = std::string("a\0b", 3); }
        EXPECT_FALSE(begin_nwn_area_assets(session, *resources, std::span{&bad, 1}, ObjectVisualRenderMode::game, assets, error)) << failure;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(assets.areas[0].context, snapshot.context);
        EXPECT_TRUE(session.queued.empty());
    }
    const std::array duplicate{snapshot, snapshot};
    EXPECT_FALSE(begin_nwn_area_assets(session, *resources, duplicate, ObjectVisualRenderMode::game, assets, error));
    EXPECT_FALSE(begin_nwn_area_assets(session, *resources, std::span{&snapshot, 1}, static_cast<ObjectVisualRenderMode>(9), assets, error));
}

TEST_F(NwnAreaAcquisition, GenerationChangesRejectResolvedAndReadyJobsBeforePublication)
{
    mount();
    for (const auto phase : {NwnTileAssetPhase::resolved, NwnTileAssetPhase::ready}) {
        begin();
        for (int i = 0; i < 30 && assets.tiles.phase != phase; ++i) {
            advance_nwn_area_assets(session, *resources, assets);
            if (!session.queued.empty()) { exchange(); }
        }
        ASSERT_EQ(assets.tiles.phase, phase) << assets.tiles.diagnostic;
        auto& scope = phase == NwnTileAssetPhase::resolved ? assets.tiles.index.scope : assets.tiles.model_assets.index.scope;
        ++scope.catalog_generation;
        EXPECT_EQ(advance_nwn_area_assets(session, *resources, assets), NwnTileAssetPhase::failed);
        EXPECT_FALSE(publish_nwn_area_assets(session, *resources, assets, error));
    }
}

TEST_F(NwnAreaAcquisition, CapturedLocalAreaPassesCodecAndPreparationWithoutCreatingObjects)
{
    auto* module = kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    auto cleanup = scope_exit([] { kernel::unload_module(); });
    auto* area = module->get_area(0);
    ASSERT_NE(area, nullptr);
    const WorkspaceAreaSource source{area->handle(), 1, 1};
    std::vector<WorkspaceAreaView> captured;
    ASSERT_TRUE(capture_workspace_areas(kernel::objects(), 7, std::span{&source, 1}, captured, error)) << error;
    snapshot.view = std::move(captured[0].view);
    std::string bytes;
    ASSERT_TRUE(encode_area_views(std::span{&snapshot, 1}, std::span{&bytes, 1}, error)) << error;
    const std::string_view wire = bytes;
    AreaViewSnapshot decoded;
    ASSERT_TRUE(decode_area_views(std::span{&wire, 1}, std::span{&decoded, 1}, error)) << error;
    mount();
    // Replace only the registry's module slot with the empty client cache;
    // installed game resources remain available, and native objects stay put.
    kernel::resman().unfreeze();
    ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
    kernel::resman().build_registry();
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin_nwn_area_assets(session, kernel::resman(), std::span{&decoded, 1}, ObjectVisualRenderMode::toolset, assets, error)) << error;
    for (int i = 0; i < 10 && assets.tiles.phase != NwnTileAssetPhase::models; ++i) {
        ASSERT_NE(advance_nwn_area_assets(session, kernel::resman(), assets), NwnTileAssetPhase::failed) << assets.tiles.diagnostic;
    }
    EXPECT_EQ(assets.tiles.phase, NwnTileAssetPhase::models);
    EXPECT_EQ(kernel::objects().object_count(), count);
    RecordProperty("captured_objects", std::to_string(decoded.view.objects.size()));
    RecordProperty("captured_model_rows", std::to_string(decoded.view.models.size()));
    RecordProperty("captured_cells", std::to_string(decoded.view.tiles.size()));
    RecordProperty("encoded_bytes", std::to_string(bytes.size()));
    RecordProperty("admitted_model_roots", std::to_string(assets.tiles.model_assets.assets.size()));
    // The dedicated-server fixture lacks some MDL payloads; this checks real
    // capture/selection/admission, not complete graphical asset availability.
}
class NwnAreaLoadingCost : public BrowserAssetAcquisition { };

TEST_F(NwnAreaLoadingCost, OptionalInstalledCorpus)
{
    const auto* corpus = nowide::getenv("ROLLNW_WORKSPACE_CORPUS");
    if (!corpus || !*corpus) { GTEST_SKIP() << "Set ROLLNW_WORKSPACE_CORPUS for installed-area loading measurements"; }
    const auto* user = nowide::getenv("ROLLNW_WORKSPACE_USER");
    ASSERT_NE(user, nullptr);
    const auto install = kernel::config().install_path();
    kernel::services().shutdown();
    kernel::config().set_paths(install, fs::path{user});
    auto options = kernel::module_load_options_for_project(fs::path{corpus});
    options.require_dependencies = true;
    ASSERT_NE(kernel::load_module(fs::path{corpus}, false, options), nullptr);
    auto cleanup = scope_exit([] { kernel::unload_module(); });
    const auto* selected = nowide::getenv("ROLLNW_WORKSPACE_AREA");
    const auto name = selected && *selected ? selected : "pl_krooks";
    const auto path = fs::path{corpus} / "shared/areas" / (std::string{name} + ".caf.json");
    const auto source = ResourceData::from_file(path);
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    const auto capture_start = std::chrono::steady_clock::now();
    ASSERT_TRUE(deserialize(area, nlohmann::json::parse(source.bytes.string_view())));
    ASSERT_TRUE(area->instantiate());
    const WorkspaceAreaSource selection{area->handle(), 1, 1};
    std::vector<WorkspaceAreaView> captured;
    ASSERT_TRUE(capture_workspace_areas(kernel::objects(), 7, std::span{&selection, 1}, captured, error)) << error;
    RecordProperty("native_load_capture_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - capture_start).count()));
    AreaViewSnapshot snapshot{{7, 9, 2}, std::move(captured[0].view)};
    ASSERT_TRUE(build_browser_catalog(catalog, 7, error)) << error;
    mount();
    ASSERT_FALSE(HasFatalFailure());
    kernel::resman().unfreeze();
    ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
    kernel::resman().build_registry();
    const auto objects = kernel::objects().object_count();
    NwnAreaAssets assets;
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(begin_nwn_area_assets(session, kernel::resman(), std::span{&snapshot, 1}, ObjectVisualRenderMode::toolset, assets, error)) << error;
    size_t calls = 0, transfers = 0;
    double longest_ms = 0;
    for (; calls < 100000 && assets.tiles.phase != NwnTileAssetPhase::ready; ++calls) {
        const auto step_start = std::chrono::steady_clock::now();
        ASSERT_NE(advance_nwn_area_assets(session, kernel::resman(), assets), NwnTileAssetPhase::failed) << assets.tiles.diagnostic;
        longest_ms = std::max(longest_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - step_start).count());
        while (!session.queued.empty()) {
            ++transfers;
            exchange();
            ASSERT_FALSE(HasFatalFailure());
        }
    }
    ASSERT_EQ(assets.tiles.phase, NwnTileAssetPhase::ready);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    RecordProperty("area", name);
    RecordProperty("cells", std::to_string(snapshot.view.tiles.size()));
    RecordProperty("objects", std::to_string(snapshot.view.objects.size()));
    RecordProperty("assets", std::to_string(assets.tiles.model_assets.assets.size()));
    RecordProperty("models", std::to_string(assets.tiles.model_assets.models.size()));
    RecordProperty("advance_calls", std::to_string(calls));
    RecordProperty("acquisition_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()));
    RecordProperty("longest_advance_ms", std::to_string(longest_ms));
    RecordProperty("transfer_chunks", std::to_string(transfers));
}
} // namespace
