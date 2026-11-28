#pragma once

#include "browser_area_presentation.hpp"

namespace nw::toolset {

// One active Area update. Prepared scenes are never drawn before the complete
// batch handoff; resetting this state cancels staging. Downloads are session-owned.
struct BrowserMembershipAssets {
    uint64_t request = 0, scene_generation = 0, publication = 0, resource_generation = 0;
    server::ViewTransferKey key;
    size_t completed = 0;
    std::optional<NwnAreaAssets> assets;
    std::optional<NwnTileAssets> tiles;
    std::vector<std::unique_ptr<render::viewer::PreviewScene>> scenes;
};

// Render-owner call: one acquisition step or one <=16-object build. True means
// the entire <=128-insertion batch is prepared. False/empty error means pending;
// false/nonempty error requires discarding staging. Never installs or acknowledges.
bool advance_browser_membership_assets(BrowserSession& session, const BrowserViews& views,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    uint64_t now_ms, BrowserMembershipAssets& output, std::string& error);

} // namespace nw::toolset
