#pragma once

#include "nwn_area_assets.hpp"

#include <nw/render/viewer/preview_scene.hpp>

namespace nw::toolset {

// Converts immutable snapshots matching completed acquisition bindings into
// owned scenes. Validates the active kernel registry/publication before any
// synchronous loader runs. Output is atomic; no native objects, subscription
// changes or applied acknowledgments. Inputs borrow only for this call.
bool build_nwn_area_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    std::span<const server::AreaViewSnapshot> input,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);
// Convert only the 1..16 object indices sealed into a completed object-only
// acquisition. Validates current publication and snapshot before loading.
// Detached outputs are already placed for the existing area visual exchange.
bool build_nwn_area_object_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    const server::AreaViewSnapshot& input, render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);
// Matching member acquisition; indices refer only to inserted display rows.
bool build_nwn_area_member_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    const server::AreaMembershipDelta& input, render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);

// Matching selected visual acquisition; no Area membership transition.
bool build_nwn_visual_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    const server::ObjectVisualSnapshot& input, render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);

} // namespace nw::toolset
