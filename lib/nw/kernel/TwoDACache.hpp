#pragma once

#include "../formats/StaticTwoDA.hpp"
#include "../resources/assets.hpp"
#include "../util/content_receipt.hpp"
#include "Kernel.hpp"

#include <absl/container/flat_hash_map.h>

#include <memory>
#include <string>
#include <vector>

namespace nw::kernel {

inline constexpr size_t twoda_sources_limit = 4096;
inline constexpr size_t twoda_sources_bytes_limit = 1024 * 1024;

struct TwoDASourceDescription {
    std::string resource; // Owned logical name; no interned-string lifetime.
    ContentReceipt source;
    bool valid = false; // Invalid + zero bytes means missing/empty input.
    bool operator==(const TwoDASourceDescription&) const = default;
};

struct TwoDACache : public Service {
    const static std::type_index type_index;

    TwoDACache(MemoryResource* memory);
    TwoDACache(const TwoDACache&) = delete;
    TwoDACache(TwoDACache&&) = default;
    TwoDACache& operator=(const TwoDACache&) = delete;
    TwoDACache& operator=(TwoDACache&&) = default;

    /// Clears the cache
    void clear();

    /// Gets a cached TwoDA
    const StaticTwoDA* get(StringView tda);

    /// Gets a cached TwoDA
    const StaticTwoDA* get(const nw::Resource& tda);

    // Owner-thread observation of already demanded inputs, including failed loads.
    // No demand or parsing. <=4096 selections, names 1..256 bytes without NUL,
    // <=1 MiB logical owned payload. Canonical name order; atomic failure.
    // Rejects conflicting retries, stale generations and cleared/incomplete caches.
    // Does not prove current derived values, native interpretation or compatibility.
    bool describe_sources(std::span<const Resource> input,
        std::vector<TwoDASourceDescription>& output, std::string& error) const;

    nlohmann::json stats() const override;

private:
    absl::flat_hash_map<Resource, std::unique_ptr<StaticTwoDA>> cached_2das_;
    // Cold history stays out of repeated successful lookups.
    struct SourceRecord {
        ContentReceipt source;
        uint64_t resource_generation = 0;
        bool valid = false, conflicted = false;
    };
    absl::flat_hash_map<Resource, SourceRecord> sources_;
    enum class SourceState { available,
        cleared,
        limit_exceeded,
        load_failed };
    SourceState source_state_ = SourceState::available;
    Resource failed_source_; // First overflow/throwing load for diagnostics.
};

inline TwoDACache& twodas()
{
    auto res = services().get_mut<TwoDACache>();
    if (!res) {
        throw std::runtime_error("kernel: unable to twoda cache service");
    }
    return *res;
}

} // namespace nw::kernel
