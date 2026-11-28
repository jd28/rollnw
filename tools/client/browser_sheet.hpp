#pragma once

#include "browser_area_presentation.hpp"
#include "workbench_information.hpp"

namespace nw::toolset {
class RmlSmallsBridge;

enum class BrowserSheetPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One explicitly selected Sheet, not a native object or a second row store.
// BrowserViews owns receipt; the bridge and area presentation own published rows.
struct BrowserSheet {
    BrowserSheetPhase phase = BrowserSheetPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle scope{};
    LanguageID language = LanguageID::english;
    NamedInspectionSelection information;
    server::ViewContext manifest_context;
    uint64_t manifest_request = 0, manifest_generation = 0;
    uint64_t request = 0, started_ms = 0;
    std::string diagnostic;
};

// Preflight before replacing the previous demand. Apply the captured selection,
// cancel prior dependent inspectors, and display an externally owned empty sheet.
// No network open until advance; single selection uses the existing batch path.
bool begin_browser_sheet(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    RmlSmallsBridge& bridge, const BrowserAreaSelection& selection,
    uint64_t manifest_request, std::span<const WorkbenchInformationBinding> bindings, LanguageID language,
    std::string_view active_resource, uint64_t now_ms, BrowserSheet& output, std::string& error);

// Call before drawing on the owner thread. Wait for capacity, open once, then
// publish the complete matching reply before the existing installer sends applied.
// No network wait or automatic reopen. Installed frames never republish rows.
// Stale scope/selection, timeout or rejection clears UI; reset_required needs a
// connection reset. Native/script/DOM borrows do not survive this call.
BrowserSheetPhase advance_browser_sheet(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    RmlSmallsBridge& bridge, std::string_view active_resource, uint64_t now_ms, BrowserSheet& output);

// Leave the surface / release resources: clear consumers before closing exactly
// this request, never a reused request from another session. Idle is a no-op.
bool cancel_browser_sheet(const BrowserSession& session, BrowserViews& views,
    BrowserAreaPresentation& presentation, RmlSmallsBridge& bridge,
    uint64_t now_ms, BrowserSheet& output, std::string& error);
} // namespace nw::toolset
