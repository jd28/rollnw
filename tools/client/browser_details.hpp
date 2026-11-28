#pragma once

#include "browser_area_presentation.hpp"
#include "browser_module_presentation.hpp"
#include "workbench_choices.hpp"
#include "workbench_text.hpp"
#include "workbench_titles.hpp"

namespace nw::toolset {
struct ObjectWorkbenchViewState;
class WorkspaceState;

enum class BrowserDetailsPhase { idle,
    loading,
    installed,
    suspended,
    failed,
    reset_required };

// One selected text panel shares the root's fences; records are still batches.
struct BrowserSelectedText {
    BrowserDetailsPhase phase = BrowserDetailsPhase::idle;
    std::optional<WorkbenchTextSelection> selected;
    server::InformationRecordSelection selection;
    uint64_t request = 0, started_ms = 0;
};

struct BrowserSelectedChoice {
    BrowserDetailsPhase phase = BrowserDetailsPhase::idle;
    std::optional<WorkbenchChoiceSelection> selected;
    server::InformationRecordSelection selection;
    uint64_t request = 0, started_ms = 0;
};

// One explicit root selection over the existing batch protocols. Workbench owns
// displayed text; BrowserViews owns receipts and queued closes. No native objects.
struct BrowserDetails {
    BrowserDetailsPhase phase = BrowserDetailsPhase::idle;
    BrowserAreaSelection selection; // Root context; Module has no scene/resource.
    ObjectHandle area{};
    ObjectHandle object{};
    uint64_t inventory_request = 0;
    server::ViewContext inventory_context;
    LanguageID language = LanguageID::english;
    std::string tab_id;
    std::vector<WorkbenchTitleBinding> bindings;
    std::vector<WorkbenchTextBinding> text_bindings;
    std::array<server::InformationRecordSelection, 2> selections; // Title, Details.
    uint64_t manifest_request = 0, manifest_generation = 0;
    uint64_t rules_request = 0, rules_generation = 0;
    uint64_t request = 0, started_ms = 0, publication = 0;
    std::string diagnostic;
    BrowserSelectedText text;
    BrowserSelectedChoice choice;
};

// Read-only child demand check over the installed root's existing Area/tab/page
// and metadata fences. No copy, publication, native lookup or network request.
bool browser_details_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    const BrowserDetails& details);

// Preflight before replacement. Caller cancels old child controllers first.
// Select the Area/member or its page Item and publish a read-only placeholder. Explicit
// demand only; acquisition starts on advance. Metadata must already be installed.
bool begin_browser_details(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserObjectTarget& target,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchTitleBinding> bindings,
    std::span<const WorkbenchTextBinding> text_bindings,
    uint64_t now_ms, BrowserDetails& output, std::string& error);

// Before drawing: acquire matching title/Details, publish both before applied,
// then retire their requests. Choice installation can retain one explicitly owned
// sibling record interest. Installed copies depend on Area/metadata/source and
// the retained page for nested Items, not replaced child interests. No retries.
BrowserDetailsPhase advance_browser_details(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, uint64_t now_ms, BrowserDetails& output, std::span<const uint64_t> retained_records = {});

// Home uses the same title/Details/text state machine without a renderer. The
// installed Module parent must be live and match the active read-only Home tab.
bool begin_browser_module_details(const BrowserSession& session, BrowserViews& views,
    const BrowserModulePresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, uint64_t manifest_request, uint64_t rules_request,
    std::span<const WorkbenchTitleBinding> bindings, std::span<const WorkbenchTextBinding> text_bindings,
    uint64_t now_ms, BrowserDetails& output, std::string& error);
BrowserDetailsPhase advance_browser_module_details(BrowserSession& session, BrowserViews& views,
    const BrowserModulePresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, uint64_t now_ms, BrowserDetails& output);

// Release only this publication and this session's exact requests. Call before
// replacing/destroying the workbench. Cleanup failure requires connection reset.
bool cancel_browser_details(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now_ms, BrowserDetails& output, std::string& error);
// Refresh only: close exact child requests and retain a non-editable owned
// display. Mismatched session/tab/language falls back to normal cancellation.
bool suspend_browser_details(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now_ms, BrowserDetails& output, std::string& error);
} // namespace nw::toolset
