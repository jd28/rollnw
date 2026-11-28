#pragma once

#include "../tools/client/nwn_body_assets.hpp"
#include "server_browser_assets_fixture.hpp"

namespace {

class NwnBodyAcquisition : public BrowserAssetAcquisition {
protected:
    WorkbenchBodyPreviews input{{7, 6, 11}, ObjectHandle{ObjectID{40000}, ObjectType::area, 7}, 9, 5, 77, {}};
    NwnBodyAssets assets;
    size_t requests = 0;
    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        auto& object = input.objects.emplace_back();
        object.owner = ObjectHandle{ObjectID{40001}, ObjectType::creature, 7};
        object.selection = {100000, 4}; // Not a locally resolvable NWN appearance.
        object.display.models = {"zz_body_rig", "zz_body_fallback"};
        object.display.wing_tail_scale = 1.75f;
        object.palette_mask = 771;
        object.colors.data[0] = 22;
    }
    void finish(const ResourceManager& registry)
    {
        for (int i = 0; i < 10000; ++i) {
            const auto phase = advance_nwn_model_assets(session, registry, assets.model_assets);
            ASSERT_NE(phase, NwnModelAssetPhase::failed) << assets.model_assets.diagnostic;
            if (phase == NwnModelAssetPhase::ready) { return; }
            if (!session.queued.empty()) {
                exchange();
                ++requests;
                if (HasFatalFailure()) { return; }
            }
        }
        FAIL() << "Body acquisition did not complete";
    }
};

} // namespace
