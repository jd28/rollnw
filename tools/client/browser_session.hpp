#pragma once

#include "project.hpp"

#include <nw/objects/ObjectHandle.hpp>
#include <nw/server/browser_protocol.hpp>
#include <nw/server/dependency_protocol.hpp>

#include <deque>
#include <filesystem>
#include <optional>

namespace nw {
struct ResourceManager;
}

namespace nw::toolset {

enum class BrowserPhase : uint8_t { disconnected,
    connecting,
    dependencies,
    catalog,
    assets,
    finalize,
    ready,
    failed };

// One client workspace owns its session directory. The application must release
// all document/render/resource consumers before close_browser_session removes it.
struct BrowserSession {
    BrowserPhase phase = BrowserPhase::disconnected;
    std::string diagnostic;
    bool changed = false;
    std::filesystem::path directory;
    std::filesystem::path resources_path;
    server::ModuleDependencyMessage dependencies;
    uint64_t generation = 0;
    uint64_t content_revision = 1;
    uint64_t sequence = 0;
    uint32_t total = 0;
    std::vector<server::CatalogResource> catalog;
    std::vector<uint32_t> received;
    std::vector<uint8_t> complete;
    std::vector<uint8_t> published; // Complete files included in the module registry.
    std::vector<uint8_t> references_checked;
    std::vector<std::vector<uint32_t>> references;
    std::deque<uint32_t> queued;
    std::optional<server::BrowserMessage> pending;
    // One exact retired request, not a request-ID range. Replies may arrive
    // behind the patch; unrelated or repeated replies remain protocol errors.
    std::optional<server::BrowserMessage> retired;
    std::optional<server::BrowserMessage> revision_update;
    std::vector<uint32_t> invalidation_resources; // <=32 published files awaiting consumer release.
    bool revision_ack_pending = false;
    bool defer_tiles = false;
    std::string open_path;
    std::vector<uint32_t> completed_maps;
};

std::filesystem::path client_cache_root();
bool start_browser_session(BrowserSession& session, const std::filesystem::path& root, std::string& error);
void close_browser_session(BrowserSession& session);
void fail_browser_session(BrowserSession& session, std::string diagnostic);
bool validate_browser_dependencies(const server::ModuleDependencyMessage& message, std::string& error);
bool accept_browser_messages(BrowserSession& session, std::span<const server::BrowserMessage> messages);
// Explicit application barrier: release every consumer of these published IDs
// before calling with their complete distinct set. Until then metadata/files
// remain unchanged and no revision ACK or resource request is emitted. Failure
// to match the set leaves the staged update intact; cache IO failure fails session.
bool complete_browser_invalidations(BrowserSession& session, std::span<const uint32_t> released, std::string& error);
bool request_browser_resources(BrowserSession& session, std::span<const uint32_t> ids);
std::optional<server::BrowserMessage> next_browser_request(BrowserSession& session);
// Complete selected resources and their item-reference closure before synchronous
// loaders run. False with empty error means pending; malformed/cyclic/missing
// references report an error. Published files are parsed at most once per session.
bool prepare_browser_resources(BrowserSession& session, std::span<const uint32_t> ids, std::string& error);
bool mount_browser_resources(BrowserSession& session, ObjectHandle& module, std::string& error);
// Explicit cold publication. The caller must release/rebuild consumers that
// retain resource-generation-dependent GPU/CPU data before refreshing. Download
// completion alone never calls this. No-op when every complete file is published.
bool publish_browser_resources(BrowserSession& session, ResourceManager& resources, std::string& error);
ProjectTreeResult browser_project_tree(const BrowserSession& session, std::string_view query);

} // namespace nw::toolset
