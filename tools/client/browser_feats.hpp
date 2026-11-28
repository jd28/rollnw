#pragma once

#include "browser_area_presentation.hpp"
#include "browser_catalogues.hpp"
#include "creature_workbench_view.hpp"
#include "workbench_catalogues.hpp"

namespace nw::toolset {

enum class BrowserFeatsPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One selected widget owns complete assignment batches; shared rules stay in
// BrowserViews. No Runtime/native-object/DOM borrows survive an advance call.
struct BrowserFeats {
    BrowserFeatsPhase phase = BrowserFeatsPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{};
    WorkbenchCatalogueBinding binding;
    WorkbenchCatalogueSelection selected;
    BrowserCatalogues catalogues;
    uint64_t manifest_request = 0, manifest_generation = 0;
    uint64_t request = 0, progress_ms = 0, presentation_generation = 0;
    server::PropsetCaptureRequest pending;
    std::vector<server::PropsetBaseline> assignments;
    uint32_t total = 0, acquired = 0;
    bool closing = false;
    std::string query, diagnostic;
};

// Live manifests and captured external Creature selection required. Invalid
// replacement preserves the previous demand. Success selects the owner and
// publishes an owned read-only loading placeholder; no implicit document open.
bool begin_browser_feats(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, const BrowserAreaSelection& selection,
    uint64_t manifest_request, uint64_t rules_request, const WorkbenchCatalogueBinding& binding,
    std::string_view active_resource, uint64_t now_ms, BrowserFeats& output, std::string& error);

// Owner-thread, before drawing. Acquires rules once, then contiguous assignments:
// first page discovers total; subsequent batches request <=16 pages. Complete
// publication precedes final applied. Installed frames only check identity and
// query changes. No network waits, native fallback or automatic retries.
BrowserFeatsPhase advance_browser_feats(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, std::string_view active_resource,
    uint64_t now_ms, BrowserFeats& output);

// Release only this widget revision before closing this session's owned requests.
// Shared catalogue cache/manifest survive. Cleanup failure requires reset.
bool cancel_browser_feats(const BrowserSession& session, BrowserViews& views,
    CreatureWorkbenchViewState& widget, uint64_t now_ms, BrowserFeats& output, std::string& error);

} // namespace nw::toolset
