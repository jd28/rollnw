#pragma once

#include "nwn_item_assets.hpp"

#include <nw/render/viewer/preview_scene.hpp>

namespace nw::toolset {

// Complete published assets -> one external, non-owning scene per received Item.
// Partitions mannequin and ordinary rows into the existing batch assemblers and
// preserves original order and exact Item handles. No native object access.
// Invalid scope, bindings, capacity or failed assembly preserve every output;
// resource-cache acquisitions during staging follow existing renderer lifetime.
bool build_nwn_item_scenes(const BrowserSession& session, const NwnItemAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);

} // namespace nw::toolset
