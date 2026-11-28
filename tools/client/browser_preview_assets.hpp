#pragma once

#include "browser_area_presentation.hpp"
#include "browser_preview.hpp"

namespace nw::toolset {
struct BrowserPreviewAssets {
    server::ViewTransferKey key;
    uint64_t scene_generation = 0, publication = 0, resource_generation = 0;
    bool ready = false, installed = false;
    std::optional<NwnAreaAssets> assets;
    std::vector<std::unique_ptr<render::viewer::PreviewScene>> scenes;
    std::vector<ObjectHandle> objects;
};
// Singleton active viewport lifecycle. One acquisition step or <=4 scene build
// per advance. False with empty error means pending; an error requires discarding
// uninstalled staging. No viewport changes until explicit installation.
bool advance_browser_preview_assets(BrowserSession&, const BrowserViews&, const BrowserPreview&,
    render::viewer::ViewerSession&, const BrowserAreaPresentation&, uint64_t now_ms,
    BrowserPreviewAssets&, std::string& error);
bool install_browser_preview_ghost(const BrowserSession&, const BrowserViews&, const BrowserPreview&,
    render::viewer::ViewerSession&, const BrowserAreaPresentation&, uint64_t now_ms,
    BrowserPreviewAssets&, std::string& error);
// Absolute source-order poses for every installed ghost (1..4). Preflights the
// whole batch, then changes render rows only. No placement policy or authority.
bool move_browser_preview_ghosts(const BrowserSession&, const BrowserViews&, const BrowserPreview&,
    render::viewer::ViewerSession&, const BrowserAreaPresentation&, uint64_t now_ms,
    const BrowserPreviewAssets&, std::span<const ObjectSpatialState>, std::string& error);
// Remove before applying other visual publications. A stale same-scene token
// rejects; a replaced/closed scene retires the token without touching its successor.
bool remove_browser_preview_ghost(render::viewer::ViewerSession&, BrowserPreviewAssets&, std::string& error);
} // namespace nw::toolset
