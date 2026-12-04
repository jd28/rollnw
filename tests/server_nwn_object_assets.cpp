#include "server_browser_assets_fixture.hpp"

#include "../tools/client/nwn_object_assets.hpp"
#include "../tools/client/nwn_preview_assets.hpp"

#include <nw/kernel/ModelCache.hpp>

namespace {
class NwnObjectAcquisition : public BrowserAssetAcquisition {
protected:
    WorkbenchObjectPreviews input{{7, 6, 11}, ObjectHandle{ObjectID{40001}, ObjectType::creature, 7}, 9, 5, 77, {}};
    NwnObjectAssets assets;
    size_t requests = 0;
    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        auto& object = input.objects.emplace_back();
        object.available = true;
        object.visual.owner = input.scope;
        object.visual.appearance = 100000; // Must use the received rig, not local appearance rules.
        object.visual.body_variant = 4;
        object.visual.hold_animation = Resref{"hold_test"};
        object.visual.base_plt_color_mask = 771;
        object.visual.base_plt_colors.data[0] = 22;
        object.display.models = {"zz_full_rig", "zz_full_fallback"};
        object.display.wing_tail_scale = 1.75f;
        object.display.humanoid = true;
        object.visual.models.push_back({.model = Resref{"zz_full_part"}, .kind = ObjectVisualModelKind::creature_model_part, .part = 3, .source_part = 7, .model_part = 1});
        object.visual.models.push_back({.model = Resref{"zz_full_sword"}, .attach_to = Resref{"hand_r"}, .kind = ObjectVisualModelKind::item_model, .slot = 13, .part = -1, .plt_color_mask = 1023});
        object.visual.models.back().plt_colors.data[4] = 37;
        object.visual.lights.push_back({.light_offset = {1.25f, -2.5f, 3.0f}, .light_color = 19});
    }
    void TearDown() override
    {
        assets = {};
        input.objects.clear();
        BrowserAssetAcquisition::TearDown();
    }
    void ordinary(ObjectType type, std::string_view name)
    {
        const auto id = uint32_t(40001 + input.objects.size());
        auto& object = input.objects.emplace_back();
        object.visual.owner = ObjectHandle{ObjectID{id}, type, 7};
        object.available = !name.empty();
        if (!name.empty()) {
            object.visual.models.push_back({.model = Resref{name}, .kind = type == ObjectType::item ? ObjectVisualModelKind::item_model : ObjectVisualModelKind::root});
        }
    }
    bool begin() { return begin_nwn_object_assets(session, *resources, input, assets, error); }
    void finish()
    {
        for (int i = 0; i < 10000; ++i) {
            const auto phase = advance_nwn_model_assets(session, *resources, assets.model_assets);
            ASSERT_NE(phase, NwnModelAssetPhase::failed) << assets.model_assets.diagnostic;
            if (phase == NwnModelAssetPhase::ready) { return; }
            if (!session.queued.empty()) {
                exchange();
                ++requests;
                if (HasFatalFailure()) { return; }
            }
        }
        FAIL() << "Object asset acquisition did not finish";
    }
    static std::string mesh()
    {
        std::string source{ResourceData::from_file("test_data/user/development/test_mtr_material.mdl").bytes.string_view()};
        const std::string_view old = "test_mtr_material";
        for (size_t pos = 0; (pos = source.find(old, pos)) != std::string::npos; pos += 12) {
            source.replace(pos, old.size(), "zz_full_part");
        }
        source.replace(source.find("bitmap null"), 11, "bitmap zz_initial");
        const std::string parent = "setsupermodel zz_full_part NULL";
        source.replace(source.find(parent), parent.size(), "setsupermodel zz_full_part zz_parent");
        return source;
    }
};

