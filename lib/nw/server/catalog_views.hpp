#pragma once

#include "browser_catalog.hpp"
#include "catalog_blueprints.hpp"
#include "view_subscriptions.hpp"

namespace nw::server {

constexpr size_t catalog_area_bytes_limit = 64 * 1024 * 1024;
constexpr size_t catalog_area_json_events_limit = 1024 * 1024;
constexpr int catalog_area_json_depth_limit = 256;
constexpr size_t catalog_area_retention_limit = 16;

struct CatalogViewAllocation {
    uint32_t bytes = 0, objects = 0;
    bool authoring_retained = false;
    bool owns_root = false;
    bool live_sim_borrowed = false;
    bool operator==(const CatalogViewAllocation&) const = default;
};

// One native-owner-thread lifetime, explicitly closed before kernel shutdown.
// Authority slots and allocation slots have identical indices. owns_root identifies
// this owner's Area or standalone allocation; borrowed roots may still carry source
// and node charges but must not be released by this owner. Only this owner may unregister
// its allocated slots. No native root is loaded until requested.
struct CatalogViews {
    ViewAuthority authority;
    uint64_t generation = 0;
    std::array<CatalogViewAllocation, view_root_limit> allocations;
    // SHA-256 of exact loaded native document bytes, indexed by authority slot. Empty for
    // released roots. Resident reuse preserves this proof without source IO.
    std::array<std::string, view_root_limit> area_source_digests;
    CatalogBlueprints blueprints;
    // Retained selections live alongside authority roots. Children have no grants.
    // Their IDs are (parent slot * 16 + source ordinal + 1) in this separate pool.
    CatalogBlueprints preview_blueprints;
};

struct CatalogAreaRetention {
    ObjectHandle root{};
    uint32_t bytes = 0; // Conservative source/checkpoint charge, never decreased.
    bool retained = false;
};

struct LiveCatalogAreaBinding {
    ObjectHandle area{};
    uint32_t document = 0;
};

// Matches a batch of area ResRefs against BrowserCatalog area documents
// (preferring native CAF JSON, falling back to GFF ARE). Unmatched entries
// write 0. Atomic on batch size mismatch.
bool match_catalog_area_documents(const BrowserCatalog& catalog,
    std::span<const Resref> resrefs, std::span<uint32_t> out_documents, std::string& error);

// Simulation-mode binding: bind already-instantiated live Area handles to their
// BrowserCatalog area documents without allocating or duplicating native Areas.
// Borrowed live-sim roots (owns_root = false, live_sim_borrowed = true) share
// ViewAuthority/CatalogViews budgets; release_catalog_views unregisters their
// ViewAuthority slots once unpinned without destroying the live native Areas.
// Atomic on failure.
bool register_live_catalog_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const LiveCatalogAreaBinding> bindings, std::string& error);

// Returns the registered catalog document ID for a live Area handle, or 0 if not registered.
[[nodiscard]] uint32_t find_catalog_area_document(const CatalogViews& owner, ObjectHandle area) noexcept;

// Cold singleton startup: bind the already registered kernel Module to its exact
// native IFO catalog source. Charges one root/node and source bytes, owns neither
// the Module nor its referenced Areas. Failure leaves catalog/view state unchanged.
bool register_catalog_module(CatalogViews& owner, const BrowserCatalog& catalog,
    uint32_t id, std::string& error);

