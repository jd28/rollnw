#include "workspace_graphs.hpp"
#include "workspace_files.hpp"
#include "workspace_identities.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/PropsetPool.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "browser_protocol.hpp"

#include <absl/container/flat_hash_set.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <limits>
#include <random>
#include <stdexcept>

namespace nw::server {
namespace {
using Json = nlohmann::json;
using Collection = WorkspaceCollection;
constexpr std::array area_names{"creatures", "doors", "encounters", "items", "placeables", "sounds", "stores", "triggers", "waypoints"};
constexpr std::array area_types{ObjectType::creature, ObjectType::door, ObjectType::encounter, ObjectType::item,
    ObjectType::placeable, ObjectType::sound, ObjectType::store, ObjectType::trigger, ObjectType::waypoint};
constexpr size_t equipment_slots = std::tuple_size_v<decltype(Equips::equips)>;
constexpr std::array store_names{"armor", "miscellaneous", "potions", "rings", "weapons"};

uint32_t fixed_object_bytes(ObjectType type, smalls::Runtime& runtime)
{
    ERRARE("[server/layouts] fixed layouts object_type={}", static_cast<uint32_t>(type));
    size_t native = 0;
    switch (type) {
    case ObjectType::creature:
        native = sizeof(Creature);
        break;
    case ObjectType::door:
        native = sizeof(Door);
        break;
    case ObjectType::encounter:
        native = sizeof(Encounter);
        break;
    case ObjectType::item:
        native = sizeof(Item);
        break;
    case ObjectType::placeable:
        native = sizeof(Placeable);
        break;
    case ObjectType::sound:
        native = sizeof(Sound);
        break;
    case ObjectType::store:
        native = sizeof(Store);
        break;
    case ObjectType::trigger:
        native = sizeof(Trigger);
        break;
    case ObjectType::waypoint:
        native = sizeof(Waypoint);
        break;
    default:
        throw std::runtime_error(error_with_context("Unsupported blueprint native layout"));
    }
    uint64_t bytes = native + sizeof(ObjectArrayPayload);
    require_with_context(bytes <= workspace_blueprint_bytes_limit, "Blueprint fixed layout byte budget exceeded");
    std::vector<smalls::TypeID> propsets;
    runtime.object_propset_types(type, propsets);
    for (const auto id : propsets) {
        const auto* def = runtime.get_struct_def(id);
        require_with_context(def && def->is_propset, "Missing blueprint propset layout");
        constexpr auto alignment = alignof(smalls::PropsetHeader);
        const uint64_t stride = (sizeof(smalls::PropsetHeader) + uint64_t{def->size} + alignment - 1) / alignment * alignment;
        ERRARE("[server/layouts] propset_stride={} accumulated={} limit={}", stride, bytes, workspace_blueprint_bytes_limit);
        require_with_context(stride <= workspace_blueprint_bytes_limit - bytes, "Blueprint fixed layout byte budget exceeded");
        bytes += stride;
    }
    return static_cast<uint32_t>(bytes);
}

void add_blueprint_costs(WorkspaceBlueprintCost& total, const WorkspaceBlueprintCost& cost)
{
    ERRARE("[server/blueprints] bytes: source={} accumulated={} payload={} accumulated={} fixed={} accumulated={} limit={}; entries={} accumulated={} limit={}",
        cost.source_bytes, total.source_bytes, cost.payload_bytes, total.payload_bytes,
        cost.fixed_bytes, total.fixed_bytes, workspace_blueprint_bytes_limit,
        cost.entries, total.entries, workspace_blueprint_entries_limit);
    require_with_context(cost.source_bytes <= workspace_blueprint_bytes_limit - total.source_bytes, "Blueprint source byte budget exceeded");
    require_with_context(cost.payload_bytes <= workspace_blueprint_bytes_limit - total.payload_bytes, "Blueprint payload byte budget exceeded");
    require_with_context(cost.entries <= workspace_blueprint_entries_limit - total.entries, "Blueprint structural entry budget exceeded");
    require_with_context(cost.fixed_bytes <= workspace_blueprint_bytes_limit - total.fixed_bytes, "Blueprint fixed layout byte budget exceeded");
    total.source_bytes += cost.source_bytes;
    total.payload_bytes += cost.payload_bytes;
    total.entries += cost.entries;
    total.fixed_bytes += cost.fixed_bytes;
}

bool inventory_collection(Collection collection)
{
    return collection == Collection::inventory || (collection >= Collection::store_armor && collection <= Collection::store_weapons);
}
bool supports_inventory(ObjectType type)
{
    return type == ObjectType::creature || type == ObjectType::item || type == ObjectType::placeable;
}
ObjectType child_type(ObjectType parent, Collection collection)
{
    if (parent == ObjectType::area && collection >= Collection::creatures && collection <= Collection::waypoints) {
        return area_types[static_cast<size_t>(collection) - 1];
    }
    if ((collection == Collection::inventory && supports_inventory(parent))
        || (collection == Collection::equipment && parent == ObjectType::creature)
        || (collection >= Collection::store_armor && collection <= Collection::store_weapons && parent == ObjectType::store)) {
        return ObjectType::item;
    }
    return ObjectType::invalid;
}
bool valid_handle(ObjectHandle handle)
{
    return handle.id != object_invalid && handle.version != ObjectHandle::max_version
        && (handle.type == ObjectType::module || handle.type == ObjectType::area || std::ranges::find(area_types, static_cast<ObjectType>(handle.type)) != area_types.end());
}
const ObjectBase& native(ObjectManager& objects, ObjectHandle handle)
{
    const auto* object = objects.get_object_base(handle);
    require_with_context(valid_handle(handle) && object && object->handle() == handle, "Stale or mismatched workspace graph handle");
    return *object;
}

void check_layouts(uint64_t world, std::span<const WorkspaceGraph> graphs)
{
    require_with_context(world && graphs.size() <= workspace_graph_limit, "Invalid workspace graph batch");
    absl::flat_hash_set<uint32_t> documents;
    absl::flat_hash_set<uint64_t> handles;
    for (const auto& graph : graphs) {
        ERRARE("[server/graphs] document={} world={} nodes={}", graph.document, graph.world, graph.nodes.size());
        require_with_context(graph.world == world && graph.document && graph.document <= browser_catalog_limit
                && documents.insert(graph.document).second,
            "Invalid or repeated workspace graph document");
        require_with_context(!graph.nodes.empty() && graph.nodes.size() <= workspace_binding_limit - handles.size(), "Workspace graph node capacity exceeded");
        const auto type = static_cast<ObjectType>(graph.nodes[0].object.type);
        require_with_context((type == ObjectType::module && graph.profile == SerializationProfile::instance && graph.nodes.size() == 1)
                || (type == ObjectType::area && graph.profile == SerializationProfile::instance)
                || (std::ranges::find(area_types, type) != area_types.end()
                    && (graph.profile == SerializationProfile::blueprint || graph.profile == SerializationProfile::instance)),
            "Unsupported workspace graph root/profile");
        std::vector<uint32_t> depths(graph.nodes.size());
        for (size_t i = 0; i < graph.nodes.size(); ++i) {
            const auto& row = graph.nodes[i];
            ERRARE("[server/graphs] node={} object={} parent={} collection={} index={}", i, row.object.to_ull(), row.parent, static_cast<int>(row.collection), row.index);
            require_with_context(valid_handle(row.object) && handles.insert(row.object.to_ull()).second, "Invalid or repeated workspace graph object");
            if (!i) {
                require_with_context(row.parent == UINT32_MAX && row.collection == Collection::root && !row.index
                        && !row.x && !row.y && !row.infinite && !row.reference,
                    "Invalid workspace graph root coordinates");
                continue;
            }
            require_with_context(row.parent < i && row.object.type == child_type(graph.nodes[row.parent].object.type, row.collection), "Invalid workspace graph ownership");
            depths[i] = depths[row.parent] + 1;
            require_with_context(depths[i] <= workspace_graph_depth_limit, "Workspace graph nesting exceeds limit");
            const bool reference = graph.profile == SerializationProfile::blueprint;
            require_with_context(row.reference == reference && (!reference || row.resref.length()), "Invalid workspace reference provenance");
            require_with_context(inventory_collection(row.collection) || (!row.x && !row.y && !row.infinite), "Invalid workspace graph container metadata");
            require_with_context(row.collection >= Collection::store_armor || !row.infinite, "Infinite item outside a store");
            require_with_context(row.collection != Collection::equipment || row.index < equipment_slots, "Invalid workspace equipment slot");
            const auto& previous = graph.nodes[i - 1];
            require_with_context(i == 1 || row.parent >= previous.parent, "Workspace graph is not breadth-first");
            const bool same_collection = i > 1 && row.parent == previous.parent && row.collection == previous.collection;
            require_with_context(i == 1 || row.parent != previous.parent || row.collection >= previous.collection, "Workspace graph collection order changed");
            if (row.collection == Collection::equipment) {
                require_with_context(!same_collection || row.index > previous.index, "Duplicate workspace equipment slot");
            } else {
                require_with_context(row.index == (same_collection ? previous.index + 1 : 0), "Workspace graph collection index gap");
            }
        }
    }
}

void append_native_children(ObjectManager& objects, const WorkspaceGraphNode& row, uint32_t parent,
    bool reference, std::vector<WorkspaceGraphNode>& rows, absl::flat_hash_set<uint64_t>& handles)
{
    const auto& object = native(objects, row.object);
    // Module areas reference independent documents; they are not graph children.
    if (row.object.type == ObjectType::module) { return; }
    const auto append = [&](ObjectHandle handle, Collection collection, size_t index, uint16_t x = 0, uint16_t y = 0, bool infinite = false) {
        ERRARE("[server/graphs] parent={} child={} collection={} index={}", row.object.to_ull(), handle.to_ull(), static_cast<int>(collection), index);
        const auto& child = native(objects, handle);
        require_with_context(child.handle().type == child_type(object.handle().type, collection), "Workspace graph child has the wrong type");
        require_with_context(handles.size() < workspace_binding_limit && handles.insert(handle.to_ull()).second, "Repeated ownership, cycle or workspace graph capacity exceeded");
        require_with_context(index <= UINT32_MAX, "Workspace graph child index exceeds limit");
        rows.push_back({handle, parent, collection, static_cast<uint32_t>(index), x, y, infinite, reference, child.resref});
    };
    if (const auto* area = object.as_area()) {
        const auto children = [&](const auto& values, Collection collection) {
            for (size_t i = 0; i < values.size(); ++i) {
                require_with_context(values[i] != nullptr, "Null workspace area child");
                append(values[i]->handle(), collection, i);
            }
        };
        children(area->creatures, Collection::creatures);
        children(area->doors, Collection::doors);
        children(area->encounters, Collection::encounters);
        children(area->items, Collection::items);
        children(area->placeables, Collection::placeables);
        children(area->sounds, Collection::sounds);
        children(area->stores, Collection::stores);
        children(area->triggers, Collection::triggers);
        children(area->waypoints, Collection::waypoints);
    }
    const auto inventory = [&](const Inventory& items, Collection collection) {
        require_with_context(items.owner == &object, "Workspace inventory owner mismatch");
        for (size_t i = 0; i < items.items.size(); ++i) {
            const auto& item = items.items[i];
            require_with_context(item.item.is<ObjectHandle>(), "Unresolved workspace inventory reference");
            append(item.item.as<ObjectHandle>(), collection, i, item.pos_x, item.pos_y, item.infinite);
        }
    };
    if (const auto* items = objects.components().find_inventory(object)) { inventory(*items, Collection::inventory); }
    if (const auto* creature = object.as_creature()) {
        require_with_context(creature->equipment.owner_ == creature, "Workspace equipment owner mismatch");
        for (size_t i = 0; i < creature->equipment.equips.size(); ++i) {
            const auto& item = creature->equipment.equips[i];
            if (item.is<Resref>()) {
                require_with_context(!item.as<Resref>().length(), "Unresolved workspace equipment reference");
            } else if (item.is<ObjectHandle>() && item.as<ObjectHandle>() != ObjectHandle{}) {
                append(item.as<ObjectHandle>(), Collection::equipment, i);
            }
        }
    }
    if (const auto* items = objects.components().find_store_inventory(object)) {
        inventory(items->armor, Collection::store_armor);
        inventory(items->miscellaneous, Collection::store_miscellaneous);
        inventory(items->potions, Collection::store_potions);
        inventory(items->rings, Collection::store_rings);
        inventory(items->weapons, Collection::store_weapons);
    }
}

bool same_coordinates(const WorkspaceGraphNode& a, const WorkspaceGraphNode& b)
{
    return a.object.type == b.object.type && a.parent == b.parent && a.collection == b.collection
        && a.index == b.index && a.x == b.x && a.y == b.y && a.infinite == b.infinite
        && a.reference == b.reference && a.resref == b.resref;
}
uint16_t position(const Json& value)
{
    require_with_context(value.is_number_integer() && value >= 0 && value <= UINT16_MAX, "Invalid workspace snapshot inventory position");
    return value.get<uint16_t>();
}

template <typename JsonValue, typename Append>
void snapshot_children(JsonValue& value, ObjectType type, Append append,
    std::span<const WorkspaceSnapshotCollection> replacements = {})
{
    if (type == ObjectType::module) {
        require_with_context(value.is_object() && value.value("$type", std::string{}) == "IFO"
                && value.contains("$version") && value.at("$version").is_number_integer()
                && value.at("$version") == Module::json_archive_version
                && value.contains("areas") && value.at("areas").is_array(),
            "Invalid workspace Module snapshot");
        for (size_t i = 0; i < value.at("areas").size(); ++i) {
            ERRARE("[server/graphs] Module area reference index={}", i);
            require_with_context(value.at("areas")[i].is_string(), "Module area must reference a separate document");
        }
        return;
    }
    require_with_context(value.is_object() && value.contains("object") && value.at("object").is_object()
            && value.at("object").contains("resref") && value.at("object").at("resref").is_string(),
        "Workspace snapshot object identity missing");
    require_with_context(type == ObjectType::area || !value.contains("$type"), "Legacy embedded workspace object");
    require_with_context(value.contains("components") && value.at("components").is_object(), "Workspace snapshot components missing");
    auto& components = value.at("components");
    for (size_t c = 0; c < area_names.size(); ++c) {
        const auto found = value.find(area_names[c]);
        if (type != ObjectType::area) {
            require_with_context(found == value.end(), "Area collection on non-area workspace snapshot");
            continue;
        }
        require_with_context(found != value.end() && found->is_array(), "Workspace snapshot area collection missing");
        auto* items = &*found;
        const auto collection = static_cast<Collection>(c + 1);
        const auto replacement = std::ranges::find(replacements, collection, &WorkspaceSnapshotCollection::collection);
        if (replacement != replacements.end()) { items = replacement->values; }
        require_with_context(items && items->is_array(), "Workspace replacement collection is not an array");
        for (size_t n = 0; n < items->size(); ++n) {
            append((*items)[n], collection, n);
        }
    }
    const auto inventory = [&](auto& items, Collection collection) {
        require_with_context(items.is_array() && child_type(type, collection) == ObjectType::item, "Invalid workspace snapshot inventory");
        for (size_t n = 0; n < items.size(); ++n) {
            auto& item = items[n];
            require_with_context(item.is_object() && item.contains("item") && item.contains("position")
                    && item.at("position").is_array() && item.at("position").size() == 2,
                "Invalid workspace snapshot inventory entry");
            bool infinite = false;
            if (collection >= Collection::store_armor) {
                require_with_context(item.contains("infinite") && item.at("infinite").is_boolean(), "Workspace snapshot store flag missing");
                infinite = item.at("infinite").template get<bool>();
            } else {
                require_with_context(!item.contains("infinite"), "Store flag outside a workspace store");
            }
            append(item.at("item"), collection, n, position(item.at("position")[0]), position(item.at("position")[1]), infinite);
        }
    };
    if (components.contains("inventory")) { inventory(components.at("inventory"), Collection::inventory); }
    const auto equipment = components.find("equipment");
    if (type == ObjectType::creature) {
        require_with_context(equipment != components.end() && (equipment->is_object() || equipment->is_null()), "Workspace snapshot equipment missing");
        size_t count = 0;
        for (size_t slot = 0; slot < equipment_slots; ++slot) {
            const auto name = equip_index_to_string(static_cast<EquipIndex>(slot));
            if (equipment->contains(name)) {
                append(equipment->at(name), Collection::equipment, slot);
                ++count;
            }
        }
        require_with_context(count == equipment->size(), "Unknown workspace snapshot equipment slot");
    } else {
        require_with_context(equipment == components.end(), "Equipment on non-creature workspace snapshot");
    }
    if (components.contains("store_inventory")) {
        auto& store = components.at("store_inventory");
        require_with_context(type == ObjectType::store && store.is_object(), "Invalid workspace snapshot store");
        for (size_t c = 0; c < store_names.size(); ++c) {
            require_with_context(store.contains(store_names[c]), "Workspace snapshot store collection missing");
            inventory(store.at(store_names[c]), static_cast<Collection>(static_cast<size_t>(Collection::store_armor) + c));
        }
    }
}

template <typename JsonValue>
std::vector<JsonValue*> snapshot_objects(const WorkspaceGraph& graph, JsonValue& snapshot)
{
    std::vector<JsonValue*> values{&snapshot};
    values.reserve(graph.nodes.size());
    for (size_t i = 0; i < values.size(); ++i) {
        auto& value = *values[i];
        const auto& row = graph.nodes[i];
        snapshot_children(value, static_cast<ObjectType>(row.object.type), [&](JsonValue& child, Collection collection, size_t index, uint16_t x = 0, uint16_t y = 0, bool infinite = false) {
            require_with_context(values.size() < graph.nodes.size(), "Workspace snapshot contains extra objects");
            const auto& expected = graph.nodes[values.size()];
            require_with_context(child.is_object() && expected.parent == i && expected.collection == collection && expected.index == index
                    && expected.x == x && expected.y == y && expected.infinite == infinite,
                "Workspace snapshot ownership changed or objects were dropped");
            values.push_back(&child);
        });
        if (row.object.type != ObjectType::module) {
            require_with_context(value.at("object").at("resref").template get_ref<const std::string&>() == row.resref.view(),
                "Workspace snapshot object identity changed");
        }
    }
    require_with_context(values.size() == graph.nodes.size(), "Workspace snapshot dropped objects");
    return values;
}

template <typename JsonValue, typename Visitor>
void visit_instance_objects(JsonValue& value, ObjectType type, size_t& total, Visitor&& visit)
{
    struct Row {
        JsonValue* value;
        ObjectType type;
        uint32_t depth;
    };
    std::vector<Row> rows{{&value, type, 0}};
    std::vector<uuids::uuid> identities;
    for (size_t i = 0; i < rows.size(); ++i) {
        require_with_context(total < workspace_binding_limit, "Instance identity node limit exceeded");
        ++total;
        const auto row = rows[i];
        snapshot_children(*row.value, row.type, [&](JsonValue& child, Collection collection, size_t, uint16_t = 0, uint16_t = 0, bool = false) {
            require_with_context(child.is_object() && row.depth < workspace_graph_depth_limit
                    && rows.size() < workspace_binding_limit,
                "Instance archive reference or depth/node limit exceeded");
            const auto child_kind = child_type(row.type, collection);
            require_with_context(child_kind != ObjectType::invalid, "Invalid instance child type");
            rows.push_back({&child, child_kind, row.depth + 1});
        });
        const auto& id = row.value->at("object").at("uuid");
        require_with_context(id.is_string(), "Instance archive UUID missing");
        const auto uuid = uuids::uuid::from_string(id.template get_ref<const std::string&>());
        require_with_context(uuid && !uuid->is_nil(), "Invalid or nil instance archive UUID");
        identities.push_back(*uuid);
        visit(*row.value, *uuid);
    }
    std::sort(identities.begin(), identities.end());
    require_with_context(std::adjacent_find(identities.begin(), identities.end()) == identities.end(), "Duplicate instance archive UUID");
}

} // namespace

bool measure_workspace_object_layouts(smalls::Runtime& runtime, std::span<const ObjectType> input,
    std::span<uint32_t> output, std::string& error)
{
    ERRARE("[server/layouts] measure count={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= 128,
            "Invalid native object layout batch");
        std::array<uint32_t, 128> staged{};
        std::array<uint32_t, area_types.size()> cache{};
        for (size_t i = 0; i < input.size(); ++i) {
            const auto found = std::ranges::find(area_types, input[i]);
            require_with_context(found != area_types.end(), "Unsupported native object layout type");
            auto& bytes = cache[static_cast<size_t>(found - area_types.begin())];
            if (!bytes) { bytes = fixed_object_bytes(input[i], runtime); }
            staged[i] = bytes;
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool measure_workspace_native_storage(ObjectManager& objects, std::span<const ObjectHandle> input,
    std::span<size_t> output, std::string& error)
{
    ERRARE("[server/storage] native storage count={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= 128,
            "Invalid native storage batch");
        std::array<size_t, 128> staged{};
        const auto& components = objects.components();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto handle = input[i];
            ERRARE("[server/storage] row={} object={}", i, handle.to_ull());
            require_with_context(objects.valid(handle)
                    && std::ranges::find(area_types, handle.type) != area_types.end(),
                "Native storage requires a live placed object");
            const auto* object = objects.get_object_base(handle);
            auto& bytes = staged[i];
            auto add = [&](size_t count, size_t stride = 1) {
                require_with_context(count <= (std::numeric_limits<size_t>::max() - bytes) / stride,
                    "Native storage byte count overflow");
                bytes += count * stride;
            };
            auto buffer = [&](const auto& values) {
                add(values.capacity(), sizeof(typename std::remove_cvref_t<decltype(values)>::value_type));
            };
            auto inventory = [&](const Inventory& value) {
                buffer(value.items);
                buffer(value.inventory_bitset);
            };
            add(object->name.retained_bytes());
            add(object->comment.capacity());
            add(1);
            add(object->effects().capacity(), sizeof(EffectHandle));
            for (const auto& effect_handle : object->effects()) {
                const auto* effect = kernel::effects().get(effect_handle.runtime_handle);
                require_with_context(effect != nullptr, "Native storage contains an invalid effect handle");
                add(Effect::total_size());
                for (size_t index = 0; index < Effect::strings_count; ++index) {
                    add(effect->strings()[index].capacity());
                    add(1);
                }
            }
            if (components.find_spatial(handle)) { add(sizeof(ObjectSpatialState)); }
            if (components.find_vitals(handle)) { add(sizeof(ObjectVitalsState)); }
            if (const auto* value = components.find_locals(handle)) {
                add(sizeof(ObjectLocalDataState));
                add(value->retained_bytes());
            }
            if (const auto* value = components.find_geometry(handle)) {
                add(sizeof(ObjectGeometryState));
                buffer(value->points);
                buffer(value->spawn_points);
            }
            if (const auto* value = components.find_visual(handle)) {
                add(sizeof(ObjectVisualState));
                buffer(value->models);
                buffer(value->lights);
            }
            if (components.find_item_layout(handle)) { add(sizeof(ObjectItemLayoutState)); }
            if (components.find_item_visuals(handle)) { add(sizeof(ObjectItemVisualState)); }
            if (const auto* value = components.find_item_properties(handle)) {
                add(sizeof(ObjectItemPropertyState));
                buffer(value->entries);
            }
            if (const auto* value = components.find_item_icons(handle)) {
                add(sizeof(ObjectItemIconState));
                buffer(value->layers);
            }

            if (const auto* value = components.find_inventory(*object)) {
                add(sizeof(ObjectInventoryState));
                inventory(*value);
            }
            if (const auto* value = components.find_store_inventory(*object)) {
                add(sizeof(ObjectStoreInventoryState));
                inventory(value->armor);
                inventory(value->miscellaneous);
                inventory(value->potions);
                inventory(value->rings);
                inventory(value->weapons);
                buffer(value->will_not_buy);
                buffer(value->will_only_buy);
            }
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool count_workspace_area_objects(std::span<const Json> input, std::span<uint32_t> output, std::string& error)
{
    ERRARE("[server/workspace_graphs] count_workspace_area_objects input={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= workspace_graph_limit, "Invalid snapshot preflight batch");
        std::array<uint32_t, workspace_graph_limit> counts{};
        size_t total = 0;
        struct Row {
            const Json* value;
            ObjectType type;
            uint32_t depth;
        };
        for (size_t n = 0; n < input.size(); ++n) {
            require_with_context(total < workspace_binding_limit, "Workspace snapshot node limit exceeded");
            ++total;
            std::vector<Row> rows{{&input[n], ObjectType::area, 0}};
            for (size_t i = 0; i < rows.size(); ++i) {
                const auto row = rows[i];
                snapshot_children(*row.value, row.type, [&](const Json& child, Collection collection, size_t, uint16_t = 0, uint16_t = 0, bool = false) {
                    require_with_context(child.is_object(), "Workspace instance must contain inline objects");
                    require_with_context(total < workspace_binding_limit && row.depth < workspace_graph_depth_limit,
                        "Workspace snapshot node/depth limit exceeded");
                    const auto type = child_type(row.type, collection);
                    require_with_context(type != ObjectType::invalid, "Invalid snapshot child type");
                    ++total;
                    rows.push_back({&child, type, row.depth + 1});
                });
            }
            counts[n] = static_cast<uint32_t>(rows.size());
        }
        std::copy_n(counts.begin(), input.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_snapshot_graphs(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceSnapshotGraphSource> input, std::span<WorkspaceSnapshotGraph> output, std::string& error)
{
    ERRARE("[server/graphs] prepare snapshot world={} roots={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && input.size() == output.size() && input.size() <= workspace_graph_limit,
            "Invalid candidate snapshot graph batch");
        std::vector<WorkspaceSnapshotGraph> staged(input.size());
        size_t bindings = 0, nodes = 0;
        std::vector<ObjectHandle> handles;
        for (size_t n = 0; n < input.size(); ++n) {
            const auto& source = input[n];
            ERRARE("[server/graphs] candidate document={} root={}", source.root.document, source.root.object.to_ull());
            require_with_context(source.source && source.root.object.type == ObjectType::area
                    && source.root.profile == SerializationProfile::instance && source.root.document
                    && source.root.document <= browser_catalog_limit,
                "Candidate snapshot requires an Area instance");
            require_with_context(source.identities.size() <= workspace_binding_limit - bindings,
                "Candidate snapshot identity capacity exceeded");
            bindings += source.identities.size();
            for (size_t i = 0; i < source.identities.size(); ++i) {
                require_with_context(!source.identities[i].uuid.is_nil()
                        && (!i || source.identities[i - 1].uuid < source.identities[i].uuid),
                    "Candidate snapshot identities must be sorted unique UUIDs");
            }
            for (size_t i = 0; i < source.replacements.size(); ++i) {
                const auto& row = source.replacements[i];
                require_with_context(row.collection >= Collection::creatures && row.collection <= Collection::waypoints
                        && row.values && row.values->is_array()
                        && (!i || source.replacements[i - 1].collection < row.collection),
                    "Candidate replacement collections must be sorted unique Area arrays");
            }
            auto& candidate = staged[n];
            candidate.graph = {world, source.root.document, SerializationProfile::instance, {}};
            const auto& root = native(objects, source.root.object);
            require_with_context(nodes < workspace_binding_limit, "Candidate snapshot node capacity exceeded");
            ++nodes;
            candidate.graph.nodes.push_back({root.handle(), UINT32_MAX, Collection::root, 0, 0, 0, false, false, root.resref});
            candidate.nodes.push_back(source.source);
            std::vector<uint32_t> depths{0};
            for (size_t i = 0; i < candidate.nodes.size(); ++i) {
                const auto row = candidate.graph.nodes[i];
                auto& value = *candidate.nodes[i];
                const auto depth = depths[i];
                require_with_context(value.at("object").at("resref").get_ref<const std::string&>() == row.resref.view(),
                    "Candidate snapshot native ResRef differs");
                handles.push_back(row.object);
                snapshot_children(value, static_cast<ObjectType>(row.object.type), [&](Json& child, Collection collection, size_t index, uint16_t x = 0, uint16_t y = 0, bool infinite = false) {
                        require_with_context(nodes < workspace_binding_limit && depth < workspace_graph_depth_limit
                                && child.is_object(),
                            "Candidate snapshot reference or node/depth capacity exceeded");
                        const auto& id = child.at("object").at("uuid");
                        require_with_context(id.is_string(), "Candidate snapshot UUID missing");
                        const auto uuid = uuids::uuid::from_string(id.get_ref<const std::string&>());
                        require_with_context(uuid && !uuid->is_nil(), "Candidate snapshot UUID invalid");
                        const auto found = std::lower_bound(source.identities.begin(), source.identities.end(), *uuid,
                            [](const auto& identity, const auto& key) { return identity.uuid < key; });
                        require_with_context(found != source.identities.end() && found->uuid == *uuid,
                            "Candidate snapshot UUID has no live binding");
                        const auto& object = native(objects, found->object);
                        require_with_context(object.uuid == *uuid && object.handle().type == child_type(row.object.type, collection),
                            "Candidate snapshot UUID/type binding changed");
                        ++nodes;
                        candidate.graph.nodes.push_back({object.handle(), static_cast<uint32_t>(i), collection,
                            static_cast<uint32_t>(index), x, y, infinite, false, object.resref});
                        candidate.nodes.push_back(&child);
                        depths.push_back(depth + 1); }, i ? std::span<const WorkspaceSnapshotCollection>{} : source.replacements);
            }
        }
        std::sort(handles.begin(), handles.end());
        require_with_context(std::adjacent_find(handles.begin(), handles.end()) == handles.end(),
            "Candidate snapshot contains shared native ownership");
        for (size_t i = 0; i < input.size(); ++i) {
            for (size_t j = 0; j < i; ++j) {
                require_with_context(input[i].root.document != input[j].root.document, "Duplicate candidate snapshot document");
            }
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_workspace_instance_identities(std::span<const WorkspaceInstanceSource> input,
    std::span<std::vector<uuids::uuid>> output, std::string& error)
{
    ERRARE("[server/graphs] instance identities roots={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= 128,
            "Invalid instance identity batch size");
        std::vector<std::vector<uuids::uuid>> staged(input.size());
        size_t total = 0;
        for (size_t n = 0; n < input.size(); ++n) {
            ERRARE("[server/graphs] instance root={} type={}", n, int(input[n].type));
            require_with_context(input[n].value && std::ranges::find(area_types, input[n].type) != area_types.end(),
                "Instance identity root must be a placed-object type");
            visit_instance_objects(*input[n].value, input[n].type, total, [&](const Json&, const uuids::uuid& uuid) {
                staged[n].push_back(uuid);
            });
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool copy_workspace_instance_archives(std::span<const WorkspaceInstanceSource> input,
    std::span<Json> output, std::string& error)
{
    ERRARE("[server/graphs] copy instance archives roots={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= 128,
            "Invalid instance copy batch size");
        if (input.empty()) { return true; }
        std::vector<Json> staged(input.size());
        std::vector<uuids::uuid> originals, generated;
        std::random_device random;
        uuids::basic_uuid_random_generator<std::random_device> generate{random};
        size_t total = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/graphs] copy root={} type={}", i, int(input[i].type));
            require_with_context(input[i].value && std::ranges::find(area_types, input[i].type) != area_types.end(),
                "Instance copy root must be a placed-object type");
            staged[i] = *input[i].value;
            visit_instance_objects(staged[i], input[i].type, total, [&](Json& value, const uuids::uuid& original) {
                const auto fresh = generate();
                require_with_context(!fresh.is_nil(), "Generated instance UUID is nil");
                originals.push_back(original);
                generated.push_back(fresh);
                value.at("object").at("uuid") = uuids::to_string(fresh);
            });
        }
        std::sort(originals.begin(), originals.end());
        std::sort(generated.begin(), generated.end());
        require_with_context(std::adjacent_find(generated.begin(), generated.end()) == generated.end(),
            "Generated instance UUID collision");
        for (const auto& uuid : generated) {
            require_with_context(!std::binary_search(originals.begin(), originals.end(), uuid),
                "Generated instance UUID collides with a source");
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool compose_workspace_blueprint_instances(uint64_t world,
    std::span<const WorkspaceBlueprintInstanceSource> input, std::span<Json> output, std::string& error)
{
    ERRARE("[server/blueprints] compose instances world={} roots={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && input.size() <= browser_request_limit && input.size() == output.size(), "Invalid blueprint instance batch");
        size_t nodes = 0, source_bytes = 0, native_bytes = 0, final_bytes = 0, source_events = 0;
        const auto measure = [&](const Json* value, size_t& bytes) {
            const detail::WorkspaceJsonMeasure request{value, 0};
            detail::WorkspaceJsonMetrics measured;
            const bool valid = detail::measure_workspace_json({&request, 1}, {&measured, 1}, error, workspace_operation_limit - bytes);
            require_with_context(valid, error);
            bytes += measured.bytes;
            return measured.events;
        };
        for (const auto& row : input) {
            require_with_context(row.graph && row.instance, "Missing blueprint instance inputs");
            check_layouts(world, {row.graph, 1});
            require_with_context(row.graph->profile == SerializationProfile::blueprint
                    && row.sources.size() == row.graph->nodes.size()
                    && row.sources.size() <= workspace_binding_limit - nodes,
                "Blueprint instance source layout differs");
            nodes += row.sources.size();
            measure(row.instance, native_bytes);
            (void)snapshot_objects(*row.graph, *row.instance);
            for (size_t i = 0; i < row.sources.size(); ++i) {
                const auto& source = row.sources[i];
                ERRARE("[server/blueprints] preflight node={} path='{}' type={}", i, source.path, static_cast<int>(source.type));
                require_with_context(source.value && source.type == row.graph->nodes[i].object.type,
                    "Blueprint instance source type differs");
                source_events += measure(source.value, source_bytes);
                require_with_context(source_events <= workspace_blueprint_entries_limit, "Blueprint instance source event limit exceeded");
                snapshot_children(*source.value, source.type, [](const Json& child, Collection, size_t, uint16_t = 0, uint16_t = 0, bool = false) {
                    require_with_context(child.is_string(), "Blueprint instance source contains an embedded child");
                });
            }
        }
        std::vector<Json> staged(input.size());
        std::vector<uuids::uuid> originals, generated;
        std::random_device random;
        uuids::basic_uuid_random_generator<std::random_device> generate{random};
        for (size_t n = 0; n < input.size(); ++n) {
            const auto& row = input[n];
            const auto& graph = *row.graph;
            staged[n] = *row.instance;
            std::vector<Json*> values{&staged[n]};
            for (size_t i = 0; i < values.size(); ++i) {
                ERRARE("[server/blueprints] compose root={} node={} path='{}'", n, i, row.sources[i].path);
                auto& value = *values[i];
                const auto& source = *row.sources[i].value;
                const auto type = static_cast<ObjectType>(graph.nodes[i].object.type);
                require_with_context(source.at("object").at("resref") == value.at("object").at("resref"),
                    "Blueprint source/native identity differs");
                // Save children by move before source arrays replace reference
                // containers. Each descendant DOM is moved, never recopied here.
                std::vector<Json> children;
                snapshot_children(value, type, [&](Json& child, Collection, size_t, uint16_t = 0, uint16_t = 0, bool = false) {
                    children.push_back(std::move(child));
                });
                const auto location = value.at("components").at("location");
                const bool has_scale = value.at("components").contains("scale");
                const auto scale = value.at("components").value("scale", Json{});
                value.update(source, true);
                value["components"]["location"] = location;
                if (has_scale) {
                    value["components"]["scale"] = scale;
                } else {
                    value["components"].erase("scale");
                }
                if (type == ObjectType::creature) {
                    auto& equipment = value.at("components").at("equipment");
                    for (auto slot = equipment.begin(); slot != equipment.end();) {
                        if (slot->is_string() && slot->get_ref<const std::string&>().empty()) {
                            slot = equipment.erase(slot);
                        } else {
                            ++slot;
                        }
                    }
                }
                size_t child_index = 0;
                snapshot_children(value, type, [&](Json& child, Collection collection, size_t index, uint16_t x = 0, uint16_t y = 0, bool infinite = false) {
                    require_with_context(child.is_string() && child_index < children.size() && values.size() < graph.nodes.size(),
                        "Blueprint instance reference count differs");
                    const auto next = values.size();
                    const auto& expected = graph.nodes[next];
                    const auto resource = Resource::from_path(path_from_string(row.sources[next].path));
                    require_with_context(!child.get_ref<const std::string&>().empty() && child.get_ref<const std::string&>().size() <= Resref::maximum_size
                            && resource.valid() && resource.type == ResourceType::uti
                            && Resref{child.get_ref<const std::string&>()} == resource.resref
                            && expected.parent == i && expected.collection == collection && expected.index == index
                            && expected.x == x && expected.y == y && expected.infinite == infinite,
                        "Blueprint instance resolved reference or coordinates differ");
                    child = std::move(children[child_index++]);
                    values.push_back(&child);
                });
                require_with_context(child_index == children.size(), "Blueprint instance source dropped children");
                if (const auto id = value.at("object").find("uuid"); id != value.at("object").end()) {
                    require_with_context(id->is_string(), "Blueprint instance UUID is not a string");
                    const auto parsed = uuids::uuid::from_string(id->get_ref<const std::string&>());
                    require_with_context(parsed.has_value(), "Blueprint instance UUID is invalid");
                    originals.push_back(*parsed);
                }
                const auto uuid = generate();
                require_with_context(!uuid.is_nil(), "Generated blueprint instance UUID is nil");
                generated.push_back(uuid);
                value["object"]["uuid"] = uuids::to_string(uuid);
            }
            require_with_context(values.size() == graph.nodes.size(), "Blueprint instance source graph is incomplete");
            measure(&staged[n], final_bytes);
        }
        std::sort(originals.begin(), originals.end());
        std::sort(generated.begin(), generated.end());
        require_with_context(std::adjacent_find(generated.begin(), generated.end()) == generated.end(), "Generated blueprint instance UUID collision");
        for (const auto& uuid : generated) {
            require_with_context(!std::binary_search(originals.begin(), originals.end(), uuid), "Generated UUID collides with blueprint source");
        }
        std::move(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_workspace_blueprint_references(std::span<const WorkspaceBlueprintSource> input,
    std::span<std::vector<Resref>> output, std::string& error)
{
    ERRARE("[server/blueprints] read references count={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= workspace_graph_limit, "Invalid blueprint source batch");
        std::array<std::vector<Resref>, workspace_graph_limit> staged;
        size_t references = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            ERRARE("[server/blueprints] source={} path='{}' type={}", i, source.path, static_cast<int>(source.type));
            require_with_context(source.value && std::ranges::find(area_types, source.type) != area_types.end(), "Unsupported blueprint source type");
            snapshot_children(*source.value, source.type, [&](const Json& child, Collection collection, size_t index, uint16_t = 0, uint16_t = 0, bool = false) {
                ERRARE("[server/blueprints] collection={} index={}", static_cast<int>(collection), index);
                require_with_context(child.is_string(), "Blueprint requires item resource references");
                const auto& text = child.get_ref<const std::string&>();
                if (text.empty() && collection == Collection::equipment) { return; }
                require_with_context(!text.empty() && text.size() <= Resref::maximum_size && text.find('\0') == text.npos, "Invalid blueprint item reference");
                require_with_context(references < workspace_binding_limit, "Blueprint reference count exceeds limit");
                ++references;
                staged[i].emplace_back(text);
            });
        }
        std::move(staged.begin(), staged.begin() + input.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool count_workspace_blueprint_objects(std::span<const std::vector<uint32_t>> references,
    std::span<const WorkspaceBlueprintCost> costs, std::span<const uint32_t> roots,
    std::span<WorkspaceBlueprintCount> output, std::string& error)
{
    ERRARE("[server/blueprints] count sources={} roots={} output={}", references.size(), roots.size(), output.size());
    error.clear();
    try {
        require_with_context(references.size() <= workspace_binding_limit && roots.size() <= workspace_graph_limit
                && roots.size() == output.size() && costs.size() == references.size(),
            "Invalid blueprint dependency batch");
        size_t edges = 0;
        WorkspaceBlueprintCost unique;
        for (size_t i = 0; i < roots.size(); ++i) {
            ERRARE("[server/blueprints] root={} source={}", i, roots[i]);
            require_with_context(roots[i] < references.size() && std::find(roots.begin(), roots.begin() + i, roots[i]) == roots.begin() + i,
                "Unknown or repeated blueprint root");
        }
        for (size_t i = 0; i < references.size(); ++i) {
            ERRARE("[server/blueprints] unique source={} references={}", i, references[i].size());
            require_with_context(costs[i].source_bytes, "Empty blueprint source");
            add_blueprint_costs(unique, costs[i]);
            require_with_context(references[i].size() <= workspace_binding_limit - edges, "Blueprint dependency edge limit exceeded");
            edges += references[i].size();
            for (auto child : references[i]) {
                ERRARE("[server/blueprints] referenced_source={}", child);
                require_with_context(child < references.size(), "Unknown blueprint dependency source");
            }
        }
        struct Frame {
            uint32_t source;
            size_t next = 0;
        };
        std::vector<Frame> pending;
        std::vector<uint8_t> states(references.size()); // 0 unvisited, 1 visiting, 2 complete.
        std::vector<WorkspaceBlueprintCount> counts(references.size());
        for (uint32_t source = 0; source < references.size(); ++source) {
            if (states[source] == 2) { continue; }
            pending.push_back({source});
            states[source] = 1;
            while (!pending.empty()) {
                auto& frame = pending.back();
                const auto& children = references[frame.source];
                ERRARE("[server/blueprints] source={} stack_depth={}", frame.source, pending.size() - 1);
                if (frame.next < children.size()) {
                    const auto child = children[frame.next++];
                    ERRARE("[server/blueprints] referenced_source={}", child);
                    require_with_context(states[child] != 1, "Cyclic blueprint references");
                    if (states[child] == 0) {
                        require_with_context(pending.size() <= workspace_graph_depth_limit, "Blueprint dependency depth exceeds limit");
                        states[child] = 1;
                        pending.push_back({child});
                    }
                    continue;
                }
                WorkspaceBlueprintCount count{1, 0, costs[frame.source]};
                for (auto child : children) {
                    ERRARE("[server/blueprints] expanded source={} referenced_source={}", frame.source, child);
                    require_with_context(counts[child].objects <= workspace_binding_limit - count.objects, "Expanded blueprint object count exceeds limit");
                    add_blueprint_costs(count.cost, counts[child].cost);
                    count.objects += counts[child].objects;
                    count.depth = std::max(count.depth, counts[child].depth + 1);
                }
                require_with_context(count.depth <= workspace_graph_depth_limit, "Blueprint dependency depth exceeds limit");
                counts[frame.source] = count;
                states[frame.source] = 2;
                pending.pop_back();
            }
        }
        std::array<WorkspaceBlueprintCount, workspace_graph_limit> staged;
        uint32_t total = 0;
        WorkspaceBlueprintCost total_cost;
        for (size_t i = 0; i < roots.size(); ++i) {
            ERRARE("[server/blueprints] root batch index={} source={}", i, roots[i]);
            staged[i] = counts[roots[i]];
            require_with_context(staged[i].objects <= workspace_binding_limit - total, "Blueprint root batch object count exceeds limit");
            add_blueprint_costs(total_cost, staged[i].cost);
            total += staged[i].objects;
        }
        std::copy_n(staged.begin(), roots.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool collect_workspace_graphs(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceGraphRoot> input, std::vector<WorkspaceGraph>& output, std::string& error)
{
    ERRARE("[server/workspace_graphs] collect_workspace_graphs world={} count={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && input.size() <= workspace_graph_limit, "Invalid workspace graph batch");
        std::vector<WorkspaceGraph> result;
        absl::flat_hash_set<uint64_t> handles;
        for (const auto& root : input) {
            ERRARE("[server/graphs] root={} document={} profile={}", root.object.to_ull(), root.document, static_cast<int>(root.profile));
            const auto& object = native(objects, root.object);
            require_with_context(handles.size() < workspace_binding_limit && handles.insert(root.object.to_ull()).second, "Repeated workspace graph root");
            WorkspaceGraph graph{world, root.document, root.profile, {{root.object, UINT32_MAX, Collection::root, 0, 0, 0, false, false, object.resref}}};
            std::vector<uint32_t> depths{0};
            for (size_t i = 0; i < graph.nodes.size(); ++i) {
                const auto row = graph.nodes[i]; // Appending can move the vector.
                const auto before = graph.nodes.size();
                append_native_children(objects, row, static_cast<uint32_t>(i), root.profile == SerializationProfile::blueprint, graph.nodes, handles);
                const auto depth = depths[i] + 1;
                require_with_context(before == graph.nodes.size() || depth <= workspace_graph_depth_limit, "Workspace graph nesting exceeds limit");
                depths.resize(graph.nodes.size(), depth);
            }
            result.push_back(std::move(graph));
        }
        check_layouts(world, result);
        output = std::move(result);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool check_workspace_snapshot_graphs(uint64_t world, std::span<const WorkspaceGraph> graphs,
    std::span<const Json> snapshots, std::string& error)
{
    ERRARE("[server/workspace_graphs] check_workspace_snapshot_graphs world={} graphs={} snapshots={}", world, graphs.size(), snapshots.size());
    error.clear();
    try {
        require_with_context(graphs.size() == snapshots.size(), "Workspace snapshot batch size mismatch");
        check_layouts(world, graphs);
        for (size_t i = 0; i < graphs.size(); ++i) {
            (void)snapshot_objects(graphs[i], snapshots[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool detail::collect_workspace_snapshot_objects(uint64_t world, const WorkspaceGraph& graph,
    Json& snapshot, std::vector<Json*>& output, std::string& error)
{
    ERRARE("[server/graphs] snapshot objects world={} document={} nodes={}", world, graph.document, graph.nodes.size());
    error.clear();
    try {
        check_layouts(world, std::span{&graph, 1});
        auto staged = snapshot_objects(graph, snapshot);
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool bind_workspace_replicas(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceGraph> server, std::span<const ObjectHandle> local_roots,
    WorkspaceReplicaMap& output, std::string& error)
{
    ERRARE("[server/workspace_graphs] bind_workspace_replicas world={} server={} local={}", world, server.size(), local_roots.size());
    error.clear();
    try {
        require_with_context(server.size() == local_roots.size(), "Workspace replica root count mismatch");
        check_layouts(world, server);
        std::vector<WorkspaceGraphRoot> roots;
        for (size_t i = 0; i < server.size(); ++i) {
            roots.push_back({local_roots[i], server[i].document, server[i].profile});
        }
        std::vector<WorkspaceGraph> local;
        if (!collect_workspace_graphs(objects, world, roots, local, error)) { return false; }
        WorkspaceReplicaMap result{world, kernel::services().generation(), {}};
        for (size_t g = 0; g < server.size(); ++g) {
            require_with_context(server[g].nodes.size() == local[g].nodes.size(), "Workspace replica dropped or added objects");
            for (size_t n = 0; n < server[g].nodes.size(); ++n) {
                const auto& from = server[g].nodes[n];
                const auto& to = local[g].nodes[n];
                require_with_context(same_coordinates(from, to), "Workspace replica ownership/type/reference mismatch");
                result.objects.push_back({from.object, to.object, server[g].document});
            }
        }
        std::ranges::sort(result.objects, {}, [](const auto& row) { return row.server.to_ull(); });
        output = std::move(result);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_workspace_replicas(ObjectManager& objects, const WorkspaceReplicaMap& bindings, uint64_t world,
    std::span<const ObjectHandle> input, std::span<ObjectHandle> output, std::string& error)
{
    ERRARE("[server/workspace_graphs] resolve_workspace_replicas world={} count={} output={}", world, input.size(), output.size());
    error.clear();
    try {
        require_with_context(world && world == bindings.world && bindings.service_generation == kernel::services().generation(), "Workspace replica incarnation/services changed");
        require_with_context(input.size() == output.size() && input.size() <= workspace_binding_limit, "Invalid workspace replica lookup batch");
        std::vector<ObjectHandle> result;
        result.reserve(input.size());
        for (auto handle : input) {
            ERRARE("[server/graphs] server object={}", handle.to_ull());
            const auto found = std::ranges::lower_bound(bindings.objects, handle.to_ull(), {}, [](const auto& row) { return row.server.to_ull(); });
            require_with_context(found != bindings.objects.end() && found->server == handle, "Unknown workspace server object");
            native(objects, found->local);
            result.push_back(found->local);
        }
        std::ranges::copy(result, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::server
