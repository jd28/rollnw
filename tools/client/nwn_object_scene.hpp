#pragma once

#include "nwn_object_assets.hpp"

#include <nw/render/viewer/preview_scene.hpp>

namespace nw::toolset {

// Published full Creature and static Door/Placeable/Waypoint visuals -> owned
// external scenes in input order. Missing components and types requiring other
// preview data reject before construction (Items use the mannequin-aware path).
// No native object lookup or ownership. Invalid source, binding, capacity or
// failed assembly preserves every output; staged renderer cache work may remain.
bool build_nwn_object_scenes(const BrowserSession& session, const NwnObjectAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);

// One retained gallery scope owns a batch of <=16 children. Acquire/publish
// input.previews through the ordinary object asset path before this transform;
// empty/unprepared galleries use an empty asset job and perform no model work.
// Source context and ordered child identities must match the acquisition.
// Failure preserves output; children are assembled and consumed only in staging.
bool build_nwn_gallery_scene(const BrowserSession& session, const WorkbenchGalleryPreviews& input,
    const NwnObjectAssets& assets, render::viewer::PreviewRenderResources& resources,
    std::unique_ptr<render::viewer::PreviewScene>& output, std::string& error);

// Published received helpers -> native-equivalent standalone scenes with external
// identity. Missing components/models keep their existing fallback presentation.
// Same generation, capacity, ownership and atomic-output rules as above.
bool build_nwn_helper_scenes(const BrowserSession& session, const NwnHelperAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error);

} // namespace nw::toolset
