#pragma once

#include "browser_details.hpp"
#include "nwn_item_scene.hpp"

namespace nw::toolset {

enum class BrowserItemPreviewsPhase { idle,
    loading,
    installed,
    suspended,
    failed,
    reset_required };

// One selected Item viewport over the shared batch protocol. Owns received
// staging; BrowserViews retains the interest and the separate viewer owns the
// installed scene. Cancel before Details/inventory/cache/device replacement.
struct BrowserItemPreviews {
    BrowserItemPreviewsPhase phase = BrowserItemPreviewsPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{}, item{};
    uint64_t root_publication = 0, inventory_request = 0;
    std::vector<PreviewRecordBinding> bindings;
    std::vector<server::InformationRecordSelection> selections;
    server::ViewContext information_context{}, rules_context{};
    uint64_t manifest_request = 0, manifest_generation = 0, rules_request = 0, rules_generation = 0;
    uint64_t request = 0, started_ms = 0, viewport_generation = 0, installed_scene = 0;
    int32_t variant = -1, displayed_variant = 0;
    bool mannequin = false, renderable = false;
    uint64_t installed_resource_generation = 0;
    bool reuse_visuals = false;
    std::vector<server::InformationRecordValues> records, pending_records;
    NwnItemAssets assets;
    std::string diagnostic;
};

// Preflight the current installed Details root before replacing the old demand.
// Variant is an opaque profile argument. No native object access or auto-open.
bool begin_browser_item_previews(const BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& area_viewer, const BrowserAreaPresentation& presentation,
    const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserDetails& root,
    std::span<const PreviewRecordBinding> bindings, int32_t variant,
    render::viewer::ViewerSession& item_viewer, uint64_t now_ms,
    BrowserItemPreviews& output, std::string& error);

// Before drawing: one paced acquisition step; published resources -> scene ->
// applied. Installed frames only revalidate fences. No automatic failure retry.
BrowserItemPreviewsPhase advance_browser_item_previews(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& area_viewer, const BrowserAreaPresentation& presentation,
    const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserDetails& root,
    render::viewer::ViewerSession& item_viewer, uint64_t now_ms, BrowserItemPreviews& output);

// Clears only the exact installed scene, closes only the original session's
// request. Successor scenes/requests survive; failed cleanup requires reset.
// Refresh may retain the same-session scene as a suspended demand, with no live
// request. Begin adopts it only for the same owner; ordinary cancel releases it.
bool cancel_browser_item_previews(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& item_viewer, uint64_t now_ms,
    BrowserItemPreviews& output, std::string& error, bool retain_scene = false);

} // namespace nw::toolset
