#pragma once

#include "browser_area_presentation.hpp"
#include "browser_metadata.hpp"
#include "workbench_titles.hpp"

namespace nw::toolset {
struct ObjectWorkbenchViewState;
class WorkspaceState;

enum class BrowserAreaObjectsPhase { idle,
    loading,
    ready,
    failed,
    reset_required };

// One active Area list. The widget owns rows; this owns their exact scope and a
// temporary <=16-owner title request. No native objects or retained borrows.
struct BrowserAreaObjects {
    BrowserAreaObjectsPhase phase = BrowserAreaObjectsPhase::idle;
    BrowserAreaSelection area;
    LanguageID language = LanguageID::english;
    uint64_t manifest_request = 0, manifest_generation = 0, rules_request = 0, rules_generation = 0;
    uint64_t request = 0, progress_ms = 0, publication = 0;
    size_t completed = 0;
    std::vector<WorkbenchTitleBinding> bindings;
    std::vector<server::InformationRecordSelection> selections;
    std::string resource, diagnostic;
};

// Explicit list visibility drives title demand; hidden lists retain completed
// names but close unfinished interests. Source/language replacement clears them.
// Returns true when owned rows/phase changed. Stable ready/failed frames do no
// requesting. Failures stop retries; failed cleanup requires connection reset.
bool advance_browser_area_objects(BrowserSession& session, BrowserViews& views,
    const BrowserMetadata& metadata, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, std::span<const WorkbenchTitleBinding> bindings,
    bool visible, uint64_t now, BrowserAreaObjects& output);

bool cancel_browser_area_objects(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now, BrowserAreaObjects& output, std::string& error);
} // namespace nw::toolset
