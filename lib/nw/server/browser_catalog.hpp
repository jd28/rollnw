#pragma once

#include "../resources/Container.hpp"
#include "browser_protocol.hpp"

#include <array>

namespace nw::server {

constexpr size_t catalog_read_bytes_limit = 16 * 1024 * 1024;

struct CatalogSource {
    std::filesystem::path path;
    std::filesystem::file_time_type modified{};
    const ContainerKey* key = nullptr;
    std::string derived; // compact area tiles only
};

namespace detail {
// Keep BrowserCatalog aggregate initialization while invalidating prepared borrows
// on its compiler-generated copy/move assignment, including same-address reset.
// This eight-byte guard is not a namespace/content revision. Zero is poisoned;
// exhaustion never wraps back to a token's previously valid lifetime.
struct BrowserCatalogEpoch {
    uint64_t value = 1;
    BrowserCatalogEpoch() = default;
    BrowserCatalogEpoch(const BrowserCatalogEpoch&) noexcept { }
    BrowserCatalogEpoch(BrowserCatalogEpoch&& other) noexcept { other.advance(); }
    BrowserCatalogEpoch& operator=(const BrowserCatalogEpoch&) noexcept
    {
        advance();
        return *this;
    }
    BrowserCatalogEpoch& operator=(BrowserCatalogEpoch&& other) noexcept
    {
        advance();
        other.advance();
        return *this;
    }
    void advance() noexcept
    {
        if (value) { ++value; }
    }
};
} // namespace detail

// Owner-thread catalog with immutable namespace and prepared content metadata
// publication. Container/key borrows outlive it; wire IDs index these tables.
struct BrowserCatalog {
    uint64_t world = 0;
    uint64_t generation = 1;
    Container* container = nullptr;
    std::vector<CatalogResource> resources;
    std::vector<CatalogSource> sources;
    uint64_t content_revision = 1;
    detail::BrowserCatalogEpoch lifetime;
};

// Borrowed complete replacement for an existing synthetic tile resource.
// Preparation copies bytes; callers may release them after preparation returns.
struct CatalogDerivedUpdate {
    uint32_t id = 0;
    std::string_view bytes;
};

// Selected metadata only, prepared before external durable file publication.
// The exact catalog receiver, namespace, table storage and source paths remain
// fixed through prepare/publish/discard; no other writer or move may interleave.
// Transport independently reserves the one outstanding peer revision barrier.
class PreparedCatalogUpdates {
public:
    PreparedCatalogUpdates() = default;
    PreparedCatalogUpdates(const PreparedCatalogUpdates&) = delete;
    PreparedCatalogUpdates& operator=(const PreparedCatalogUpdates&) = delete;
    PreparedCatalogUpdates(PreparedCatalogUpdates&&) noexcept;
    PreparedCatalogUpdates& operator=(PreparedCatalogUpdates&&) noexcept;
    bool ready() const noexcept { return owner_ != nullptr; }
    const BrowserCatalog* receiver() const noexcept { return owner_; }
    bool belongs_to(const BrowserCatalog& catalog) const noexcept;
    const BrowserMessage& patch() const noexcept { return patch_; }
    std::string_view wire() const noexcept { return wire_; }

private:
    friend bool prepare_catalog_updates(const BrowserCatalog&, std::span<const ResourcePatchRow>, PreparedCatalogUpdates&, std::string&, std::span<const CatalogDerivedUpdate>);
    friend bool publish_catalog_updates(BrowserCatalog&, PreparedCatalogUpdates&&, std::string&);
    struct Row {
        CatalogResource before;
        std::filesystem::path path;
        std::filesystem::file_time_type modified{};
        const ContainerKey* key = nullptr;
        size_t derived_bytes = 0;
        std::string replacement;
    };
    const BrowserCatalog* owner_ = nullptr;
    const CatalogResource* resources_ = nullptr;
    const CatalogSource* sources_ = nullptr;
    Container* container_ = nullptr;
    size_t size_ = 0;
    uint64_t epoch_ = 0;
    BrowserMessage patch_;
    std::string wire_;
    std::vector<Row> rows_;
};

// 1..32 unique existing rows; strict UTF-8 names <=512 bytes without ASCII controls/DEL,
// size <=256 MiB. Content changes require path-backed sources or an explicit
// nonempty synthetic tile replacement (<=16 MiB total). Every replacement must
// match one changed row's ID/size; duplicate and unused replacements reject. Label-only rows
// keep their size. All allocation/patch encoding precedes success. Output and
// catalog remain unchanged on failure; no filesystem writes or native reads.
bool prepare_catalog_updates(const BrowserCatalog& catalog, std::span<const ResourcePatchRow> input,
    PreparedCatalogUpdates& output, std::string& error, std::span<const CatalogDerivedUpdate> derived = {});

// If the batch includes external files, call only after proving they durably
// drained. Observes changed files' size/mtime before any metadata store, then
// swaps names/sizes/mtimes and staged synthetic bytes and advances content_revision
// once. Namespace never changes; synthetic-only batches require no filesystem IO.
// Failure preserves catalog/token; post-durable failure requires host fencing.
bool publish_catalog_updates(BrowserCatalog& catalog, PreparedCatalogUpdates&& prepared, std::string& error);

// Rebinds catalog.container and all path-backed CatalogSource::key pointers after
// kernel::resman().refresh_module_resources(), advancing catalog.lifetime.
bool rebind_browser_catalog_container(BrowserCatalog& catalog, std::string& error);

// Atomic catalog topology publication: applies metadata/content patches, appends
// dense new resources (with matching sources), tombstones removed IDs ("deleted"),
// advances content_revision by 1 and lifetime, and encodes one resource_patch wire.
// Failure leaves catalog and wire_out unchanged.
bool publish_catalog_topology(BrowserCatalog& catalog, std::span<const ResourcePatchRow> patches,
    std::span<const CatalogResource> added_meta, std::span<const CatalogSource> added_sources,
    std::span<const uint32_t> removed_ids, std::span<const CatalogDerivedUpdate> derived,
    std::string& wire_out, std::string& error);

// Cold singleton startup; uses the already-loaded module container. No source writes.
bool build_browser_catalog(BrowserCatalog& catalog, uint64_t world, std::string& error);
// Exact catalog sources, <=4 rows / 16 MiB total; atomic output. No ResRef lookup,
// arbitrary paths or synthetic tiles. Cold native loading shares the browser's
// source validation. The immutable catalog/container must remain alive.
bool read_catalog_resources(const BrowserCatalog& catalog, std::span<const uint32_t> ids,
    std::span<std::string> output, std::string& error);
// Requests and replies are batches. Invalid request clears that reply, reports an
// error and never resolves caller-provided paths. Old content revisions return
// correlated retry before offsets/IO; future revisions and unannounced file changes reject.
bool serve_browser_requests(const BrowserCatalog& catalog, std::span<const BrowserMessage> input,
    std::span<BrowserMessage> output, std::string& error);

} // namespace nw::server
