#pragma once

#include "../ui/smalls_object_properties.hpp"
#include "browser_views.hpp"

namespace nw::toolset {

// Owned input for the existing Home title, Details and module HAK presentation.
// Independent of the area viewer; no native objects or resource-service borrows.
struct BrowserModulePresentation {
    uint64_t request = 0, catalog_generation = 0;
    server::ViewContext context;
    std::filesystem::path session_directory;
    LanguageID language = LanguageID::english;
    std::string name;
    ObjectDetailsSnapshot details;
    ProjectModuleSummary summary;
    std::string tlk;
};

// <=2 unique ready/applying/live Module requests; equal output capacity. Owned
// outputs are published atomically. Reuses read-only Details and this world's
// validated startup manifest, without filesystem/native lookup or acknowledgment.
bool build_browser_module_presentations(const BrowserSession& session, const BrowserViews& views,
    std::span<const uint64_t> requests, std::span<BrowserModulePresentation> output, std::string& error);

// Singleton Home consumer over the batch builder. Publish before applied, release
// old presentation before close. False + empty error means drain controls first.
// Preflight failure preserves output; post-handoff failure clears it and requires
// connection reset. Nothing is opened automatically.
bool install_browser_module_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, BrowserModulePresentation& output, uint64_t now_ms, std::string& error);

// Current installed identity, including exact language and cancellation state.
bool browser_module_presentation_current(const BrowserSession& session, const BrowserViews& views,
    const BrowserModulePresentation& output);

// Call before using presentation and before session teardown. Returns whether it
// cleared invalid data. Owned strings do not depend on local resource generations.
bool reconcile_browser_module_presentation(const BrowserSession& session, const BrowserViews& views,
    BrowserModulePresentation& output);
// Release output and close both installed/pending module interests only. Valid
// after disconnect resets BrowserViews; on control failure close/reset connection.
bool close_browser_module_presentation(BrowserViews& views, BrowserModulePresentation& output,
    uint64_t now_ms, std::string& error);

} // namespace nw::toolset
