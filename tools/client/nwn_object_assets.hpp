#pragma once

#include "nwn_model_assets.hpp"
#include "workbench_helper_preview.hpp"
#include "workbench_object_preview.hpp"

namespace nw::toolset {

struct NwnObjectAssets {
    WorkbenchObjectPreviews previews;
    std::vector<uint32_t> creatures; // Rig binding indices -> original preview indices.
    std::vector<CreatureModelBinding> bindings;
    NwnModelAssets model_assets;
};

// Owned resolved visuals -> one paced model graph, with received Creature rigs.
// Missing components add no requests. Required rig candidates must exist; absent
// optional models preserve renderer fallback. No native objects or local rules.
// Failure preserves output and queues nothing. Advance/publish model_assets with
// existing functions; the caller still fences current selection before install.
bool begin_nwn_object_assets(const BrowserSession& session, const ResourceManager& resources,
    const WorkbenchObjectPreviews& input, NwnObjectAssets& output, std::string& error);

struct NwnHelperAssets {
    WorkbenchHelperPreviews previews;
    NwnModelAssets model_assets;
};

// Received Sound/Store/Waypoint helpers -> one existing paced dependency graph.
// Markers are optional: missing models retain native procedural/empty fallbacks.
// Same atomic admission, explicit advance/publication and lifetime as above.
bool begin_nwn_helper_assets(const BrowserSession& session, const ResourceManager& resources,
    const WorkbenchHelperPreviews& input, NwnHelperAssets& output, std::string& error);

} // namespace nw::toolset
