#pragma once

#include "nwn_model_assets.hpp"

#include <nw/objects/ObjectDisplay.hpp>

namespace nw::toolset {

// <=16 received rig descriptions (the gallery prefix) and <=16384 optional model names. Empty rig and
// model batches are valid for standalone/empty previews. All input spans are
// borrowed only for this call; output owns selected bindings and one paced graph.
// First-present rig candidates are required, optional models preserve renderer
// fallback. Failure preserves both outputs and admits no resource requests.
bool begin_nwn_preview_model_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const CreatureModelBinding> rigs,
    std::span<const std::string_view> models, std::vector<CreatureModelBinding>& bindings,
    NwnModelAssets& output, std::string& error);

// Consumer boundary after explicit publication, before synchronous model loads.
// Rejects incomplete graphs, replaced registry/session scopes and unpublished
// catalog resources. Does not publish resources or change the graph.
bool validate_nwn_preview_assets_published(const BrowserSession& session,
    const ResourceManager& resources, const NwnModelAssets& graph, std::string& error);

} // namespace nw::toolset
