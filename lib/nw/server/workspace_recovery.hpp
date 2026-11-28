#pragma once

#include <filesystem>
#include <string>

namespace nw::server {

class WorkspaceStore;
struct CatalogViews;
struct BrowserCatalog;

// Cold owner-thread startup only, before peers/transport. An existing recovery
// store, immutable directory catalog and current profile assignment bindings are
// required. Missing/clean stores are no-ops. Load only dirty native CAF sources
// (<=16 documents, <=64 MiB resident source bytes, <=100000 graph nodes), bind
// existing UUIDs and replay retained records sequentially. Preserve original JSON
// fields while overlaying selected current native values, then checkpoint/drain
// the complete head before releasing roots and refreshing the module catalog.
// Services/configuration/resources remain fixed through replay/publication.
// Failure leaves readiness unavailable and requires discarding the entire host;
// never retry a partially replayed world. Accepted data remains in the journal
// or the completed checkpoint.
bool recover_workspace_operations(WorkspaceStore& store, const std::filesystem::path& project,
    CatalogViews& views, BrowserCatalog& catalog, std::string& error);

} // namespace nw::server
