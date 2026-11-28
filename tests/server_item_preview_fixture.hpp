#pragma once

#include "../tools/client/nwn_item_assets.hpp"
#include "server_browser_assets_fixture.hpp"

namespace {
class NwnItemAcquisition : public BrowserAssetAcquisition {
protected:
    WorkbenchItemPreviews input{{7, 6, 11}, ObjectHandle{ObjectID{40000}, ObjectType::area, 7}, 9, 5, 77, {}};
    NwnItemAssets assets;
    size_t requests = 0;
    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        auto& object = input.objects.emplace_back();
        object.mannequin = true;
        object.visual.owner = ObjectHandle{ObjectID{40001}, ObjectType::item, 7};
        object.visual.appearance = 100000; // Received rig, impossible to resolve in local NWN rules.
        object.visual.body_variant = 4;
        object.display.models = {"zz_item_rig", "zz_item_fallback"};
        object.display.humanoid = true;
        object.display.wing_tail_scale = 1.75f;
        object.visual.base_plt_color_mask = (1u << plt_layer_skin) | (1u << plt_layer_cloth1);
        object.visual.base_plt_colors.data[plt_layer_skin] = 22;
        object.visual.base_plt_colors.data[plt_layer_cloth1] = 13;
        auto& row = object.visual.models.emplace_back(ObjectVisualModel{.model = Resref{"zz_item_part"},
            .kind = ObjectVisualModelKind::creature_model_part,
            .model_part = 1});
        row.plt_color_mask = 1u << plt_layer_cloth1;
        row.plt_colors.data[plt_layer_cloth1] = 37;
    }
    void ordinary(std::string_view name = "zz_item_model")
    {
        const auto id = uint32_t(40001 + input.objects.size());
        auto& object = input.objects.emplace_back();
        object.visual.owner = ObjectHandle{ObjectID{id}, ObjectType::item, 7};
        object.visual.base_plt_color_mask = 1u << plt_layer_skin;
        object.visual.base_plt_colors.data[plt_layer_skin] = 19;
        auto& row = object.visual.models.emplace_back(ObjectVisualModel{.model = Resref{name}, .kind = ObjectVisualModelKind::item_model});
        row.plt_color_mask = 1u << plt_layer_cloth1;
        row.plt_colors.data[plt_layer_cloth1] = 51;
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
        FAIL() << "Item acquisition did not complete";
    }
};
} // namespace
