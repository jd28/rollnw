#pragma once

#include "../i18n/Language.hpp"
#include "../smalls/propset_views.hpp"
#include "../smalls/record_snapshot.hpp"

namespace nw::server {

constexpr size_t rule_catalogues_limit = smalls::record_snapshot_batch_limit;
constexpr size_t rule_catalogues_bytes_limit = 16 * 1024 * 1024;

struct RuleCatalogueExport {
    std::string_view name;
    uint32_t source = 0;
    std::span<const uint32_t> fields; // First selected field is the unique integer record key.
    smalls::PropsetClient clients = smalls::PropsetClient::shared;
    LanguageID language = LanguageID::invalid; // Language-independent; otherwise exact locale.
};

struct RuleCatalogue {
    std::string name, schema;
    smalls::PropsetClient clients = smalls::PropsetClient::shared;
    LanguageID language = LanguageID::invalid;
    uint32_t total = 0;
    std::vector<smalls::RecordColumn> columns; // Metadata only: all offsets are zero.
    bool operator==(const RuleCatalogue&) const = default;
};

struct RuleCatalogueRequest {
    uint64_t world = 0, generation = 0;
    uint32_t catalogue = 0, page = 0; // Sorted catalogue position + 1; zero-based 128-row page.
    bool operator==(const RuleCatalogueRequest&) const = default;
};

// One immutable server generation of shared profile records, independent of
// objects and Runtime lifetime. Names/types are profile data, never native policy.
// Metadata accessors borrow until replacement/reset/destruction. IDs are scoped
// by world/generation; record keys retain their signed profile-defined values.
class RuleCatalogues {
public:
    uint64_t world() const noexcept { return world_; }
    uint64_t generation() const noexcept { return generation_; }
    std::span<const RuleCatalogue> catalogues() const noexcept { return catalogues_; }
    size_t retained_bytes() const noexcept { return retained_bytes_; }

private:
    friend bool freeze_rule_catalogues(smalls::Runtime&, uint64_t, uint64_t, std::span<const smalls::Value>, std::span<const RuleCatalogueExport>, RuleCatalogues&, std::string&);
    friend bool read_rule_catalogue_pages(const RuleCatalogues&, smalls::PropsetClient, std::span<const uint32_t>, std::span<const RuleCatalogueRequest>, std::span<smalls::RecordPage>, std::string&);
    uint64_t world_ = 0, generation_ = 0;
    std::vector<RuleCatalogue> catalogues_;
    std::vector<uint32_t> first_pages_;
    std::vector<smalls::RecordPage> pages_;
    size_t retained_bytes_ = 0;
};

// Trusted owner-thread export batch. <=16 sources/exports, sorted (name,language)
// determines IDs; duplicate pairs reject. Existing record copier limits apply.
// Each key is a unique scalar int/newtype; sparse/negative keys remain unchanged.
// Freeze all rows into canonical pages; empty sources have one empty page.
// <=16 MiB retained capacity, no borrowed VM data. Capture/key-validation scratch
// is bounded separately (<=1 MiB page and <=256 KiB keys). Previous state survives
// any failure. Replacements require the same world and strictly newer generation;
// new worlds require explicit reset. Empty exports publish an empty generation.
// True singleton output: one common server generation, many catalogue inputs.
bool freeze_rule_catalogues(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const smalls::Value> sources, std::span<const RuleCatalogueExport> exports,
    RuleCatalogues& output, std::string& error);

// Selected-profile startup adapter; roots all provider results only until the
// ordinary freeze completes. Missing hook publishes an empty generation. No
// network-selected function names, native profile names or game feature list.
bool freeze_profile_rule_catalogues(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    RuleCatalogues& output, std::string& error);

// <=16 requests, <=1 MiB aggregate owned output. Host supplies exact admitted
// catalogue IDs and one game/toolset audience; declaration alone is not a grant.
// Validate the whole batch before copying. Unknown/repeated grants/requests,
// stale identities, denied audiences and out-of-range pages reject atomically.
// No profile execution, VM access or object lookup. Output follows request order.
bool read_rule_catalogue_pages(const RuleCatalogues& input, smalls::PropsetClient client,
    std::span<const uint32_t> admitted, std::span<const RuleCatalogueRequest> requests,
    std::span<smalls::RecordPage> output, std::string& error);

// Owner-thread lifecycle release, after dependent consumers are released.
void reset_rule_catalogues(std::span<RuleCatalogues> states);

} // namespace nw::server
