#include "workspace_lifecycle.hpp"

#include "../formats/Tileset.hpp"
#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../kernel/TilesetRegistry.hpp"
#include "../model/Mdl.hpp"
#include "../objects/Area.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Door.hpp"
#include "../objects/Encounter.hpp"
#include "../objects/Item.hpp"
#include "../objects/Module.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Placeable.hpp"
#include "../objects/Sound.hpp"
#include "../objects/Store.hpp"
#include "../objects/Trigger.hpp"
#include "../objects/Waypoint.hpp"
#include "../resources/ResourceManager.hpp"
#include "../resources/StaticDirectory.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/component_propset_json.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "../util/scope_exit.hpp"
#include "transport_gns.hpp"
#include "workspace_files.hpp"

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <nlohmann/json.hpp>
#include <xxhash/xxh3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <random>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace nw::server {
namespace {
using Json = nlohmann::json;

struct BlueprintKindSpec {
    ObjectType object_type;
    ResourceType::type resource_type;
    std::string_view directory;
    std::string_view area_category;
};

constexpr std::array blueprint_specs{
    BlueprintKindSpec{ObjectType::creature, ResourceType::utc, "blueprints/creatures", "creatures"},
    BlueprintKindSpec{ObjectType::door, ResourceType::utd, "blueprints/doors", "doors"},
    BlueprintKindSpec{ObjectType::encounter, ResourceType::ute, "blueprints/encounters", "encounters"},
    BlueprintKindSpec{ObjectType::item, ResourceType::uti, "blueprints/items", "items"},
    BlueprintKindSpec{ObjectType::placeable, ResourceType::utp, "blueprints/placeables", "placeables"},
    BlueprintKindSpec{ObjectType::sound, ResourceType::uts, "blueprints/sounds", "sounds"},
    BlueprintKindSpec{ObjectType::store, ResourceType::utm, "blueprints/stores", "stores"},
    BlueprintKindSpec{ObjectType::trigger, ResourceType::utt, "blueprints/triggers", "triggers"},
    BlueprintKindSpec{ObjectType::waypoint, ResourceType::utw, "blueprints/waypoints", "waypoints"},
};

constexpr std::array store_sections{"armor", "miscellaneous", "potions", "rings", "weapons"};
constexpr int32_t min_area_dim = 2;
constexpr int32_t max_area_dim = 32;
constexpr int ref_op_version = 1;

const BlueprintKindSpec* find_spec(ResourceType::type type) noexcept
{
    const auto it = std::ranges::find(blueprint_specs, type, &BlueprintKindSpec::resource_type);
    return it == blueprint_specs.end() ? nullptr : &*it;
}

const BlueprintKindSpec* find_spec(ObjectType type) noexcept
{
    const auto it = std::ranges::find(blueprint_specs, type, &BlueprintKindSpec::object_type);
    return it == blueprint_specs.end() ? nullptr : &*it;
}

bool inside(const fs::path& outer, const fs::path& inner)
{
    const auto relative = inner.lexically_relative(outer);
    return !relative.empty() && !relative.is_absolute()
        && std::none_of(relative.begin(), relative.end(), [](const auto& part) { return part == ".."; });
}

std::string trim_ascii(std::string_view value)
{
    size_t first = 0;
    while (first < value.size() && std::isspace(static_cast<unsigned char>(value[first]))) {
        ++first;
    }
    size_t last = value.size();
    while (last > first && std::isspace(static_cast<unsigned char>(value[last - 1]))) {
        --last;
    }
    return std::string{value.substr(first, last - first)};
}

bool validate_resref(std::string_view text, std::string& normalized, std::string& error)
{
    normalized.clear();
    if (text.empty() || text.size() > std::min<size_t>(Resref::maximum_size, 246)) {
        error = "ResRef must contain between 1 and 246 letters, digits, or underscores";
        return false;
    }
    for (unsigned char ch : text) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')) {
            error = "ResRef must contain only letters, digits, or underscores, without a path or extension";
            return false;
        }
        normalized.push_back(static_cast<char>(std::tolower(ch)));
    }
    const bool numbered = normalized.size() == 4
        && (normalized.starts_with("com") || normalized.starts_with("lpt"))
        && normalized[3] >= '1' && normalized[3] <= '9';
    if (numbered || normalized == "con" || normalized == "prn" || normalized == "aux" || normalized == "nul") {
        error = "ResRef is a reserved filesystem name";
        normalized.clear();
        return false;
    }
    return true;
}

std::string read_file_bytes(const fs::path& path)
{
    std::ifstream input{path, std::ios::binary};
    std::string bytes{std::istreambuf_iterator<char>{input}, {}};
    if (!input.is_open() || input.bad()) { throw std::runtime_error("Cannot read file: " + path_to_string(path)); }
    return bytes;
}

void write_file_atomic(const fs::path& destination, std::string_view bytes)
{
    detail::create_workspace_directories(destination.parent_path());
    auto temporary = destination;
    temporary += ".rollnw-tmp-" + detail::workspace_random_token();
    detail::write_workspace_file(temporary, bytes);
    detail::publish_workspace_file(temporary, destination);
}

Json fingerprint(std::string_view bytes)
{
    const auto hash = XXH3_128bits(bytes.data(), bytes.size());
    return Json::array({bytes.size(), hash.low64, hash.high64});
}

std::string make_area_tiles_summary(const Json& area_json)
{
    const Json out = {
        {"width", area_json.at("width")},
        {"height", area_json.at("height")},
        {"tileset", area_json.at("tileset")},
        {"tiles", area_json.at("tiles")},
    };
    return out.dump();
}

std::string sanitize_catalog_label(std::string text, std::string_view fallback)
{
    if (text.empty()) { text = std::string{fallback}; }
    std::replace_if(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; }, ' ');
    if (text.size() > 512) {
        size_t end = 512;
        while (end && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) {
            --end;
        }
        text.resize(end);
    }
    return text;
}

std::string file_catalog_label(const fs::path& path, ResourceType::type type, std::string_view resref)
{
    std::string name;
    switch (type) {
    case ResourceType::caf:
        name = Area::get_name_from_file(path);
        break;
    case ResourceType::utc:
        name = Creature::get_name_from_file(path);
        break;
    case ResourceType::uti:
        name = Item::get_name_from_file(path);
        break;
    case ResourceType::utd:
        name = Door::get_name_from_file(path);
        break;
    case ResourceType::ute:
        name = Encounter::get_name_from_file(path);
        break;
    case ResourceType::utp:
        name = Placeable::get_name_from_file(path);
        break;
    case ResourceType::uts:
        name = Sound::get_name_from_file(path);
        break;
    case ResourceType::utm:
        name = Store::get_name_from_file(path);
        break;
    case ResourceType::utt:
        name = Trigger::get_name_from_file(path);
        break;
    case ResourceType::utw:
        name = Waypoint::get_name_from_file(path);
        break;
    default:
        break;
    }
    return sanitize_catalog_label(std::move(name), resref);
}

bool is_ground_tile_candidate(const Tileset& tileset, size_t index) noexcept
{
    if (index >= tileset.tile_topologies.size() || index >= tileset.grouped_tiles.size()) { return false; }
    const auto& topo = tileset.tile_topologies[index];
    return topo.valid && tileset.grouped_tiles[index] == 0
        && std::ranges::all_of(topo.terrain, [&](int32_t v) { return v == tileset.default_terrain; })
        && std::ranges::all_of(topo.crosser, [](int32_t v) { return v == -1; })
        && std::ranges::all_of(topo.height, [&](int32_t v) { return v == topo.height[0]; });
}

bool model_has_shadow_caster(StringView model)
{
    if (model.empty()) { return false; }
    auto data = kernel::resman().demand(Resource{Resref{model}, ResourceType::mdl});
    if (data.bytes.size() == 0) { return false; }
    const nw::model::Mdl mdl{std::move(data)};
    if (!mdl.valid()) { return false; }
    return std::ranges::any_of(mdl.model.nodes, [](const auto& node) {
        const auto* mesh = dynamic_cast<const nw::model::TrimeshNode*>(node.get());
        return mesh && mesh->render && mesh->shadow && !mesh->vertices.empty() && !mesh->indices.empty();
    });
}

bool collect_ground_tiles(const Tileset& tileset, std::vector<AreaTile>& output)
{
    output.clear();
    if (tileset.default_terrain < 0 || tileset.tile_topologies.size() != tileset.tiles.size()
        || tileset.grouped_tiles.size() != tileset.tiles.size()) { return false; }
    size_t fallback = tileset.tiles.size();
    size_t preferred = tileset.tiles.size();
    for (size_t i = 0; i < tileset.tiles.size(); ++i) {
        if (!is_ground_tile_candidate(tileset, i)) { continue; }
        if (fallback == tileset.tiles.size()) { fallback = i; }
        if (model_has_shadow_caster(tileset.tiles[i].model)) {
            preferred = i;
            break;
        }
    }
    if (fallback == tileset.tiles.size()) { return false; }
    if (preferred == tileset.tiles.size()) { preferred = fallback; }
    const int32_t rel_height = tileset.tile_topologies[preferred].height[0];
    output.reserve(tileset.tiles.size());
    output.push_back(AreaTile{.id = static_cast<int32_t>(preferred)});
    for (size_t i = 0; i < tileset.tiles.size(); ++i) {
        if (i == preferred || !is_ground_tile_candidate(tileset, i)
            || tileset.tile_topologies[i].height[0] != rel_height) { continue; }
        output.push_back(AreaTile{.id = static_cast<int32_t>(i)});
    }
    return true;
}

