#pragma once

#include "browser_area_presentation.hpp"
#include "browser_icons.hpp"
#include "inventory_workbench_view.hpp"

namespace nw::toolset {

enum class BrowserInventoryPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One explicitly selected grid. Complete staged batches are owned before applied;
// the live page/manifest protect published values after temporary summaries close.
// Only strings, indices and full server identities persist across advance calls.
struct BrowserInventory {
    BrowserInventoryPhase phase = BrowserInventoryPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{}, object{};
    uint64_t inventory_request = 0;
    server::ViewContext inventory_context;
    WorkbenchInformationBinding binding;
    LanguageID language = LanguageID::english;
    uint8_t page = 0, variant = 0;
    uint64_t manifest_request = 0, manifest_generation = 0;
    uint64_t page_request = 0, summary_request = 0, icon_request = 0;
    uint64_t started_ms = 0, presentation_generation = 0;
    size_t summary_first = 0;
    server::InventoryPageSnapshot pages;
    std::vector<ObjectHandle> items;
    std::vector<NamedInspection> summaries;
    server::ItemIconViewSnapshot icons;
    BrowserIconAssets assets;
    std::string diagnostic;
};

// Preflight preserves the previous demand. Success releases its consumers before
// close, selects the external owner and publishes a read-only loading placeholder.
// Manifest must already be installed; this call never opens a connection/document.
bool begin_browser_inventory(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, const BrowserAreaSelection& selection,
    uint64_t manifest_request, const WorkbenchInformationBinding& binding,
    LanguageID language, uint8_t page, uint8_t variant, std::string_view active_resource,
    uint64_t now_ms, BrowserInventory& output, std::string& error);
// Selected contained Item uses the same batch lifecycle while its placed selection stays fixed.
bool begin_browser_inventory(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, const BrowserObjectTarget& target,
    uint64_t manifest_request, const WorkbenchInformationBinding& binding,
    LanguageID language, uint8_t page, uint8_t variant, std::string_view active_resource,
    uint64_t now_ms, BrowserInventory& output, std::string& error);

// Owner-thread render-safe boundary, before drawing. No network waits or implicit
// retries. Page-button changes are explicit replacement demands. Installed frames
// only validate scope/subscriptions. Registry publication precedes CPU composition;
// widget publication precedes icon applied. Failures clear only our widget revision.
BrowserInventoryPhase advance_browser_inventory(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, std::string_view active_resource,
    uint64_t now_ms, BrowserInventory& output);
// Hidden parent grids use the displayed widget's registered texture cache.
BrowserInventoryPhase advance_browser_inventory(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, std::string_view active_resource,
    uint64_t now_ms, BrowserInventory& output, ItemIconTextureCache& cache);

// Clear consumers before dependent closes; never close a reused request from a
// different session. Queued asset bytes may finish in the session cache. Caller
// must reset the connection if cleanup reports reset_required.
bool cancel_browser_inventory(const BrowserSession& session, BrowserViews& views,
    InventoryWorkbenchViewState& widget, uint64_t now_ms, BrowserInventory& output, std::string& error);

} // namespace nw::toolset
