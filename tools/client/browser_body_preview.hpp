#pragma once

#include "browser_area_presentation.hpp"
#include "nwn_body_scene.hpp"

namespace nw::toolset {

enum class BrowserBodyPreviewsPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One viewport's explicit selected-body demand over the shared batch protocol.
// Owns staging and displaced visuals; BrowserViews owns the retained interest.
// Cancel before leaving Appearance or replacing resource services/session cache.
struct BrowserBodyPreviews {
    BrowserBodyPreviewsPhase phase = BrowserBodyPreviewsPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{};
    AreaObjectTransformInput placement;
    std::vector<BodyPreviewBinding> bindings;
    std::vector<server::InformationRecordSelection> selections;
    server::ViewContext information_context{}, rules_context{};
    uint64_t manifest_request = 0, manifest_generation = 0, rules_request = 0, rules_generation = 0;
    uint64_t request = 0, started_ms = 0, publication = 0;
    NwnBodyAssets assets;
    std::array<std::unique_ptr<render::viewer::PreviewScene>, 1> displaced;
    std::string diagnostic;
};

// Preflight before cancelling the prior demand. One selected Creature in the
// current external Area; no implicit metadata opens or native object access.
bool begin_browser_body_previews(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, uint64_t manifest_request, uint64_t rules_request,
    std::span<const BodyPreviewBinding> bindings, uint64_t now_ms,
    BrowserBodyPreviews& output, std::string& error);

// Render-owner boundary, before drawing. One paced acquisition step per call;
// publish resources before building, exchange before applied. No network waits.
// Failed demands retain diagnostics and never retry automatically.
BrowserBodyPreviewsPhase advance_browser_body_previews(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, uint64_t now_ms, BrowserBodyPreviews& output);

// Restore only our exact scene/publication; discard backups after replacement.
// Close only our request in its original session. A failed cleanup needs reset.
// Already queued resource downloads may finish; they are session-owned.
bool cancel_browser_body_previews(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, uint64_t now_ms,
    BrowserBodyPreviews& output, std::string& error);

} // namespace nw::toolset