bool fill_ground_tiles(std::span<AreaTile> output, std::span<const AreaTile> candidates, uint64_t seed) noexcept
{
    if (candidates.empty() || std::ranges::any_of(candidates, [](const AreaTile& c) { return c.id < 0; })) { return false; }
    if (output.empty()) { return true; }
    std::mt19937_64 rng{seed};
    std::uniform_int_distribution<size_t> pick{0, candidates.size() - 1};
    std::uniform_int_distribution<int32_t> orient{0, 3};
    bool has_preferred = false;
    for (auto& tile : output) {
        const size_t idx = pick(rng);
        tile = candidates[idx];
        tile.orientation = orient(rng);
        has_preferred = has_preferred || idx == 0;
    }
    std::uniform_int_distribution<size_t> slot{0, output.size() - 1};
    if (!has_preferred) {
        auto& tile = output[slot(rng)];
        tile = candidates.front();
        tile.orientation = orient(rng);
    }
    if (output.size() > 1) {
        const auto alt = std::ranges::find_if(candidates, [&](const AreaTile& c) { return c.id != candidates.front().id; });
        if (alt != candidates.end() && std::ranges::all_of(output, [&](const AreaTile& t) { return t.id == candidates.front().id; })) {
            auto& tile = output[slot(rng)];
            tile = *alt;
            tile.orientation = orient(rng);
        } else if (alt == candidates.end() && std::ranges::all_of(output, [&](const AreaTile& t) { return t.orientation == output.front().orientation; })) {
            output.back().orientation = (output.front().orientation + 1) % 4;
        }
    }
    return true;
}

uint64_t area_tile_seed(std::string_view resref, StringView tileset, int32_t width, int32_t height)
{
    std::string material;
    material.reserve(resref.size() + tileset.size() + 24);
    material.append(resref);
    material.push_back('\0');
    material.append(tileset);
    material.push_back('\0');
    material.append(std::to_string(width));
    material.push_back('x');
    material.append(std::to_string(height));
    return XXH3_64bits(material.data(), material.size());
}

ObjectBase* allocate_object(ObjectType type)
{
    switch (type) {
    case ObjectType::creature:
        return kernel::objects().make<Creature>();
    case ObjectType::door:
        return kernel::objects().make<Door>();
    case ObjectType::encounter:
        return kernel::objects().make<Encounter>();
    case ObjectType::item:
        return kernel::objects().make<Item>();
    case ObjectType::placeable:
        return kernel::objects().make<Placeable>();
    case ObjectType::sound:
        return kernel::objects().make<Sound>();
    case ObjectType::store:
        return kernel::objects().make<Store>();
    case ObjectType::trigger:
        return kernel::objects().make<Trigger>();
    case ObjectType::waypoint:
        return kernel::objects().make<Waypoint>();
    case ObjectType::area:
        return kernel::objects().make<Area>();
    default:
        return nullptr;
    }
}

void strip_blueprint_identity(Json& value)
{
    if (value.is_object() && value.contains("object") && value["object"].is_object()) {
        value["object"].erase("uuid");
    }
}

bool snapshot_object_json(ObjectHandle handle, SerializationProfile profile, Json& value, std::string& error)
{
    auto* object = kernel::objects().get_object_base(handle);
    if (!object || !find_spec(handle.type)) {
        error = "Blueprint source is unavailable, stale, or unsupported";
        return false;
    }
    const auto res = object_to_component_propset_json(object, value, &kernel::runtime(), profile);
    error = res.error;
    return res.ok;
}

template <typename T>
bool load_blueprint_json_snapshot(Resource resource, Json& value, std::string& error)
{
    auto data = kernel::resman().demand(resource);
    if (data.bytes.size() == 0) {
        error = "Missing blueprint: " + resource.filename();
        return false;
    }
    auto* obj = kernel::objects().make<T>();
    if (!obj) {
        error = "Failed to allocate blueprint object";
        return false;
    }
    const auto handle = obj->handle();
    auto cleanup = scope_exit([&] {
        if (kernel::objects().valid(handle)) { kernel::objects().destroy(handle); }
    });
    bool loaded = false;
    if (string::startswith(data.bytes.string_view(), T::serial_id)) {
        Gff archive{std::move(data)};
        loaded = archive.valid() && deserialize(obj, archive.toplevel(), SerializationProfile::blueprint);
    } else {
        const auto parsed = Json::parse(data.bytes.string_view());
        loaded = deserialize(obj, parsed, SerializationProfile::blueprint);
    }
    if (!loaded) {
        error = "Failed to load blueprint: " + resource.filename();
        return false;
    }
    if (!snapshot_object_json(handle, SerializationProfile::blueprint, value, error)) { return false; }
    if (value.at("object").at("resref").get<Resref>() != resource.resref) {
        error = "Blueprint key and internal ResRef disagree: " + resource.filename();
        return false;
    }
    strip_blueprint_identity(value);
    return true;
}

std::vector<Resource> blueprint_item_deps(const Json& value)
{
    std::vector<Resource> result;
    const auto& components = value.at("components");
    if (const auto inv = components.find("inventory"); inv != components.end()) {
        if (!inv->is_array()) { throw std::runtime_error("Blueprint inventory must be an array"); }
        for (const auto& row : *inv) {
            const auto ref = row.at("item").get<std::string>();
            if (ref.empty()) { throw std::runtime_error("Empty inventory blueprint reference"); }
            result.emplace_back(ref, ResourceType::uti);
        }
    }
    if (const auto eq = components.find("equipment"); eq != components.end() && !eq->is_null()) {
        if (!eq->is_object()) { throw std::runtime_error("Blueprint equipment must be an object"); }
        for (const auto& ref : *eq) {
            const auto text = ref.get<std::string>();
            if (text.empty()) { throw std::runtime_error("Empty equipment blueprint reference"); }
            result.emplace_back(text, ResourceType::uti);
        }
    }
    if (const auto st = components.find("store_inventory"); st != components.end() && st->is_object()) {
        for (const auto* sec : store_sections) {
            if (!st->contains(sec) || !st->at(sec).is_array()) { continue; }
            for (const auto& row : st->at(sec)) {
                const auto ref = row.at("item").get<std::string>();
                if (ref.empty()) { throw std::runtime_error("Empty store blueprint reference"); }
                result.emplace_back(ref, ResourceType::uti);
            }
        }
    }
    return result;
}

