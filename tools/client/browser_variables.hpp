#pragma once

#include "browser_views.hpp"
#include "object_edits.hpp"

namespace nw::toolset {
struct ObjectWorkbenchViewState;
class WorkspaceState;

// Sixteen worst-case names/string values fit the existing 1 MiB batch limit.
// The complete selected table has the same working budget as selected lists.
constexpr uint32_t browser_variable_page_rows = 16;
constexpr size_t browser_variable_bytes_limit = 16 * 1024 * 1024;

enum class BrowserVariablesPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One displayed table. Only incomplete rows are staged here; the widget owns
// the complete publication. Parent membership is captured once at a live,
// immutable context. No native/VM/DOM references survive an owner-thread call.
struct BrowserVariables {
    BrowserVariablesPhase phase = BrowserVariablesPhase::idle;
    server::ViewTransferKey parent;
    ObjectHandle scope{}, owner{};
    ScalarVariableSelection pending;
    uint32_t resource = 0, total = 0;
    uint64_t parent_request = 0, catalog_generation = 0, service_generation = 0;
    uint64_t inventory_request = 0;
    server::ViewContext inventory_context;
    uint64_t request = 0, progress_ms = 0, root_publication = 0, publication = 0;
    std::filesystem::path session_directory;
    std::string tab_id, resource_path;
    std::vector<ObjectVariableSnapshotRow> rows;
    size_t bytes = 0;
    bool closing = false;
    std::string diagnostic;
};

// Explicit Variables section demand under a live Home Module, catalog Area,
// or installed inventory page containing the displayed Item.
// Validate owner membership and root identity before replacing prior demand.
// Publishes a read-only placeholder; no network request until advance.
bool begin_browser_variables(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t parent_request, uint64_t now_ms, BrowserVariables& output, std::string& error);

// Pace count-one batches at one parent sequence. Stage before intermediate
// applied; publish the complete table before final applied and retain that
// interest for invalidation. No prefix exposure, truncation or automatic retry.
BrowserVariablesPhase advance_browser_variables(BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now_ms, BrowserVariables& output);

// Release staging and only this root/widget publication, then close the exact
// request in its original session. Failed cleanup requires connection reset.
bool cancel_browser_variables(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now_ms, BrowserVariables& output, std::string& error);
} // namespace nw::toolset
