#include "nwn_item_assets.hpp"

#include "nwn_preview_assets.hpp"

#include <nw/util/error_context.hpp>

namespace nw::toolset {

bool begin_nwn_item_assets(const BrowserSession& session, const ResourceManager& resources,
    const WorkbenchItemPreviews& input, NwnItemAssets& output, std::string& error)
{
    ERRARE("[client/item-assets] world {} sequence {} owners {}", input.context.world, input.context.sequence, input.objects.size());
    try {
        if (!validate_workbench_item_previews(input, error)) { return false; }
        BrowserAssetIndex index;
        if (!index_browser_assets(session, resources, index, error)) { return false; }
        require_with_context(input.context.world == index.scope.world, "Item preview belongs to another server incarnation");
        NwnItemAssets next;
        next.previews = input;
        std::vector<CreatureModelBinding> rigs;
        std::vector<std::string_view> models;
        for (size_t i = 0; i < input.objects.size(); ++i) {
            const auto& object = input.objects[i];
            if (object.mannequin) {
                next.mannequins.push_back(uint32_t(i));
                rigs.push_back({{object.visual.appearance, object.visual.body_variant}, object.display, {}});
            }
            for (const auto& row : object.visual.models) {
                models.push_back(row.model.view());
            }
        }
        if (!begin_nwn_preview_model_assets(session, resources, std::move(index), rigs, models,
                next.bindings, next.model_assets, error)) { return false; }
        output = std::move(next);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
