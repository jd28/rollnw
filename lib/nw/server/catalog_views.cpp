#include "catalog_views.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "../resources/ResourceManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "workspace_files.hpp"
#include "workspace_graphs.hpp"
#include "workspace_identities.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <utility>

namespace nw::server {
namespace {
using Json = nlohmann::json;
struct CatalogUsage {
    size_t bytes = 0, objects = 0, roots = 0;
    size_t payload = 0, entries = 0, fixed = 0;
};
void check_usage(const CatalogUsage& usage)
{
    ERRARE("[server/catalog-views] resident roots={}/{} objects={}/{} source={}/{} payload={} fixed={} byte_limit={} entries={}/{}",
        usage.roots, view_root_limit, usage.objects, workspace_binding_limit, usage.bytes, catalog_area_bytes_limit,
        usage.payload, usage.fixed, workspace_blueprint_bytes_limit, usage.entries, workspace_blueprint_entries_limit);
    require_with_context(usage.roots <= view_root_limit && usage.objects <= workspace_binding_limit
            && usage.bytes <= catalog_area_bytes_limit && usage.payload <= workspace_blueprint_bytes_limit
            && usage.fixed <= workspace_blueprint_bytes_limit && usage.entries <= workspace_blueprint_entries_limit,
        "Shared catalog resident limit exceeded");
}
void add_blueprint_usage(CatalogUsage& usage, const WorkspaceBlueprintCount& count)
{
    usage.bytes += count.cost.source_bytes;
    usage.objects += count.objects;
    ++usage.roots;
    usage.payload += count.cost.payload_bytes;
    usage.entries += count.cost.entries;
    usage.fixed += count.cost.fixed_bytes;
}
CatalogUsage catalog_usage(const CatalogViews& owner)
{
    CatalogUsage result;
    for (size_t i = 0; i < owner.allocations.size(); ++i) {
        result.bytes += owner.allocations[i].bytes;
        result.objects += owner.allocations[i].objects;
        result.roots += owner.authority.roots[i].source.document != 0;
    }
    for (const auto& root : owner.blueprints.roots) {
        if (!root.document) { continue; }
        // Root/source/node charges are already in the aligned allocations.
        result.payload += root.count.cost.payload_bytes;
        result.entries += root.count.cost.entries;
        result.fixed += root.count.cost.fixed_bytes;
    }
    for (const auto& root : owner.preview_blueprints.roots) {
        if (root.document) { add_blueprint_usage(result, root.count); }
    }
    check_usage(result);
    return result;
}

constexpr size_t preview_prefix_limit = smalls::profile_preview_resource_limit;
uint32_t preview_id(size_t parent, size_t row) { return static_cast<uint32_t>(parent * preview_prefix_limit + row + 1); }

size_t preview_bytes(const ViewPreviewObjects& selection)
{
    size_t result = selection.rows.capacity() * sizeof(smalls::ProfilePreviewObject) + selection.diagnostic.capacity() + 1;
    for (const auto& row : selection.rows) {
        require_with_context(row.diagnostic.size() <= 16 * 1024, "Preview resource diagnostic exceeds 16 KiB");
        result += row.diagnostic.capacity() + 1 + row.resource.resref.view().size() + 1;
    }
    return result;
}

bool release_catalog_previews(CatalogViews& owner, std::string& error)
{
    ERRARE("[server/catalog-previews] sweep world={} sequence={}", owner.authority.world, owner.authority.sequence);
    try {
        std::array<uint32_t, workspace_graph_limit> ids;
        std::array<bool, view_root_limit> expired{};
        size_t count = 0, retained = 0;
        for (size_t i = 0; i < owner.authority.previews.size(); ++i) {
            const auto& selection = owner.authority.previews[i];
            if (selection.parent == ObjectHandle{}) { continue; }
            ERRARE("[server/catalog-previews] parent slot={} object={}", i, selection.parent.to_ull());
            require_with_context(selection.rows.size() <= preview_prefix_limit, "Invalid retained preview prefix");
            const auto& root = owner.authority.roots[i];
            expired[i] = !root.pins || selection.parent != root.source.object
                || root.sequence != owner.authority.sequence || selection.sequence < root.changed_sequence || selection.sequence > owner.authority.sequence
                || selection.resource_generation != kernel::resman().generation()
                || owner.preview_blueprints.resource_generation != kernel::resman().generation();
            for (size_t j = 0; j < selection.rows.size(); ++j) {
                const auto& row = selection.rows[j];
                if (row.object == ObjectHandle{}) { continue; }
                const auto id = preview_id(i, j);
                const auto receipt = std::ranges::find(owner.preview_blueprints.roots, id, &CatalogBlueprintRoot::document);
                require_with_context(receipt != owner.preview_blueprints.roots.end() && receipt->object == row.object
                        && receipt->resource == row.resource && kernel::objects().valid(row.object),
                    "Preview registration does not match its native owner");
                ++retained;
                if (expired[i]) { ids[count++] = id; }
            }
        }
        require_with_context(retained == static_cast<size_t>(std::ranges::count_if(owner.preview_blueprints.roots, [](const auto& root) { return root.document != 0; })),
            "Preview owner has unregistered children");
        if (count && !release_catalog_blueprints(owner.preview_blueprints, std::span{ids}.first(count), error)) { return false; }
        for (size_t i = 0; i < expired.size(); ++i) {
            if (expired[i]) { owner.authority.previews[i] = {}; }
        }
        if (std::ranges::all_of(owner.authority.previews, [](const auto& row) { return row.parent == ObjectHandle{}; })) {
            owner.preview_blueprints = {};
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void destroy_area(Area* area)
{
    if (!area) { return; }
    area->clear();
    kernel::objects().destroy(area->handle());
}
uint32_t find(const CatalogViews& owner, uint32_t id)
{
    for (uint32_t i = 0; i < owner.authority.roots.size(); ++i) {
        if (owner.authority.roots[i].source.document == id) { return i; }
    }
    return UINT32_MAX;
}
void release(CatalogViews& owner, uint32_t index)
{
    const auto handle = owner.authority.roots[index].source.object;
    owner.authority.roots[index] = {};
    owner.allocations[index] = {};
    owner.area_source_digests[index].clear();
    destroy_area(kernel::objects().get<Area>(handle));
}
void check_display_extents(const Json& value)
{
    require_with_context(value.at("$type").get<std::string>() == Area::serial_id && value.at("$version") == Area::json_archive_version, "Unsupported native area format");
    const auto extent = [&](const char* key) {
        const auto& number = value.at(key);
        require_with_context(number.is_number_unsigned(), "Invalid native area extent");
        const auto result = number.get<uint64_t>();
        require_with_context(result && result <= view_cells_limit, "Native area extent exceeds limit");
        return result;
    };
    const auto width = extent("width"), height = extent("height");
    ERRARE("[server/areas] width={} height={} actual_tiles={} limit={}", width, height, value.at("tiles").size(), view_cells_limit);
    require_with_context(width <= view_cells_limit / height && value.at("tiles").is_array()
            && value.at("tiles").size() == width * height,
        "Invalid native area tile count");
    size_t placed = 0;
    for (const auto name : {"creatures", "doors", "encounters", "items", "placeables", "sounds", "stores", "triggers", "waypoints"}) {
        const auto& rows = value.at(name);
        require_with_context(rows.is_array() && rows.size() <= view_objects_limit - placed, "Native area placed-object limit exceeded");
        placed += rows.size();
    }
}
} // namespace

bool match_catalog_area_documents(const BrowserCatalog& catalog,
    std::span<const Resref> resrefs, std::span<uint32_t> out_documents, std::string& error)
{
    error.clear();
    if (resrefs.size() != out_documents.size()) {
        error = error_with_context("Catalog area document match batch size mismatch");
        return false;
    }
    if (resrefs.empty()) {
        return true;
    }
    std::vector<uint32_t> staged(resrefs.size(), 0u);
    std::vector<uint8_t> matched_caf(resrefs.size(), 0u);
    for (const auto& row : catalog.resources) {
        const bool is_caf = row.type == ResourceType::caf && row.format == "json"
            && valid_catalog_path(row.path) && row.path.ends_with(".json");
        const bool is_are = row.type == ResourceType::are && row.format == "gff"
            && valid_catalog_path(row.path);
        if (!is_caf && !is_are) {
            continue;
        }
        const Resource parsed = Resource::from_path(path_from_string(row.path));
        if (is_caf && parsed.type != ResourceType::caf) {
            continue;
        }
        if (is_are && parsed.type != ResourceType::are) {
            continue;
        }
        for (size_t i = 0; i < resrefs.size(); ++i) {
            if (resrefs[i].empty() || parsed.resref != resrefs[i]) {
                continue;
            }
            if (is_caf) {
                staged[i] = row.id;
                matched_caf[i] = 1u;
            } else if (!matched_caf[i] && staged[i] == 0u) {
                staged[i] = row.id;
            }
        }
    }
    std::copy(staged.begin(), staged.end(), out_documents.begin());
    return true;
}

bool register_live_catalog_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const LiveCatalogAreaBinding> bindings, std::string& error)
{
    ERRARE("[server/catalog-views] register live areas world={} generation={} count={}",
        catalog.world, catalog.generation, bindings.size());
    error.clear();
    std::array<ObjectHandle, view_root_limit> registered_handles{};
    std::array<uint32_t, view_root_limit> registered_slots{};
    size_t registered_count = 0;
    try {
        require_with_context(bindings.size() <= view_root_limit, "Live catalog area batch exceeds root limit");
        require_with_context(owner.authority.world && owner.authority.world == catalog.world
                && catalog.generation && owner.generation == catalog.generation
                && owner.authority.sequence <= INT64_MAX
                && owner.authority.service_generation == kernel::services().generation(),
            "Stale catalog area owner");
        if (bindings.empty()) {
            return true;
        }
        auto usage = catalog_usage(owner);
        std::array<ViewRootSource, view_root_limit> sources{};
        std::array<CatalogViewAllocation, view_root_limit> staged_allocs{};
        for (size_t i = 0; i < bindings.size(); ++i) {
            const auto& binding = bindings[i];
            ERRARE("[server/catalog-views] live batch={} area={} document={}", i, binding.area.to_ull(), binding.document);
            require_with_context(binding.area.type == ObjectType::area && kernel::objects().valid(binding.area),
                "Invalid live catalog area handle");
            require_with_context(binding.document && binding.document <= catalog.resources.size(),
                "Unknown live catalog area document");
            require_with_context(std::ranges::none_of(bindings.first(i), [&](const auto& prior) {
                return prior.area == binding.area || prior.document == binding.document;
            }),
                "Repeated live catalog area or document");
            require_with_context(find(owner, binding.document) == UINT32_MAX
                    && find_catalog_area_document(owner, binding.area) == 0u,
                "Live catalog area or document is already registered");
            const auto& row = catalog.resources[binding.document - 1];
            const bool valid_caf = row.id == binding.document && row.type == ResourceType::caf && row.format == "json"
                && valid_catalog_path(row.path) && row.path.ends_with(".json")
                && Resource::from_path(path_from_string(row.path)).type == ResourceType::caf;
            const bool valid_are = row.id == binding.document && row.type == ResourceType::are && row.format == "gff"
                && valid_catalog_path(row.path);
            require_with_context(valid_caf || valid_are, "Unsupported live catalog area format");
            const auto* area = kernel::objects().get<Area>(binding.area);
            require_with_context(area != nullptr, "Missing live catalog area");
            const size_t placed = area->creatures.size() + area->doors.size() + area->encounters.size()
                + area->items.size() + area->placeables.size() + area->sounds.size()
                + area->stores.size() + area->triggers.size() + area->waypoints.size();
            require_with_context(placed <= view_objects_limit, "Live catalog area placed-object limit exceeded");
            const uint32_t obj_count = static_cast<uint32_t>(1 + placed);
            usage.bytes += row.size;
            usage.objects += obj_count;
            ++usage.roots;
            check_usage(usage);
            sources[i] = ViewRootSource{binding.area, binding.document, 1, false};
            staged_allocs[i] = CatalogViewAllocation{row.size, obj_count, false, false, true};
        }
        for (size_t offset = 0; offset < bindings.size(); offset += view_batch_limit) {
            const size_t chunk = std::min<size_t>(view_batch_limit, bindings.size() - offset);
            if (!register_view_roots(owner.authority, std::span{sources}.subspan(offset, chunk), error)) {
                throw std::runtime_error(error_with_context(error));
            }
            for (size_t k = 0; k < chunk; ++k) {
                const size_t idx = offset + k;
                const uint32_t slot = find(owner, bindings[idx].document);
                require_with_context(slot != UINT32_MAX, "Registered live catalog area slot missing");
                owner.allocations[slot] = staged_allocs[idx];
                owner.area_source_digests[slot].clear();
                registered_handles[registered_count] = bindings[idx].area;
                registered_slots[registered_count++] = slot;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        for (size_t i = 0; i < registered_count; ++i) {
            owner.allocations[registered_slots[i]] = {};
            owner.area_source_digests[registered_slots[i]].clear();
        }
        for (size_t offset = 0; offset < registered_count; offset += view_batch_limit) {
            const size_t chunk = std::min<size_t>(view_batch_limit, registered_count - offset);
            std::string cleanup_error;
            unregister_view_roots(owner.authority, std::span{registered_handles}.subspan(offset, chunk), cleanup_error);
        }
        return false;
    }
}

uint32_t find_catalog_area_document(const CatalogViews& owner, ObjectHandle area) noexcept
{
    if (area == ObjectHandle{}) {
        return 0u;
    }
    for (const auto& root : owner.authority.roots) {
        if (root.source.document != 0u && root.source.object == area) {
            return root.source.document;
        }
    }
    return 0u;
}

bool register_catalog_module(CatalogViews& owner, const BrowserCatalog& catalog, uint32_t id, std::string& error)
{
    ERRARE("[server/catalog-views] register Module document={} world={}", id, catalog.world);
    error.clear();
    try {
        const auto module = owner.authority.module.object;
        require_with_context(owner.authority.world && owner.authority.world == catalog.world
                && owner.generation == catalog.generation && catalog.generation
                && owner.authority.service_generation == kernel::services().generation()
                && module.type == ObjectType::module && kernel::objects().valid(module),
            "Catalog Module requires the current registered kernel Module");
        require_with_context(id && id <= catalog.resources.size() && find(owner, id) == UINT32_MAX,
            "Unknown or already registered Module document");
        const auto& resource = catalog.resources[id - 1];
        require_with_context(resource.id == id && resource.type == ResourceType::ifo && resource.format == "json"
                && valid_catalog_path(resource.path) && resource.path.ends_with(".ifo.json"),
            "Catalog Module requires a native IFO JSON source");
        auto usage = catalog_usage(owner);
        usage.bytes += resource.size;
        ++usage.objects;
        ++usage.roots;
        check_usage(usage);
        std::string bytes;
        if (!read_catalog_resources(catalog, {&id, 1}, {&bytes, 1}, error)) { return false; }
        const WorkspaceIdentitySource source{{module, id, SerializationProfile::instance}, resource.path, bytes};
        PreparedWorkspaceIdentities checked;
        if (!prepare_workspace_identities(kernel::objects(), catalog.world, {&source, 1}, checked, error)) { return false; }
        auto digest = detail::workspace_digest(bytes);
        const ViewRootSource root{module, id, 1, false};
        if (!register_view_roots(owner.authority, {&root, 1}, error)) { return false; }
        const auto slot = find(owner, id);
        owner.allocations[slot] = {resource.size, 1, false, false};
        owner.area_source_digests[slot] = std::move(digest);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedCatalogAreaRetentions::PreparedCatalogAreaRetentions(PreparedCatalogAreaRetentions&& other) noexcept
{
    *this = std::move(other);
}

PreparedCatalogAreaRetentions& PreparedCatalogAreaRetentions::operator=(PreparedCatalogAreaRetentions&& other) noexcept
{
    if (this != &other) {
        rows_ = other.rows_;
        owner_ = std::exchange(other.owner_, nullptr);
        world_ = other.world_;
        generation_ = other.generation_;
        service_generation_ = other.service_generation_;
        sequence_ = other.sequence_;
        runtime_generation_ = other.runtime_generation_;
        propset_generation_ = other.propset_generation_;
        text_generation_ = other.text_generation_;
        count_ = std::exchange(other.count_, 0);
    }
    return *this;
}

bool prepare_catalog_area_retentions(CatalogViews& owner, std::span<const CatalogAreaRetention> input,
    PreparedCatalogAreaRetentions& output, std::string& error)
{
    ERRARE("[server/catalog-views] prepare authoring retention world={} generation={} count={}", owner.authority.world, owner.generation, input.size());
    error.clear();
    try {
        require_with_context(input.size() <= catalog_area_retention_limit, "Catalog authoring retention batch exceeds limit");
        require_with_context(owner.authority.world && owner.generation && owner.authority.sequence <= INT64_MAX
                && owner.authority.service_generation == kernel::services().generation(),
            "Stale catalog authoring owner");
        size_t bytes = catalog_usage(owner).bytes;
        PreparedCatalogAreaRetentions staged;
        staged.owner_ = &owner;
        staged.world_ = owner.authority.world;
        staged.generation_ = owner.generation;
        staged.service_generation_ = owner.authority.service_generation;
        staged.sequence_ = owner.authority.sequence;
        staged.runtime_generation_ = kernel::runtime().propset_generation();
        staged.propset_generation_ = owner.authority.propset_bindings.manifest().generation;
        staged.text_generation_ = owner.authority.text_bindings.generation();
        for (const auto& request : input) {
            ERRARE("[server/catalog-views] retain root={} bytes={} retained={}", request.root.to_ull(), request.bytes, request.retained);
            require_with_context((request.root.type == ObjectType::area || request.root.type == ObjectType::module || standalone_view_scope(request.root))
                    && kernel::objects().valid(request.root),
                "Invalid catalog authoring root");
            require_with_context(request.bytes && request.bytes <= catalog_read_bytes_limit, "Catalog authoring source charge exceeds limit");
            const auto root = std::ranges::find(owner.authority.roots, request.root, [](const auto& row) { return row.source.object; });
            require_with_context(root != owner.authority.roots.end() && root->source.document && root->sequence == owner.authority.sequence
                    && root->bindings.world == owner.authority.world && !root->bindings.objects.empty(),
                "Catalog authoring Area is not a current root");
            const auto index = static_cast<uint32_t>(root - owner.authority.roots.begin());
            const auto& allocation = owner.allocations[index];
            require_with_context(allocation.objects && !owner.area_source_digests[index].empty(), "Catalog authoring root has no source proof");
            require_with_context(request.bytes >= allocation.bytes, "Catalog authoring source charge cannot decrease");
            require_with_context(std::ranges::none_of(std::span{staged.rows_}.first(staged.count_),
                                     [&](const auto& row) { return row.slot == index; }),
                "Repeated catalog authoring Area");
            const size_t growth = request.bytes - allocation.bytes;
            require_with_context(growth <= catalog_area_bytes_limit - bytes, "Shared catalog authoring source budget exceeded");
            bytes += growth;
            staged.rows_[staged.count_++] = {request.root, index, root->source.document, root->sequence,
                allocation, {request.bytes, allocation.objects, request.retained, allocation.owns_root, allocation.live_sim_borrowed}};
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_catalog_area_retentions(CatalogViews& owner, PreparedCatalogAreaRetentions&& prepared) noexcept
{
    if (prepared.owner_ != &owner || prepared.world_ != owner.authority.world
        || prepared.generation_ != owner.generation || prepared.sequence_ != owner.authority.sequence
        || prepared.service_generation_ != owner.authority.service_generation
        || prepared.service_generation_ != kernel::services().generation()
        || prepared.runtime_generation_ != kernel::runtime().propset_generation()
        || prepared.propset_generation_ != owner.authority.propset_bindings.manifest().generation
        || prepared.text_generation_ != owner.authority.text_bindings.generation()) { return false; }
    size_t bytes = 0;
    for (const auto& allocation : owner.allocations) {
        bytes += allocation.bytes;
    }
    for (const auto& root : owner.preview_blueprints.roots) {
        if (root.document) { bytes += root.count.cost.source_bytes; }
    }
    if (bytes > catalog_area_bytes_limit) { return false; }
    for (const auto& row : std::span{prepared.rows_}.first(prepared.count_)) {
        const auto& root = owner.authority.roots[row.slot];
        if (root.source.object != row.root || root.source.document != row.document || root.sequence != row.sequence
            || owner.allocations[row.slot] != row.before || !kernel::objects().valid(row.root)
            || root.bindings.world != owner.authority.world || root.bindings.objects.empty()
            || owner.area_source_digests[row.slot].empty()) { return false; }
        const size_t growth = row.after.bytes - row.before.bytes;
        if (growth > catalog_area_bytes_limit - bytes) { return false; }
        bytes += growth;
    }
    for (const auto& row : std::span{prepared.rows_}.first(prepared.count_)) {
        owner.allocations[row.slot] = row.after;
    }
    prepared.owner_ = nullptr;
    prepared.count_ = 0;
    return true;
}

bool load_catalog_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const uint32_t> ids, std::span<ObjectHandle> output, std::string& error)
{
    return load_catalog_areas(owner, catalog, ids, output, {}, error);
}

bool load_catalog_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const uint32_t> ids, std::span<ObjectHandle> output,
    std::span<std::string> source_output, std::string& error)
{
    ERRARE("[server/catalog_areas] load_catalog_areas world={} generation={} count={} output={}", catalog.world, catalog.generation, ids.size(), output.size());
    error.clear();
    std::array<uint32_t, browser_request_limit> added{};
    size_t added_count = 0;
    try {
        require_with_context(ids.size() == output.size() && ids.size() <= browser_request_limit, "Invalid catalog area batch");
        require_with_context(source_output.empty() || source_output.size() == ids.size(), "Catalog area source output capacity mismatch");
        require_with_context(owner.authority.world && owner.authority.world == catalog.world && catalog.generation && owner.generation == catalog.generation
                && owner.authority.sequence <= INT64_MAX
                && owner.authority.service_generation == kernel::services().generation(),
            "Stale catalog area owner");
        const auto usage = catalog_usage(owner);
        size_t bytes = usage.bytes, objects = usage.objects, occupied = usage.roots;
        std::array<uint32_t, browser_request_limit> missing{}, indices{};
        size_t missing_count = 0;
        std::array<ObjectHandle, browser_request_limit> handles;
        for (size_t i = 0; i < ids.size(); ++i) {
            const auto id = ids[i];
            ERRARE("[server/areas] batch={} resource_id={}", i, id);
            require_with_context(id && id <= catalog.resources.size() && std::find(ids.begin(), ids.begin() + i, id) == ids.begin() + i,
                "Unknown or repeated catalog area");
            const auto& row = catalog.resources[id - 1];
            ERRARE("[server/areas] path='{}' type={} format='{}' bytes={}",
                std::string_view{row.path}, row.type, std::string_view{row.format}, row.size);
            const auto index = find(owner, id);
            const bool borrowed_live_area = index != UINT32_MAX
                && !owner.allocations[index].owns_root
                && owner.allocations[index].objects
                && owner.authority.roots[index].source.object.type == ObjectType::area;
            const bool valid_caf = row.id == id && row.type == ResourceType::caf && row.format == "json"
                && valid_catalog_path(row.path) && row.path.ends_with(".json")
                && Resource::from_path(path_from_string(row.path)).type == ResourceType::caf;
            const bool valid_borrowed_are = borrowed_live_area && row.id == id
                && row.type == ResourceType::are && row.format == "gff" && valid_catalog_path(row.path);
            require_with_context(valid_caf || valid_borrowed_are,
                "Unsupported catalog area format");
            if (index != UINT32_MAX) {
                require_with_context(source_output.empty(), "Exact catalog area source output requires a newly loaded root");
                const auto& root = owner.authority.roots[index];
                require_with_context(owner.allocations[index].objects && root.source.object.type == ObjectType::area,
                    "Catalog document is registered by a different native owner");
                require_with_context(root.sequence == owner.authority.sequence && kernel::objects().valid(root.source.object), "Stale native area");
                handles[i] = root.source.object;
            } else {
                require_with_context(row.size <= catalog_area_bytes_limit - bytes, "Resident area source budget exceeded");
                bytes += row.size;
                missing[missing_count] = id;
                indices[missing_count++] = static_cast<uint32_t>(i);
            }
        }
        require_with_context(missing_count <= view_root_limit - occupied, "Resident area root limit exceeded");
        std::array<std::string, browser_request_limit> sources;
        if (!read_catalog_resources(catalog, std::span{missing}.first(missing_count), std::span{sources}.first(missing_count), error)) { throw std::runtime_error(error_with_context(error)); }
        std::array<Json, browser_request_limit> parsed;
        std::array<std::string, browser_request_limit> digests;
        std::array<uint32_t, browser_request_limit> counts{};
        size_t events = 0;
        for (size_t i = 0; i < missing_count; ++i) {
            const auto& resource = catalog.resources[missing[i] - 1];
            ERRARE("[server/areas] parse resource_id={} path='{}' bytes={}", missing[i], std::string_view{resource.path}, sources[i].size());
            try {
                parsed[i] = Json::parse(sources[i], [&](int depth, Json::parse_event_t, Json&) {
                    require_with_context(depth <= catalog_area_json_depth_limit && ++events <= catalog_area_json_events_limit, "Native area JSON complexity exceeds limit");
                    return true;
                });
                check_display_extents(parsed[i]);
                digests[i] = detail::workspace_digest(sources[i]);
            } catch (const std::exception& ex) {
                throw std::runtime_error(error_with_context(ex.what()));
            }
        }
        if (!count_workspace_area_objects(std::span{parsed}.first(missing_count), std::span{counts}.first(missing_count), error)) { throw std::runtime_error(error_with_context(error)); }
        for (size_t i = 0; i < missing_count; ++i) {
            require_with_context(counts[i] <= workspace_binding_limit - objects, "Resident area object limit exceeded");
            objects += counts[i];
        }
        for (size_t i = 0; i < missing_count; ++i) {
            const auto count = counts[i];
            ERRARE("[server/areas] load resource_id={} path='{}' objects={}", missing[i], std::string_view{catalog.resources[missing[i] - 1].path}, count);
            std::unique_ptr<Area, decltype(&destroy_area)> area{kernel::objects().make<Area>(), destroy_area};
            require_with_context(area != nullptr, "Cannot allocate catalog area");
            require_with_context(deserialize(area.get(), parsed[i]) && area->instantiate(), "Native area failed to load");
            const WorkspaceGraphRoot graph_root{area->handle(), missing[i]};
            std::vector<WorkspaceGraph> graphs;
            if (!collect_workspace_graphs(kernel::objects(), owner.authority.world, std::span{&graph_root, 1}, graphs, error)) { throw std::runtime_error(error_with_context(error)); }
            if (!check_workspace_snapshot_graphs(owner.authority.world, graphs, std::span{&parsed[i], 1}, error)) { throw std::runtime_error(error_with_context(error)); }
            const WorkspaceAreaSource source{area->handle(), missing[i], 1, false};
            if (!register_view_roots(owner.authority, std::span{&source, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
            const auto slot = find(owner, missing[i]);
            added[added_count++] = slot;
            owner.allocations[slot] = {catalog.resources[missing[i] - 1].size, count, false, true};
            owner.area_source_digests[slot] = std::move(digests[i]);
            handles[indices[i]] = area->handle();
            area.release();
        }
        std::copy_n(handles.begin(), ids.size(), output.begin());
        for (size_t i = 0; i < source_output.size(); ++i) {
            source_output[i] = std::move(sources[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        for (size_t i = 0; i < added_count; ++i) {
            release(owner, added[i]);
        }
        return false;
    }
}

bool load_catalog_objects(CatalogViews& owner, const BrowserCatalog& catalog,
    std::span<const uint32_t> ids, std::span<ObjectHandle> output, std::string& error)
{
    ERRARE("[server/catalog-views] load objects world={} generation={} count={}", catalog.world, catalog.generation, ids.size());
    error.clear();
    auto staged = owner.blueprints;
    std::array<uint32_t, browser_request_limit> missing{}, positions{};
    size_t missing_count = 0;
    bool loaded = false;
    try {
        require_with_context(ids.size() == output.size() && ids.size() <= browser_request_limit, "Invalid catalog object batch");
        require_with_context(owner.authority.world && owner.authority.world == catalog.world
                && catalog.generation && owner.generation == catalog.generation && owner.authority.sequence <= INT64_MAX
                && owner.authority.service_generation == kernel::services().generation(),
            "Stale catalog object owner");
        if (!staged.world) {
            require_with_context(!staged.generation && !staged.service_generation && !staged.resource_generation
                    && std::ranges::all_of(staged.roots, [](const auto& root) { return root == CatalogBlueprintRoot{}; })
                    && std::ranges::all_of(staged.layout_bytes, [](auto value) { return value == 0; }),
                "Invalid uninitialized catalog blueprint owner");
            staged.world = catalog.world;
            staged.generation = catalog.generation;
            staged.service_generation = owner.authority.service_generation;
            staged.resource_generation = kernel::resman().generation();
        }
        require_with_context(staged.world == catalog.world && staged.generation == catalog.generation
                && staged.service_generation == owner.authority.service_generation && staged.resource_generation == kernel::resman().generation()
                && kernel::resman().is_frozen(),
            "Stale catalog blueprint resources");
        auto usage = catalog_usage(owner);
        std::array<ObjectHandle, browser_request_limit> handles;
        for (size_t i = 0; i < ids.size(); ++i) {
            const auto id = ids[i];
            ERRARE("[server/catalog-views] batch={} document={}", i, id);
            require_with_context(id && id <= catalog.resources.size() && std::find(ids.begin(), ids.begin() + i, id) == ids.begin() + i,
                "Unknown or repeated catalog object");
            const auto& resource = catalog.resources[id - 1];
            const auto index = find(owner, id);
            if (index == UINT32_MAX) {
                require_with_context(std::ranges::none_of(staged.roots, [&](const auto& root) { return root.document == id; }),
                    "Catalog blueprint is missing its authority registration");
                missing[missing_count] = id;
                positions[missing_count++] = static_cast<uint32_t>(i);
                continue;
            }
            const auto& root = owner.authority.roots[index];
            const auto receipt = std::ranges::find(staged.roots, id, &CatalogBlueprintRoot::document);
            require_with_context(resource.id == id && resource.format == "json"
                    && serial_id_to_obj_type(ResourceType::to_string(static_cast<ResourceType::type>(resource.type))) == root.source.object.type
                    && owner.allocations[index].objects && standalone_view_scope(root.source.object)
                    && receipt != staged.roots.end() && receipt->object == root.source.object
                    && owner.allocations[index].bytes >= receipt->count.cost.source_bytes
                    && owner.allocations[index].objects == receipt->count.objects,
                "Catalog object belongs to another owner or has inconsistent accounting");
            require_with_context(root.sequence == owner.authority.sequence && kernel::objects().valid(root.source.object), "Stale native catalog object");
            handles[i] = root.source.object;
        }
        require_with_context(missing_count <= view_root_limit - usage.roots, "Shared catalog root limit exceeded");
        CatalogBlueprintSources sources{catalog.world, catalog.generation, staged.service_generation, staged.resource_generation};
        if (missing_count && !read_catalog_blueprints(catalog, std::span{missing}.first(missing_count), sources, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        for (size_t i = 0; i < sources.data().counts.size(); ++i) {
            const auto& count = sources.data().counts[i];
            ERRARE("[server/catalog-views] document={} source_bytes={} objects={} resident_bytes={} resident_objects={}",
                sources.data().documents[i], count.cost.source_bytes, count.objects, usage.bytes, usage.objects);
            add_blueprint_usage(usage, count);
            check_usage(usage);
        }
        std::array<std::string, browser_request_limit> digests;
        for (size_t i = 0; i < missing_count; ++i) {
            digests[i] = detail::workspace_digest(sources.data().sources[i].bytes.string_view());
        }
        std::array<ObjectHandle, browser_request_limit> added;
        // An empty source batch validates cached ownership/layouts without rereading documents.
        if (!load_catalog_blueprints(staged, sources, std::span{added}.first(missing_count), error)) {
            throw std::runtime_error(error_with_context(error));
        }
        loaded = true;
        std::array<ViewRootSource, browser_request_limit> registrations;
        for (size_t i = 0; i < missing_count; ++i) {
            registrations[i] = {added[i], missing[i], 1};
        }
        if (!register_view_roots(owner.authority, std::span{registrations}.first(missing_count), error)) {
            throw std::runtime_error(error_with_context(error));
        }
        for (size_t i = 0; i < missing_count; ++i) {
            const auto index = find(owner, missing[i]);
            owner.allocations[index] = {sources.data().counts[i].cost.source_bytes, sources.data().counts[i].objects, false, true};
            owner.area_source_digests[index] = std::move(digests[i]);
            handles[positions[i]] = added[i];
        }
        owner.blueprints = staged;
        std::copy_n(handles.begin(), ids.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (loaded && missing_count) {
            std::string cleanup_error;
            if (!release_catalog_blueprints(staged, std::span{missing}.first(missing_count), cleanup_error)) {
                error += "\n" + cleanup_error;
            }
        }
        return false;
    }
}

bool load_catalog_previews(CatalogViews& owner, std::span<const ObjectHandle> parents, std::string& error)
{
    ERRARE("[server/catalog-previews] load world={} sequence={} parents={}", owner.authority.world, owner.authority.sequence, parents.size());
    error.clear();
    auto native = owner.preview_blueprints;
    std::array<uint32_t, workspace_graph_limit> added{};
    size_t added_count = 0;
    try {
        require_with_context(parents.size() <= browser_request_limit && owner.authority.world && owner.generation
                && owner.authority.sequence <= INT64_MAX && owner.authority.service_generation == kernel::services().generation()
                && kernel::resman().is_frozen(),
            "Invalid or stale catalog preview owner/batch");
        if (parents.empty()) { return true; }
        if (!native.world) {
            require_with_context(!native.generation && !native.service_generation && !native.resource_generation
                    && std::ranges::all_of(native.layout_bytes, [](auto value) { return value == 0; })
                    && std::ranges::all_of(native.roots, [](const auto& root) { return root == CatalogBlueprintRoot{}; })
                    && std::ranges::all_of(owner.authority.previews, [](const auto& row) { return row == ViewPreviewObjects{}; }),
                "Invalid uninitialized preview owner");
            native.world = owner.authority.world;
            native.generation = owner.generation;
            native.service_generation = owner.authority.service_generation;
            native.resource_generation = kernel::resman().generation();
        }
        const auto check_epoch = [&] {
            require_with_context(native.world == owner.authority.world && native.generation == owner.generation
                    && native.service_generation == kernel::services().generation()
                    && native.resource_generation == kernel::resman().generation() && kernel::resman().is_frozen(),
                "Stale preview resources; sweep expired selections first");
            require_with_context(owner.blueprints.world == native.world && owner.blueprints.generation == native.generation
                    && owner.blueprints.service_generation == native.service_generation && owner.blueprints.resource_generation == native.resource_generation,
                "Stale catalog preview parent resources");
        };
        check_epoch();
        auto usage = catalog_usage(owner);
        std::array<ObjectHandle, browser_request_limit> missing;
        std::array<uint32_t, browser_request_limit> slots;
        size_t missing_count = 0;
        for (size_t i = 0; i < parents.size(); ++i) {
            const auto parent = parents[i];
            ERRARE("[server/catalog-previews] batch={} parent={}", i, parent.to_ull());
            require_with_context(kernel::objects().valid(parent) && standalone_view_scope(parent)
                    && std::find(parents.begin(), parents.begin() + i, parent) == parents.begin() + i,
                "Stale, unsupported or repeated preview parent");
            const auto root = std::ranges::find(owner.authority.roots, parent, [](const auto& row) { return row.source.object; });
            require_with_context(root != owner.authority.roots.end() && root->source.document && root->sequence == owner.authority.sequence,
                "Preview parent has no current authority root");
            const auto slot = static_cast<uint32_t>(root - owner.authority.roots.begin());
            const auto receipt = std::ranges::find(owner.blueprints.roots, root->source.document, &CatalogBlueprintRoot::document);
            require_with_context(owner.allocations[slot].objects && receipt != owner.blueprints.roots.end() && receipt->object == parent,
                "Preview parent belongs to another native owner");
            const auto& selection = owner.authority.previews[slot];
            if (selection.parent != ObjectHandle{}) {
                require_with_context(selection.parent == parent && selection.sequence >= root->changed_sequence && selection.sequence <= owner.authority.sequence
                        && selection.resource_generation == native.resource_generation,
                    "Stale preview selection; sweep expired selections first");
                for (size_t j = 0; j < selection.rows.size(); ++j) {
                    const auto& row = selection.rows[j];
                    if (row.object == ObjectHandle{}) { continue; }
                    const auto child = std::ranges::find(native.roots, preview_id(slot, j), &CatalogBlueprintRoot::document);
                    require_with_context(child != native.roots.end() && child->resource == row.resource && child->object == row.object
                            && kernel::objects().valid(row.object),
                        "Stale or inconsistent preview child");
                }
                continue;
            }
            missing[missing_count] = parent;
            slots[missing_count++] = slot;
        }
        // An empty load validates the existing pool/layout costs without source IO.
        const CatalogBlueprintSources empty{native.world, native.generation, native.service_generation, native.resource_generation};
        if (!load_catalog_blueprints(native, empty, {}, error)) { throw std::runtime_error(error_with_context(error)); }
        if (!missing_count) { return true; }
        std::array<smalls::ProfilePreviewResources, browser_request_limit> selected;
        if (!kernel::runtime().profile_preview_resources(std::span{missing}.first(missing_count),
                std::span{selected}.first(missing_count), error)) { throw std::runtime_error(error_with_context(error)); }
        std::array<ViewPreviewObjects, browser_request_limit> staged;
        struct Pending {
            BlueprintResourceRoot source;
            uint32_t selection = 0, row = 0;
        };
        std::vector<Pending> pending;
        pending.reserve(missing_count * preview_prefix_limit);
        for (size_t i = 0; i < missing_count; ++i) {
            auto& target = staged[i];
            target.parent = missing[i];
            target.sequence = owner.authority.sequence;
            target.resource_generation = native.resource_generation;
            target.total = selected[i].total;
            target.diagnostic = std::move(selected[i].diagnostic);
            target.rows.resize(selected[i].resources.size());
            for (size_t j = 0; j < target.rows.size(); ++j) {
                target.rows[j].resource = selected[i].resources[j];
                const auto id = preview_id(slots[i], j);
                require_with_context(std::ranges::none_of(native.roots, [&](const auto& root) { return root.document == id; }),
                    "Unprepared preview parent already owns native children");
                pending.push_back({{id, target.rows[j].resource}, static_cast<uint32_t>(i), static_cast<uint32_t>(j)});
            }
        }
        const auto acquire = [&](std::span<const Pending> batch, std::string& diagnostic) {
            ERRARE("[server/catalog-previews] acquire rows={}", batch.size());
            try {
                std::array<BlueprintResourceRoot, browser_request_limit> requests;
                for (size_t i = 0; i < batch.size(); ++i) {
                    requests[i] = batch[i].source;
                }
                CatalogBlueprintSources sources;
                if (!read_resource_blueprints(native.world, native.generation, std::span{requests}.first(batch.size()), sources, diagnostic)) {
                    throw std::runtime_error(error_with_context(diagnostic));
                }
                auto candidate = usage;
                for (const auto& count : sources.data().counts) {
                    add_blueprint_usage(candidate, count);
                }
                check_usage(candidate);
                std::array<ObjectHandle, browser_request_limit> handles;
                if (!load_catalog_blueprints(native, sources, std::span{handles}.first(batch.size()), diagnostic)) {
                    throw std::runtime_error(error_with_context(diagnostic));
                }
                for (size_t i = 0; i < batch.size(); ++i) {
                    added[added_count++] = batch[i].source.id;
                    staged[batch[i].selection].rows[batch[i].row].object = handles[i];
                }
                usage = candidate;
                return true;
            } catch (const std::exception& ex) {
                diagnostic = error_with_context(ex.what());
                return false;
            }
        };
        for (size_t first = 0; first < pending.size(); first += browser_request_limit) {
            const auto batch = std::span{pending}.subspan(first, std::min<size_t>(browser_request_limit, pending.size() - first));
            std::string diagnostic;
            if (acquire(batch, diagnostic)) { continue; }
            check_epoch();
            for (size_t i = 0; i < batch.size(); ++i) {
                const auto& row = batch[i];
                ERRARE("[server/catalog-previews] parent={} row={} resource='{}' format={}",
                    staged[row.selection].parent.to_ull(), row.row, row.source.resource.resref.view(), uint32_t(row.source.resource.type));
                if (batch.size() > 1 && acquire(batch.subspan(i, 1), diagnostic)) { continue; }
                check_epoch();
                staged[row.selection].rows[row.row].diagnostic = error_with_context(diagnostic);
            }
        }
        check_epoch();
        size_t metadata = sizeof(owner.authority.previews);
        for (const auto& selection : owner.authority.previews) {
            metadata += preview_bytes(selection);
        }
        for (const auto& selection : std::span{staged}.first(missing_count)) {
            metadata += preview_bytes(selection);
        }
        ERRARE("[server/catalog-previews] retained metadata={} limit={}", metadata, smalls::profile_preview_bytes_limit);
        require_with_context(metadata <= smalls::profile_preview_bytes_limit, "Retained preview metadata exceeds 1 MiB");
        owner.preview_blueprints = native;
        for (size_t i = 0; i < missing_count; ++i) {
            owner.authority.previews[slots[i]] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (added_count) {
            std::string cleanup;
            if (!release_catalog_blueprints(native, std::span{added}.first(added_count), cleanup)) { error += "\n" + cleanup; }
        }
        return false;
    }
}

bool release_catalog_views(CatalogViews& owner, std::string& error)
{
    ERRARE("[server/catalog-views] release_catalog_views generation={} current={}", owner.authority.service_generation, kernel::services().generation());
    error.clear();
    if (owner.authority.service_generation != kernel::services().generation()) {
        error = error_with_context("Cannot release catalog views across kernel generations");
        return false;
    }
    std::array<uint32_t, view_root_limit> documents{}, indices{};
    size_t count = 0;
    for (uint32_t i = 0; i < owner.authority.roots.size(); ++i) {
        const auto& root = owner.authority.roots[i];
        if (!owner.allocations[i].owns_root || !root.source.document || root.source.object.type == ObjectType::area) { continue; }
        const auto receipt = std::ranges::find(owner.blueprints.roots, root.source.document, &CatalogBlueprintRoot::document);
        if (receipt == owner.blueprints.roots.end() || receipt->object != root.source.object) {
            ERRARE("[server/catalog-views] release document={} object={}", root.source.document, root.source.object.to_ull());
            error = error_with_context("Catalog blueprint registration does not match its owner");
            return false;
        }
        if (!root.pins && !owner.allocations[i].authoring_retained) {
            documents[count] = root.source.document;
            indices[count++] = i;
        }
    }
    if (!release_catalog_previews(owner, error)) { return false; }
    if (count) {
        if (!release_catalog_blueprints(owner.blueprints, std::span{documents}.first(count), error)) { return false; }
        for (size_t i = 0; i < count; ++i) {
            owner.authority.roots[indices[i]] = {};
            owner.allocations[indices[i]] = {};
            owner.area_source_digests[indices[i]].clear();
        }
    }
    std::array<ObjectHandle, view_root_limit> live_borrowed_handles{};
    std::array<uint32_t, view_root_limit> live_borrowed_slots{};
    size_t live_borrowed_count = 0;
    for (uint32_t i = 0; i < owner.authority.roots.size(); ++i) {
        const auto& root = owner.authority.roots[i];
        if (!root.source.document || root.pins || owner.allocations[i].authoring_retained) { continue; }
        if (owner.allocations[i].owns_root) {
            release(owner, i);
        } else if (owner.allocations[i].live_sim_borrowed && root.source.object.type == ObjectType::area) {
            live_borrowed_handles[live_borrowed_count] = root.source.object;
            live_borrowed_slots[live_borrowed_count++] = i;
        }
    }
    if (live_borrowed_count) {
        for (size_t offset = 0; offset < live_borrowed_count; offset += view_batch_limit) {
            const size_t chunk = std::min<size_t>(view_batch_limit, live_borrowed_count - offset);
            if (!unregister_view_roots(owner.authority,
                    std::span{live_borrowed_handles}.subspan(offset, chunk), error)) {
                return false;
            }
            for (size_t k = 0; k < chunk; ++k) {
                const uint32_t slot = live_borrowed_slots[offset + k];
                owner.allocations[slot] = {};
                owner.area_source_digests[slot].clear();
            }
        }
    }
    return true;
}

bool evict_catalog_documents(CatalogViews& owner, std::span<const uint32_t> documents, std::string& error)
{
    ERRARE("[server/catalog-views] evict documents={} generation={}", documents.size(), owner.authority.service_generation);
    error.clear();
    if (owner.authority.service_generation != kernel::services().generation()) {
        error = error_with_context("Cannot evict catalog views across kernel generations");
        return false;
    }
    std::array<uint32_t, view_root_limit> bp_docs{}, bp_slots{};
    size_t bp_count = 0;
    for (uint32_t i = 0; i < owner.authority.roots.size(); ++i) {
        const auto& root = owner.authority.roots[i];
        if (!owner.allocations[i].owns_root || !root.source.document) { continue; }
        if (std::ranges::find(documents, root.source.document) == documents.end()) { continue; }
        owner.allocations[i].authoring_retained = false;
        if (root.source.object.type == ObjectType::area) {
            release(owner, i);
        } else {
            bp_docs[bp_count] = root.source.document;
            bp_slots[bp_count++] = i;
        }
    }
    // Synchronize resource_generation on retained blueprint pools after refresh_module_resources().
    const auto res_gen = kernel::resman().generation();
    if (owner.blueprints.world) { owner.blueprints.resource_generation = res_gen; }
    if (owner.preview_blueprints.world) { owner.preview_blueprints.resource_generation = res_gen; }
    for (auto& preview : owner.authority.previews) {
        if (preview.parent != ObjectHandle{}) { preview.resource_generation = res_gen; }
    }
    if (!release_catalog_previews(owner, error)) { return false; }
    if (bp_count) {
        if (!release_catalog_blueprints(owner.blueprints, std::span{bp_docs}.first(bp_count), error)) { return false; }
        for (size_t i = 0; i < bp_count; ++i) {
            owner.authority.roots[bp_slots[i]] = {};
            owner.allocations[bp_slots[i]] = {};
            owner.area_source_digests[bp_slots[i]].clear();
        }
    }
    return true;
}

} // namespace nw::server
