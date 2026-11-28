#pragma once

#include "browser_views.hpp"

namespace nw::toolset {

enum class BrowserCataloguesPhase { idle,
    loading,
    ready,
    failed,
    reset_required };

// One connection demand over selected catalogues. Values belong to BrowserViews;
// only IDs and traversal/session identity persist here. No native objects or VM.
struct BrowserCatalogues {
    BrowserCataloguesPhase phase = BrowserCataloguesPhase::idle;
    std::filesystem::path session_directory;
    uint64_t catalog_generation = 0, manifest_request = 0, rules_generation = 0;
    server::ViewContext context;
    std::vector<uint32_t> catalogues;
    size_t next_catalogue = 0;
    uint32_t next_page = 0;
    uint64_t page_request = 0, progress_ms = 0;
    std::string diagnostic;
};

// 1..16 unique IDs in a live manifest, toolset audience. Invalid demand preserves
// the prior controller and views. Success cancels only the prior page interest;
// acquired records and the shared manifest remain available. No automatic opens.
bool begin_browser_catalogues(const BrowserSession& session, BrowserViews& views,
    uint64_t manifest_request, std::span<const uint32_t> catalogues, uint64_t now_ms,
    BrowserCatalogues& output, std::string& error);

// Owner-thread, before drawing. Traverses each selected page once; skips cached
// pages and reuses the existing batch transfer/install/close lifecycle. A page
// can fill the aggregate reply budget, so each request currently selects one.
// No network wait, implicit retry, record copies or partial-ready catalogue.
BrowserCataloguesPhase advance_browser_catalogues(BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, BrowserCatalogues& output);

// Complete-only borrow, valid until the next view/controller mutation. A stale
// session/manifest or incomplete demand returns nullptr, including before advance.
const server::RuleCatalogueCache* browser_catalogues(const BrowserSession& session,
    const BrowserViews& views, const BrowserCatalogues& demand);

// Owned selected propset batch (<=16 owners/128 field pages), preserving output
// on failure. Requires complete demanded catalogues and matching nonzero rules
// generations. Receipt may be ready/applying/live with live parents; caller
// publishes before applied. No key interpretation, local rules or cache copy.
bool build_browser_catalogue_propsets(const BrowserSession& session, const BrowserViews& views,
    const BrowserCatalogues& demand, uint64_t request, server::PropsetBaseline& output, std::string& error);

// Cancel only this session's page request. Cache and manifest survive; failure
// to close requires a connection reset. Consumers must end borrows first.
bool cancel_browser_catalogues(const BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, BrowserCatalogues& output, std::string& error);

} // namespace nw::toolset
