#pragma once

#include "browser_catalog.hpp"
#include "workspace_graphs.hpp"

namespace nw::server {

constexpr int catalog_blueprint_json_depth_limit = 256;

struct CatalogBlueprintData {
    uint64_t world = 0, generation = 0, service_generation = 0, resource_generation = 0;
    std::vector<uint32_t> documents; // Catalog IDs, or separate resource-owner IDs.
    // The first documents.size() rows are acquired roots. Later rows are
    // unique dependency winners, separate even when a root has the same key.
    std::vector<ResourceData> sources;
    std::vector<std::vector<uint32_t>> references; // Aligned source-index edges.
    std::vector<WorkspaceBlueprintCost> costs;     // Aligned source/layout charges.
    std::vector<WorkspaceBlueprintCount> counts;   // Aligned with documents.
};

struct CatalogBlueprintDocument;
struct BlueprintResourceRoot;
struct CatalogBlueprints;
struct CatalogBlueprintSourceOverlay;

// Prepared owner-thread batch. Only acquisition can publish data/images; const
// inspection cannot invalidate their relationship. Borrows end on move/reset.
// Move-only: decoded documents and exact source bytes are owned, never re-demanded.
class CatalogBlueprintSources {
public:
    CatalogBlueprintSources();
    CatalogBlueprintSources(uint64_t world, uint64_t generation, uint64_t services, uint64_t resources);
    ~CatalogBlueprintSources();
    CatalogBlueprintSources(CatalogBlueprintSources&&) noexcept;
    CatalogBlueprintSources& operator=(CatalogBlueprintSources&&) noexcept;
    CatalogBlueprintSources(const CatalogBlueprintSources&) = delete;
    CatalogBlueprintSources& operator=(const CatalogBlueprintSources&) = delete;

    const CatalogBlueprintData& data() const noexcept { return data_; }

private:
    friend bool read_catalog_blueprints(const BrowserCatalog&, std::span<const uint32_t>, CatalogBlueprintSources&, std::string&);
    friend bool read_resource_blueprints(uint64_t, uint64_t, std::span<const BlueprintResourceRoot>, CatalogBlueprintSources&, std::string&);
    friend bool load_catalog_blueprints(CatalogBlueprints&, const CatalogBlueprintSources&, std::span<ObjectHandle>, std::string&);
    friend bool compose_catalog_blueprint_instances(const CatalogBlueprints&, const CatalogBlueprintSources&,
        std::span<const CatalogBlueprintSourceOverlay>, std::span<nlohmann::json>, std::string&);
    CatalogBlueprintData data_;
    std::vector<CatalogBlueprintDocument> parsed_;
};

// Exact authored roots require JSON; installed HAK/base dependencies may use GFF.
// Kernel-owner batch, <=4 distinct placed-object catalog roots, <=16 MiB root
// bytes. Entire closure <=64 MiB per byte column, <=1,048,576 structural entries,
// 100,000 sources/edges/objects, depth 64. Budgets cover unique and expanded uses.
// Catalog, profile layouts and kernel resource registries remain pinned/unchanged
// during this call. Owns exact bytes and parsed images; no native allocation, disk writes or wire
// admission. Release before kernel shutdown (Resource names use interned Resrefs).
// Failure leaves output untouched. Empty batches are valid. Consumers
// revalidate generations and current layout costs before materialization from
// retained images, never reparse/re-demand. Service generation does not fence new schemas.
bool read_catalog_blueprints(const BrowserCatalog& catalog, std::span<const uint32_t> ids,
    CatalogBlueprintSources& output, std::string& error);

struct BlueprintResourceRoot {
    uint32_t id = 0; // Server-owned identity in a separate CatalogBlueprints owner.
    Resource resource;
};

// Same frozen-source and budget contract as catalog reads, using resource registry
// winners (GFF allowed only in HAK/base layers; JSON in any layer) instead of exact catalog files. <=4 distinct
// IDs in [1,100000]; repeated keys preserve rows and later create distinct graphs.
// Preflight all rows before IO; invalid/missing input preserves output. No native
// allocation or client admission. The host retains the ID/key mapping and epoch.
bool read_resource_blueprints(uint64_t world, uint64_t generation,
    std::span<const BlueprintResourceRoot> input, CatalogBlueprintSources& output, std::string& error);

// Map every frozen source row to its exact winning module catalog document.
// Zero means an external winner (HAK/base/override/custom), never a same-named
// module fallback. Uses current module container/key provenance, not byte equality.
// Owner-thread cold query; catalog/container/source epochs stay pinned. Missing
// winners, stale epochs/tables or inconsistent module entries reject atomically.
// No file IO or native allocation; output aligns with sources.data().sources.
bool resolve_catalog_blueprint_documents(const BrowserCatalog&, const CatalogBlueprintSources&,
    std::span<uint32_t> output, std::string& error);

struct CatalogBlueprintRoot {
    uint32_t document = 0;
    ObjectHandle object{};
    WorkspaceBlueprintCount count{};
    Resource resource; // A resident ID cannot be reused for a different key.
    bool operator==(const CatalogBlueprintRoot&) const = default;
};

// Kernel-owner lifetime; release all roots before shutdown. No Area/subscription
// semantics. Sources/profile and live ownership remain stable during each call.
struct CatalogBlueprints {
    uint64_t world = 0, generation = 0, service_generation = 0, resource_generation = 0;
    std::array<CatalogBlueprintRoot, workspace_graph_limit> roots;
    std::array<uint32_t, static_cast<size_t>(ObjectType::player) + 1> layout_bytes{};
};

// <=4 frozen roots, atomic owner/output publication. Existing document IDs reuse
// their native handle only for the same key. Revalidates live generations, reflected layouts and resident plus
// new costs before native allocation. No source rereads or recursive dependency
// loads; failed batches destroy every newly allocated native handle.
bool load_catalog_blueprints(CatalogBlueprints& owner, const CatalogBlueprintSources& sources,
    std::span<ObjectHandle> output, std::string& error);

struct CatalogBlueprintSourceOverlay {
    uint32_t source = 0;                   // Index into the frozen source table, not a catalog ID.
    const nlohmann::json* value = nullptr; // Current accepted native JSON.
};

// Compose <=4 already resident roots from their frozen dependency-source mapping.
// Sorted unique overlays replace selected source DOMs (including dependencies);
// caller supplies every accepted edit and proves that source still wins. Ownership
// changes require reacquisition: changed references/coordinates reject. All owners,
// sources/profile/resource generations remain pinned. No disk reads or mutation of
// resident objects; installed legacy assets reuse the transient NWN JSON feeder.
// Same output/expanded-source budgets as compose_workspace_blueprint_instances;
// failure preserves output. Does not grant authority, attach objects or publish.
bool compose_catalog_blueprint_instances(const CatalogBlueprints&, const CatalogBlueprintSources&,
    std::span<const CatalogBlueprintSourceOverlay>, std::span<nlohmann::json>, std::string& error);

// <=64 distinct resident document IDs. Validate the entire batch before releasing
// its owned graphs. Empty batches are valid. Stale kernel generations reject.
bool release_catalog_blueprints(CatalogBlueprints& owner, std::span<const uint32_t> ids,
    std::string& error);

} // namespace nw::server
