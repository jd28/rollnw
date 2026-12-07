#include "catalog_blueprints.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/ProfileNativeSupport.hpp"
#include "../objects/Item.hpp"
#include "../objects/ObjectManager.hpp"
#include "../resources/ResourceManager.hpp"
#include "../resources/StaticDirectory.hpp"
#include "../serialization/Gff.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"

#include <absl/container/flat_hash_map.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <memory>
#include <numeric>
#include <stdexcept>

namespace nw::server {
struct CatalogBlueprintDocument {
    nlohmann::json json;
    std::unique_ptr<Gff> gff;
};

CatalogBlueprintSources::CatalogBlueprintSources() = default;
CatalogBlueprintSources::CatalogBlueprintSources(uint64_t world, uint64_t generation, uint64_t services, uint64_t resources)
    : data_{world, generation, services, resources}
{
}
CatalogBlueprintSources::~CatalogBlueprintSources() = default;
CatalogBlueprintSources::CatalogBlueprintSources(CatalogBlueprintSources&&) noexcept = default;
CatalogBlueprintSources& CatalogBlueprintSources::operator=(CatalogBlueprintSources&&) noexcept = default;

namespace {
using Json = nlohmann::json;

ObjectType blueprint_type(Resource resource)
{
    const auto type = serial_id_to_obj_type(ResourceType::to_string(resource.type));
    switch (type) {
    case ObjectType::creature:
    case ObjectType::door:
    case ObjectType::encounter:
    case ObjectType::item:
    case ObjectType::placeable:
    case ObjectType::sound:
    case ObjectType::store:
    case ObjectType::trigger:
    case ObjectType::waypoint:
        return type;
    default:
        throw std::runtime_error(error_with_context("Unsupported catalog blueprint type"));
    }
}

uint32_t fixed_blueprint_bytes(ObjectType type, smalls::Runtime& runtime)
{
    uint32_t bytes = 0;
    std::string error;
    const bool measured = measure_workspace_object_layouts(runtime, {&type, 1}, {&bytes, 1}, error);
    require_with_context(measured, error);
    return bytes;
}

struct ParsedBlueprint {
    CatalogBlueprintDocument document;
    std::vector<Resref> references;
    WorkspaceBlueprintCost cost;
};

ParsedBlueprint parse_blueprint(const ResourceData& source, std::string_view path,
    LegacyBlueprintGffLimits& remaining, bool project_source, std::string& error)
{
    ParsedBlueprint result;
    const auto type = blueprint_type(source.name);
    const auto before = remaining;
    if (source.bytes.size() >= 3 && string::icmp(source.bytes.string_view().substr(0, 3), ResourceType::to_string(source.name.type))) {
        ResourceLayer layer = ResourceLayer::unknown;
        if (!project_source) {
            (void)kernel::resman().resource_layers(std::span{&source.name, 1}, std::span{&layer, 1});
        }
        const bool installed_asset = layer == ResourceLayer::module_dependency || layer == ResourceLayer::base;
        require_with_context(installed_asset, "Native JSON blueprint required; legacy GFF is allowed only from installed HAK/base resources");
        GffHeader header;
        require_with_context(source.bytes.read_at(0, &header, sizeof(header)), "Truncated blueprint GFF header");
        const uint64_t entries = uint64_t{header.struct_count} + header.field_count + header.label_count
            + header.field_idx_count / 4 + header.list_idx_count / 4;
        ERRARE("[server/blueprints] GFF table entries={} remaining={}", entries, remaining.entries);
        require_with_context(entries <= remaining.entries, "Blueprint GFF table allocation budget exceeded");
        result.document.gff = std::make_unique<Gff>(source.copy());
        const auto* gff_hooks = active_legacy_gff_hooks();
        require_with_context(gff_hooks && gff_hooks->read_blueprint_gff_references,
            "Legacy GFF blueprint compatibility is not available for the active profile");
        const LegacyBlueprintGffSource input{result.document.gff.get(), path};
        if (!gff_hooks->read_blueprint_gff_references(std::span{&input, 1}, remaining, std::span{&result.references, 1}, error)) {
            throw std::runtime_error(error_with_context(error));
        }
    } else {
        result.document.json = Json::parse(source.bytes.string_view(), [&](int depth, Json::parse_event_t event, Json& parsed) {
            require_with_context(depth <= catalog_blueprint_json_depth_limit && remaining.entries,
                "Blueprint JSON complexity exceeds limit");
            --remaining.entries;
            if (event == Json::parse_event_t::key || (event == Json::parse_event_t::value && parsed.is_string())) {
                const auto bytes = parsed.get_ref<const Json::string_t&>().size();
                ERRARE("[server/blueprints] JSON payload_bytes={} remaining={}", bytes, remaining.payload_bytes);
                require_with_context(bytes <= remaining.payload_bytes, "Blueprint JSON payload byte budget exceeded");
                remaining.payload_bytes -= static_cast<uint32_t>(bytes);
            }
            return true;
        });
        const WorkspaceBlueprintSource input{&result.document.json, type, path};
        if (!read_workspace_blueprint_references(std::span{&input, 1}, std::span{&result.references, 1}, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        require_with_context(result.references.size() <= remaining.references, "Blueprint closure reference budget exceeded");
        remaining.references -= static_cast<uint32_t>(result.references.size());
    }
    result.cost.source_bytes = static_cast<uint32_t>(source.bytes.size());
    result.cost.payload_bytes = before.payload_bytes - remaining.payload_bytes;
    result.cost.entries = before.entries - remaining.entries;
    return result;
}

uint32_t find_blueprint(const CatalogBlueprints& owner, uint32_t document)
{
    for (uint32_t i = 0; i < owner.roots.size(); ++i) {
        if (owner.roots[i].document == document) { return i; }
    }
    return UINT32_MAX;
}

void check_resident_counts(std::span<const WorkspaceBlueprintCount> counts)
{
    uint64_t objects = 0, source = 0, payload = 0, entries = 0, fixed = 0;
    for (size_t i = 0; i < counts.size(); ++i) {
        const auto& count = counts[i];
        require_with_context(count.objects && count.cost.source_bytes && count.cost.fixed_bytes
                && count.depth <= workspace_graph_depth_limit,
            "Invalid resident blueprint count");
        objects += count.objects;
        source += count.cost.source_bytes;
        payload += count.cost.payload_bytes;
        entries += count.cost.entries;
        fixed += count.cost.fixed_bytes;
        ERRARE("[server/blueprints] resident index={} objects={} source_bytes={} payload_bytes={} entries={} fixed_bytes={}",
            i, objects, source, payload, entries, fixed);
        ERRARE("[server/blueprints] object_limit={} byte_limit={} entry_limit={}",
            workspace_binding_limit, workspace_blueprint_bytes_limit, workspace_blueprint_entries_limit);
        require_with_context(objects <= workspace_binding_limit && source <= workspace_blueprint_bytes_limit
                && payload <= workspace_blueprint_bytes_limit && entries <= workspace_blueprint_entries_limit
                && fixed <= workspace_blueprint_bytes_limit,
            "Resident blueprint budget exceeded");
    }
}

template <typename Archive>
bool deserialize_blueprint(ObjectBase* object, const Archive& archive)
{
    constexpr auto profile = SerializationProfile::blueprint;
    switch (object->handle().type) {
    case ObjectType::creature:
        return deserialize(object->as_creature(), archive, profile);
    case ObjectType::door:
        return deserialize(object->as_door(), archive, profile);
    case ObjectType::encounter:
        return deserialize(object->as_encounter(), archive, profile);
    case ObjectType::item:
        return deserialize(object->as_item(), archive, profile);
    case ObjectType::placeable:
        return deserialize(object->as_placeable(), archive, profile);
    case ObjectType::sound:
        return deserialize(object->as_sound(), archive, profile);
    case ObjectType::store:
        return deserialize(object->as_store(), archive, profile);
    case ObjectType::trigger:
        return deserialize(object->as_trigger(), archive, profile);
    case ObjectType::waypoint:
        return deserialize(object->as_waypoint(), archive, profile);
    default:
        return false;
    }
}

struct BlueprintNode {
    uint32_t source = 0, first_child = 0;
    ObjectHandle object{};
};

void bind_blueprints(std::span<const BlueprintNode> nodes, const CatalogBlueprintData& sources)
{
    auto& objects = kernel::objects();
    for (const auto& node : nodes) {
        auto* object = objects.get_object_base(node.object);
        const auto& edges = sources.references[node.source];
        size_t next = 0;
        ERRARE("[server/blueprints] bind source={} object={} children={}", node.source, node.object.to_ull(), edges.size());
        const auto bind = [&](auto& slot) {
            ERRARE("[server/blueprints] child ordinal={}", next);
            require_with_context(next < edges.size() && slot.template is<Resref>(), "Unexpected native blueprint child");
            const auto& child = nodes[node.first_child + next];
            require_with_context(child.source == edges[next] && child.object.type == ObjectType::item
                    && slot.template as<Resref>() == sources.sources[child.source].name.resref,
                "Native blueprint reference mismatch");
            slot = child.object;
            ++next;
        };
        const auto inventory = [&](Inventory& items) {
            require_with_context(items.owner == object, "Native blueprint inventory owner mismatch");
            for (auto& item : items.items) {
                bind(item.item);
            }
        };
        if (auto* items = objects.components().find_inventory(*object)) { inventory(*items); }
        if (auto* creature = object->as_creature()) {
            require_with_context(creature->equipment.owner_ == creature, "Native blueprint equipment owner mismatch");
            for (auto& item : creature->equipment.equips) {
                if (item.empty()) { continue; }
                if (item.is<Resref>() && !item.as<Resref>().length()) { continue; }
                if (item.is<ObjectHandle>() && item.as<ObjectHandle>() == ObjectHandle{}) { continue; }
                bind(item);
            }
        }
        if (auto* store = objects.components().find_store_inventory(*object)) {
            inventory(store->armor);
            inventory(store->miscellaneous);
            inventory(store->potions);
            inventory(store->rings);
            inventory(store->weapons);
        }
        require_with_context(next == edges.size(), "Native blueprint omitted expected children");
    }
}

void read_blueprint_dependencies(CatalogBlueprintData& staged, std::vector<CatalogBlueprintDocument>& images,
    std::span<const std::string_view> paths, size_t project_roots, std::string& error)
{
    auto& resources = kernel::resman();
    size_t bytes = 0;
    for (const auto& source : staged.sources) {
        bytes += source.bytes.size();
    }
    absl::flat_hash_map<Resource, uint32_t> dependencies;
    std::array<uint32_t, static_cast<size_t>(ObjectType::player) + 1> fixed_bytes{};
    LegacyBlueprintGffLimits remaining{workspace_binding_limit, workspace_blueprint_entries_limit, workspace_blueprint_bytes_limit};
    for (size_t i = 0; i < staged.sources.size(); ++i) {
        const auto key = staged.sources[i].name;
        const auto path = i < paths.size() ? std::string{paths[i]} : key.filename();
        ERRARE("[server/blueprints] source={} resource='{}' bytes={} acquired={}", i, std::string_view{path}, staged.sources[i].bytes.size(), bytes);
        try {
            auto parsed = parse_blueprint(staged.sources[i], path, remaining, i < project_roots, error);
            auto references = std::move(parsed.references);
            auto cost = parsed.cost;
            images.push_back(std::move(parsed.document));
            const auto type = blueprint_type(key);
            auto& fixed = fixed_bytes.at(static_cast<size_t>(type));
            if (!fixed) { fixed = fixed_blueprint_bytes(type, kernel::runtime()); }
            cost.fixed_bytes = fixed;
            staged.costs.push_back(cost);
            std::vector<Resource> missing;
            for (const auto reference : references) {
                const Resource item{reference, ResourceType::uti};
                if (dependencies.try_emplace(item, UINT32_MAX).second) { missing.push_back(item); }
            }
            require_with_context(missing.size() <= workspace_binding_limit - staged.sources.size(), "Blueprint closure source limit exceeded");
            for (size_t first = 0; first < missing.size(); first += browser_request_limit) {
                const auto count = std::min(size_t{browser_request_limit}, missing.size() - first);
                std::array<ResourceData, browser_request_limit> acquired;
                if (!resources.read_resources(std::span{missing}.subspan(first, count), workspace_blueprint_bytes_limit - bytes,
                        std::span{acquired}.first(count), error)) { throw std::runtime_error(error_with_context(error)); }
                for (size_t n = 0; n < count; ++n) {
                    auto& source = acquired[n];
                    bytes += source.bytes.size();
                    dependencies.at(source.name) = static_cast<uint32_t>(staged.sources.size());
                    staged.sources.push_back(std::move(source));
                }
            }
            auto& edges = staged.references.emplace_back();
            edges.reserve(references.size());
            for (const auto reference : references) {
                edges.push_back(dependencies.at({reference, ResourceType::uti}));
            }
        } catch (const std::exception& ex) {
            throw std::runtime_error(error_with_context(ex.what()));
        }
    }
    std::vector<uint32_t> root_indices(paths.size());
    std::iota(root_indices.begin(), root_indices.end(), 0u);
    staged.counts.resize(paths.size());
    if (!count_workspace_blueprint_objects(staged.references, staged.costs, root_indices, staged.counts, error)) {
        std::string roots;
        for (size_t i = 0; i < paths.size(); ++i) {
            roots += fmt::format("root={} resource='{}'; ", i, paths[i]);
        }
        ERRARE("[server/blueprints] counted roots {}", std::string_view{roots});
        throw std::runtime_error(error_with_context(error));
    }
}
} // namespace

bool read_catalog_blueprints(const BrowserCatalog& catalog, std::span<const uint32_t> ids,
    CatalogBlueprintSources& output, std::string& error)
{
    ERRARE("[server/blueprints] acquire world={} generation={} roots={}", catalog.world, catalog.generation, ids.size());
    error.clear();
    try {
        require_with_context(ids.size() <= browser_request_limit && catalog.world && catalog.generation
                && catalog.resources.size() == catalog.sources.size() && catalog.resources.size() <= browser_catalog_limit,
            "Invalid blueprint catalog/batch");
        auto& resources = kernel::resman();
        require_with_context(resources.is_frozen(), "Blueprint resource registry is not frozen");
        CatalogBlueprintSources prepared;
        auto& staged = prepared.data_;
        staged.world = catalog.world;
        staged.generation = catalog.generation;
        staged.service_generation = kernel::services().generation();
        staged.resource_generation = resources.generation();
        staged.documents.assign(ids.begin(), ids.end());
        staged.sources.resize(ids.size());
        for (size_t i = 0; i < ids.size(); ++i) {
            const auto id = ids[i];
            ERRARE("[server/blueprints] root={} document={}", i, id);
            require_with_context(id && id <= catalog.resources.size() && std::find(ids.begin(), ids.begin() + i, id) == ids.begin() + i,
                "Unknown or repeated catalog blueprint");
            const auto& row = catalog.resources[id - 1];
            ERRARE("[server/blueprints] path='{}' type={} format='{}' bytes={}", std::string_view{row.path}, row.type, std::string_view{row.format}, row.size);
            require_with_context(row.id == id && valid_catalog_path(row.path) && row.size
                    && row.format == "json" && row.path.ends_with(".json"),
                "Invalid catalog blueprint source");
            const auto key = Resource::from_path(path_from_string(row.path));
            require_with_context(key.valid() && static_cast<uint32_t>(key.type) == row.type, "Catalog blueprint path/type mismatch");
            (void)blueprint_type(key);
            staged.sources[i].name = key;
        }
        std::array<std::string, browser_request_limit> roots;
        if (!read_catalog_resources(catalog, ids, std::span{roots}.first(ids.size()), error)) { throw std::runtime_error(error_with_context(error)); }
        for (size_t i = 0; i < ids.size(); ++i) {
            auto& source = staged.sources[i];
            ERRARE("[server/blueprints] root={} path='{}' format='{}'", ids[i], std::string_view{catalog.resources[ids[i] - 1].path}, std::string_view{catalog.resources[ids[i] - 1].format});
            source.bytes.append(roots[i].data(), roots[i].size());
            std::string{}.swap(roots[i]);
        }

        std::array<std::string_view, browser_request_limit> paths;
        for (size_t i = 0; i < ids.size(); ++i) {
            paths[i] = catalog.resources[ids[i] - 1].path;
        }
        read_blueprint_dependencies(staged, prepared.parsed_, std::span{paths}.first(ids.size()), ids.size(), error);
        require_with_context(catalog.world == staged.world && catalog.generation == staged.generation
                && kernel::services().generation() == staged.service_generation && resources.is_frozen() && resources.generation() == staged.resource_generation,
            "Blueprint source generations changed during acquisition");
        output = std::move(prepared);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_resource_blueprints(uint64_t world, uint64_t generation,
    std::span<const BlueprintResourceRoot> input, CatalogBlueprintSources& output, std::string& error)
{
    ERRARE("[server/blueprints] acquire resources world={} generation={} roots={}", world, generation, input.size());
    error.clear();
    try {
        require_with_context(world && generation && input.size() <= browser_request_limit, "Invalid resource blueprint epoch or batch");
        auto& resources = kernel::resman();
        require_with_context(resources.is_frozen(), "Blueprint resource registry is not frozen");
        CatalogBlueprintSources prepared{world, generation, kernel::services().generation(), resources.generation()};
        auto& staged = prepared.data_;
        std::array<Resource, browser_request_limit> keys;
        std::array<std::string, browser_request_limit> names;
        std::array<std::string_view, browser_request_limit> paths;
        staged.documents.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[server/blueprints] root={} id={} resource='{}' type={}", i, row.id,
                row.resource.resref.view(), static_cast<uint32_t>(row.resource.type));
            require_with_context(row.id && row.id <= browser_catalog_limit
                    && std::ranges::find(staged.documents, row.id) == staged.documents.end() && row.resource.valid(),
                "Invalid or repeated resource blueprint identity/key");
            (void)blueprint_type(row.resource);
            staged.documents.push_back(row.id);
            keys[i] = row.resource;
            names[i] = row.resource.filename();
            paths[i] = names[i];
        }
        staged.sources.resize(input.size());
        if (!resources.read_resources(std::span{keys}.first(input.size()), catalog_read_bytes_limit, staged.sources, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        read_blueprint_dependencies(staged, prepared.parsed_, std::span{paths}.first(input.size()), 0, error);
        require_with_context(kernel::services().generation() == staged.service_generation && resources.is_frozen()
                && resources.generation() == staged.resource_generation,
            "Blueprint source generations changed during acquisition");
        output = std::move(prepared);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_catalog_blueprint_documents(const BrowserCatalog& catalog, const CatalogBlueprintSources& input,
    std::span<uint32_t> output, std::string& error)
{
    const auto& data = input.data();
    auto& resources = kernel::resman();
    ERRARE("[server/blueprints] resolve documents world={} generation={} sources={}", data.world, data.generation, data.sources.size());
    error.clear();
    try {
        require_with_context(data.world && data.world == catalog.world && data.generation == catalog.generation
                && data.service_generation == kernel::services().generation()
                && data.resource_generation == resources.generation() && resources.is_frozen()
                && catalog.container && catalog.container == resources.module_container(),
            "Stale blueprint source/catalog provenance");
        require_with_context(output.size() == data.sources.size() && output.size() <= workspace_binding_limit
                && catalog.resources.size() == catalog.sources.size() && catalog.resources.size() <= browser_catalog_limit,
            "Invalid blueprint document mapping tables");
        std::vector<uint32_t> staged(output.size());
        absl::flat_hash_map<Resource, const ContainerKey*> requested;
        for (const auto& source : data.sources) {
            const auto* winner = resources.resource_container(source.name);
            require_with_context(winner, "Frozen blueprint resource has no current winner");
            if (winner == catalog.container) { requested.emplace(source.name, nullptr); }
        }
        if (!requested.empty()) {
            require_with_context(dynamic_cast<const StaticDirectory*>(catalog.container),
                "Authored blueprint winner requires a directory module");
            // ResourceRegistry::insert retains the first key visited within a
            // container. Reuse that same frozen enumeration, only for requested
            // module winners; do not guess from catalog sorting or equal bytes.
            catalog.container->visit([&](Resource resource, const ContainerKey* key) {
                const auto found = requested.find(resource);
                if (found != requested.end() && !found->second) { found->second = key; }
            });
            absl::flat_hash_map<const ContainerKey*, uint32_t> documents;
            for (const auto& [resource, key] : requested) {
                ERRARE("[server/blueprints] module resource='{}' type={}", resource.resref.view(), uint32_t(resource.type));
                require_with_context(key, "Winning module blueprint entry is missing");
                documents.emplace(key, 0);
            }
            for (size_t i = 0; i < catalog.sources.size(); ++i) {
                const auto& source = catalog.sources[i];
                const auto found = documents.find(source.key);
                if (found == documents.end()) { continue; }
                const auto& row = catalog.resources[i];
                ERRARE("[server/blueprints] catalog row={} path='{}'", i, std::string_view{row.path});
                const auto* key = static_cast<const nw::detail::StaticDirectoryKey*>(source.key);
                require_with_context(!found->second && row.id == i + 1 && row.format == "json"
                        && row.type == uint32_t(key->name.type) && !source.path.empty()
                        && (path_to_string(source.path) == key->path
                            || path_to_string(std::filesystem::weakly_canonical(source.path)) == key->path),
                    "Winning blueprint catalog entry is inconsistent");
                found->second = row.id;
            }
            for (size_t i = 0; i < data.sources.size(); ++i) {
                const auto found = requested.find(data.sources[i].name);
                if (found == requested.end()) { continue; }
                const auto document = documents.find(found->second);
                require_with_context(document != documents.end() && document->second,
                    "Winning module blueprint is absent from catalog");
                staged[i] = document->second;
            }
        }
        std::copy(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool load_catalog_blueprints(CatalogBlueprints& owner, const CatalogBlueprintSources& input,
    std::span<ObjectHandle> output, std::string& error)
{
    const auto& sources = input.data_;
    const auto& parsed = input.parsed_;
    ERRARE("[server/blueprints] load world={} generation={} roots={}", sources.world, sources.generation, sources.documents.size());
    error.clear();
    std::vector<BlueprintNode> nodes;
    try {
        const auto size = sources.documents.size();
        require_with_context(size <= browser_request_limit && output.size() == size && sources.counts.size() == size
                && (size || sources.sources.empty())
                && sources.sources.size() >= size && sources.sources.size() == sources.costs.size()
                && sources.sources.size() == sources.references.size() && sources.sources.size() == parsed.size()
                && sources.sources.size() <= workspace_binding_limit,
            "Invalid frozen blueprint batch");
        require_with_context(owner.world && owner.generation && owner.world == sources.world && owner.generation == sources.generation
                && owner.service_generation == sources.service_generation && owner.service_generation == kernel::services().generation()
                && owner.resource_generation == sources.resource_generation && owner.resource_generation == kernel::resman().generation()
                && kernel::resman().is_frozen(),
            "Stale frozen blueprint owner or sources");
        auto fixed_bytes = owner.layout_bytes;
        for (size_t i = 0; i < fixed_bytes.size(); ++i) {
            if (!fixed_bytes[i]) { continue; }
            const auto current = fixed_blueprint_bytes(static_cast<ObjectType>(i), kernel::runtime());
            ERRARE("[server/blueprints] object_type={} resident_layout_bytes={} current_layout_bytes={}", i, fixed_bytes[i], current);
            require_with_context(fixed_bytes[i] == current,
                "Resident blueprint profile layout costs changed; release resident roots first");
        }
        // Bytes, reference edges and closure counts were validated together by
        // acquisition and cannot be changed through the prepared batch. Only
        // live reflected layout costs can change between acquisition and load.
        for (size_t i = 0; i < sources.sources.size(); ++i) {
            const auto type = blueprint_type(sources.sources[i].name);
            auto& fixed = fixed_bytes.at(static_cast<size_t>(type));
            if (!fixed) { fixed = fixed_blueprint_bytes(type, kernel::runtime()); }
            ERRARE("[server/blueprints] source={} layout_bytes={} recorded={}", i, fixed, sources.costs[i].fixed_bytes);
            require_with_context(fixed == sources.costs[i].fixed_bytes, "Frozen blueprint source or profile layout costs changed");
        }

        auto& objects = kernel::objects();
        std::array<WorkspaceBlueprintCount, workspace_graph_limit + browser_request_limit> resident_counts;
        size_t occupied = 0;
        for (size_t i = 0; i < owner.roots.size(); ++i) {
            const auto& root = owner.roots[i];
            if (!root.document) {
                require_with_context(root == CatalogBlueprintRoot{}, "Invalid empty blueprint slot");
                continue;
            }
            ERRARE("[server/blueprints] resident slot={} document={} object={}", i, root.document, root.object.to_ull());
            require_with_context(find_blueprint(owner, root.document) == i && objects.valid(root.object)
                    && root.resource.valid() && blueprint_type(root.resource) == root.object.type,
                "Stale, repeated or invalid resident blueprint");
            resident_counts[occupied++] = root.count;
        }
        std::array<ObjectHandle, browser_request_limit> handles;
        std::array<uint32_t, browser_request_limit> missing{}, starts{};
        size_t missing_count = 0, native_count = 0;
        for (size_t i = 0; i < size; ++i) {
            const auto document = sources.documents[i];
            require_with_context(document && document <= browser_catalog_limit
                    && std::find(sources.documents.begin(), sources.documents.begin() + i, document) == sources.documents.begin() + i,
                "Invalid or repeated frozen blueprint document");
            const auto slot = find_blueprint(owner, document);
            if (slot != UINT32_MAX) {
                ERRARE("[server/blueprints] reused root={} resident_resource='{}' type={} requested_resource='{}' type={}", document,
                    owner.roots[slot].resource.resref.view(), static_cast<uint32_t>(owner.roots[slot].resource.type),
                    sources.sources[i].name.resref.view(), static_cast<uint32_t>(sources.sources[i].name.type));
                require_with_context(owner.roots[slot].resource == sources.sources[i].name, "Resident blueprint resource key changed");
                require_with_context(owner.roots[slot].count == sources.counts[i], "Resident blueprint costs changed");
                handles[i] = owner.roots[slot].object;
            } else {
                missing[missing_count] = static_cast<uint32_t>(i);
                resident_counts[occupied + missing_count++] = sources.counts[i];
                native_count += sources.counts[i].objects;
            }
        }
        require_with_context(occupied + missing_count <= owner.roots.size(), "Resident blueprint root limit exceeded");
        check_resident_counts(std::span{resident_counts}.first(occupied + missing_count));
        nodes.reserve(native_count);
        for (size_t n = 0; n < missing_count; ++n) {
            const auto source = missing[n];
            starts[n] = static_cast<uint32_t>(nodes.size());
            nodes.push_back({source});
            for (size_t i = starts[n]; i < nodes.size(); ++i) {
                const auto& children = sources.references[nodes[i].source];
                require_with_context(children.size() <= native_count - nodes.size(), "Blueprint node plan exceeds admitted count");
                nodes[i].first_child = static_cast<uint32_t>(nodes.size());
                for (const auto child : children) {
                    nodes.push_back({child});
                }
            }
            require_with_context(nodes.size() - starts[n] == sources.counts[source].objects, "Blueprint node plan count mismatch");
        }
        for (auto& node : nodes) {
            const auto& source = sources.sources[node.source];
            const auto path = source.name.filename();
            ERRARE("[server/blueprints] deserialize source={} resource='{}'", node.source, std::string_view{path});
            try {
                // Record allocation before propset initialization can throw.
                auto* object = objects.objects_array_.alloc(blueprint_type(source.name));
                require_with_context(object, "Cannot allocate native blueprint");
                node.object = object->handle();
                objects.initialize_new_object(object);
                const auto& value = parsed[node.source];
                require_with_context(value.gff ? deserialize_blueprint(object, value.gff->toplevel()) : deserialize_blueprint(object, value.json),
                    "Native blueprint deserialization failed");
                if (node.source >= size) { object->uuid = {}; }
            } catch (const std::exception& ex) {
                throw std::runtime_error(error_with_context(ex.what()));
            }
        }
        bind_blueprints(nodes, sources);
        std::array<WorkspaceGraphRoot, browser_request_limit> graph_roots;
        for (size_t n = 0; n < missing_count; ++n) {
            graph_roots[n] = {nodes[starts[n]].object, sources.documents[missing[n]], SerializationProfile::blueprint};
        }
        std::vector<WorkspaceGraph> before;
        if (!collect_workspace_graphs(objects, owner.world, std::span{graph_roots}.first(missing_count), before, error)) { throw std::runtime_error(error_with_context(error)); }
        for (size_t n = 0; n < before.size(); ++n) {
            require_with_context(before[n].nodes.size() == sources.counts[missing[n]].objects, "Native blueprint ownership count mismatch");
            for (size_t i = 0; i < before[n].nodes.size(); ++i) {
                require_with_context(before[n].nodes[i].object == nodes[starts[n] + i].object, "Native blueprint ownership order mismatch");
            }
        }
        for (const auto& node : nodes) {
            const auto* object = objects.get_object_base(node.object);
            if (object->tag) { objects.object_tag_map_.insert({object->tag, node.object}); }
        }
        for (auto node = nodes.rbegin(); node != nodes.rend(); ++node) {
            const auto resource = sources.sources[node->source].name;
            ERRARE("[server/blueprints] instantiate source={} resource='{}.{}' object={}", node->source,
                resource.resref.view(), ResourceType::to_string(resource.type), node->object.to_ull());
            require_with_context(objects.get_object_base(node->object)->instantiate(), "Native blueprint instantiation failed");
        }
        std::vector<WorkspaceGraph> after;
        if (!collect_workspace_graphs(objects, owner.world, std::span{graph_roots}.first(missing_count), after, error)) { throw std::runtime_error(error_with_context(error)); }
        for (size_t n = 0; n < before.size(); ++n) {
            require_with_context(before[n].nodes == after[n].nodes, "Blueprint instantiation changed ownership");
        }
        for (size_t i = 0; i < fixed_bytes.size(); ++i) {
            if (!fixed_bytes[i]) { continue; }
            const auto current = fixed_blueprint_bytes(static_cast<ObjectType>(i), kernel::runtime());
            ERRARE("[server/blueprints] object_type={} admitted_layout_bytes={} current_layout_bytes={}", i, fixed_bytes[i], current);
            require_with_context(fixed_bytes[i] == current,
                "Profile layout changed during blueprint loading");
        }
        for (size_t n = 0; n < missing_count; ++n) {
            const auto index = missing[n];
            const auto slot = find_blueprint(owner, 0);
            handles[index] = graph_roots[n].object;
            owner.roots[slot] = {sources.documents[index], handles[index], sources.counts[index], sources.sources[index].name};
        }
        owner.layout_bytes = fixed_bytes;
        std::copy_n(handles.begin(), size, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        for (auto node = nodes.rbegin(); node != nodes.rend(); ++node) {
            kernel::objects().destroy(node->object);
        }
        return false;
    }
}

bool compose_catalog_blueprint_instances(const CatalogBlueprints& owner, const CatalogBlueprintSources& input,
    std::span<const CatalogBlueprintSourceOverlay> overlays, std::span<Json> output, std::string& error)
{
    const auto& data = input.data_;
    ERRARE("[server/blueprints] compose catalog world={} roots={} overlays={}", data.world, data.documents.size(), overlays.size());
    error.clear();
    try {
        require_with_context(owner.world && owner.generation && owner.world == data.world && owner.generation == data.generation
                && owner.service_generation == data.service_generation && data.service_generation == kernel::services().generation()
                && owner.resource_generation == data.resource_generation && data.resource_generation == kernel::resman().generation()
                && kernel::resman().is_frozen(),
            "Stale catalog instance owner or sources");
        require_with_context(output.size() == data.documents.size() && output.size() <= browser_request_limit,
            "Invalid catalog instance output batch");
        require_with_context(overlays.size() <= data.sources.size(), "Catalog instance overlay count exceeds sources");
        for (size_t i = 0; i < overlays.size(); ++i) {
            require_with_context(overlays[i].value && overlays[i].source < data.sources.size()
                    && (!i || overlays[i - 1].source < overlays[i].source)
                    && !input.parsed_[overlays[i].source].gff,
                "Invalid, repeated or legacy catalog instance overlay");
        }
        std::vector<WorkspaceGraphRoot> roots;
        roots.reserve(data.documents.size());
        for (size_t i = 0; i < data.documents.size(); ++i) {
            const auto slot = find_blueprint(owner, data.documents[i]);
            require_with_context(slot != UINT32_MAX, "Catalog instance root is not resident");
            const auto& root = owner.roots[slot];
            require_with_context(root.resource == data.sources[i].name && root.count == data.counts[i],
                "Catalog instance resident source differs");
            roots.push_back({root.object, root.document, SerializationProfile::blueprint});
        }
        std::vector<WorkspaceGraph> graphs;
        const bool collected = collect_workspace_graphs(kernel::objects(), owner.world, roots, graphs, error);
        require_with_context(collected, error);
        std::vector<std::string> paths(data.sources.size());
        std::vector<Json> legacy(data.sources.size());
        std::vector<const Json*> sources(data.sources.size());
        std::array<uint32_t, static_cast<size_t>(ObjectType::player) + 1> layout_bytes{};
        auto overlay = overlays.begin();
        for (size_t i = 0; i < sources.size(); ++i) {
            paths[i] = data.sources[i].name.filename();
            ERRARE("[server/blueprints] compose source={} resource='{}'", i, std::string_view{paths[i]});
            const auto type = blueprint_type(data.sources[i].name);
            auto& fixed = layout_bytes[static_cast<size_t>(type)];
            if (!fixed) { fixed = fixed_blueprint_bytes(type, kernel::runtime()); }
            require_with_context(fixed == data.costs[i].fixed_bytes,
                "Catalog instance profile layout changed");
            if (overlay != overlays.end() && overlay->source == i) {
                sources[i] = overlay->value;
                ++overlay;
            } else if (input.parsed_[i].gff) {
                const auto* gff_hooks = active_legacy_gff_hooks();
                require_with_context(gff_hooks && gff_hooks->gff_to_propset_component_json,
                    "Legacy GFF blueprint compatibility is not available for the active profile");
                std::string convert_error;
                const bool converted = gff_hooks->gff_to_propset_component_json(*input.parsed_[i].gff, legacy[i],
                    &kernel::runtime(), SerializationProfile::blueprint, convert_error);
                require_with_context(converted, convert_error);
                sources[i] = &legacy[i];
            } else {
                sources[i] = &input.parsed_[i].json;
            }
        }
        std::vector<Json> instances(roots.size());
        std::vector<std::vector<WorkspaceBlueprintSource>> source_rows(roots.size());
        std::vector<WorkspaceBlueprintInstanceSource> requests;
        requests.reserve(roots.size());
        for (size_t i = 0; i < roots.size(); ++i) {
            std::vector<uint32_t> indices{static_cast<uint32_t>(i)};
            indices.reserve(graphs[i].nodes.size());
            source_rows[i].reserve(graphs[i].nodes.size());
            for (size_t n = 0; n < indices.size(); ++n) {
                const auto source = indices[n];
                const auto& edges = data.references[source];
                require_with_context(edges.size() <= graphs[i].nodes.size() - indices.size(),
                    "Catalog instance dependency graph changed");
                indices.insert(indices.end(), edges.begin(), edges.end());
                source_rows[i].push_back({sources[source], blueprint_type(data.sources[source].name), paths[source]});
            }
            require_with_context(indices.size() == graphs[i].nodes.size(), "Catalog instance graph lost dependencies");
            const auto captured = object_to_component_propset_json(kernel::objects().get_object_base(roots[i].object),
                instances[i], &kernel::runtime(), SerializationProfile::instance);
            require_with_context(bool(captured), captured.error);
            requests.push_back({&graphs[i], &instances[i], source_rows[i]});
        }
        return compose_workspace_blueprint_instances(owner.world, requests, output, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool release_catalog_blueprints(CatalogBlueprints& owner, std::span<const uint32_t> ids, std::string& error)
{
    ERRARE("[server/blueprints] release world={} roots={}", owner.world, ids.size());
    error.clear();
    try {
        require_with_context(owner.service_generation == kernel::services().generation(), "Cannot release blueprints across kernel generations");
        require_with_context(ids.size() <= owner.roots.size(), "Invalid blueprint release batch");
        std::array<uint32_t, workspace_graph_limit> slots;
        for (size_t i = 0; i < ids.size(); ++i) {
            ERRARE("[server/blueprints] release index={} document={}", i, ids[i]);
            slots[i] = find_blueprint(owner, ids[i]);
            require_with_context(ids[i] && slots[i] != UINT32_MAX && std::find(ids.begin(), ids.begin() + i, ids[i]) == ids.begin() + i
                    && kernel::objects().valid(owner.roots[slots[i]].object),
                "Unknown, stale or repeated blueprint release");
        }
        for (size_t i = 0; i < ids.size(); ++i) {
            kernel::objects().destroy(owner.roots[slots[i]].object);
            owner.roots[slots[i]] = {};
        }
        if (std::ranges::none_of(owner.roots, [](const auto& root) { return root.document != 0; })) { owner.layout_bytes = {}; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