TEST_F(NwnObjectAcquisition, MixedVisualsOwnTheirRowsAndAcquireOnlyTheSelectedDependencyClosure)
{
    const auto rig = add("zz_full_rig.mdl", model("zz_full_rig"));
    const auto fallback = add("zz_full_fallback.mdl", model("zz_full_fallback"));
    const auto part = add("zz_full_part.mdl", mesh());
    const auto sword = add("zz_full_sword.mdl", model("zz_full_sword"));
    const auto prop = add("zz_prop.mdl", model("zz_prop"));
    const auto parent = add("zz_parent.mdl", model("zz_parent"));
    const auto material = add("zz_full_part.mtr", "texture0 zz_final\ntexture1 zz_normal\n");
    const auto texture = add("zz_final.tga", "pixels");
    const auto txi = add("zz_final.txi", "blending additive");
    const auto normal = add("zz_normal.tga", "pixels");
    const auto initial = add("zz_initial.tga", "unused bitmap");
    const auto document = add("selected.utc.json", "authored document must not transfer");
    const auto unrelated = add("unrelated.mdl", model("unrelated"));
    write(root / "base/zz_full_rig.mdl", "invalid shadowed base");
    ordinary(ObjectType::door, "zz_prop");
    ordinary(ObjectType::placeable, "zz_prop");
    ordinary(ObjectType::item, "zz_full_sword");
    ordinary(ObjectType::store, "");
    std::swap(input.objects[0], input.objects[1]);
    const auto owners = std::array{input.objects[0].visual.owner, input.objects[1].visual.owner, input.objects[2].visual.owner,
        input.objects[3].visual.owner, input.objects[4].visual.owner};
    mount();
    const auto native_objects = kernel::objects().object_count();
    const auto native_models = kernel::models().map_.size();
    ASSERT_TRUE(begin()) << error;
    EXPECT_TRUE(session.queued.empty());
    EXPECT_EQ(assets.creatures, (std::vector<uint32_t>{1}));
    input.objects.clear(); // Discovery retains owned inputs.
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_EQ(assets.previews.objects.size(), 5u);
    for (size_t i = 0; i < owners.size(); ++i) {
        EXPECT_EQ(assets.previews.objects[i].visual.owner, owners[i]);
    }
    const auto& creature = assets.previews.objects[1];
    EXPECT_EQ(creature.visual.hold_animation.view(), "hold_test");
    EXPECT_EQ(creature.visual.models[1].slot, 13);
    EXPECT_EQ(creature.visual.models[1].plt_colors.data[4], 37);
    EXPECT_EQ(creature.visual.models[1].attach_to.view(), "hand_r");
    ASSERT_EQ(creature.visual.lights.size(), 1u);
    EXPECT_EQ(creature.visual.lights[0].light_color, 19);
    EXPECT_EQ(creature.visual.lights[0].light_offset, (glm::vec3{1.25f, -2.5f, 3.0f}));
    ASSERT_EQ(assets.bindings.size(), 1u);
    EXPECT_EQ(assets.bindings[0].model, "zz_full_rig");
    EXPECT_EQ(assets.bindings[0].display.wing_tail_scale, 1.75f);
    for (const auto id : {rig, part, sword, prop, parent, material, texture, txi, normal}) {
        EXPECT_TRUE(session.complete[id - 1]) << id;
    }
    for (const auto id : {fallback, initial, document, unrelated}) {
        EXPECT_FALSE(session.complete[id - 1]) << id;
    }
    EXPECT_EQ(assets.model_assets.models.size(), 5u);
    EXPECT_EQ(assets.model_assets.assets.size(), 9u);
    EXPECT_FALSE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error));
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, assets.model_assets, error)) << error;
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
    EXPECT_EQ(resources->demand(Resource{"zz_full_rig"sv, ResourceType::mdl}).bytes.string_view(), model("zz_full_rig"));
    EXPECT_EQ(kernel::objects().object_count(), native_objects);
    EXPECT_EQ(kernel::models().map_.size(), native_models);
    RecordProperty("request_batches", int(requests));
    RecordProperty("acquired_assets", int(assets.model_assets.assets.size()));
}