// Fixed owner-thread preparation; no source/native writes. Holds
// only slot indices/full handles and scalar before/after metadata. Keep this owner,
// services, schemas, roots and all catalog allocations fixed until publication or
// discard. Only the matching native edit may publish during that interval, before
// authority/root sequence advancement. No event pumping, scripts or other loads.
class PreparedCatalogAreaRetentions {
public:
    PreparedCatalogAreaRetentions() = default;
    PreparedCatalogAreaRetentions(const PreparedCatalogAreaRetentions&) = delete;
    PreparedCatalogAreaRetentions& operator=(const PreparedCatalogAreaRetentions&) = delete;
    PreparedCatalogAreaRetentions(PreparedCatalogAreaRetentions&& other) noexcept;
    PreparedCatalogAreaRetentions& operator=(PreparedCatalogAreaRetentions&& other) noexcept;
    bool ready() const noexcept { return owner_ != nullptr; }

private:
    friend bool prepare_catalog_area_retentions(CatalogViews&, std::span<const CatalogAreaRetention>, PreparedCatalogAreaRetentions&, std::string&);
    friend bool publish_catalog_area_retentions(CatalogViews&, PreparedCatalogAreaRetentions&&) noexcept;
    struct Row {
        ObjectHandle root{};
        uint32_t slot = 0, document = 0;
        uint64_t sequence = 0;
        CatalogViewAllocation before{}, after{};
    };
    std::array<Row, catalog_area_retention_limit> rows_{};
    const CatalogViews* owner_ = nullptr;
    uint64_t world_ = 0, generation_ = 0, service_generation_ = 0, sequence_ = 0;
    uint64_t runtime_generation_ = 0, propset_generation_ = 0, text_generation_ = 0;
    size_t count_ = 0;
};

// <=16 distinct source-backed native roots (owned Area/standalone or borrowed Module),
// each charge 1..16 MiB and >= its current charge.
// Shared 64 MiB budget includes all catalog and preview allocations. Preparation
// failure preserves any prior token. Empty batches are valid. Retention is distinct
// from reader pins; the authoring owner must release only clean documents. Clearing
// retention keeps the conservative charge until eviction, even if readers remain.
bool prepare_catalog_area_retentions(CatalogViews& owner, std::span<const CatalogAreaRetention> input,
    PreparedCatalogAreaRetentions& output, std::string& error);

// All guards precede fixed indexed scalar stores. Stale/wrong/consumed tokens
// reject without writes. A failure after durable acceptance must fence the host.
bool publish_catalog_area_retentions(CatalogViews& owner, PreparedCatalogAreaRetentions&& prepared) noexcept;

// <=4 distinct CAF/json catalog IDs; <=16 MiB newly read per call. Other document
// formats reject before allocation. Atomic output; failed calls destroy newly loaded roots, retaining old
// roots/subscriptions. <=64 roots, 64 MiB source bytes, 100,000 owned nodes total.
// Initialize authority world/service/sequence and catalog generation first.
bool load_catalog_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const uint32_t> ids, std::span<ObjectHandle> output, std::string& error);

// Same loader, optionally forwarding the exact parsed source strings for cold
// recovery. Nonempty source output must align with IDs and requires every root
// to be newly loaded. Source strings and handles publish together on success.
bool load_catalog_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const uint32_t> ids, std::span<ObjectHandle> output,
    std::span<std::string> sources, std::string& error);

// <=4 distinct standalone catalog IDs, atomic output/publication. Reuse current
// resident handles without source IO; otherwise acquire frozen blueprint sources,
// check shared Area/blueprint source, node and root limits, load and register.
// Only this owner may unregister its allocated roots. No implicit grants/pins.
bool load_catalog_objects(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const uint32_t> ids, std::span<ObjectHandle> output, std::string& error);

// <=4 distinct owned standalone parents, <=16 selected children each. Reuse the
// same full parent/sequence without IO. Missing/bad sources retain unavailable
// rows; invalid owners/epochs/profile results or >1 MiB aggregate metadata reject
// atomically. Diagnostics <=16 KiB. All native roots share existing source/node/
// root budgets; both blueprint pools share payload/entry/fixed-byte budgets.
// Registry stays frozen and services unchanged. No client grants or source writes.
bool load_catalog_previews(CatalogViews& owner, std::span<const ObjectHandle> parents,
    std::string& error);

// Batch sweep after request processing/transport close. Destroy all unpinned
// owned roots, including inventories/equipment; keep pinned/authoring-retained roots and foreign
// registrations. Release preview children first, including stale preview epochs.
// Refuse a different kernel generation rather than interpreting
// old handles in the new manager.
bool release_catalog_views(CatalogViews& owner, std::string& error);

// Force-evict specific catalog document IDs (e.g. deleted areas or reference-updated
// documents) and synchronize blueprint resource_generation after a module refresh.
bool evict_catalog_documents(CatalogViews& owner, std::span<const uint32_t> documents, std::string& error);

} // namespace nw::server
