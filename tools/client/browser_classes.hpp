#pragma once

#include "browser_area_presentation.hpp"
#include "workbench_information.hpp"

namespace nw::toolset {
struct ObjectWorkbenchViewState;
class WorkspaceState;

enum class BrowserClassesPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One displayed section over typed record batches. BrowserViews owns receipt;
// the widget owns numeric rows and text. No retained native/VM borrows.
struct BrowserClasses {
    BrowserClassesPhase phase = BrowserClassesPhase::idle;
    BrowserAreaSelection selection;
    ObjectHandle area{};
    LanguageID language = LanguageID::invalid;
    server::InformationRecordSelection record;
    server::ViewContext manifest_context{}, rules_context{};
    std::string tab_id;
    uint64_t manifest_request = 0, manifest_generation = 0, rules_request = 0, rules_generation = 0;
    uint64_t request = 0, started_ms = 0, root_publication = 0, publication = 0;
    std::string diagnostic;
};

// Complete typed class records -> owned widget rows, one output per selection.
// Validate against the exact request and received schema before publication.
// No native object/rule lookup; failure preserves every output.
bool build_received_class_presentations(const server::PropsetManifest& manifest,
    const server::ViewInterestMessage& request, const server::InformationRecordsView& input,
    std::span<CreatureClassPresentationSnapshot> output, std::string& error);

// Explicit section demand. Preflight the selected external root and installed UI
// declaration before replacement; publish loading text without a network open.
bool begin_browser_classes(const BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchInformationBinding> bindings,
    uint64_t now_ms, BrowserClasses& output, std::string& error);

// Before drawing: open once, publish complete matching values before applied,
// retain the interest for invalidation. No automatic retry or native fallback.
// Caller cancels before replacing bindings or releasing UI/resource consumers.
BrowserClassesPhase advance_browser_classes(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t now_ms, BrowserClasses& output);

// Clear only this root/widget publication and close its exact original-session
// request. Cleanup failure requires a connection reset.
bool cancel_browser_classes(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now_ms, BrowserClasses& output, std::string& error);
} // namespace nw::toolset