TEST_F(NwnObjectAcquisition, LocalOverrideHakAndBaseAssetsDoNotDownloadShadowedModuleResources)
{
    const auto rig = add("zz_full_rig.mdl", "invalid shadowed module");
    const auto sword = add("zz_full_sword.mdl", "invalid shadowed module");
    const auto document = add("selected.utc.json", "authored document");
    write(root / "hak/test_hak/zz_full_rig.mdl", model("zz_full_rig"));
    write(root / "override/zz_full_sword.mdl", model("zz_full_sword"));
    write(root / "base/zz_full_part.mdl", model("zz_full_part"));
    mount();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(requests, 0u);
    for (const auto id : {rig, sword, document}) {
        EXPECT_FALSE(session.complete[id - 1]);
    }
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
    EXPECT_EQ(assets.previews.scope, input.scope);
    EXPECT_EQ(assets.model_assets.models.size(), 3u);
}

TEST_F(NwnObjectAcquisition, AbsentComponentsAndMissingOptionalModelsNeedNoTransfers)
{
    input.objects.clear();
    ordinary(ObjectType::sound, "");
    ordinary(ObjectType::waypoint, "zz_missing");
    ordinary(ObjectType::encounter, "");
    input.scope = input.objects[0].visual.owner;
    mount();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_TRUE(assets.creatures.empty() && assets.bindings.empty() && assets.model_assets.assets.empty());
    EXPECT_EQ(requests, 0u);
    ASSERT_EQ(assets.previews.objects.size(), 3u);
    EXPECT_FALSE(assets.previews.objects[0].available);
    EXPECT_EQ(assets.previews.objects[1].visual.models[0].model.view(), "zz_missing");
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
}

TEST_F(NwnObjectAcquisition, InvalidAdmissionsPreserveThePreviousJobAndQueueNothing)
{
    write(root / "base/zz_full_rig.mdl", model("zz_full_rig"));
    mount();
    ASSERT_TRUE(begin()) << error;
    const auto good = input;
    const auto previous = assets.model_assets.assets.size();
    for (int mode = 0; mode < 6; ++mode) {
        input = good;
        if (mode == 0) { input.context.world++; }
        if (mode == 1) { input.objects[0].display.models = {"zz_missing"}; }
        if (mode == 2) { input.objects.push_back(input.objects[0]); }
        if (mode == 3) { input.objects[0].visual.base_plt_color_mask = UINT32_MAX; }
        if (mode == 4) { input.objects[0].visual.lights[0].light_color = -1; }
        if (mode == 5) { input.objects[0].available = false; }
        EXPECT_FALSE(begin()) << mode;
        EXPECT_EQ(assets.model_assets.assets.size(), previous);
        ASSERT_EQ(assets.bindings.size(), 1u);
        EXPECT_EQ(assets.bindings[0].model, "zz_full_rig");
        EXPECT_EQ(assets.previews.context.world, 7u);
        EXPECT_TRUE(session.queued.empty());
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
}

TEST_F(NwnObjectAcquisition, ExpandedModelRowsCoalesceAndKeepSharedHelperBoundsAtomic)
{
    write(root / "base/zz_full_rig.mdl", model("zz_full_rig"));
    write(root / "base/zz_full_part.mdl", model("zz_full_part"));
    const auto first_model = input.objects[0].visual.models[0];
    input.objects[0].visual.models.assign(16384, first_model);
    mount();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(assets.model_assets.models.size(), 2u);
    EXPECT_EQ(requests, 0u);
    EXPECT_EQ(assets.previews.objects[0].visual.models.size(), 16384u);
    auto previous_bindings = assets.bindings;
    const auto previous_assets = assets.model_assets.assets.size();
    BrowserAssetIndex index;
    ASSERT_TRUE(index_browser_assets(session, *resources, index, error)) << error;
    std::vector<std::string_view> too_many(16385, "zz_full_part");
    EXPECT_FALSE(begin_nwn_preview_model_assets(session, *resources, index, {}, too_many, assets.bindings, assets.model_assets, error));
    EXPECT_EQ(assets.bindings[0].model, previous_bindings[0].model);
    EXPECT_EQ(assets.model_assets.assets.size(), previous_assets);
    std::vector<CreatureModelBinding> rigs(17, assets.bindings[0]);
    EXPECT_FALSE(begin_nwn_preview_model_assets(session, *resources, index, rigs, {}, assets.bindings, assets.model_assets, error));
    EXPECT_EQ(assets.bindings[0].model, previous_bindings[0].model);
    EXPECT_EQ(assets.model_assets.assets.size(), previous_assets);
    EXPECT_TRUE(session.queued.empty());
    RecordProperty("model_rows", 16384);
    RecordProperty("distinct_models", int(assets.model_assets.models.size()));
}

TEST_F(NwnObjectAcquisition, SixteenGalleryChildrenShareOnePacedAssetGraph)
{
    add("zz_full_rig.mdl", model("zz_full_rig"));
    add("zz_full_part.mdl", model("zz_full_part"));
    add("zz_full_sword.mdl", model("zz_full_sword"));
    const auto child = input.objects.front();
    input.scope = ObjectHandle{ObjectID{40000}, ObjectType::encounter, 7};
    input.objects.assign(16, child);
    for (size_t i = 0; i < input.objects.size(); ++i) {
        input.objects[i].visual.owner.id = ObjectID{uint32_t(50000 + i)};
        input.objects[i].display.models = {"zz_missing", "zz_full_rig", "zz_unused"};
    }
    mount();
    const auto native_count = kernel::objects().object_count();
    ASSERT_TRUE(begin()) << error;
    EXPECT_TRUE(session.queued.empty());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, assets.model_assets, error)) << error;
    EXPECT_EQ(assets.previews.objects.size(), 16u);
    ASSERT_EQ(assets.bindings.size(), 16u);
    ASSERT_EQ(assets.creatures.size(), 16u);
    EXPECT_EQ(assets.model_assets.models.size(), 3u);
    for (size_t i = 0; i < 16; ++i) {
        EXPECT_EQ(assets.creatures[i], i);
        EXPECT_EQ(assets.bindings[i].model, "zz_full_rig");
        EXPECT_EQ(assets.previews.objects[i].visual.owner, input.objects[i].visual.owner);
    }
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    input.objects.push_back(child);
    EXPECT_FALSE(begin());
    EXPECT_NE(error.find("1..16"), error.npos) << error;
    EXPECT_EQ(assets.previews.objects.size(), 16u);
    EXPECT_TRUE(session.queued.empty());
    RecordProperty("gallery_children", 16);
    RecordProperty("distinct_models", int(assets.model_assets.models.size()));
    RecordProperty("resource_batches", int(requests));
}

