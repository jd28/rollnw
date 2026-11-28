#pragma once

#include "nwn_model_assets.hpp"

#include <nw/objects/ObjectDisplay.hpp>

namespace nw::toolset {

// Owned base-rig bindings and acquisition graph. Reuses the model job's phase,
// advance and explicit publication APIs; no second lifecycle or service borrow.
// Body/attachment rows remain in the caller's visual projection and are composed
// with this graph by the area installer. This job acquires root dependencies only.
struct NwnCreatureAssets {
    std::vector<CreatureModelBinding> bindings;
    NwnModelAssets model_assets;
};

// Resolve only; shared by standalone rig and complete-area acquisition. No
// graph or queue admission. Same bounds/atomic output as begin below.
bool resolve_nwn_creature_models(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const CreatureModelSelection> input,
    std::vector<CreatureModelBinding>& output, std::string& error);

// <=4096 profile appearance/variant pairs. Resolves ordered candidates against
// installed winners and the complete catalog before queue admission. Missing or
// invalid recipes/roots reject atomically. Output owns the exact policy and root
// used by prepared scene assembly. No native objects, registry publication or GPU.
bool begin_nwn_creature_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const CreatureModelSelection> input, NwnCreatureAssets& output, std::string& error);

} // namespace nw::toolset
