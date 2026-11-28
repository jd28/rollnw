#include "nwn_body_assets.hpp"

#include "nwn_preview_assets.hpp"

#include <nw/util/error_context.hpp>

namespace nw::toolset {

bool begin_nwn_body_assets(const BrowserSession& session, const ResourceManager& resources,
    const WorkbenchBodyPreviews& input, NwnBodyAssets& output, std::string& error)
{
    ERRARE("[client/body-assets] world {} sequence {} owners {}", input.context.world, input.context.sequence, input.objects.size());
    try {
        if (!validate_workbench_body_previews(input, error)) { return false; }
        BrowserAssetIndex index;
        if (!index_browser_assets(session, resources, index, error)) { return false; }
        require_with_context(input.context.world == index.scope.world, "Body preview belongs to another server incarnation");
        NwnBodyAssets next;
        next.previews = input;
        std::vector<CreatureModelBinding> rigs;
        std::vector<std::string_view> models;
        for (const auto& object : input.objects) {
            rigs.push_back({object.selection, object.display, {}});
            for (const auto& row : object.models) {
                models.push_back(row.model);
            }
        }
        if (!begin_nwn_preview_model_assets(session, resources, std::move(index), rigs, models,
                next.bindings, next.model_assets, error)) { return false; }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
