#pragma once

#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::server {

struct BrowserMessage;
// Documents already bounded/parsed by detail::read_json; same semantics as the
// wire decoder, without reparsing for mixed browser/workspace control routing.
bool decode_browser_documents(std::span<const nlohmann::json> input, std::span<BrowserMessage> output);

// Exact version match requires coordinated client/server upgrades.
constexpr uint32_t browser_version = 1;
constexpr uint32_t browser_catalog_limit = 100000;
constexpr uint32_t browser_resource_limit = 256 * 1024 * 1024;
constexpr uint32_t browser_page_size = 24;
constexpr uint32_t browser_chunk_size = 24 * 1024;
constexpr uint32_t browser_request_limit = 4;
constexpr uint32_t browser_patch_limit = 32;

// Catalog order preserves module-container visit order: the first non-synthetic
// row for a Resource key wins within the module, as in ResourceRegistry::insert.
// Higher-priority installed containers still take precedence on the client.
struct CatalogResource {
    uint32_t id = 0; // one-based index in the immutable catalog
    uint32_t size = 0;
    uint32_t type = 0;
    std::string path; // logical relative hierarchy, never a server filesystem path
    std::string name;
    std::string format; // json, gff, binary or tiles
    bool startup = false;
};

struct ResourceRequest {
    uint32_t id = 0;
    uint32_t offset = 0;
};

struct ResourceChunk {
    uint32_t id = 0;
    uint32_t offset = 0;
    std::string bytes;
};

// Existing namespace rows only. Paths/types/formats/startup flags are unchanged.
// A label-only update preserves acquired resource bytes and derived consumers.
struct ResourcePatchRow {
    uint32_t id = 0, size = 0;
    std::string name;
    bool content_changed = false;
    bool operator==(const ResourcePatchRow&) const = default;
};

enum class BrowserMessageKind : uint8_t { ready,
    catalog_request,
    catalog,
    resources_request,
    chunks,
    view_capabilities_request,
    view_capabilities,
    area_open,
    area_failed,
    module_open,
    module_failed,
    object_open,
    object_failed,
    resource_patch,
    revision_ack,
    resource_retry };

// Protocol v4: owned cold rows, bounded UTF-8 JSON, binary chunks hex encoded.
// world/generation/request are canonical decimal strings. Catalog IDs are dense;
// request 0 is reserved for readiness. Callers validate correlation and ordering.
// Batch capacity mismatch leaves output unchanged; malformed rows clear output.
struct BrowserMessage {
    BrowserMessageKind kind = BrowserMessageKind::ready;
    uint64_t world = 0;
    uint64_t generation = 0;
    uint64_t request = 0;
    uint32_t offset = 0;
    uint32_t total = 0;
    std::vector<CatalogResource> catalog;
    std::vector<ResourceRequest> resources;
    std::vector<ResourceChunk> chunks;
    // Opt-in projection grants: ViewReadCapability in view_interest.hpp.
    // read_area_views admits native CAF/json through area_open;
    // authored documents stay on the server and do not alter the snapshot layout.
    uint32_t capabilities = 0;
    uint32_t interest_revision = 0; // Supported RNVI revision (u16); 0 makes no claim.
    uint32_t transfer_window = 0;   // Optional negotiated RNWT streaming window (bytes, aligned to 24 KiB).
    uint32_t resource = 0;
    bool toolset = false;
    bool spatial_updates = false;    // area_open: explicit spatial-update opt-in.
    bool tile_updates = false;       // area_open: tile-update opt-in, requires spatial_updates.
    bool membership_updates = false; // area_open: combined membership/tile opt-in, requires tile_updates.
    uint32_t status = 0;             // area/module/object_failed: ViewInterestStatus, 1..5
    uint32_t language = 0;           // module_open: valid LanguageID; no automatic opening.
    // Raw catalog/resource traffic only; native views keep their existing epoch.
    // Patch: previous -> content, exactly +1. ACK: content, request zero.
    // Retry: previous is the original requested revision; content is current.
    uint64_t content_revision = 1;
    uint64_t previous_revision = 0;
    std::vector<ResourcePatchRow> patches;
    std::vector<CatalogResource> added; // resource_patch: dense appended catalog rows.
    std::vector<uint32_t> removed;      // resource_patch: tombstoned existing catalog IDs.
};

bool valid_catalog_path(std::string_view path);
bool valid_resource_patches(std::span<const ResourcePatchRow> rows) noexcept;
bool encode_browser_messages(std::span<const BrowserMessage> input, std::span<std::string> output);
bool decode_browser_messages(std::span<const std::string_view> input, std::span<BrowserMessage> output);

} // namespace nw::server