bool snapshot_blueprint_closure(Resource root, absl::flat_hash_map<Resource, Json>& out, std::string& error)
{
    out.clear();
    error.clear();
    try {
        Json root_json;
        bool ok = false;
        switch (root.type) {
        case ResourceType::utc:
            ok = load_blueprint_json_snapshot<Creature>(root, root_json, error);
            break;
        case ResourceType::utd:
            ok = load_blueprint_json_snapshot<Door>(root, root_json, error);
            break;
        case ResourceType::ute:
            ok = load_blueprint_json_snapshot<Encounter>(root, root_json, error);
            break;
        case ResourceType::uti:
            ok = load_blueprint_json_snapshot<Item>(root, root_json, error);
            break;
        case ResourceType::utp:
            ok = load_blueprint_json_snapshot<Placeable>(root, root_json, error);
            break;
        case ResourceType::uts:
            ok = load_blueprint_json_snapshot<Sound>(root, root_json, error);
            break;
        case ResourceType::utm:
            ok = load_blueprint_json_snapshot<Store>(root, root_json, error);
            break;
        case ResourceType::utt:
            ok = load_blueprint_json_snapshot<Trigger>(root, root_json, error);
            break;
        case ResourceType::utw:
            ok = load_blueprint_json_snapshot<Waypoint>(root, root_json, error);
            break;
        default:
            error = "Unsupported blueprint type";
            break;
        }
        if (!ok) { return false; }
        out.emplace(root, std::move(root_json));
        struct Frame {
            Resource key;
            std::vector<Resource> children;
            size_t next = 0;
        };
        std::vector<Frame> stack{{root, blueprint_item_deps(out.at(root)), 0}};
        absl::flat_hash_set<Resource> active{root};
        absl::flat_hash_set<Resource> complete;
        while (!stack.empty()) {
            auto& top = stack.back();
            if (top.next == top.children.size()) {
                active.erase(top.key);
                complete.insert(top.key);
                stack.pop_back();
                continue;
            }
            const Resource child = top.children[top.next++];
            if (active.contains(child)) {
                error = "Cyclic blueprint dependency: " + child.filename();
                out.clear();
                return false;
            }
            if (complete.contains(child)) { continue; }
            if (!out.contains(child)) {
                Json child_json;
                if (!load_blueprint_json_snapshot<Item>(child, child_json, error)) {
                    out.clear();
                    return false;
                }
                out.emplace(child, std::move(child_json));
            }
            active.insert(child);
            stack.push_back({child, blueprint_item_deps(out.at(child)), 0});
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        out.clear();
        return false;
    }
}

bool validate_lossless_nested_items(ObjectHandle source, absl::flat_hash_map<Resource, Json>& saved_items, std::string& error)
{
    std::vector<ObjectHandle> pending{source};
    absl::flat_hash_set<uint64_t> visited;
    for (size_t i = 0; i < pending.size(); ++i) {
        const auto h = pending[i];
        if (!visited.insert(h.to_ull()).second) {
            error = "Repeated or cyclic item ownership in blueprint source";
            return false;
        }
        auto* obj = kernel::objects().get_object_base(h);
        if (!obj) {
            error = "Stale nested blueprint object";
            return false;
        }
        if (i != 0) {
            const Resource res{obj->resref, ResourceType::uti};
            if (!res.valid()) {
                error = "Nested item has no blueprint reference; save the item as a blueprint first";
                return false;
            }
            if (!saved_items.contains(res)) {
                Json saved_json;
                if (!load_blueprint_json_snapshot<Item>(res, saved_json, error)) { return false; }
                saved_items.emplace(res, std::move(saved_json));
            }
            Json actual;
            if (!snapshot_object_json(h, SerializationProfile::blueprint, actual, error)) { return false; }
            strip_blueprint_identity(actual);
            if (actual != saved_items.at(res)) {
                error = "Nested item " + res.filename() + " has edits that blueprint references cannot preserve; update or save that item first";
                return false;
            }
        }
        const auto append = [&](const auto& entry) {
            if (entry.template is<ObjectHandle>()) {
                pending.push_back(entry.template as<ObjectHandle>());
            } else if (entry.template is<Resref>() && !entry.template as<Resref>().empty()) {
                const Resource r{entry.template as<Resref>(), ResourceType::uti};
                if (!kernel::resman().contains(r)) { error = "Missing nested item blueprint: " + r.filename(); }
            }
        };
        if (const auto* inv = kernel::objects().components().find_inventory(*obj)) {
            for (const auto& row : inv->items) {
                append(row.item);
            }
        }
        if (auto* cr = obj->as_creature()) {
            for (const auto& eq : cr->equipment.equips) {
                append(eq);
            }
        }
        if (auto* st = obj->as_store()) {
            const auto& si = st->inventory();
            for (const auto* bag : {&si.armor, &si.miscellaneous, &si.potions, &si.rings, &si.weapons}) {
                for (const auto& row : bag->items) {
                    append(row.item);
                }
            }
        }
        if (!error.empty()) { return false; }
    }
    return true;
}

fs::path resolve_module_root(const fs::path& project, std::string& error)
{
    auto& resources = kernel::resman();
    if (!resources.module_container() || resources.module_format() != ModuleResourceFormat::native_json) {
        error = "Lifecycle operations require an active native JSON project";
        return {};
    }
    const auto canonical_project = fs::canonical(project);
    const auto root = fs::canonical(fs::path{resources.module_container()->path()});
    if (fs::exists(root / "package.json")) {
        error = "Lifecycle operations require a flat module resource namespace";
        return {};
    }
    if (!inside(canonical_project, root)) {
        error = "Active module resources are outside this project";
        return {};
    }
    return root;
}

fs::path resolve_target_directory(const fs::path& project, const fs::path& root, std::string_view dir_text, std::string& error)
{
    fs::path candidate = dir_text.empty() ? root : fs::path{dir_text};
    if (candidate.is_absolute()) {
        error = "Destination directory must be relative to the project";
        return {};
    }
    // Accept either project-relative ("shared/areas") or module-root-relative ("areas").
    const auto canonical_project = fs::canonical(project);
    const auto root_rel = root.lexically_relative(canonical_project).generic_string();
    fs::path full = (!root_rel.empty() && (dir_text == root_rel || dir_text.starts_with(root_rel + "/")))
        ? (canonical_project / candidate)
        : (root / candidate);
    if (!fs::exists(full)) {
        // Allow creating standard subdirectories inside root (e.g., blueprints/items).
        const auto normalized = full.lexically_normal();
        if (!inside(root, normalized) && normalized != root) {
            error = "Destination directory must be inside the loaded module resource root";
            return {};
        }
        detail::create_workspace_directories(normalized);
        full = normalized;
    }
    const auto canonical_dir = fs::canonical(full);
    if (canonical_dir != root && !inside(root, canonical_dir)) {
        error = "Destination directory must be inside the loaded module resource root";
        return {};
    }
    if (!fs::is_directory(canonical_dir)) {
        error = "Destination path is not a directory";
        return {};
    }
    return canonical_dir;
}

bool refresh_and_publish(WorkspaceLifecycleBindings& b,
    std::span<const ResourcePatchRow> patches,
    std::span<const CatalogResource> added_meta,
    std::span<const CatalogSource> added_sources,
    std::span<const uint32_t> removed_ids,
    std::span<const CatalogDerivedUpdate> derived,
    std::string& error)
{
    std::string wire;
    if (!publish_catalog_topology(*b.catalog, patches, added_meta, added_sources, removed_ids, derived, wire, error)) {
        return false;
    }
    if (b.transport && b.transport->sockets) {
        if (!broadcast_browser_publication(*b.transport, b.catalog->content_revision, std::move(wire), error)) {
            return false;
        }
    }
    return true;
}

bool ensure_clean_before_lifecycle(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b, std::string& error)
{
    if (b.transport && browser_publication_pending(*b.transport)) {
        error = "Pending catalog revision acknowledgment; submit again shortly";
        return false;
    }
    if (!checkpoint_workspace_authoring(owner, error)) { return false; }
    if (b.transport && browser_publication_pending(*b.transport)) {
        error = "Flushed pending edits; submit the lifecycle operation again";
        return false;
    }
    return true;
}

// --- Blueprint reference scanning & replacement (exact server-side parity) ---

struct RefMatch {
    std::string pointer;
    bool covered = false;
};

struct DocRefs {
    std::vector<RefMatch> rows;
    size_t reference_uses = 0;
};

template <typename F>
void visit_object_children(const Json& obj, const std::string& base_ptr, F&& visit)
{
    if (!obj.is_object() || !obj.contains("components") || !obj["components"].is_object()) { return; }
    const auto& comps = obj["components"];
    const auto visit_inv = [&](const Json& arr, const std::string& prefix) {
        if (!arr.is_array()) { return; }
        for (size_t i = 0; i < arr.size(); ++i) {
            if (!arr[i].is_object() || !arr[i].contains("item")) { continue; }
            visit(arr[i]["item"], base_ptr + prefix + "/" + std::to_string(i) + "/item");
        }
    };
    if (comps.contains("inventory")) { visit_inv(comps["inventory"], "/components/inventory"); }
    if (comps.contains("equipment") && comps["equipment"].is_object()) {
        for (const auto& [slot, val] : comps["equipment"].items()) {
            visit(val, base_ptr + "/components/equipment/" + slot);
        }
    }
    if (comps.contains("store_inventory") && comps["store_inventory"].is_object()) {
        for (const auto* sec : store_sections) {
            if (comps["store_inventory"].contains(sec)) {
                visit_inv(comps["store_inventory"][sec], std::string{"/components/store_inventory/"} + sec);
            }
        }
    }
}

DocRefs scan_document_references(const Json& doc, ResourceType::type doc_type, Resource target)
{
    DocRefs result;
    const auto* target_spec = find_spec(target.type);
    if (!target_spec) { return result; }
    struct Node {
        const Json* value;
        std::string pointer;
        ObjectType type;
        bool definition;
        bool covered;
    };
    std::vector<Node> stack;
    if (doc_type == ResourceType::caf) {
        for (const auto& spec : blueprint_specs) {
            if (!doc.contains(spec.area_category) || !doc[spec.area_category].is_array()) { continue; }
            const auto& arr = doc[spec.area_category];
            for (size_t i = 0; i < arr.size(); ++i) {
                stack.push_back({&arr[i], "/" + std::string{spec.area_category} + "/" + std::to_string(i), spec.object_type, false, false});
            }
        }
    } else if (const auto* spec = find_spec(doc_type)) {
        stack.push_back({&doc, "", spec->object_type, true, false});
    }
    for (size_t idx = 0; idx < stack.size(); ++idx) {
        const auto node = stack[idx];
        bool matched = false;
        if (!node.definition && node.type == target_spec->object_type && node.value->is_object()
            && node.value->contains("object") && (*node.value)["object"].is_object()
            && (*node.value)["object"].contains("resref") && (*node.value)["object"]["resref"].is_string()) {
            const Resref r{(*node.value)["object"]["resref"].get_ref<const std::string&>()};
            if (r == target.resref) {
                matched = true;
                result.rows.push_back({node.pointer, node.covered});
            }
        }
        const bool child_covered = node.covered || matched;
        visit_object_children(*node.value, node.pointer, [&](const Json& item_val, std::string ptr) {
            if (item_val.is_string()) {
                if (target.type == ResourceType::uti && Resref{item_val.get_ref<const std::string&>()} == target.resref) {
                    ++result.reference_uses;
                }
            } else if (item_val.is_object()) {
                stack.push_back({&item_val, std::move(ptr), ObjectType::item, false, child_covered});
            }
        });
    }
    return result;
}

Json expand_blueprint_to_instance(Resource source, const absl::flat_hash_map<Resource, Json>& closure, size_t depth = 0)
{
    if (depth > 32) { throw std::runtime_error("Blueprint expansion depth exceeded"); }
    Json out = closure.at(source);
    if (out.contains("components") && out["components"].is_object()) {
        auto& comps = out["components"];
        const auto expand_inv = [&](Json& arr) {
            if (!arr.is_array()) { return; }
            for (auto& row : arr) {
                if (row.is_object() && row.contains("item") && row["item"].is_string()) {
                    const Resource child{row["item"].get<std::string>(), ResourceType::uti};
                    row["item"] = expand_blueprint_to_instance(child, closure, depth + 1);
                }
            }
        };
        if (comps.contains("inventory")) { expand_inv(comps["inventory"]); }
        if (comps.contains("equipment") && comps["equipment"].is_object()) {
            for (auto& [slot, val] : comps["equipment"].items()) {
                if (val.is_string()) {
                    const Resource child{val.get<std::string>(), ResourceType::uti};
                    val = expand_blueprint_to_instance(child, closure, depth + 1);
                }
            }
        }
        if (comps.contains("store_inventory") && comps["store_inventory"].is_object()) {
            for (const auto* sec : store_sections) {
                if (comps["store_inventory"].contains(sec)) { expand_inv(comps["store_inventory"][sec]); }
            }
        }
    }
    return out;
}

void apply_blueprint_replacements_to_doc(Json& doc, const DocRefs& refs, Resource source,
    const absl::flat_hash_map<Resource, Json>& closure)
{
    for (const auto& match : refs.rows) {
        if (match.covered || match.pointer.empty()) { continue; }
        const Json::json_pointer ptr{match.pointer};
        auto& existing = doc.at(ptr);
        Json replacement = expand_blueprint_to_instance(source, closure);
        // Preserve existing placement location/scale and object UUID.
        if (existing.contains("object") && existing["object"].is_object() && existing["object"].contains("uuid")) {
            replacement["object"]["uuid"] = existing["object"]["uuid"];
        }
        if (existing.contains("components") && existing["components"].is_object()) {
            const auto& old_c = existing["components"];
            if (old_c.contains("location")) { replacement["components"]["location"] = old_c["location"]; }
            if (old_c.contains("scale")) { replacement["components"]["scale"] = old_c["scale"]; }
        }
        existing = std::move(replacement);
    }
}

struct AreaFile {
    fs::path path;
    Resref resref;
    std::string rel_path;
    std::string bytes; // New CAF on creation, original CAF on deletion.
    std::string name;
    std::string tiles_bytes;
    uint32_t id = 0;
    uint32_t tiles_id = 0;
};

// The registered Module is borrowed from the kernel. Keep its identity and
// source proof intact across the same catalog revision as the area changes.
struct AreaMembership {
    Module* module = nullptr;
    size_t slot = 0;
    fs::path path;
    std::string before;
    std::string after;
    std::string digest;
    Vector<Resref> areas;
    std::vector<ResourcePatchRow> patches;
};

bool prepare_area_membership(WorkspaceLifecycleBindings& b, const fs::path& root,
    std::span<const AreaFile> files, bool create, AreaMembership& edit, std::string& error)
{
    auto& views = *b.views;
    const auto handle = views.authority.module.object;
    auto* module = kernel::objects().get<Module>(handle);
    const auto& roots = views.authority.roots;
    const auto found = std::ranges::find(roots, handle, [](const auto& row) { return row.source.object; });
    if (!module || !module->areas.is<Vector<Resref>>() || found == roots.end()
        || !found->source.document || found->source.document > b.catalog->resources.size()) {
        error = "Area membership requires the registered native module";
        return false;
    }
    edit.module = module;
    edit.slot = static_cast<size_t>(found - roots.begin());
    const auto id = found->source.document;
    const auto& meta = b.catalog->resources[id - 1];
    edit.path = b.catalog->sources[id - 1].path;
    if (meta.type != ResourceType::ifo || meta.format != "json" || meta.size > workspace_document_limit
        || fs::is_symlink(edit.path) || !inside(root, fs::canonical(edit.path))) {
        error = "Invalid module source for area membership";
        return false;
    }
    if (!read_catalog_resources(*b.catalog, {&id, 1}, {&edit.before, 1}, error)) { return false; }
    if (detail::workspace_digest(edit.before) != views.area_source_digests[edit.slot]) {
        error = "Module changed on disk; reopen the project before editing areas";
        return false;
    }

    auto document = Json::parse(edit.before);
    auto& listed = document.at("areas").get_ref<Json::array_t&>();
    const auto& current = module->areas.as<Vector<Resref>>();
    if (!std::ranges::equal(listed, current, {}, [](const Json& value) { return value.get<Resref>(); })) {
        error = "Module area list is out of date";
        return false;
    }
    if (create) {
        for (const auto& file : files) {
            if (std::ranges::find(current, file.resref) != current.end()) {
                error = "Area already listed in module: " + file.resref.string();
                return false;
            }
            listed.emplace_back(file.resref.string());
        }
    } else {
        const auto selected = [&](Resref area) {
            return std::ranges::find(files, area, &AreaFile::resref) != files.end();
        };
        std::erase_if(listed, [&](const Json& area) { return selected(area.get<Resref>()); });
        if (listed.empty() && !current.empty()) {
            error = "Cannot delete the last playable area";
            return false;
        }
        // Play uses the first listed area if the entry ResRef is absent.
        const bool fallback = !current.empty() && std::ranges::find(current, module->entry_area) == current.end();
        if (selected(module->entry_area) || (fallback && selected(current.front()))) {
            error = "Choose a different module entry area before deleting this one";
            return false;
        }
        if (listed.size() == current.size()) { return true; } // Unlisted drafts only.
    }

    document.at("areas").get_to(edit.areas);
    edit.after = detail::encode_workspace_json(document, workspace_document_limit);
    edit.digest = detail::workspace_digest(edit.after);
    edit.patches.push_back({id, static_cast<uint32_t>(edit.after.size()), meta.name, true});
    return true;
}

void commit_area_files(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b,
    const fs::path& root, std::span<const AreaFile> files, bool create, WorkspaceLifecycleReply& reply)
{
    AreaMembership edit;
    std::string error;
    if (!prepare_area_membership(b, root, files, create, edit, error)) {
        reply.diagnostic = std::move(error);
        return;
    }

    std::vector<uint32_t> removed;
    for (const auto& file : files) {
        if (file.id) { removed.push_back(file.id); }
        if (file.tiles_id) { removed.push_back(file.tiles_id); }
        reply.paths.push_back(file.rel_path);
    }
    const auto refresh = [&](std::span<const uint32_t> evict) {
        if (!kernel::resman().refresh_module_resources(error)
            || !rebind_browser_catalog_container(*b.catalog, error)
            || !evict_workspace_authoring_documents(owner, evict, error)) {
            throw std::runtime_error(error);
        }
    };
    const bool changed = !edit.patches.empty();
    const auto allocation = b.views->allocations[edit.slot];
    size_t touched = 0;
    bool module_touched = false;
    std::string wire;
    try {
        if (changed) {
            const auto bytes = std::max(allocation.bytes, edit.patches.front().size);
            const CatalogAreaRetention charge{edit.module->handle(), bytes, false};
            PreparedCatalogAreaRetentions prepared;
            if (!prepare_catalog_area_retentions(*b.views, {&charge, 1}, prepared, error)) {
                throw std::runtime_error(error);
            }
            if (!publish_catalog_area_retentions(*b.views, std::move(prepared))) {
                throw std::runtime_error("Module source charge became stale");
            }
        }
        // A reference can be published only while its CAF is durable.
        // Interruption can leave a draft, never a reference to a missing file.
        if (!create && changed) {
            module_touched = true;
            write_file_atomic(edit.path, edit.after);
        }
        for (const auto& file : files) {
            if (create) {
                // As in the client resource writer, link a complete sibling
                // exclusively. A racing destination never belongs to rollback.
                auto temporary = file.path;
                temporary += ".rollnw-tmp-" + detail::workspace_random_token();
                detail::write_workspace_file(temporary, file.bytes);
                std::error_code ec;
                fs::create_hard_link(temporary, file.path, ec);
                if (!ec) { ++touched; }
                detail::remove_workspace_file(temporary); // Syncs the parent directory.
                if (ec) { throw fs::filesystem_error("Cannot publish new area", file.path, ec); }
            } else {
                ++touched; // Removal can succeed before directory sync fails.
                detail::remove_workspace_file(file.path);
            }
        }
        if (create) {
            module_touched = true;
            write_file_atomic(edit.path, edit.after);
        }
        refresh(removed);

        std::vector<CatalogResource> added;
        std::vector<CatalogSource> sources;
        if (create) {
            std::unordered_map<std::string, const ContainerKey*> keys;
            b.catalog->container->visit([&](Resource, const ContainerKey* key) {
                const auto* entry = static_cast<const nw::detail::StaticDirectoryKey*>(key);
                if (entry) { keys.emplace(entry->path, key); }
            });
            for (const auto& file : files) {
                const auto path = fs::canonical(file.path);
                const auto key = keys.find(path_to_string(path));
                added.push_back({0, static_cast<uint32_t>(file.bytes.size()), ResourceType::caf, file.rel_path, file.name, "json", false});
                sources.push_back({path, fs::last_write_time(path), key == keys.end() ? nullptr : key->second, {}});
                added.push_back({0, static_cast<uint32_t>(file.tiles_bytes.size()), ResourceType::caf, file.rel_path + ".tiles", file.name, "tiles", false});
                sources.push_back({{}, {}, nullptr, file.tiles_bytes});
            }
        }
        if (!publish_catalog_topology(*b.catalog, edit.patches, added, sources, removed, {}, wire, error)) {
            throw std::runtime_error(error);
        }
    } catch (const std::exception& ex) {
        reply.paths.clear();
        reply.diagnostic = ex.what();
        b.views->allocations[edit.slot] = allocation;
        if (!touched && !module_touched) { return; }
        try {
            const auto restore_module = [&] {
                // Atomic publication may fail either before or after rename.
                const auto bytes = detail::read_workspace_file(edit.path, workspace_document_limit);
                if (bytes == edit.before) { return; }
                if (bytes != edit.after) { throw std::runtime_error("Module changed during area rollback"); }
                write_file_atomic(edit.path, edit.before);
                fs::last_write_time(edit.path, b.catalog->sources[edit.patches.front().id - 1].modified);
            };
            if (create && module_touched) { restore_module(); }
            for (const auto& file : files.first(touched)) {
                if (create) {
                    if (detail::read_workspace_file(file.path, workspace_document_limit) != file.bytes) {
                        throw std::runtime_error("Area changed during creation rollback");
                    }
                    detail::remove_workspace_file(file.path);
                } else if (!fs::exists(file.path)) {
                    detail::write_workspace_file(file.path, file.bytes);
                    fs::last_write_time(file.path, b.catalog->sources[file.id - 1].modified);
                }
            }
            if (!create && module_touched) { restore_module(); }
            refresh({});
        } catch (const std::exception& failure) {
            reply.diagnostic += std::string{"; area rollback failed: "} + failure.what();
        }
        return;
    }

    if (changed) {
        edit.module->areas.as<Vector<Resref>>().swap(edit.areas);
        b.views->area_source_digests[edit.slot].swap(edit.digest);
    }
    reply.content_revision = b.catalog->content_revision;
    if (b.transport && b.transport->sockets
        && !broadcast_browser_publication(*b.transport, reply.content_revision, std::move(wire), error)) {
        reply.diagnostic = "Area changes saved but clients must reconnect: " + error;
        return;
    }
    reply.ok = true;
    if (!create) {
        for (const auto& file : files) {
            std::error_code ec;
            fs::remove(*b.project / ".rollnw/maps" / (file.resref.string() + ".png"), ec);
        }
    }
}

void run_create_areas(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    std::string error;
    if (!ensure_clean_before_lifecycle(owner, b, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto root = resolve_module_root(*b.project, error);
    if (root.empty()) {
        reply.diagnostic = std::move(error);
        return;
    }
    std::unordered_set<std::string> existing_cafs;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) { continue; }
        const auto res = Resource::from_path(entry.path(), false);
        if (res.type == ResourceType::caf) { existing_cafs.insert(res.filename()); }
    }
    std::vector<AreaFile> staged;
    staged.reserve(req.areas.size());
    std::unordered_set<std::string> batch_resrefs;
    std::unordered_map<std::string, std::vector<AreaTile>> ground_cache;
    for (const auto& row : req.areas) {
        std::string normalized;
        if (!validate_resref(row.resref, normalized, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        const Resource resource{normalized, ResourceType::caf};
        if (!batch_resrefs.insert(resource.filename()).second) {
            reply.diagnostic = "Duplicate area ResRef in creation batch: " + resource.filename();
            return;
        }
        if (existing_cafs.contains(resource.filename()) || kernel::resman().contains(resource)) {
            reply.diagnostic = "Area ResRef already exists: " + resource.filename();
            return;
        }
        if (row.width < min_area_dim || row.width > max_area_dim || row.height < min_area_dim || row.height > max_area_dim) {
            reply.diagnostic = "Area width and height must be between 2 and 32 tiles";
            return;
        }
        const auto clean_name = trim_ascii(row.name);
        if (clean_name.empty()) {
            reply.diagnostic = "Area name is required";
            return;
        }
        const auto dir = resolve_target_directory(*b.project, root, row.directory, error);
        if (dir.empty()) {
            reply.diagnostic = std::move(error);
            return;
        }
        const auto target = dir / (resource.filename() + ".json");
        if (fs::exists(target) || fs::is_symlink(target)) {
            reply.diagnostic = "Area destination already exists: " + path_to_string(target);
            return;
        }
        const Resref tileset_ref{row.tileset};
        auto found = ground_cache.find(tileset_ref.string());
        if (found == ground_cache.end()) {
            auto* ts = kernel::tilesets().get(tileset_ref.view());
            std::vector<AreaTile> candidates;
            if (!kernel::resman().contains(Resource{tileset_ref, ResourceType::set}) || !ts
                || !collect_ground_tiles(*ts, candidates)) {
                reply.diagnostic = "Tileset cannot provide a flat default ground tile: " + tileset_ref.string();
                return;
            }
            found = ground_cache.emplace(tileset_ref.string(), std::move(candidates)).first;
        }
        auto* area = kernel::objects().make<Area>();
        if (!area) {
            reply.diagnostic = "Area allocation failed";
            return;
        }
        const auto handle = area->handle();
        auto cleanup = scope_exit([&] {
            if (kernel::objects().valid(handle)) { kernel::objects().destroy(handle); }
        });
        area->resref = resource.resref;
        area->tag = kernel::strings().intern(resource.resref.view());
        if (!area->name.add(LanguageID::english, clean_name)) {
            reply.diagnostic = "Area name initialization failed";
            return;
        }
        area->tileset_resref = tileset_ref;
        area->width = row.width;
        area->height = row.height;
        area->shadow_opacity = 50;
        area->weather.day_night_cycle = 1;
        area->weather.is_night = 0;
        area->weather.sun_shadows = 1;
        area->weather.moon_shadows = 1;
        area->weather.color_moon_diffuse = 0x00c86464u;
        area->weather.color_moon_fog = 0x00643232u;
        area->weather.color_sun_ambient = 0x00643232u;
        area->weather.color_sun_diffuse = 0x00ffffffu;
        area->weather.color_sun_fog = 0x00917e68u;
        area->weather.fog_clip_distance = 45.0f;
        area->tiles.resize(static_cast<size_t>(row.width) * static_cast<size_t>(row.height));
        if (!fill_ground_tiles(area->tiles, found->second, area_tile_seed(normalized, tileset_ref.view(), row.width, row.height))
            || !area->instantiate()) {
            reply.diagnostic = "Area initialization failed";
            return;
        }
        Json serialized;
        serialize(area, serialized);
        AreaFile item;
        item.path = target;
        item.resref = resource.resref;
        item.rel_path = fs::relative(target, root).generic_string();
        item.name = sanitize_catalog_label(clean_name, normalized);
        item.bytes = serialized.dump(2) + "\n";
        item.tiles_bytes = make_area_tiles_summary(serialized);
        staged.push_back(std::move(item));
    }

    commit_area_files(owner, b, root, staged, true, reply);
}

void run_delete_areas(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    std::string error;
    if (!ensure_clean_before_lifecycle(owner, b, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto root = resolve_module_root(*b.project, error);
    if (root.empty()) {
        reply.diagnostic = std::move(error);
        return;
    }
    std::vector<AreaFile> targets;
    targets.reserve(req.deletions.size());
    for (const auto& row : req.deletions) {
        if (!row.resource_id || row.resource_id > b.catalog->resources.size()) {
            reply.diagnostic = "Unknown area catalog resource";
            return;
        }
        if (std::ranges::any_of(targets, [&](const AreaFile& t) { return t.id == row.resource_id; })) {
            reply.diagnostic = "Duplicate area deletion request";
            return;
        }
        const auto& meta = b.catalog->resources[row.resource_id - 1];
        const auto& src = b.catalog->sources[row.resource_id - 1];
        if (meta.format != "json" || meta.type != ResourceType::caf || meta.path != row.expected_path || src.path.empty()) {
            reply.diagnostic = "Area deletion target does not match a live native CAF resource";
            return;
        }
        if (fs::is_symlink(src.path) || !fs::is_regular_file(src.path) || !inside(root, fs::canonical(src.path))) {
            reply.diagnostic = "Area file is unavailable inside the module root";
            return;
        }
        AreaFile t;
        t.id = row.resource_id;
        t.path = src.path;
        t.rel_path = meta.path;
        if (!read_catalog_resources(*b.catalog, {&t.id, 1}, {&t.bytes, 1}, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        t.resref = Resource::from_path(src.path, false).resref;
        const auto tiles_path = meta.path + ".tiles";
        for (const auto& r : b.catalog->resources) {
            if (r.format == "tiles" && r.path == tiles_path) {
                t.tiles_id = r.id;
                break;
            }
        }
        targets.push_back(std::move(t));
    }
    commit_area_files(owner, b, root, targets, false, reply);
}

void run_create_blueprints(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    std::string error;
    if (!ensure_clean_before_lifecycle(owner, b, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto root = resolve_module_root(*b.project, error);
    if (root.empty()) {
        reply.diagnostic = std::move(error);
        return;
    }
    absl::flat_hash_set<Resource> existing;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) { continue; }
        const auto res = Resource::from_path(entry.path(), false);
        if (find_spec(res.type)) { existing.insert(res); }
    }
    struct StagedBp {
        Resource resource;
        fs::path target;
        std::string rel_path;
        std::string bytes;
        std::string label;
    };
    std::vector<ObjectHandle> handles;
    auto destroy_handles = scope_exit([&] {
        for (auto h : handles) {
            if (kernel::objects().valid(h)) { kernel::objects().destroy(h); }
        }
    });
    std::vector<smalls::ProfileBlueprintInitialization> inits;
    std::vector<StagedBp> staged;
    absl::flat_hash_set<Resource> batch_keys;
    for (const auto& row : req.blueprints) {
        const auto rtype = static_cast<ResourceType::type>(row.resource_type);
        const auto* spec = find_spec(rtype);
        if (!spec) {
            reply.diagnostic = "Unsupported blueprint resource type";
            return;
        }
        std::string normalized;
        if (!validate_resref(row.resref, normalized, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        const Resource resource{normalized, rtype};
        if (!batch_keys.insert(resource).second || existing.contains(resource) || kernel::resman().contains(resource)) {
            reply.diagnostic = "Blueprint ResRef already exists: " + resource.filename();
            return;
        }
        if (spec->object_type != ObjectType::item && row.base_item != -1) {
            reply.diagnostic = "Only Item blueprints accept a base-item type";
            return;
        }
        if (spec->object_type != ObjectType::creature && (row.race != -1 || row.class_id != -1 || !row.last_name.empty())) {
            reply.diagnostic = "Only Creature blueprints accept last name, race, and class";
            return;
        }
        if (spec->object_type == ObjectType::creature && (row.race < 0 || row.class_id < 0)) {
            reply.diagnostic = "Choose a race and class for the Creature blueprint";
            return;
        }
        const std::string dir_str = row.directory.empty() ? std::string{spec->directory} : row.directory;
        const auto dir = resolve_target_directory(*b.project, root, dir_str, error);
        if (dir.empty()) {
            reply.diagnostic = std::move(error);
            return;
        }
        const auto target = dir / (resource.filename() + ".json");
        if (fs::exists(target) || fs::is_symlink(target)) {
            reply.diagnostic = "Blueprint destination already exists: " + path_to_string(target);
            return;
        }
        auto* obj = allocate_object(spec->object_type);
        if (!obj) {
            reply.diagnostic = "Blueprint allocation failed";
            return;
        }
        handles.push_back(obj->handle());
        const std::string_view name_view = row.name.empty() ? std::string_view{normalized} : std::string_view{row.name};
        inits.push_back({obj->handle(), name_view, row.last_name, row.race, row.class_id, row.base_item});
        staged.push_back({resource, target, fs::relative(target, root).generic_string(), {}, {}});
    }
    String init_err;
    if (!kernel::runtime().profile_initialize_blueprints(inits, init_err)) {
        reply.diagnostic = init_err.empty() ? "Profile could not initialize blueprint batch" : std::string{init_err};
        return;
    }
    for (size_t i = 0; i < staged.size(); ++i) {
        auto* obj = kernel::objects().get_object_base(handles[i]);
        const auto& row = req.blueprints[i];
        const std::string_view name_view = row.name.empty() ? staged[i].resource.resref.view() : std::string_view{row.name};
        if (obj->handle().type != ObjectType::creature && !obj->name.add(LanguageID::english, name_view)) {
            reply.diagnostic = "Blueprint name initialization failed";
            return;
        }
        obj->resref = staged[i].resource.resref;
        obj->tag = kernel::strings().intern(obj->resref.view());
        if (!obj->instantiate()) {
            reply.diagnostic = "Blueprint initialization failed";
            return;
        }
        Json serialized;
        if (!snapshot_object_json(handles[i], SerializationProfile::blueprint, serialized, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        strip_blueprint_identity(serialized);
        staged[i].bytes = serialized.dump(2) + "\n";
        staged[i].label = sanitize_catalog_label(std::string{name_view}, staged[i].resource.resref.view());
    }
    std::vector<fs::path> written;
    auto rollback = [&] {
        for (const auto& p : written) {
            std::error_code ec;
            fs::remove(p, ec);
        }
    };
    try {
        for (const auto& s : staged) {
            write_file_atomic(s.target, s.bytes);
            written.push_back(s.target);
        }
        String refresh_err;
        if (!kernel::resman().refresh_module_resources(refresh_err)) {
            rollback();
            reply.diagnostic = "Resource refresh failed after creating blueprint: " + std::string{refresh_err};
            return;
        }
        if (!rebind_browser_catalog_container(*b.catalog, error)
            || !evict_workspace_authoring_documents(owner, {}, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        std::unordered_map<std::string, const ContainerKey*> keys;
        b.catalog->container->visit([&](Resource, const ContainerKey* key) {
            const auto* entry = static_cast<const nw::detail::StaticDirectoryKey*>(key);
            if (entry) { keys.emplace(entry->path, key); }
        });
        std::vector<CatalogResource> added_meta;
        std::vector<CatalogSource> added_sources;
        for (const auto& s : staged) {
            const auto canonical_target = fs::canonical(s.target);
            const auto key_it = keys.find(path_to_string(canonical_target));
            const auto label = file_catalog_label(canonical_target, s.resource.type, s.resource.resref.view());
            added_meta.push_back({0, static_cast<uint32_t>(s.bytes.size()), static_cast<uint32_t>(s.resource.type), s.rel_path, label, "json", false});
            added_sources.push_back({canonical_target, fs::last_write_time(canonical_target), key_it == keys.end() ? nullptr : key_it->second, {}});
            reply.paths.push_back(s.rel_path);
        }
        if (!refresh_and_publish(b, {}, added_meta, added_sources, {}, {}, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        reply.ok = true;
        reply.content_revision = b.catalog->content_revision;
    } catch (const std::exception& ex) {
        rollback();
        reply.diagnostic = ex.what();
    }
}

void run_save_as_or_update_blueprints(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    const bool is_update = req.kind == WorkspaceLifecycleKind::update_blueprints;
    std::string error;
    if (!ensure_clean_before_lifecycle(owner, b, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto root = resolve_module_root(*b.project, error);
    if (root.empty()) {
        reply.diagnostic = std::move(error);
        return;
    }
    absl::flat_hash_map<Resource, std::vector<fs::path>> existing_paths;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) { continue; }
        const auto res = Resource::from_path(entry.path(), false);
        if (find_spec(res.type)) { existing_paths[res].push_back(entry.path()); }
    }
    struct StagedWrite {
        Resource resource;
        fs::path target;
        std::string rel_path;
        std::string bytes;
        uint32_t existing_catalog_id = 0;
        std::optional<std::string> backup;
    };
    std::vector<StagedWrite> staged;
    absl::flat_hash_set<Resource> batch_keys;
    absl::flat_hash_map<Resource, Json> saved_items;
    const size_t count = is_update ? req.updates.size() : req.save_as.size();
    for (size_t i = 0; i < count; ++i) {
        const ObjectHandle source = is_update ? req.updates[i].source : req.save_as[i].source;
        const auto* obj = kernel::objects().get_object_base(source);
        const auto* spec = obj ? find_spec(source.type) : nullptr;
        if (!obj || !spec) {
            reply.diagnostic = "Selected blueprint source is unavailable or unsupported";
            return;
        }
        std::string normalized;
        if (is_update) {
            if (!validate_resref(obj->resref.view(), normalized, error)) {
                reply.diagnostic = "Update requires a valid source ResRef: " + error;
                return;
            }
        } else {
            if (!validate_resref(req.save_as[i].resref, normalized, error)) {
                reply.diagnostic = std::move(error);
                return;
            }
        }
        const Resource dest{normalized, spec->resource_type};
        if (!batch_keys.insert(dest).second) {
            reply.diagnostic = "Duplicate blueprint destination in batch: " + dest.filename();
            return;
        }
        if (!validate_lossless_nested_items(source, saved_items, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        Json serialized;
        if (!snapshot_object_json(source, SerializationProfile::blueprint, serialized, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        serialized["object"]["resref"] = normalized;
        strip_blueprint_identity(serialized);
        const auto& matches = existing_paths[dest];
        if (matches.size() > 1) {
            reply.diagnostic = "Ambiguous duplicate project blueprint: " + dest.filename();
            return;
        }
        StagedWrite row;
        row.resource = dest;
        row.bytes = serialized.dump(2) + "\n";
        if (is_update) {
            if (!kernel::resman().contains(dest)) {
                reply.diagnostic = "Update requires the source's existing blueprint reference; use Save as New Blueprint";
                return;
            }
            if (!matches.empty()) {
                row.target = fs::canonical(matches.front());
                if (kernel::resman().resource_container(dest) != kernel::resman().module_container()) {
                    reply.diagnostic = "This project blueprint is shadowed by a higher-priority resource";
                    return;
                }
                row.backup = read_file_bytes(row.target);
                row.rel_path = fs::relative(row.target, root).generic_string();
                for (const auto& cat : b.catalog->resources) {
                    if (cat.format == "json" && cat.path == row.rel_path) {
                        row.existing_catalog_id = cat.id;
                        break;
                    }
                }
            } else {
                if (!kernel::resman().module_can_override(dest)) {
                    reply.diagnostic = "Inherited blueprint has higher priority than module resources";
                    return;
                }
                const auto dir = resolve_target_directory(*b.project, root, spec->directory, error);
                if (dir.empty()) {
                    reply.diagnostic = std::move(error);
                    return;
                }
                row.target = dir / (dest.filename() + ".json");
                row.rel_path = fs::relative(row.target, root).generic_string();
            }
        } else {
            if (!matches.empty() || kernel::resman().contains(dest)) {
                reply.diagnostic = "ResRef already exists in the module resource namespace: " + dest.filename();
                return;
            }
            const std::string dir_str = req.save_as[i].directory.empty() ? std::string{spec->directory} : req.save_as[i].directory;
            const auto dir = resolve_target_directory(*b.project, root, dir_str, error);
            if (dir.empty()) {
                reply.diagnostic = std::move(error);
                return;
            }
            row.target = dir / (dest.filename() + ".json");
            if (fs::exists(row.target) || fs::is_symlink(row.target)) {
                reply.diagnostic = "Blueprint destination already exists: " + path_to_string(row.target);
                return;
            }
            row.rel_path = fs::relative(row.target, root).generic_string();
        }
        staged.push_back(std::move(row));
    }

    std::vector<size_t> written;
    auto rollback = [&] {
        for (size_t idx : written) {
            try {
                if (staged[idx].backup) {
                    write_file_atomic(staged[idx].target, *staged[idx].backup);
                } else {
                    std::error_code ec;
                    fs::remove(staged[idx].target, ec);
                }
            } catch (...) {
            }
        }
    };
    try {
        std::vector<uint32_t> evict_ids;
        for (size_t i = 0; i < staged.size(); ++i) {
            write_file_atomic(staged[i].target, staged[i].bytes);
            written.push_back(i);
            if (staged[i].existing_catalog_id) { evict_ids.push_back(staged[i].existing_catalog_id); }
        }
        String refresh_err;
        if (!kernel::resman().refresh_module_resources(refresh_err)) {
            rollback();
            reply.diagnostic = "Resource refresh failed after blueprint write: " + std::string{refresh_err};
            return;
        }
        if (!rebind_browser_catalog_container(*b.catalog, error)
            || !evict_workspace_authoring_documents(owner, evict_ids, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        std::unordered_map<std::string, const ContainerKey*> keys;
        b.catalog->container->visit([&](Resource, const ContainerKey* key) {
            const auto* entry = static_cast<const nw::detail::StaticDirectoryKey*>(key);
            if (entry) { keys.emplace(entry->path, key); }
        });
        std::vector<ResourcePatchRow> patches;
        std::vector<CatalogResource> added_meta;
        std::vector<CatalogSource> added_sources;
        for (const auto& s : staged) {
            const auto label = file_catalog_label(s.target, s.resource.type, s.resource.resref.view());
            if (s.existing_catalog_id) {
                patches.push_back({s.existing_catalog_id, static_cast<uint32_t>(s.bytes.size()), label, true});
            } else {
                const auto canonical_target = fs::canonical(s.target);
                const auto key_it = keys.find(path_to_string(canonical_target));
                added_meta.push_back({0, static_cast<uint32_t>(s.bytes.size()), static_cast<uint32_t>(s.resource.type), s.rel_path, label, "json", false});
                added_sources.push_back({canonical_target, fs::last_write_time(canonical_target), key_it == keys.end() ? nullptr : key_it->second, {}});
            }
            reply.paths.push_back(s.rel_path);
        }
        if (!refresh_and_publish(b, patches, added_meta, added_sources, {}, {}, error)) {
            reply.diagnostic = std::move(error);
            return;
        }
        reply.ok = true;
        reply.content_revision = b.catalog->content_revision;
    } catch (const std::exception& ex) {
        rollback();
        reply.diagnostic = ex.what();
    }
}

fs::path ref_ops_root(const fs::path& project)
{
    return fs::canonical(project) / ".rollnw/operations/blueprints";
}

void run_scan_blueprint_references(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    std::string error;
    if (!ensure_clean_before_lifecycle(owner, b, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto root = resolve_module_root(*b.project, error);
    if (root.empty()) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto rtype = static_cast<ResourceType::type>(req.reference_scan.resource_type);
    if (!find_spec(rtype)) {
        reply.diagnostic = "Unsupported blueprint source type";
        return;
    }
    std::string normalized;
    if (!validate_resref(req.reference_scan.resref, normalized, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    const Resource source{normalized, rtype};
    const auto source_data = kernel::resman().demand(source);
    if (source_data.bytes.size() == 0) {
        reply.diagnostic = "Source blueprint is missing: " + source.filename();
        return;
    }
    absl::flat_hash_map<Resource, Json> closure;
    if (!snapshot_blueprint_closure(source, closure, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    // Discover scoped documents from the live catalog.
    struct ScopedDoc {
        uint32_t id = 0;
        ResourceType::type type = ResourceType::invalid;
        fs::path path;
        std::string rel_path;
    };
    std::vector<ScopedDoc> docs;
    if (req.reference_scan.whole_module) {
        for (size_t i = 0; i < b.catalog->resources.size(); ++i) {
            const auto& cat = b.catalog->resources[i];
            const auto& src = b.catalog->sources[i];
            if (cat.format != "json" || src.path.empty()) { continue; }
            const auto t = static_cast<ResourceType::type>(cat.type);
            if (t != ResourceType::caf && !find_spec(t)) { continue; }
            docs.push_back({cat.id, t, src.path, cat.path});
        }
    } else {
        const auto id = req.reference_scan.area_resource_id;
        if (!id || id > b.catalog->resources.size()) {
            reply.diagnostic = "Selected area catalog resource is invalid";
            return;
        }
        const auto& cat = b.catalog->resources[id - 1];
        const auto& src = b.catalog->sources[id - 1];
        if (cat.format != "json" || cat.type != ResourceType::caf || src.path.empty()) {
            reply.diagnostic = "Selected scope resource is not a native CAF area";
            return;
        }
        docs.push_back({cat.id, ResourceType::caf, src.path, cat.path});
    }

    const auto ops_dir = ref_ops_root(*b.project);
    detail::create_workspace_directories(ops_dir);
    const std::string op_id = "srv-" + detail::workspace_random_token();
    const auto op_dir = ops_dir / op_id;
    detail::create_workspace_directories(op_dir);
    try {
        Json manifest{
            {"version", ref_op_version},
            {"stage", "ready"},
            {"resref", normalized},
            {"type", static_cast<uint32_t>(rtype)},
            {"source_fingerprint", fingerprint(source_data.bytes.string_view())},
            {"rows", Json::array()},
        };
        uint64_t total_instances = 0, total_covered = 0, total_ref_uses = 0;
        for (const auto& d : docs) {
            const auto before_bytes = read_file_bytes(d.path);
            auto parsed = Json::parse(before_bytes);
            const auto refs = scan_document_references(parsed, d.type, source);
            total_ref_uses += refs.reference_uses;
            size_t matches = 0, covered = 0;
            for (const auto& m : refs.rows) {
                m.covered ? ++covered : ++matches;
            }
            total_instances += matches;
            total_covered += covered;
            if (!matches) { continue; }
            const Json original = parsed;
            apply_blueprint_replacements_to_doc(parsed, refs, source, closure);
            const bool changed = parsed != original;
            const std::string after_bytes = changed ? (parsed.dump(2) + "\n") : before_bytes;
            const size_t row_idx = manifest["rows"].size();
            write_file_atomic(op_dir / (std::to_string(row_idx) + ".before"), before_bytes);
            write_file_atomic(op_dir / (std::to_string(row_idx) + ".after"), after_bytes);
            manifest["rows"].push_back({
                {"catalog_id", d.id},
                {"path", d.rel_path},
                {"file_path", fs::relative(fs::canonical(d.path), root).generic_string()},
                {"type", static_cast<uint32_t>(d.type)},
                {"changed", changed},
                {"before", fingerprint(before_bytes)},
                {"after", fingerprint(after_bytes)},
            });
            if (changed && reply.paths.size() < 128) { reply.paths.push_back(d.rel_path); }
        }
        write_file_atomic(op_dir / "manifest.json", manifest.dump(2) + "\n");
        reply.ok = true;
        reply.operation_id = op_id;
        reply.stage = "ready";
        reply.instances = total_instances;
        reply.covered = total_covered;
        reply.reference_uses = total_ref_uses;
        reply.content_revision = b.catalog->content_revision;
    } catch (const std::exception& ex) {
        std::error_code ec;
        fs::remove_all(op_dir, ec);
        reply.diagnostic = ex.what();
    }
}

void run_apply_or_restore_blueprint_references(WorkspaceAuthoring& owner, WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    const bool is_restore = req.kind == WorkspaceLifecycleKind::restore_blueprint_references;
    std::string error;
    if (!ensure_clean_before_lifecycle(owner, b, error)) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto root = resolve_module_root(*b.project, error);
    if (root.empty()) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto ops_dir = ref_ops_root(*b.project);
    fs::path op_dir;
    std::string op_id = req.operation_id;
    if (!op_id.empty()) {
        op_dir = ops_dir / op_id;
    } else if (is_restore && fs::is_directory(ops_dir)) {
        // Pick latest completed or interrupted operation.
        std::vector<fs::path> candidates;
        for (const auto& entry : fs::directory_iterator(ops_dir)) {
            if (!entry.is_directory() || !fs::exists(entry.path() / "manifest.json")) { continue; }
            try {
                const auto m = Json::parse(read_file_bytes(entry.path() / "manifest.json"));
                const auto st = m.value("stage", std::string{});
                if (st == "complete" || st == "saving" || st == "recovery") { candidates.push_back(entry.path()); }
            } catch (...) {
            }
        }
        std::sort(candidates.begin(), candidates.end());
        if (!candidates.empty()) {
            op_dir = candidates.back();
            op_id = op_dir.filename().string();
        }
    }
    if (op_dir.empty() || !fs::is_directory(op_dir) || !fs::exists(op_dir / "manifest.json")) {
        reply.diagnostic = "Blueprint reference operation not found";
        return;
    }
    try {
        auto manifest = Json::parse(read_file_bytes(op_dir / "manifest.json"));
        const auto stage = manifest.at("stage").get<std::string>();
        if (!is_restore && stage != "ready") {
            reply.diagnostic = "Blueprint reference operation is not ready to apply";
            return;
        }
        if (is_restore && stage != "complete" && stage != "saving" && stage != "recovery") {
            reply.diagnostic = "Blueprint reference operation is not in a restorable state";
            return;
        }
        if (!is_restore) {
            const Resource src_res{manifest.at("resref").get<std::string>(), static_cast<ResourceType::type>(manifest.at("type").get<uint32_t>())};
            const auto src_data = kernel::resman().demand(src_res);
            if (src_data.bytes.size() == 0 || fingerprint(src_data.bytes.string_view()) != manifest.at("source_fingerprint")) {
                reply.diagnostic = "The source blueprint changed; scan references again";
                return;
            }
        }
        struct PendingFile {
            uint32_t catalog_id = 0;
            ResourceType::type type = ResourceType::invalid;
            std::string rel_path;
            fs::path path;
            std::string before;
            std::string after;
            bool changed = false;
        };
        std::vector<PendingFile> files;
        const auto& rows = manifest.at("rows");
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            const auto rel = r.at("path").get<std::string>();
            const auto file_rel = r.value("file_path", rel);
            const auto target = fs::weakly_canonical(root / file_rel);
            if (!inside(root, target) || fs::is_symlink(root / file_rel) || !fs::is_regular_file(target)) {
                reply.diagnostic = "Affected document is missing or invalid: " + rel;
                return;
            }
            const auto before = read_file_bytes(op_dir / (std::to_string(i) + ".before"));
            const auto after = read_file_bytes(op_dir / (std::to_string(i) + ".after"));
            if (fingerprint(before) != r.at("before") || fingerprint(after) != r.at("after")) {
                reply.diagnostic = "Staged operation files were modified";
                return;
            }
            const auto current = read_file_bytes(target);
            if (!is_restore) {
                if (current != before) {
                    reply.diagnostic = "Document changed since scan; prepare the update again: " + rel;
                    return;
                }
            } else {
                if (current != before && current != after) {
                    reply.diagnostic = "Recovery conflict: file has subsequent edits: " + rel;
                    return;
                }
            }
            files.push_back({r.at("catalog_id").get<uint32_t>(), static_cast<ResourceType::type>(r.at("type").get<uint32_t>()),
                rel, target, before, after, r.at("changed").get<bool>()});
        }

        std::vector<size_t> written;
        auto rollback = [&] {
            for (size_t idx : written) {
                try {
                    write_file_atomic(files[idx].path, is_restore ? files[idx].after : files[idx].before);
                } catch (...) {
                }
            }
        };
        std::vector<uint32_t> evict_ids;
        for (size_t i = 0; i < files.size(); ++i) {
            if (!files[i].changed) { continue; }
            const auto& desired = is_restore ? files[i].before : files[i].after;
            if (read_file_bytes(files[i].path) == desired) { continue; }
            write_file_atomic(files[i].path, desired);
            written.push_back(i);
            if (files[i].catalog_id) { evict_ids.push_back(files[i].catalog_id); }
        }
        String refresh_err;
        if (!written.empty() && !kernel::resman().refresh_module_resources(refresh_err)) {
            rollback();
            reply.diagnostic = "Resource refresh failed during blueprint reference update: " + std::string{refresh_err};
            return;
        }
        if (!written.empty()) {
            if (!rebind_browser_catalog_container(*b.catalog, error)
                || !evict_workspace_authoring_documents(owner, evict_ids, error)) {
                reply.diagnostic = std::move(error);
                return;
            }
            // Publish updated catalog rows (in chunks of browser_patch_limit if needed).
            std::vector<ResourcePatchRow> patches;
            std::vector<std::string> derived_storage;
            std::vector<CatalogDerivedUpdate> derived;
            for (size_t idx : written) {
                const auto& f = files[idx];
                const auto& desired = is_restore ? f.before : f.after;
                uint32_t cat_id = 0;
                for (const auto& c : b.catalog->resources) {
                    if (c.format == "json" && c.path == f.rel_path) {
                        cat_id = c.id;
                        break;
                    }
                }
                if (!cat_id) { continue; }
                const auto res = Resource::from_path(f.path, false);
                const auto label = file_catalog_label(f.path, f.type, res.resref.view());
                patches.push_back({cat_id, static_cast<uint32_t>(desired.size()), label, true});
                if (f.type == ResourceType::caf) {
                    const auto tiles_path = f.rel_path + ".tiles";
                    for (const auto& c : b.catalog->resources) {
                        if (c.format == "tiles" && c.path == tiles_path) {
                            derived_storage.push_back(make_area_tiles_summary(Json::parse(desired)));
                            patches.push_back({c.id, static_cast<uint32_t>(derived_storage.back().size()), label, true});
                            derived.push_back({c.id, derived_storage.back()});
                            break;
                        }
                    }
                }
                if (reply.paths.size() < 128) { reply.paths.push_back(f.rel_path); }
            }
            if (!patches.empty()) {
                if (patches.size() > browser_patch_limit) {
                    rollback();
                    reply.diagnostic = "Blueprint reference update exceeded single-revision catalog patch limit";
                    return;
                }
                if (!refresh_and_publish(b, patches, {}, {}, {}, derived, error)) {
                    reply.diagnostic = std::move(error);
                    return;
                }
            }
        }
        manifest["stage"] = is_restore ? "restored" : "complete";
        write_file_atomic(op_dir / "manifest.json", manifest.dump(2) + "\n");
        reply.ok = true;
        reply.operation_id = op_id;
        reply.stage = is_restore ? "restored" : "complete";
        reply.content_revision = b.catalog->content_revision;
    } catch (const std::exception& ex) {
        reply.diagnostic = ex.what();
    }
}

void run_cancel_blueprint_references(WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    const auto op_dir = ref_ops_root(*b.project) / req.operation_id;
    if (!fs::is_directory(op_dir) || !fs::exists(op_dir / "manifest.json")) {
        reply.diagnostic = "Blueprint reference operation not found";
        return;
    }
    try {
        const auto manifest = Json::parse(read_file_bytes(op_dir / "manifest.json"));
        const auto stage = manifest.value("stage", std::string{});
        if (stage != "ready") {
            reply.diagnostic = "Cannot cancel a completed or active recovery operation";
            return;
        }
        std::error_code ec;
        fs::remove_all(op_dir, ec);
        reply.ok = true;
        reply.operation_id = req.operation_id;
        reply.stage = "cancelled";
        reply.content_revision = b.catalog->content_revision;
    } catch (const std::exception& ex) {
        reply.diagnostic = ex.what();
    }
}

// The preference is project-relative. Only return a current catalog key,
// never a host path. A missing or retired blueprint reopens the picker.
void run_get_preview_test_actor(WorkspaceLifecycleBindings& b, WorkspaceLifecycleReply& reply)
{
    try {
        const auto root = resolve_module_root(*b.project, reply.diagnostic);
        if (root.empty()) { return; }
        const auto project = fs::canonical(*b.project);
        const auto manifest = Json::parse(read_file_bytes(project / "rollnw.json"));
        const auto preview = manifest.value("preview", Json::object());
        if (preview.contains("test_actor") && preview["test_actor"].is_string()) {
            const auto& path = preview["test_actor"].get_ref<const std::string&>();
            if (valid_catalog_path(path)) {
                const auto source = project / fs::path{path};
                const auto found = std::ranges::find_if(b.catalog->resources, [&](const CatalogResource& row) {
                    return row.type == ResourceType::utc && row.format == "json"
                        && b.catalog->sources.at(row.id - 1).path == source;
                });
                if (found != b.catalog->resources.end()) { reply.actor_path = found->path; }
            }
        }
        reply.ok = true;
    } catch (const std::exception&) {
        reply.diagnostic = "Cannot read the project's preview test actor";
    }
}

void run_set_preview_test_actor(WorkspaceLifecycleBindings& b,
    const WorkspaceLifecycleRequest& req, WorkspaceLifecycleReply& reply)
{
    std::string error;
    const auto root = resolve_module_root(*b.project, error);
    if (root.empty()) {
        reply.diagnostic = std::move(error);
        return;
    }
    const auto found = std::ranges::find_if(b.catalog->resources, [&](const CatalogResource& row) {
        return row.format == "json" && row.type == ResourceType::utc && row.path == req.actor_path;
    });
    if (found == b.catalog->resources.end()) {
        reply.diagnostic = "Preview test actor must be a live Creature (.utc.json) resource in the catalog";
        return;
    }
    const auto& src = b.catalog->sources[found->id - 1];
    if (src.path.empty() || fs::is_symlink(src.path) || !fs::is_regular_file(src.path)
        || !inside(root, fs::canonical(src.path))) {
        reply.diagnostic = "Preview test actor file is unavailable";
        return;
    }
    const auto manifest_path = fs::canonical(*b.project) / "rollnw.json";
    if (!fs::is_regular_file(manifest_path)) {
        reply.diagnostic = "Project manifest rollnw.json is missing";
        return;
    }
    try {
        auto manifest = Json::parse(read_file_bytes(manifest_path));
        if (!manifest.is_object()) {
            reply.diagnostic = "Project manifest must be a JSON object";
            return;
        }
        if (manifest.contains("preview") && !manifest.at("preview").is_object()) {
            reply.diagnostic = "Project preview settings must be a JSON object";
            return;
        }
        const auto rel_from_project = fs::relative(fs::canonical(src.path), fs::canonical(*b.project)).generic_string();
        manifest["preview"]["test_actor"] = rel_from_project;
        write_file_atomic(manifest_path, manifest.dump(2) + "\n");
        reply.ok = true;
        reply.actor_path = found->path;
        reply.content_revision = b.catalog->content_revision;
    } catch (const std::exception& ex) {
        reply.diagnostic = ex.what();
    }
}

} // namespace

bool execute_workspace_lifecycles(WorkspaceAuthoring& owner,
    std::span<const WorkspaceLifecycleRequest> input,
    std::span<WorkspaceLifecycleReply> output,
    std::string& error)
{
    error.clear();
    if (input.size() != output.size() || input.size() > 8) {
        error = error_with_context("Invalid workspace lifecycle batch size");
        return false;
    }
    WorkspaceLifecycleBindings bindings;
    if (!workspace_authoring_lifecycle_bindings(owner, bindings, error)) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& req = input[i];
        auto& reply = output[i];
        reply = {};
        reply.request = req.request;
        reply.world = bindings.catalog->world;
        reply.catalog_generation = bindings.catalog->generation;
        reply.content_revision = bindings.catalog->content_revision;
        reply.kind = req.kind;
        if (req.world != bindings.catalog->world || req.catalog_generation != bindings.catalog->generation) {
            reply.diagnostic = "Stale world or catalog generation";
            continue;
        }
        if (req.content_revision != bindings.catalog->content_revision) {
            reply.diagnostic = "Catalog changed; refresh and submit again";
            continue;
        }
        switch (req.kind) {
        case WorkspaceLifecycleKind::create_areas:
        case WorkspaceLifecycleKind::delete_areas:
            try {
                const size_t count = req.kind == WorkspaceLifecycleKind::create_areas ? req.areas.size() : req.deletions.size();
                if (!count || count > workspace_lifecycle_batch_limit) {
                    reply.diagnostic = "Invalid area lifecycle batch size";
                    break;
                }
                if (req.kind == WorkspaceLifecycleKind::create_areas) {
                    run_create_areas(owner, bindings, req, reply);
                } else {
                    run_delete_areas(owner, bindings, req, reply);
                }
            } catch (const std::exception& ex) {
                reply.diagnostic = ex.what();
            }
            break;
        case WorkspaceLifecycleKind::create_blueprints:
            run_create_blueprints(owner, bindings, req, reply);
            break;
        case WorkspaceLifecycleKind::save_as_blueprints:
        case WorkspaceLifecycleKind::update_blueprints:
            run_save_as_or_update_blueprints(owner, bindings, req, reply);
            break;
        case WorkspaceLifecycleKind::scan_blueprint_references:
            run_scan_blueprint_references(owner, bindings, req, reply);
            break;
        case WorkspaceLifecycleKind::apply_blueprint_references:
        case WorkspaceLifecycleKind::restore_blueprint_references:
            run_apply_or_restore_blueprint_references(owner, bindings, req, reply);
            break;
        case WorkspaceLifecycleKind::cancel_blueprint_references:
            run_cancel_blueprint_references(bindings, req, reply);
            break;
        case WorkspaceLifecycleKind::set_preview_test_actor:
            run_set_preview_test_actor(bindings, req, reply);
            break;
        case WorkspaceLifecycleKind::get_preview_test_actor:
            run_get_preview_test_actor(bindings, reply);
            break;
        }
    }
    return true;
}

} // namespace nw::server
