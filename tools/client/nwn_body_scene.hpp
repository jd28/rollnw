#pragma once

#include "nwn_body_assets.hpp"

#include <nw/render/viewer/preview_scene.hpp>

namespace nw::toolset {

// Uses acquisition's owned source batch after explicit resource publication.
// Returns external, non-owning scenes atomically; no native object lookup,
// viewer installation or subscription acknowledgment. Caller must still fence
// current selection/metadata before installation and release scenes before cache.
bool build_nwn_body_scenes(const BrowserSession& session, const NwnBodyAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);

} // namespace nw::toolset
