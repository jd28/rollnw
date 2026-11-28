#pragma once

#include "nwn_model_assets.hpp"
#include "workbench_body_preview.hpp"

namespace nw::toolset {

// One owned source batch for the entire acquisition/assembly lifetime. Advance
// and publish model_assets with the existing paced model acquisition functions.
struct NwnBodyAssets {
    WorkbenchBodyPreviews previews;
    std::vector<CreatureModelBinding> bindings;
    NwnModelAssets model_assets;
};

// Resolve received candidates using installed/HAK/catalog precedence; never
// evaluate local appearance rules. Required rigs must exist. Missing body parts
// retain renderer diagnostics/fallback. Admission failure preserves output and
// queues nothing; discarding a job follows NwnModelAssets cancellation semantics.
bool begin_nwn_body_assets(const BrowserSession& session, const ResourceManager& resources,
    const WorkbenchBodyPreviews& input, NwnBodyAssets& output, std::string& error);

} // namespace nw::toolset
