#pragma once

#include "browser_area_presentation.hpp"
#include "workbench_appearance.hpp"

namespace nw::toolset {
struct ObjectWorkbenchViewState;
struct BrowserIntegerEdit;
struct CommandResult;
struct CommandInvocation;
struct CommandContext;
class ToolsetBackend;
class WorkspaceState;

enum class BrowserAppearancesPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One displayed Appearance demand over the shared batch protocol. BrowserViews
// owns transfer state; the workbench owns displayed values. No response copy or
// native/VM/DOM borrow survives publication.
struct BrowserAppearances {
    BrowserAppearancesPhase phase = BrowserAppearancesPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{};
    ObjectHandle object{};
    uint64_t inventory_request = 0;
    server::ViewContext inventory_context{};
    LanguageID language = LanguageID::english;
    std::string tab_id;
    std::vector<WorkbenchAppearanceBinding> bindings;
    std::vector<server::InformationRecordSelection> selections;
    server::ViewContext information_context{}, rules_context{};
    uint64_t manifest_request = 0, manifest_generation = 0, rules_request = 0, rules_generation = 0;
    uint64_t request = 0, started_ms = 0, root_publication = 0, publication = 0;
    bool subscription_released = false; // Keep displayed values while options or a candidate reuse the record slot.
    uint64_t options_request = 0, options_started_ms = 0;
    uint64_t body_request = 0, body_started_ms = 0;
    int32_t requested_body_part = -1;
    uint64_t item_model_request = 0, item_model_started_ms = 0;
    int32_t requested_item_part = -1, requested_item_axis = 0;
    AppearanceEditorField options_field = AppearanceEditorField::appearance;
    int32_t options_after = -1;
    size_t options_bytes = 0;
    AppearanceCatalog options; // Bounded, unpublished pages until enumeration completes.
    std::string diagnostic;
};

bool current_browser_appearance_edits(const BrowserIntegerEdit& edit,
    const BrowserAppearances& demand, const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace);
CommandResult submit_browser_appearance_commands(BrowserAppearances& demand,
    ObjectWorkbenchViewState& widget, WorkspaceState& workspace, ToolsetBackend& backend,
    const CommandInvocation& invocation, CommandContext& context, uint64_t now_ms);

// Explicit section demand, never auto-open. Preflight the matching external root
// and selected viewer owner before replacement. Bindings remain immutable until
// cancellation; caller cancels before UI-package/root replacement.
bool begin_browser_appearances(const BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchAppearanceBinding> bindings,
    uint64_t now_ms, BrowserAppearances& output, std::string& error, uint64_t inventory_request = 0);

// Before drawing: pace one selected batch, publish before applied, retain the
// interest while displayed. Installed frames check identities only. Navigation
// cancels; failed acquisition stays visible and never retries automatically.
BrowserAppearancesPhase advance_browser_appearances(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now_ms, BrowserAppearances& output);

// Clear only this root/widget publication, retaining its external ownership.
// Close only its exact request in the original session; cleanup failure requires
// connection reset. Late acceptance/close draining belongs to BrowserViews.
bool cancel_browser_appearances(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now_ms, BrowserAppearances& output, std::string& error);
} // namespace nw::toolset
