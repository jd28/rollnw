#pragma once

#include "nwn_model_assets.hpp"
#include "workbench_item_preview.hpp"

namespace nw::toolset {

// Received values and all discovery state are owned until scene installation.
// Mannequin indices map compact rig bindings back to the original Item order.
struct NwnItemAssets {
    WorkbenchItemPreviews previews;
    std::vector<uint32_t> mannequins;
    std::vector<CreatureModelBinding> bindings;
    NwnModelAssets model_assets;
};

// First-present received rigs and optional model roots, using existing resource
// precedence and one paced graph for the whole mixed batch. No native Item or
// Creature is created. Failure preserves output and queues nothing.
bool begin_nwn_item_assets(const BrowserSession& session, const ResourceManager& resources,
    const WorkbenchItemPreviews& input, NwnItemAssets& output, std::string& error);

} // namespace nw::toolset