TEST_F(NwnObjectAcquisition, AbandonedJobsMalformedSourcesAndStaleGenerationsNeverPublish)
{
    const auto rig = add("zz_full_rig.mdl", "malformed model");
    mount();
    ASSERT_TRUE(begin()) << error;
    assets = {}; // Admission itself has queued no work.
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(session.complete[rig - 1]);
    ASSERT_TRUE(begin()) << error;
    for (int i = 0; i < 100; ++i) {
        if (advance_nwn_model_assets(session, *resources, assets.model_assets) == NwnModelAssetPhase::failed) { break; }
        if (!session.queued.empty()) { exchange(); }
    }
    EXPECT_EQ(assets.model_assets.phase, NwnModelAssetPhase::failed);
    EXPECT_FALSE(publish_nwn_model_assets(session, *resources, assets.model_assets, error));
    ASSERT_TRUE(begin()) << error;
    resources->build_registry();
    EXPECT_EQ(advance_nwn_model_assets(session, *resources, assets.model_assets), NwnModelAssetPhase::failed);
    EXPECT_FALSE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error));
    EXPECT_EQ(session.published[rig - 1], 0);
}
class NwnHelperAcquisition : public BrowserAssetAcquisition {
protected:
    WorkbenchHelperPreviews input{{7, 6, 11}, ObjectHandle{ObjectID{40001}, ObjectType::sound, 7}, 9, 5, 77, {}};
    NwnHelperAssets assets;
    size_t requests = 0;
    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        for (const auto type : {ObjectType::sound, ObjectType::store, ObjectType::waypoint}) {
            auto& row = input.objects.emplace_back();
            row.owner = ObjectHandle{ObjectID{uint32_t(40000 + input.objects.size())}, type, 7};
            row.available = true;
            row.appearance = 100000; // Asset admission must not consult local rules.
            row.model = Resref{type == ObjectType::sound ? "zz_helper_sound" : type == ObjectType::store ? "zz_helper_store"
                                                                                                         : "zz_helper_wp"};
            row.position = {2, 3, 4};
            row.orientation = {0, 0, 1};
            row.scale = {1, 2, 3};
            if (type == ObjectType::sound) { row.sound = {1, 12, -2, true, true}; }
        }
    }
    void TearDown() override
    {
        assets = {};
        BrowserAssetAcquisition::TearDown();
    }
    bool begin() { return begin_nwn_helper_assets(session, *resources, input, assets, error); }
    void finish()
    {
        for (int i = 0; i < 10000; ++i) {
            const auto phase = advance_nwn_model_assets(session, *resources, assets.model_assets);
            ASSERT_NE(phase, NwnModelAssetPhase::failed) << assets.model_assets.diagnostic;
            if (phase == NwnModelAssetPhase::ready) { return; }
            if (!session.queued.empty()) {
                exchange();
                ++requests;
                if (HasFatalFailure()) { return; }
            }
        }
        FAIL() << "Helper asset acquisition did not finish";
    }
};

