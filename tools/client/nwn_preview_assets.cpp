#include "nwn_preview_assets.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <cmath>

namespace nw::toolset {

bool begin_nwn_preview_model_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const CreatureModelBinding> rigs,
    std::span<const std::string_view> models, std::vector<CreatureModelBinding>& bindings,
    NwnModelAssets& output, std::string& error)
{
    ERRARE("[client/preview-assets] world {} rigs {} models {}", index.scope.world, rigs.size(), models.size());
    try {
        require_with_context(rigs.size() <= 16 && models.size() <= 16384, "Preview asset batch exceeds 16 rigs or 16384 model rows");
        if (!validate_browser_asset_index(session, resources, index, error)) { return false; }
        const auto key = [](std::string_view name) {
            require_with_context(!name.empty() && name.size() <= Resref::maximum_size && name.find('\0') == name.npos,
                "Invalid preview model resource name");
            return Resource{name, ResourceType::mdl};
        };
        std::vector<Resource> candidates;
        for (const auto& rig : rigs) {
            require_with_context(rig.selection.appearance >= 0 && rig.selection.body_variant >= 0
                    && rig.display.valid() && rig.display.models.size() <= 3,
                "Invalid preview rig selection or candidates");
            for (const auto scale : {rig.display.wing_tail_scale, rig.display.helmet_scale, rig.display.hand_item_scale}) {
                require_with_context(std::isfinite(scale) && scale >= 0, "Invalid preview rig scale");
            }
            for (const auto& name : rig.display.models) {
                candidates.push_back(key(name));
            }
        }
        std::vector<BrowserAssetLocation> locations(candidates.size());
        if (!locate_browser_assets(session, resources, index, candidates, locations, error)) { return false; }
        std::vector<CreatureModelBinding> selected(rigs.begin(), rigs.end());
        size_t first = 0;
        for (size_t i = 0; i < selected.size(); ++i) {
            auto& rig = selected[i];
            ERRARE("[client/preview-assets] rig {} appearance {} candidates {}", i, rig.selection.appearance, rig.display.models.size());
            rig.model.clear();
            for (size_t j = 0; j < rig.display.models.size(); ++j) {
                if (locations[first + j].available) {
                    rig.model = rig.display.models[j];
                    break;
                }
            }
            require_with_context(!rig.model.empty(), "No received preview rig candidate is available");
            first += rig.display.models.size();
        }
        std::vector<std::string_view> roots;
        for (const auto& rig : selected) {
            roots.push_back(rig.model);
        }
        for (size_t begin = 0; begin < models.size(); begin += browser_asset_batch_limit) {
            const auto count = std::min(browser_asset_batch_limit, models.size() - begin);
            candidates.clear();
            for (size_t j = 0; j < count; ++j) {
                candidates.push_back(key(models[begin + j]));
            }
            locations.resize(count);
            if (!locate_browser_assets(session, resources, index, candidates, locations, error)) { return false; }
            for (size_t j = 0; j < count; ++j) {
                if (locations[j].available) { roots.push_back(models[begin + j]); }
            }
        }
        NwnModelAssets staged;
        if (!begin_nwn_model_assets(session, resources, std::move(index), roots, staged, error)) { return false; }
        bindings = std::move(selected);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_nwn_preview_assets_published(const BrowserSession& session,
    const ResourceManager& resources, const NwnModelAssets& graph, std::string& error)
{
    ERRARE("[client/preview-assets] publication world {} phase {} resources {}", graph.index.scope.world, int(graph.phase), graph.assets.size());
    try {
        require_with_context(graph.phase == NwnModelAssetPhase::ready, "Preview assets are not ready");
        if (!validate_browser_asset_index(session, resources, graph.index, error)) { return false; }
        for (size_t begin = 0; begin < graph.assets.size(); begin += browser_asset_batch_limit) {
            const auto count = std::min(browser_asset_batch_limit, graph.assets.size() - begin);
            std::vector<Resource> keys;
            keys.reserve(count);
            for (size_t j = 0; j < count; ++j) {
                const auto& asset = graph.assets[begin + j];
                keys.emplace_back(asset.name, asset.type);
            }
            std::vector<BrowserAssetLocation> locations(count);
            if (!locate_browser_assets(session, resources, graph.index, keys, locations, error)) { return false; }
            for (size_t j = 0; j < count; ++j) {
                ERRARE("[client/preview-assets] asset '{}' type {}", std::string_view{graph.assets[begin + j].name}, uint32_t(graph.assets[begin + j].type));
                const auto& location = locations[j];
                require_with_context(location.available && (!location.catalog || session.published[location.catalog - 1]),
                    "Preview resource has not been published");
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
