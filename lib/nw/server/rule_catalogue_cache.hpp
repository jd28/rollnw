#pragma once

#include "view_transfer.hpp"

#include <array>

namespace nw::server {

constexpr size_t rule_catalogue_cache_bytes_limit = 16 * 1024 * 1024;

// One connection's immutable shared records. Empty page slots are indexed from
// manifest totals; only acquired pages own values. No objects, VM or disk cache.
// Manifest access borrows until replacement/reset/destruction; page reads own data.
class RuleCatalogueCache {
public:
    const RuleCatalogueManifestView& manifest() const noexcept { return manifest_; }
    size_t retained_bytes() const noexcept { return retained_bytes_; }
    bool complete(uint32_t catalogue) const noexcept;
    // Bounds-checked direct page presence; unknown IDs/indices return false.
    bool contains(uint32_t catalogue, uint32_t page) const noexcept;

private:
    friend bool install_rule_catalogue_manifests(std::span<const ViewTransferKey>, std::span<const ViewSnapshot>, std::span<RuleCatalogueCache>, std::string&);
    friend bool install_rule_catalogue_pages(const ViewTransferKey&, std::span<const RuleCatalogueRequest>, const ViewSnapshot&, RuleCatalogueCache&, std::string&);
    friend bool read_cached_rule_catalogue_pages(const RuleCatalogueCache&, std::span<const RuleCatalogueRequest>, std::span<smalls::RecordPage>, std::string&);
    RuleCatalogueManifestView manifest_;
    ViewTransferKey last_key_;
    std::array<RuleCatalogueRequest, rule_catalogues_limit> last_requests_{};
    uint32_t last_count_ = 0;
    std::vector<uint32_t> first_pages_, acquired_;
    std::vector<uint8_t> present_;
    std::vector<RuleCataloguePageValues> pages_;
    size_t retained_bytes_ = 0;
};

// <=16 independent connections; atomic publication, <=16 MiB new staging.
// Expected keys come from admitted requests, snapshots from completed transfer.
// Same-generation metadata is immutable; a newer subscription preserves cached
// values. A newer generation clears them. New worlds require explicit reset.
bool install_rule_catalogue_manifests(std::span<const ViewTransferKey> expected,
    std::span<const ViewSnapshot> received, std::span<RuleCatalogueCache> output, std::string& error);

// Batch of <=16 exact pending pages for one connection response. Match the live
// manifest subscription/generation and monotonic transfer key. Exact repeats are
// harmless; changed existing pages or repeated keys across acquired pages reject.
// <=1 MiB new page staging, <=16 MiB retained cache. All validation/allocation
// precedes noexcept moves into empty slots; failure preserves every cached value.
bool install_rule_catalogue_pages(const ViewTransferKey& expected, std::span<const RuleCatalogueRequest> requests,
    const ViewSnapshot& received, RuleCatalogueCache& output, std::string& error);

// <=16 pages, <=1 MiB owned output, atomic. Missing/stale/duplicate requests fail;
// never synthesize an empty/default page. Columns/offsets derive from the manifest.
bool read_cached_rule_catalogue_pages(const RuleCatalogueCache& input, std::span<const RuleCatalogueRequest> requests,
    std::span<smalls::RecordPage> output, std::string& error);

// Release consumers before resetting on disconnect/restart.
void reset_rule_catalogue_caches(std::span<RuleCatalogueCache> states);

} // namespace nw::server
