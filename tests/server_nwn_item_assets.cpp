#include "server_item_preview_fixture.hpp"

#include "../tools/client/nwn_preview_assets.hpp"

namespace {
TEST_F(NwnItemAcquisition, StandaloneRootReusesInstalledMannequinAssetsWithoutAuthoredDownloads)
{
    input.scope = input.objects[0].visual.owner;
    write(root / "hak" / "test_hak" / "zz_item_rig.mdl", model("zz_item_rig"));
    write(root / "hak" / "test_hak" / "zz_item_part.mdl", model("zz_item_part"));
    const auto document = add("selected.uti.json", "authored bytes must not be acquired");
    mount();
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin_nwn_item_assets(session, *resources, input, assets, error)) << error;
    ASSERT_NO_FATAL_FAILURE(finish(*resources));
    EXPECT_EQ(assets.previews.scope, input.scope);
    ASSERT_EQ(assets.bindings.size(), 1u);
    EXPECT_EQ(assets.bindings[0].model, "zz_item_rig");
    EXPECT_EQ(assets.mannequins, (std::vector<uint32_t>{0}));
    EXPECT_EQ(requests, 0u);
    EXPECT_FALSE(session.complete[document - 1]);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(NwnItemAcquisition, MixedRowsUseOnePacedGraphAndModulePrecedenceWithoutNativeObjects)
{
    const auto rig = add("zz_item_rig.mdl", model("zz_item_rig"));
    const auto fallback = add("zz_item_fallback.mdl", model("zz_item_fallback"));
    const auto part = add("zz_item_part.mdl", model("zz_item_part"));
    const auto item = add("zz_item_model.mdl", model("zz_item_model"));
    write(root / "base" / "zz_item_rig.mdl", "invalid shadowed base");
    ordinary();
    ordinary(); // Same model, distinct Item identity/palette.
    std::swap(input.objects[0], input.objects[1]);
    input.objects[2].visual.models.push_back({.model = Resref{"zz_missing"}, .kind = ObjectVisualModelKind::item_model});
    mount();
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin_nwn_item_assets(session, *resources, input, assets, error)) << error;
    EXPECT_TRUE(session.queued.empty());
    EXPECT_EQ(assets.mannequins, (std::vector<uint32_t>{1}));
    const auto owners = std::array{input.objects[0].visual.owner, input.objects[1].visual.owner, input.objects[2].visual.owner};
    input.objects.clear();
    finish(*resources);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.bindings.size(), 1u);
    EXPECT_EQ(assets.bindings[0].model, "zz_item_rig");
    EXPECT_EQ(assets.bindings[0].display.wing_tail_scale, 1.75f);
    EXPECT_EQ(assets.model_assets.models.size(), 3u);
    for (size_t i = 0; i < owners.size(); ++i) {
        EXPECT_EQ(assets.previews.objects[i].visual.owner, owners[i]);
    }
    EXPECT_EQ(assets.previews.objects[1].visual.models[0].plt_colors.data[plt_layer_cloth1], 37);
    EXPECT_TRUE(session.complete[rig - 1] && session.complete[part - 1] && session.complete[item - 1]);
    EXPECT_FALSE(session.complete[fallback - 1]);
    EXPECT_EQ(requests, 1u);
    EXPECT_FALSE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error));
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, assets.model_assets, error)) << error;
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), count);
    RecordProperty("resource_request_batches", int(requests));
    RecordProperty("distinct_models", int(assets.model_assets.models.size()));
}

TEST_F(NwnItemAcquisition, InstalledHakAndBaseModelsRequireNoDownloadsAcrossSharedPreviews)
{
    const auto shadowed = add("zz_item_fallback.mdl", "invalid shadowed module");
    write(root / "hak" / "test_hak" / "zz_item_fallback.mdl", model("zz_item_fallback"));
    write(root / "base" / "zz_item_part.mdl", model("zz_item_part"));
    input.objects.push_back(input.objects[0]);
    input.objects[1].visual.owner = ObjectHandle{ObjectID{40002}, ObjectType::item, 7};
    ordinary("zz_item_part");
    mount();
    ASSERT_TRUE(begin_nwn_item_assets(session, *resources, input, assets, error)) << error;
    finish(*resources);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.bindings.size(), 2u);
    for (const auto& binding : assets.bindings) {
        EXPECT_EQ(binding.model, "zz_item_fallback");
    }
    EXPECT_EQ(assets.model_assets.models.size(), 2u);
    EXPECT_FALSE(session.complete[shadowed - 1]);
    EXPECT_EQ(requests, 0u);
    ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
    RecordProperty("resource_request_batches", int(requests));
}

TEST_F(NwnItemAcquisition, MissingOptionalAndEmptyStandaloneModelsProduceEmptyGraphs)
{
    ordinary("zz_missing");
    input.objects.erase(input.objects.begin());
    mount();
    for (bool empty : {false, true}) {
        if (empty) { input.objects[0].visual.models.clear(); }
        ASSERT_TRUE(begin_nwn_item_assets(session, *resources, input, assets, error)) << error;
        finish(*resources);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_TRUE(assets.bindings.empty() && assets.mannequins.empty() && assets.model_assets.assets.empty());
        EXPECT_EQ(requests, 0u);
        ASSERT_TRUE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error)) << error;
    }
}

TEST_F(NwnItemAcquisition, InvalidInputsPreserveThePriorJobAndStaleOrMalformedSourcesFail)
{
    add("zz_item_rig.mdl", "malformed model");
    mount();
    ASSERT_TRUE(begin_nwn_item_assets(session, *resources, input, assets, error)) << error;
    const auto good = input;
    for (int mode = 0; mode < 5; ++mode) {
        input = good;
        if (mode == 0) { input.objects[0].display.models = {"zz_missing"}; }
        if (mode == 1) { input.context.world++; }
        if (mode == 2) { input.objects[0].visual.models[0].plt_color_mask = UINT32_MAX; }
        if (mode == 3) { input.objects[0].visual.owner.type = ObjectType::creature; }
        if (mode == 4) { input.objects[0].display.helmet_scale = -1; }
        EXPECT_FALSE(begin_nwn_item_assets(session, *resources, input, assets, error)) << mode;
        EXPECT_EQ(assets.bindings[0].model, "zz_item_rig");
        EXPECT_EQ(assets.mannequins, (std::vector<uint32_t>{0}));
        EXPECT_TRUE(session.queued.empty());
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
    for (int i = 0; i < 100; ++i) {
        if (advance_nwn_model_assets(session, *resources, assets.model_assets) == NwnModelAssetPhase::failed) { break; }
        if (!session.queued.empty()) { exchange(); }
    }
    EXPECT_EQ(assets.model_assets.phase, NwnModelAssetPhase::failed);
    EXPECT_FALSE(validate_nwn_preview_assets_published(session, *resources, assets.model_assets, error));
    input = good;
    ASSERT_TRUE(begin_nwn_item_assets(session, *resources, input, assets, error)) << error;
    resources->build_registry();
    EXPECT_EQ(advance_nwn_model_assets(session, *resources, assets.model_assets), NwnModelAssetPhase::failed);
}
} // namespace
