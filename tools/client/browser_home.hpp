#pragma once

#include "browser_details.hpp"
#include "browser_metadata.hpp"
#include "browser_variables.hpp"

namespace nw::toolset {
enum class BrowserHomePhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One active Home inspector. Module identity is server-owned, independent of
// native resource-bootstrap objects and renderer lifetime. All values own storage.
struct BrowserHome {
    BrowserHomePhase phase = BrowserHomePhase::idle;
    BrowserModulePresentation presentation;
    BrowserDetails details;
    BrowserVariables variables;
    uint64_t service_generation = 0, started_ms = 0;
    std::string tab_id, diagnostic;
};

// Owner-thread singleton coordinator over batch record/variable protocols.
// Active read-only Home is explicit demand; no document or native object opens.
// Returns whether UI hydration is needed. Failure does not retry unchanged demand.
bool advance_browser_home(BrowserSession& session, BrowserViews& views, const BrowserMetadata& metadata,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    std::span<const WorkbenchTitleBinding> titles, std::span<const WorkbenchTextBinding> text,
    uint64_t now_ms, BrowserHome& output);

// Release children before the exact Module parent, before resource/session teardown.
// A false result requires resetting the connection; newer publications are preserved.
bool cancel_browser_home(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now_ms, BrowserHome& output, std::string& error);
} // namespace nw::toolset