TEST_F(NwnHelperAcquisition, ReceivedMarkersOwnTheirValuesAndAcquireOnlyTheirDependencyClosure)
{
    auto sound = model("zz_helper_sound");
    const std::string parent = "setsupermodel zz_helper_sound NULL";
    sound.replace(sound.find(parent), parent.size(), "setsupermodel zz_helper_sound zz_helper_parent");
    const auto sound_id = add("zz_helper_sound.mdl", sound);
    const auto parent_id = add("zz_helper_parent.mdl", model("zz_helper_parent"));
    const auto store_id = add("zz_helper_store.mdl", model("zz_helper_store"));
    const auto wp_id = add("zz_helper_wp.mdl", model("zz_helper_wp"));
    const auto document = add("selected.uts.json", "Do not transfer authored documents");
    const auto unrelated = add("unrelated.mdl", "Do not transfer unselected assets");
    write(root / "base/zz_helper_sound.mdl", "invalid shadowed base");
    mount();
    const auto native = kernel::objects().object_count();
    const auto models = kernel::models().map_.size();
    ASSERT_TRUE(begin()) << error;
    EXPECT_TRUE(session.queued.empty());
    input.objects.clear();
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_EQ(assets.previews.objects.size(), 3u);
    const auto& row = assets.previews.objects[0];
    EXPECT_EQ(row.position, (glm::vec3{2, 3, 4}));
    EXPECT_EQ(row.scale, (glm::vec3{1, 2, 3}));
    EXPECT_EQ(row.sound.distance_max, 12);
    EXPECT_EQ(row.sound.elevation, -2);
    EXPECT_TRUE(row.sound.positional && row.sound.random_position);
    for (const auto id : {sound_id, parent_id, store_id, wp_id}) {
        EXPECT_TRUE(session.complete[id - 1]);
    }
    for (const auto id : {document, unrelated}) {
        EXPECT_FALSE(session.complete[id - 1]);
    }
    EXPECT_EQ(assets.model_assets.models.size(), 4u);
    EXPECT_FALSE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error));
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, assets.model_assets, error)) << error;
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
    EXPECT_EQ(resources->demand(Resource{"zz_helper_sound"sv, ResourceType::mdl}).bytes.string_view(), sound);
    EXPECT_EQ(kernel::objects().object_count(), native);
    EXPECT_EQ(kernel::models().map_.size(), models);
    RecordProperty("request_batches", int(requests));
    RecordProperty("acquired_assets", int(assets.model_assets.assets.size()));
}

TEST_F(NwnHelperAcquisition, LocalOverridesHaksAndBaseRequireNoResourceTransfers)
{
    const auto sound = add("zz_helper_sound.mdl", "invalid shadowed module");
    const auto store = add("zz_helper_store.mdl", "invalid shadowed module");
    const auto document = add("selected.utm.json", "authored document");
    write(root / "hak/test_hak/zz_helper_sound.mdl", model("zz_helper_sound"));
    write(root / "override/zz_helper_store.mdl", model("zz_helper_store"));
    write(root / "base/zz_helper_wp.mdl", model("zz_helper_wp"));
    mount();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(requests, 0u);
    EXPECT_EQ(assets.model_assets.models.size(), 3u);
    for (const auto id : {sound, store, document}) {
        EXPECT_FALSE(session.complete[id - 1]);
    }
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
}

