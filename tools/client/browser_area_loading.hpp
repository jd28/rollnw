#pragma once

#include "browser_area_presentation.hpp"

namespace nw::toolset {

enum class BrowserAreaLoadingPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// One explicit demand for the pinned Area viewport. Owns acquisition staging,
// never the connection, decoded snapshot or installed scene. No native objects.
struct BrowserAreaLoading {
    BrowserAreaLoadingPhase phase = BrowserAreaLoadingPhase::idle;
    uint32_t resource = 0;
    bool toolset = false;
    uint64_t request = 0, started_ms = 0;
    uint64_t world = 0, catalog_generation = 0, service_generation = 0;
    std::filesystem::path session_directory;
    NwnAreaAssets assets;
    std::optional<BrowserAreaSceneReuse> retained_scene;
    std::vector<uint32_t> changed_objects;
    size_t next_object = 0;
    uint64_t visual_publication = 0;
    bool refreshing = false;
    std::string diagnostic;
};

// A detached scene is display-only until its replacement arrives. Both the
// viewport and the suspended inspector must stop displaying it together.
bool retained_browser_area_scene_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaLoading& loading);

// Explicit singleton demand; validates a catalog CAF before discovery/queue
// admission. Cancel an unfinished demand before replacing it. Failure preserves
// output. Discovery alone never opens a document or acquires its authored bytes.
bool begin_browser_area_loading(BrowserSession& session, BrowserViews& views,
    uint32_t resource, bool toolset, uint64_t now_ms, BrowserAreaLoading& output, std::string& error);

// Owner-thread, render-safe boundary. Advances one bounded asset batch;
// no network waits. Ready assets publish before synchronous scene construction,
// then the existing consumer installs before applied. Old consumers remain until
// handoff. Installed/failed states do not retry; diagnostics are owned by loading.
// Loading resync closes staging and reacquires within the original wait lease;
// server rejection/closure never retries. Partially exchanged owners remain in
// the repair set until reconciled against the latest structurally compatible view.
// reset_required means the caller must close/reset the connection.
BrowserAreaLoadingPhase advance_browser_area_loading(BrowserSession& session, BrowserViews& views,
    BrowserAreaLoading& loading, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, uint64_t now_ms);

// Release staging and cancel an unfinished request. Already queued resource
// transfers may finish in the session cache. Installed consumers stay owned by
// BrowserAreaPresentation and close through close_browser_area_presentation.
// A detached retained scene remains ViewerSession-owned; the caller clears its
// viewport on cancellation before releasing resources/session files.
// Never closes a reused request belonging to another session. False needs reset.
bool cancel_browser_area_loading(const BrowserSession& session, BrowserViews& views,
    BrowserAreaLoading& loading, uint64_t now_ms, std::string& error);

} // namespace nw::toolset
