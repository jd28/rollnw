#include "nwn_creature_assets.hpp"

#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
void require(bool value, const std::string& error)
{
    if (!value) { throw std::runtime_error(error); }
}
} // namespace

bool resolve_nwn_creature_models(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const CreatureModelSelection> input,
    std::vector<CreatureModelBinding>& output, std::string& error)
{
    error.clear();
    try {
        require(input.size() <= 4096, "Creature model batch exceeds limit");
        require(validate_browser_asset_index(session, resources, index, error), error);
        std::vector<CreatureModelDisplay> displays(input.size());
        require(kernel::runtime().profile_creature_models(input, displays, error), error);
        std::vector<CreatureModelBinding> next(input.size());
        std::vector<Resource> keys;
        std::vector<BrowserAssetLocation> locations;
        for (size_t i = 0; i < input.size(); ++i) {
            auto& binding = next[i];
            binding.selection = input[i];
            binding.display = std::move(displays[i]);
            require(binding.display.valid(), binding.display.error);
            const auto& candidates = binding.display.models;
            for (size_t begin = 0; begin < candidates.size() && binding.model.empty(); begin += browser_asset_batch_limit) {
                const auto count = std::min(browser_asset_batch_limit, candidates.size() - begin);
                keys.clear();
                for (size_t j = 0; j < count; ++j) {
                    keys.emplace_back(candidates[begin + j], ResourceType::mdl);
                }
                locations.resize(count);
                require(locate_browser_assets(session, resources, index, keys, locations, error), error);
                for (size_t j = 0; j < count; ++j) {
                    if (locations[j].available) {
                        binding.model = candidates[begin + j];
                        break;
                    }
                }
            }
            require(!binding.model.empty(), "No creature root model available for appearance " + std::to_string(input[i].appearance));
        }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool begin_nwn_creature_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const CreatureModelSelection> input, NwnCreatureAssets& output, std::string& error)
{
    try {
        BrowserAssetIndex index;
        NwnCreatureAssets next;
        if (!index_browser_assets(session, resources, index, error)
            || !resolve_nwn_creature_models(session, resources, index, input, next.bindings, error)) { return false; }
        std::vector<std::string_view> roots;
        roots.reserve(next.bindings.size());
        for (const auto& binding : next.bindings) {
            roots.push_back(binding.model);
        }
        if (!begin_nwn_model_assets(session, resources, std::move(index), roots, next.model_assets, error)) { return false; }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::toolset
