#include "server_browser_assets_fixture.hpp"

#include "../tools/client/nwn_creature_assets.hpp"

#include <nw/kernel/Rules.hpp>

namespace {
class NwnCreatureAcquisition : public BrowserAssetAcquisition {
protected:
    NwnCreatureAssets assets;
    size_t requests = 0;
    AppearanceInfo original;
    AppearanceInfo* appearance = nullptr;
    const std::array<CreatureModelSelection, 1> input{{{6, 0}}};

    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        ASSERT_GT(kernel::rules().appearances.entries.size(), 6u);
        appearance = &kernel::rules().appearances.entries[6];
        original = *appearance;
        appearance->label = "Test Body";
        appearance->model = Resref{"h"};
        appearance->model_type = AppearanceModelType::parts;
        appearance->wing_tail_scale = 1.75f;
        appearance->helmet_scale_m = 0.75f;
    }
    void TearDown() override
    {
        if (appearance) { *appearance = original; }
        BrowserAssetAcquisition::TearDown();
    }
    void finish()
    {
        for (size_t step = 0; step < 100; ++step) {
            const auto phase = advance_nwn_model_assets(session, *resources, assets.model_assets);
            ASSERT_NE(phase, NwnModelAssetPhase::failed) << assets.model_assets.diagnostic;
            if (phase == NwnModelAssetPhase::ready) { return; }
            if (!session.queued.empty()) {
                ++requests;
                exchange();
            }
            if (HasFatalFailure()) { return; }
        }
        FAIL() << "Creature rig acquisition did not finish";
    }
};

TEST_F(NwnCreatureAcquisition, CatalogCandidatePrecedesInstalledFallbackAndOwnsPolicy)
{
    const auto selected = add("pmh0.mdl", model("pmh0"));
    const auto unused = add("unused.mdl", model("unused"));
    write(root / "base" / "a_test_body.mdl", model("a_test_body"));
    mount();
    const auto objects = kernel::objects().object_count();
    const auto generation = resources->generation();
    auto selection = input;
    ASSERT_TRUE(begin_nwn_creature_assets(session, *resources, selection, assets, error)) << error;
    ASSERT_EQ(assets.bindings.size(), 1u);
    EXPECT_EQ(assets.bindings[0].model, "pmh0");
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(publish_nwn_model_assets(session, *resources, assets.model_assets, error));
    selection[0] = {-1, -1};
    appearance->model = Resref{"changed"};
    appearance->wing_tail_scale = 9.0f;
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(assets.bindings[0].selection.appearance, 6);
    EXPECT_EQ(assets.bindings[0].model, "pmh0");
    EXPECT_FLOAT_EQ(assets.bindings[0].display.wing_tail_scale, 1.75f);
    EXPECT_FLOAT_EQ(assets.bindings[0].display.helmet_scale, 0.75f);
    EXPECT_TRUE(session.complete[selected - 1]);
    EXPECT_EQ(requests, 1u);
    RecordProperty("rig_request_count", std::to_string(requests));
    RecordProperty("rig_source_bytes", std::to_string(model("pmh0").size()));
    EXPECT_FALSE(session.complete[unused - 1]);
    EXPECT_FALSE(session.published[selected - 1]);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(resources->generation(), generation);
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, assets.model_assets, error)) << error;
    EXPECT_TRUE(session.published[selected - 1]);
}

TEST_F(NwnCreatureAcquisition, InstalledHakWinsWithoutDownloadingModuleOrFallbacks)
{
    const auto shadowed = add("pmh0.mdl", "invalid module bytes must not load");
    write(root / "hak" / "test_hak" / "pmh0.mdl", model("pmh0"));
    mount();
    ASSERT_TRUE(begin_nwn_creature_assets(session, *resources, input, assets, error)) << error;
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(assets.bindings[0].model, "pmh0");
    EXPECT_FALSE(session.complete[shadowed - 1]);
    EXPECT_TRUE(session.queued.empty());
    EXPECT_EQ(requests, 0u);
}

TEST_F(NwnCreatureAcquisition, FallsBackInProfileOrderAndCoalescesRepeatedRoots)
{
    write(root / "base" / "a_test_body.mdl", model("a_test_body"));
    const auto unused = add("a_ma.mdl", model("a_ma"));
    mount();
    const std::array rows{input[0], input[0]};
    ASSERT_TRUE(begin_nwn_creature_assets(session, *resources, rows, assets, error)) << error;
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(assets.bindings.size(), 2u);
    EXPECT_EQ(assets.bindings[0].model, "a_test_body");
    EXPECT_EQ(assets.bindings[1].model, "a_test_body");
    EXPECT_EQ(assets.model_assets.models.size(), 1u);
    EXPECT_FALSE(session.complete[unused - 1]);
    EXPECT_EQ(requests, 0u);
}

TEST_F(NwnCreatureAcquisition, MissingAndInvalidInputsPreserveOutputAndQueue)
{
    mount();
    assets.bindings.push_back({.model = "retained"});
    for (const auto rows : {input, std::array<CreatureModelSelection, 1>{{{-1, 0}}}}) {
        EXPECT_FALSE(begin_nwn_creature_assets(session, *resources, rows, assets, error));
        EXPECT_FALSE(error.empty());
        ASSERT_EQ(assets.bindings.size(), 1u);
        EXPECT_EQ(assets.bindings[0].model, "retained");
        EXPECT_TRUE(session.queued.empty());
    }
    std::vector<CreatureModelSelection> oversized(4097);
    EXPECT_FALSE(begin_nwn_creature_assets(session, *resources, oversized, assets, error));
    EXPECT_TRUE(begin_nwn_creature_assets(session, *resources, {}, assets, error));
    EXPECT_TRUE(assets.bindings.empty());
}

TEST_F(NwnCreatureAcquisition, StaleScopeAndMalformedRootsFailBeforePublication)
{
    const auto selected = add("a_ma.mdl", "not a model");
    add("fresh.mdl", model("fresh"));
    mount();
    ASSERT_TRUE(begin_nwn_creature_assets(session, *resources, input, assets, error)) << error;
    EXPECT_EQ(assets.bindings[0].model, "a_ma");
    const auto generation = resources->generation();
    // A separate completed acquisition publishes a new registry generation.
    const Resource fresh{"fresh"sv, ResourceType::mdl};
    BrowserAssets other;
    ASSERT_TRUE(queue_browser_assets(session, *resources, std::span{&fresh, 1}, other, error)) << error;
    download(other);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(publish_browser_assets(session, *resources, other, error)) << error;
    ASSERT_GT(resources->generation(), generation);
    EXPECT_EQ(advance_nwn_model_assets(session, *resources, assets.model_assets), NwnModelAssetPhase::failed);
    EXPECT_FALSE(publish_nwn_model_assets(session, *resources, assets.model_assets, error));
    ASSERT_TRUE(begin_nwn_creature_assets(session, *resources, input, assets, error)) << error;
    for (int i = 0; i < 10 && assets.model_assets.phase != NwnModelAssetPhase::failed; ++i) {
        advance_nwn_model_assets(session, *resources, assets.model_assets);
        if (!session.queued.empty()) {
            ++requests;
            exchange();
        }
    }
    EXPECT_EQ(assets.model_assets.phase, NwnModelAssetPhase::failed);
    EXPECT_FALSE(session.published[selected - 1]);
}
} // namespace
