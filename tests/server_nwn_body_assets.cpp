#include "server_body_preview_fixture.hpp"

namespace {

TEST_F(NwnBodyAcquisition, StandaloneRootReusesInstalledRigWithoutDownloadingAnAuthoredDocument)
{
    input.scope = input.objects[0].owner;
    write(root / "hak" / "test_hak" / "zz_body_rig.mdl", model("zz_body_rig"));
    const auto document = add("selected.utc.json", "authored bytes must not be acquired");
    mount();
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin_nwn_body_assets(session, *resources, input, assets, error)) << error;
    ASSERT_NO_FATAL_FAILURE(finish(*resources));
    EXPECT_EQ(assets.previews.scope, input.scope);
    ASSERT_EQ(assets.bindings.size(), 1u);
    EXPECT_EQ(assets.bindings[0].model, "zz_body_rig");
    EXPECT_EQ(requests, 0u);
    EXPECT_FALSE(session.complete[document - 1]);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(NwnBodyAcquisition, ReceivedCandidatesSelectModuleBeforeBaseAndRetainOwnedBodyRows)
{
    const auto chosen = add("zz_body_rig.mdl", model("zz_body_rig"));
    const auto fallback = add("zz_body_fallback.mdl", model("zz_body_fallback"));
    const auto body = add("zz_body_part.mdl", model("zz_body_part"));
    write(root / "base" / "zz_body_rig.mdl", "invalid shadowed base model");
    input.objects[0].models = {{.model = "zz_body_part", .kind = 2}, {.model = "zz_missing", .kind = 2}};
    mount();
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin_nwn_body_assets(session, *resources, input, assets, error)) << error;
    EXPECT_TRUE(session.queued.empty());
    input.objects.clear();
    finish(*resources);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.bindings.size(), 1);
    EXPECT_EQ(assets.bindings[0].model, "zz_body_rig");
    EXPECT_EQ(assets.bindings[0].display.wing_tail_scale, 1.75f);
    EXPECT_EQ(assets.previews.objects[0].models[1].model, "zz_missing");
    EXPECT_EQ(assets.model_assets.models.size(), 2);
    EXPECT_TRUE(session.complete[chosen - 1]);
    EXPECT_TRUE(session.complete[body - 1]);
    EXPECT_FALSE(session.complete[fallback - 1]);
    EXPECT_FALSE(session.published[chosen - 1]);
    EXPECT_EQ(requests, 1); // Both models use the existing resource batch.
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, assets.model_assets, error)) << error;
    EXPECT_TRUE(session.published[chosen - 1]);
    EXPECT_EQ(kernel::objects().object_count(), count);
    RecordProperty("resource_request_batches", int(requests));
}

TEST_F(NwnBodyAcquisition, InstalledHakWinsAndSharedFallbacksCoalesceWithoutDownloads)
{
    const auto shadowed = add("zz_body_fallback.mdl", "invalid shadowed module model");
    write(root / "hak" / "test_hak" / "zz_body_fallback.mdl", model("zz_body_fallback"));
    input.objects.push_back(input.objects[0]);
    input.objects[1].owner = ObjectHandle{ObjectID{40002}, ObjectType::creature, 7};
    mount();
    ASSERT_TRUE(begin_nwn_body_assets(session, *resources, input, assets, error)) << error;
    finish(*resources);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.bindings.size(), 2);
    for (const auto& binding : assets.bindings) {
        EXPECT_EQ(binding.model, "zz_body_fallback");
    }
    EXPECT_EQ(assets.model_assets.models.size(), 1);
    EXPECT_EQ(requests, 0);
    EXPECT_FALSE(session.complete[shadowed - 1]);
    RecordProperty("resource_request_batches", int(requests));
}

TEST_F(NwnBodyAcquisition, MissingRigsInvalidDataAndWrongWorldRejectWithoutQueueOrReplacement)
{
    add("zz_body_rig.mdl", model("zz_body_rig"));
    mount();
    ASSERT_TRUE(begin_nwn_body_assets(session, *resources, input, assets, error)) << error;
    const auto good = input;
    for (int i = 0; i < 4; ++i) {
        input = good;
        switch (i) {
        case 0:
            input.objects[0].display.models = {"zz_missing"};
            break;
        case 1:
            ++input.context.world;
            break;
        case 2:
            input.objects[0].display.wing_tail_scale = -1;
            break;
        case 3:
            input.objects[0].models.push_back({.model = "", .kind = 2});
            break;
        }
        EXPECT_FALSE(begin_nwn_body_assets(session, *resources, input, assets, error)) << i;
        EXPECT_EQ(assets.bindings[0].model, "zz_body_rig");
        EXPECT_TRUE(session.queued.empty());
        EXPECT_NE(error.find("body"), error.npos) << error;
    }
}

TEST_F(NwnBodyAcquisition, MalformedModelsAndChangedRegistryFailTheSharedPacedJob)
{
    add("zz_body_rig.mdl", "invalid model");
    mount();
    ASSERT_TRUE(begin_nwn_body_assets(session, *resources, input, assets, error)) << error;
    for (int i = 0; i < 100; ++i) {
        if (advance_nwn_model_assets(session, *resources, assets.model_assets) == NwnModelAssetPhase::failed) { break; }
        if (!session.queued.empty()) { exchange(); }
    }
    EXPECT_EQ(assets.model_assets.phase, NwnModelAssetPhase::failed);
    EXPECT_FALSE(assets.model_assets.diagnostic.empty());
    EXPECT_FALSE(publish_nwn_model_assets(session, *resources, assets.model_assets, error));
    ASSERT_TRUE(begin_nwn_body_assets(session, *resources, input, assets, error)) << error;
    resources->build_registry();
    EXPECT_EQ(advance_nwn_model_assets(session, *resources, assets.model_assets), NwnModelAssetPhase::failed);
}

} // namespace
