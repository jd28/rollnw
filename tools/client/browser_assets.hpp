#pragma once

#include "browser_session.hpp"

#include <nw/resources/assets.hpp>

namespace nw {
struct ResourceManager;
}

namespace nw::toolset {

constexpr size_t browser_asset_batch_limit = 128;

// Owned acquisition plan. Catalog IDs are indices, not filesystem paths or live
// object identities. Never retains a Resource/Resref, service or container borrow.
struct BrowserAssets {
    uint64_t world = 0, catalog_generation = 0, service_generation = 0;
    uint64_t resource_generation = 0;
    std::filesystem::path session_directory;
    std::vector<uint32_t> resources;
    uint64_t module_bytes = 0;
};

// Immutable catalog lookup for one service/registry/session generation. Owns its
// names; catalog IDs are first-wins for duplicate resource keys.
struct BrowserAssetIndex {
    struct Entry {
        std::string name;
        ResourceType::type type = ResourceType::invalid;
        uint32_t catalog = 0;
    };
    BrowserAssets scope;
    std::vector<Entry> entries;
};

struct BrowserAssetLocation {
    uint32_t catalog = 0; // Zero means installed, when available is true.
    bool available = false;
};

bool index_browser_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex& output, std::string& error);
bool validate_browser_asset_index(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::string& error);

// Parallel batches <=128. Missing keys are normal lookup results. Reads require
// every key present and complete; false + empty error means pending. Output is
// unchanged on pending/error. Module bytes are read from complete cache files,
// without publishing the registry; installed winners use the existing manager.
// Read batches accept <=256 MiB (local sizes are known only after demand).
bool locate_browser_assets(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const Resource> keys,
    std::span<BrowserAssetLocation> output, std::string& error);
bool read_browser_assets(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const Resource> keys,
    std::span<ResourceData> output, std::string& error);

// Exact required keys, <=128 rows / <=256 MiB of unique module bytes per batch.
// Input ResRefs borrow the active Strings service for this call. Duplicate keys
// coalesce; installed winners require no download. Missing/invalid/stale inputs
// reject before queue admission and preserve output. One key uses the same path.
// ResourceManager is borrowed only during calls and must represent this session.
bool queue_browser_assets(BrowserSession& session, const ResourceManager& resources,
    std::span<const Resource> keys, BrowserAssets& output, std::string& error);
bool queue_browser_assets(BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const Resource> keys, BrowserAssets& output, std::string& error);

// Pure readiness query: false + empty error means pending. Does not publish files
// to the resource registry or acknowledge scene installation. Stale/failed scope
// reports an error; the caller can discard this plan while retaining old views.
bool browser_assets_downloaded(const BrowserSession& session, const BrowserAssets& assets, std::string& error);

// Call only at a consumer-safe boundary (see publish_browser_resources). Pending
// or stale plans reject. Successful publication stamps the registry generation;
// a later generation change requires new admission before a synchronous loader.
bool publish_browser_assets(BrowserSession& session, ResourceManager& resources,
    BrowserAssets& assets, std::string& error);

} // namespace nw::toolset