TEST_F(NwnHelperAcquisition, UnavailableAndMissingMarkersPreserveFallbackDataWithoutDownloads)
{
    input.objects[0].available = false;
    input.objects[0].model = {};
    input.objects[0].sound = {};
    input.objects[0].diagnostic = "Sound display state unavailable";
    input.objects[1].model = {}; // Available procedural helper without a model.
    input.objects[2].diagnostic = "Selected model is not installed";
    mount();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_TRUE(assets.model_assets.assets.empty());
    EXPECT_EQ(requests, 0u);
    EXPECT_FALSE(assets.previews.objects[0].available);
    EXPECT_EQ(assets.previews.objects[0].diagnostic, input.objects[0].diagnostic);
    EXPECT_TRUE(assets.previews.objects[1].model.empty());
    EXPECT_EQ(assets.previews.objects[2].model.view(), "zz_helper_wp");
    EXPECT_EQ(assets.previews.objects[2].diagnostic, input.objects[2].diagnostic);
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
}

TEST_F(NwnHelperAcquisition, InvalidAdmissionsPreserveThePreviousJobAndQueueNothing)
{
    write(root / "base/zz_helper_sound.mdl", model("zz_helper_sound"));
    mount();
    ASSERT_TRUE(begin()) << error;
    const auto good = input;
    const auto count = assets.model_assets.assets.size();
    for (int mode = 0; mode < 6; ++mode) {
        input = good;
        if (mode == 0) { input.context.world++; }
        if (mode == 1) { input.objects.push_back(input.objects[0]); }
        if (mode == 2) { input.objects[0].scale.x = 0; }
        if (mode == 3) { input.objects[0].sound.distance_min = -1; }
        if (mode == 4) { input.objects[0].available = false; }
        if (mode == 5) { input.objects[0].owner.type = ObjectType::creature; }
        EXPECT_FALSE(begin()) << mode;
        EXPECT_EQ(assets.model_assets.assets.size(), count);
        EXPECT_EQ(assets.previews.context.world, 7u);
        ASSERT_EQ(assets.previews.objects.size(), 3u);
        EXPECT_EQ(assets.previews.objects[0].model.view(), "zz_helper_sound");
        EXPECT_TRUE(session.queued.empty());
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
    input = good;
    const auto prototype = input.objects[1];
    input.objects.resize(16, prototype);
    for (size_t i = 3; i < input.objects.size(); ++i) {
        input.objects[i].owner.id = ObjectID{uint32_t(40001 + i)};
    }
    ASSERT_TRUE(begin()) << error;
    EXPECT_EQ(assets.previews.objects.size(), 16u);
    input.objects.push_back(prototype);
    EXPECT_FALSE(begin());
    EXPECT_EQ(assets.previews.objects.size(), 16u);
    EXPECT_TRUE(session.queued.empty());
}

TEST_F(NwnHelperAcquisition, MalformedMarkersAndReplacedRegistriesNeverPublish)
{
    const auto marker = add("zz_helper_sound.mdl", "malformed marker");
    mount();
    ASSERT_TRUE(begin()) << error;
    assets = {}; // Abandoning admission has no queued transfer side effects.
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(session.complete[marker - 1]);
    ASSERT_TRUE(begin()) << error;
    for (int i = 0; i < 100; ++i) {
        if (advance_nwn_model_assets(session, *resources, assets.model_assets) == NwnModelAssetPhase::failed) { break; }
        if (!session.queued.empty()) { exchange(); }
    }
    EXPECT_EQ(assets.model_assets.phase, NwnModelAssetPhase::failed);
    EXPECT_FALSE(publish_nwn_model_assets(session, *resources, assets.model_assets, error));
    ASSERT_TRUE(begin()) << error;
    resources->build_registry();
    EXPECT_EQ(advance_nwn_model_assets(session, *resources, assets.model_assets), NwnModelAssetPhase::failed);
    EXPECT_FALSE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error));
    EXPECT_EQ(session.published[marker - 1], 0);
}

} // namespace
