#pragma once

#include "browser_views.hpp"

namespace nw::toolset {

enum class BrowserMetadataPhase { idle,
    discovering,
    loading,
    ready,
    failed };

// One connection singleton; BrowserViews owns every received byte. Entries are
// information/rule manifests, in that order. Zero request means not advertised.
// No object selection, catalogue pages, native resources or runtime borrows.
struct BrowserMetadata {
    BrowserMetadataPhase phase = BrowserMetadataPhase::idle;
    std::filesystem::path session_directory;
    uint64_t world = 0, catalog_generation = 0, discovery_request = 0, progress_ms = 0;
    uint32_t capabilities = 0;
    size_t next = 0;
    std::array<uint64_t, 2> requests{}, generations{};
    std::array<server::ViewTransferKey, 2> installed{};
    std::string diagnostic;
};

// Explicit once-per-connection start after startup resources are finalized.
// Failure preserves output; no requests for unadvertised services or objects.
bool begin_browser_metadata(BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, BrowserMetadata& output, std::string& error);

// Owner-thread, before selected consumers. Install complete manifests before
// applied; readiness requires live acknowledgments. No retry or network wait.
// Caller closes this connection on failure and resets this value when closing
// BrowserViews. Metadata has no separate cancellation/replacement lifetime.
BrowserMetadataPhase advance_browser_metadata(BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, BrowserMetadata& output);

} // namespace nw::toolset
