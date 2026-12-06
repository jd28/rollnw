#include "area_gff_ownership.hpp"

#include "../../kernel/Kernel.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../serialization/Gff.hpp"
#include "../../util/error_context.hpp"

#include <absl/container/flat_hash_set.h>

#include <algorithm>
#include <array>
#include <stdexcept>

namespace nwn1 {
namespace {
using namespace nw;
using Collection = AreaGffCollection;
constexpr std::array area_lists{"Creature List", "Door List", "Encounter List", "List", "Placeable List", "SoundList", "StoreList", "TriggerList", "WaypointList"};
constexpr std::array area_types{ObjectType::creature, ObjectType::door, ObjectType::encounter, ObjectType::item,
    ObjectType::placeable, ObjectType::sound, ObjectType::store, ObjectType::trigger, ObjectType::waypoint};
constexpr size_t equipment_slots = std::tuple_size_v<decltype(Equips::equips)>;
constexpr size_t store_buckets = 5;

void charge(size_t count, uint32_t& remaining)
{
    ERRARE("[nwn1/area_gff] entries={} remaining={}", count, remaining);
    require_with_context(count <= remaining, "Legacy GFF table/edge work exceeds limit");
    remaining -= static_cast<uint32_t>(count);
}

size_t payload_size(const GffFieldEntry& field, std::span<const uint8_t> data, uint32_t& remaining)
{
    if (field.type <= SerializationType::int32 || field.type == SerializationType::float_
        || field.type >= SerializationType::struct_) { return 0; }
    size_t offset = field.data_or_offset;
    const auto bounds = [&](size_t start, size_t size) {
        require_with_context(start <= data.size() && size <= data.size() - start, "Invalid legacy GFF payload span");
    };
    const auto word = [&](size_t start) {
        bounds(start, 4);
        uint32_t value = 0;
        std::memcpy(&value, data.data() + start, 4);
        return value;
    };
    if (field.type <= SerializationType::double_) {
        bounds(offset, 8);
        return 8;
    }
    const size_t prefix = field.type == SerializationType::resref ? 1 : 4;
    bounds(offset, prefix);
    const size_t size = prefix == 1 ? data[offset] : word(offset);
    bounds(offset + prefix, size);
    if (field.type == SerializationType::locstring) {
        require_with_context(size >= 8, "Invalid legacy localized-string header");
        const auto count = word(offset + 8);
        charge(count, remaining);
        const auto end = offset + prefix + size;
        offset += 12;
        for (uint32_t i = 0; i < count; ++i) {
            require_with_context(end - offset >= 8, "Invalid legacy localized-string entry span");
            const auto length = word(offset + 4);
            offset += 8;
            require_with_context(length <= end - offset, "Invalid legacy localized-string text span");
            offset += length;
        }
        require_with_context(offset == end, "Invalid legacy localized-string payload size");
    }
    return prefix + size;
}

void check_tables(const Gff* gff, std::string_view type, uint32_t& remaining, uint32_t& payload_bytes)
{
    ERRARE("[nwn1/area_gff] file type='{}'", type);
    require_with_context(gff != nullptr, "Required legacy area GFF missing");
    if (!gff->valid()) { throw std::runtime_error(error_with_context(fmt::format("Invalid legacy area GFF: {}", gff->error()))); }
    require_with_context(gff->type() == type && gff->version() == "V3.2", "Unsupported legacy area GFF type/version");
    const auto& h = *gff->head_;
    charge(size_t{h.struct_count} + h.field_count + h.label_count + h.field_idx_count / 4 + h.list_idx_count / 4, remaining);
    require_with_context(h.struct_count, "Legacy GFF root missing");
    std::vector<uint8_t> fields(h.field_count), structs(h.struct_count);
    structs.at(0) = 1;
    const auto own_field = [&](uint32_t index) {
        require_with_context(index < fields.size() && !fields[index], "Invalid or repeated legacy GFF field ownership");
        fields[index] = 1;
    };
    const auto own_struct = [&](uint32_t index) {
        require_with_context(index < structs.size(), "Invalid legacy GFF list child or struct reference");
        require_with_context(!structs[index], "Shared or cyclic legacy GFF struct ownership");
        structs[index] = 1;
    };
    for (uint32_t i = 0; i < h.struct_count; ++i) {
        const auto& row = gff->structs_[i];
        ERRARE("[nwn1/area_gff] struct={} fields={} offset={}", i, row.field_count, row.field_index);
        if (!row.field_count) { continue; }
        if (row.field_count == 1) {
            own_field(row.field_index);
        } else {
            require_with_context(row.field_index % 4 == 0 && row.field_index <= h.field_idx_count
                    && row.field_count <= (h.field_idx_count - row.field_index) / 4,
                "Invalid legacy GFF field span");
            charge(row.field_count, remaining);
            for (size_t f = 0; f < row.field_count; ++f) {
                own_field(gff->field_indices_[row.field_index / 4 + f]);
            }
        }
    }
    for (uint32_t i = 0; i < h.field_count; ++i) {
        const auto& field = gff->fields_[i];
        ERRARE("[nwn1/area_gff] field={} type={} offset={}", i, field.type, field.data_or_offset);
        require_with_context(field.label_idx < h.label_count && field.type <= SerializationType::list, "Invalid legacy GFF field type/label");
        const auto bytes = payload_size(field, gff->field_data(), remaining);
        ERRARE("[nwn1/area_gff] encoded_payload_bytes={} remaining={}", bytes, payload_bytes);
        require_with_context(bytes <= payload_bytes, "Legacy GFF encoded payload budget exceeded");
        payload_bytes -= static_cast<uint32_t>(bytes);
        if (field.type == SerializationType::struct_) {
            own_struct(field.data_or_offset);
        } else if (field.type == SerializationType::list) {
            require_with_context(field.data_or_offset % 4 == 0 && field.data_or_offset < h.list_idx_count, "Invalid legacy GFF list offset");
            const size_t index = field.data_or_offset / 4;
            const auto count = gff->list_indices_[index];
            require_with_context(count <= h.list_idx_count / 4 - index - 1, "Invalid legacy GFF list span");
            charge(count, remaining);
            for (size_t child = 0; child < count; ++child) {
                own_struct(gff->list_indices_[index + child + 1]);
            }
        }
    }
}

GffField list(const GffStruct& value, StringView name)
{
    const auto field = value[name];
    ERRARE("[nwn1/area_gff] struct={} list='{}'", value.index(), name);
    require_with_context(!field.valid() || field.type() == SerializationType::list, "Legacy ownership list has wrong type");
    return field;
}

Resref identity(const GffStruct& value)
{
    Resref result;
    require_with_context(value.get_to("TemplateResRef", result, false) || value.get_to("ResRef", result, false), "Legacy object ResRef missing");
    return result;
}

void inspect_source(const AreaGffSources& source, AreaGffLimits limits, AreaGffLayout& layout, uint32_t& remaining_objects)
{
    const auto are = source.area->toplevel(), git = source.instances->toplevel();
    require_with_context(are.get_to("Width", layout.width, false) && are.get_to("Height", layout.height, false)
            && layout.width > 0 && layout.height > 0 && static_cast<uint32_t>(layout.width) <= limits.tiles / static_cast<uint32_t>(layout.height),
        "Invalid legacy area extents");
    const auto tiles = list(are, "Tile_List");
    ERRARE("[nwn1/area_gff] width={} height={} tiles={}", layout.width, layout.height, tiles.size());
    require_with_context(tiles.size() == size_t{static_cast<uint32_t>(layout.width)} * layout.height, "Invalid legacy area tile count");
    for (size_t i = 0; i < tiles.size(); ++i) {
        ERRARE("[nwn1/area_gff] tile={} x={} y={}", i, i % layout.width, i / layout.width);
        AreaTile tile;
        require_with_context(deserialize(tile, tiles[i]) && tile.id >= kAreaTileVoidId && tile.orientation >= 0 && tile.orientation <= 3,
            "Invalid legacy area tile");
    }
    require_with_context(remaining_objects, "Legacy area object budget exceeded");
    --remaining_objects;
    layout.objects.push_back({identity(are), UINT32_MAX, 0, ObjectType::area});
    struct SourceRow {
        GffStruct value;
        uint32_t depth;
    };
    std::vector<SourceRow> rows{{git, 0}};
    std::vector<uint8_t> visited(source.instances->head_->struct_count);
    visited.at(0) = 1;
    for (size_t parent = 0; parent < rows.size(); ++parent) {
        const auto row = rows[parent];
        const auto type = layout.objects[parent].type;
        ERRARE("[nwn1/area_gff] object={} struct={} type={} depth={}", parent, row.value.index(), static_cast<int>(type), row.depth);
        const auto append = [&](const GffStruct& child, ObjectType child_type, Collection collection, size_t index,
                                uint16_t x = 0, uint16_t y = 0, bool infinite = false) {
            ERRARE("[nwn1/area_gff] child struct={} collection={} index={}", child.index(), static_cast<int>(collection), index);
            require_with_context(child.valid() && child.index() < visited.size() && !visited[child.index()], "Shared or cyclic legacy object ownership");
            require_with_context(remaining_objects && row.depth < limits.depth, "Legacy object count/depth limit exceeded");
            require_with_context(!child.has_field("InventoryRes") && !child.has_field("EquippedRes"), "Legacy area requires inline instances");
            visited[child.index()] = 1;
            --remaining_objects;
            layout.objects.push_back({identity(child), static_cast<uint32_t>(parent), static_cast<uint32_t>(index), child_type, collection, x, y, infinite});
            rows.push_back({child, row.depth + 1});
        };
        if (type == ObjectType::area) {
            size_t placed = 0;
            for (size_t c = 0; c < area_lists.size(); ++c) {
                const auto values = list(git, area_lists[c]);
                require_with_context(values.size() <= limits.placed - placed, "Legacy area placed-object limit exceeded");
                placed += values.size();
                for (size_t i = 0; i < values.size(); ++i) {
                    append(values[i], area_types[c], static_cast<Collection>(c + 1), i);
                }
            }
            continue;
        }
        const auto inventory = [&](const GffStruct& value, Collection collection) {
            const auto values = list(value, "ItemList");
            for (size_t i = 0; i < values.size(); ++i) {
                const auto child = values[i];
                uint16_t x = 0, y = 0;
                bool infinite = false;
                require_with_context(child.get_to("Repos_PosX", x, false) && child.get_to("Repos_Posy", y, false), "Invalid legacy inventory coordinates");
                if (collection >= Collection::store_armor && child.has_field("Infinite")) {
                    require_with_context(child.get_to("Infinite", infinite, false), "Invalid legacy store infinite flag");
                }
                append(child, ObjectType::item, collection, i, x, y, infinite);
            }
        };
        if (type == ObjectType::creature || type == ObjectType::item || type == ObjectType::placeable) { inventory(row.value, Collection::inventory); }
        if (type == ObjectType::creature) {
            const auto equipped = list(row.value, "Equip_ItemList");
            std::array<uint32_t, equipment_slots> indices;
            indices.fill(UINT32_MAX);
            for (size_t i = 0; i < equipped.size(); ++i) {
                const auto index = static_cast<size_t>(equip_slot_to_index(static_cast<EquipSlot>(equipped[i].id())));
                require_with_context(index < indices.size() && indices[index] == UINT32_MAX, "Invalid or repeated legacy equipment slot");
                indices[index] = static_cast<uint32_t>(i);
            }
            for (size_t i = 0; i < indices.size(); ++i) {
                if (indices[i] != UINT32_MAX) { append(equipped[indices[i]], ObjectType::item, Collection::equipment, i); }
            }
        }
        if (type == ObjectType::store) {
            const auto buckets = list(row.value, "StoreList");
            require_with_context(buckets.size() == store_buckets, "Invalid legacy store bucket count");
            std::array<uint32_t, store_buckets> indices;
            indices.fill(UINT32_MAX);
            for (size_t i = 0; i < buckets.size(); ++i) {
                const auto index = buckets[i].id();
                require_with_context(index < indices.size() && indices[index] == UINT32_MAX, "Invalid or repeated legacy store bucket");
                indices[index] = static_cast<uint32_t>(i);
            }
            for (size_t i = 0; i < indices.size(); ++i) {
                inventory(buckets[indices[i]], static_cast<Collection>(static_cast<size_t>(Collection::store_armor) + i));
            }
        }
    }
}
} // namespace

bool preflight_area_gff_objects(std::span<const AreaGffSources> input,
    AreaGffLimits limits, std::span<AreaGffLayout> output, std::string& error)
{
    ERRARE("[nwn1/area_gff] preflight count={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= 4 && limits.objects && limits.depth && limits.placed && limits.tiles && limits.entries && limits.payload_bytes,
            "Invalid legacy area preflight batch/limits");
        std::array<AreaGffLayout, 4> staged;
        auto remaining_objects = limits.objects, remaining_entries = limits.entries;
        auto remaining_payload = limits.payload_bytes;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[nwn1/area_gff] batch={} path='{}'", i, input[i].path);
            check_tables(input[i].area, "ARE", remaining_entries, remaining_payload);
            check_tables(input[i].instances, "GIT", remaining_entries, remaining_payload);
            if (input[i].comments) { check_tables(input[i].comments, "GIC", remaining_entries, remaining_payload); }
            inspect_source(input[i], limits, staged[i], remaining_objects);
        }
        std::move(staged.begin(), staged.begin() + input.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_blueprint_gff_references(std::span<const BlueprintGffSource> input,
    BlueprintGffLimits& limits, std::span<std::vector<nw::Resref>> output, std::string& error)
{
    ERRARE("[nwn1/blueprint_gff] references count={} output={} remaining_references={} entries={} payload_bytes={}", input.size(), output.size(), limits.references, limits.entries, limits.payload_bytes);
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= 64 && limits.entries && limits.payload_bytes,
            "Invalid legacy blueprint batch/limits");
        std::array<std::vector<Resref>, 64> staged;
        auto remaining_entries = limits.entries, remaining_payload = limits.payload_bytes, remaining_references = limits.references;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[nwn1/blueprint_gff] source={} path='{}'", i, input[i].path);
            const auto* gff = input[i].blueprint;
            require_with_context(gff && gff->valid(), "Invalid legacy blueprint GFF");
            const auto type = serial_id_to_obj_type(gff->type());
            require_with_context(std::ranges::find(area_types, type) != area_types.end(), "Unsupported legacy blueprint type");
            check_tables(gff, gff->type(), remaining_entries, remaining_payload);
            const auto root = gff->toplevel();
            (void)identity(root);
            const auto append = [&](const GffStruct& value, StringView field, bool empty_allowed) {
                ERRARE("[nwn1/blueprint_gff] struct={} field='{}'", value.index(), field);
                require_with_context(!value.has_field("TemplateResRef") && !value.has_field("ResRef")
                        && !value.has_field("ItemList") && !value.has_field("Equip_ItemList"),
                    "Legacy blueprint requires reference-only items");
                Resref reference;
                require_with_context(value.get_to(field, reference, false), "Invalid legacy blueprint item reference");
                if (reference.empty() && empty_allowed) { return; }
                require_with_context(!reference.empty(), "Empty legacy blueprint inventory reference");
                require_with_context(remaining_references, "Legacy blueprint reference budget exceeded");
                --remaining_references;
                staged[i].push_back(reference);
            };
            const auto inventory = [&](const GffStruct& value, bool store) {
                const auto items = list(value, "ItemList");
                for (size_t n = 0; n < items.size(); ++n) {
                    const auto item = items[n];
                    ERRARE("[nwn1/blueprint_gff] inventory={} entry={}", value.index(), n);
                    uint16_t x = 0, y = 0;
                    bool infinite = false;
                    require_with_context(item.get_to("Repos_PosX", x, false) && item.get_to("Repos_Posy", y, false), "Invalid legacy blueprint inventory coordinates");
                    if (item.has_field("Infinite")) {
                        require_with_context(store && item.get_to("Infinite", infinite, false), "Invalid legacy blueprint infinite flag");
                    }
                    require_with_context(!item.has_field("EquippedRes"), "Equipment reference in legacy blueprint inventory");
                    append(item, "InventoryRes", false);
                }
            };
            if (type == ObjectType::creature || type == ObjectType::item || type == ObjectType::placeable) {
                inventory(root, false);
            } else {
                require_with_context(!root.has_field("ItemList"), "Inventory on unsupported legacy blueprint type");
            }
            if (type == ObjectType::creature) {
                const auto equipped = list(root, "Equip_ItemList");
                std::array<uint32_t, equipment_slots> indices;
                indices.fill(UINT32_MAX);
                for (size_t n = 0; n < equipped.size(); ++n) {
                    const auto slot = static_cast<size_t>(equip_slot_to_index(static_cast<EquipSlot>(equipped[n].id())));
                    require_with_context(slot < indices.size() && indices[slot] == UINT32_MAX, "Invalid or repeated legacy blueprint equipment slot");
                    indices[slot] = static_cast<uint32_t>(n);
                }
                for (auto index : indices) {
                    if (index == UINT32_MAX) { continue; }
                    require_with_context(!equipped[index].has_field("InventoryRes"), "Inventory reference in legacy blueprint equipment");
                    append(equipped[index], "EquippedRes", true);
                }
            } else {
                require_with_context(!root.has_field("Equip_ItemList"), "Equipment on non-creature legacy blueprint");
            }
            if (type == ObjectType::store) {
                const auto buckets = list(root, "StoreList");
                require_with_context(buckets.size() == store_buckets, "Invalid legacy blueprint store bucket count");
                std::array<uint32_t, store_buckets> indices;
                indices.fill(UINT32_MAX);
                for (size_t n = 0; n < buckets.size(); ++n) {
                    const auto slot = buckets[n].id();
                    require_with_context(slot < indices.size() && indices[slot] == UINT32_MAX, "Invalid or repeated legacy blueprint store bucket");
                    indices[slot] = static_cast<uint32_t>(n);
                }
                for (auto index : indices) {
                    inventory(buckets[index], true);
                }
            } else {
                require_with_context(!root.has_field("StoreList"), "Store inventory on non-store legacy blueprint");
            }
        }
        std::move(staged.begin(), staged.begin() + input.size(), output.begin());
        limits = {remaining_references, remaining_entries, remaining_payload};
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool check_area_gff_objects(std::span<const AreaGffLayout> layouts,
    std::span<const nw::Area* const> areas, std::string& error)
{
    ERRARE("[nwn1/area_gff] check layouts={} areas={}", layouts.size(), areas.size());
    error.clear();
    try {
        require_with_context(layouts.size() == areas.size() && areas.size() <= 4, "Invalid legacy area ownership comparison batch");
        auto& objects = kernel::objects();
        const auto resolve = [&](ObjectHandle handle) {
            const auto* object = objects.get_object_base(handle);
            require_with_context(object && object->handle() == handle, "Stale or mismatched legacy ownership handle");
            return object;
        };
        absl::flat_hash_set<uint64_t> handles;
        for (size_t n = 0; n < areas.size(); ++n) {
            ERRARE("[nwn1/area_gff] batch={}", n);
            const auto* area = areas[n];
            const auto& layout = layouts[n];
            require_with_context(area && !layout.objects.empty() && area->width == layout.width && area->height == layout.height,
                "Legacy area dimensions or root changed");
            std::vector<const ObjectBase*> values{area};
            for (size_t i = 0; i < values.size(); ++i) {
                const auto* object = values[i];
                const auto& expected = layout.objects[i];
                ERRARE("[nwn1/area_gff] object={} handle={} expected_type={} resref='{}'", i, object->handle().to_ull(), static_cast<int>(expected.type), expected.resref.view());
                require_with_context(objects.get_object_base(object->handle()) == object && handles.insert(object->handle().to_ull()).second
                        && object->handle().type == expected.type && object->resref == expected.resref,
                    "Legacy object identity or unique ownership changed");
                const auto append = [&](const ObjectBase* child, Collection collection, size_t index, uint16_t x = 0, uint16_t y = 0, bool infinite = false) {
                    require_with_context(child && values.size() < layout.objects.size(), "Legacy area contains null or extra objects");
                    const auto& next = layout.objects[values.size()];
                    require_with_context(next.parent == i && next.collection == collection && next.index == index
                            && next.x == x && next.y == y && next.infinite == infinite,
                        "Legacy ownership changed or objects were dropped");
                    values.push_back(child);
                };
                if (const auto* root = object->as_area()) {
                    const auto placed = [&](const auto& rows, Collection collection) {
                        for (size_t j = 0; j < rows.size(); ++j) {
                            append(rows[j], collection, j);
                        }
                    };
                    placed(root->creatures, Collection::creatures);
                    placed(root->doors, Collection::doors);
                    placed(root->encounters, Collection::encounters);
                    placed(root->items, Collection::items);
                    placed(root->placeables, Collection::placeables);
                    placed(root->sounds, Collection::sounds);
                    placed(root->stores, Collection::stores);
                    placed(root->triggers, Collection::triggers);
                    placed(root->waypoints, Collection::waypoints);
                }
                const auto inventory = [&](const Inventory& items, Collection collection) {
                    require_with_context(items.owner == object, "Legacy inventory owner changed");
                    for (size_t j = 0; j < items.items.size(); ++j) {
                        const auto& item = items.items[j];
                        require_with_context(item.item.is<ObjectHandle>(), "Unresolved legacy instance inventory");
                        append(resolve(item.item.as<ObjectHandle>()), collection, j, item.pos_x, item.pos_y, item.infinite);
                    }
                };
                if (const auto* items = objects.components().find_inventory(*object)) { inventory(*items, Collection::inventory); }
                if (const auto* creature = object->as_creature()) {
                    require_with_context(creature->equipment.owner_ == creature, "Legacy equipment owner changed");
                    for (size_t j = 0; j < creature->equipment.equips.size(); ++j) {
                        const auto& item = creature->equipment.equips[j];
                        if (item.is<Resref>()) {
                            require_with_context(!item.as<Resref>().length(), "Unresolved legacy equipment");
                        } else if (item.is<ObjectHandle>() && item.as<ObjectHandle>() != ObjectHandle{}) {
                            append(resolve(item.as<ObjectHandle>()), Collection::equipment, j);
                        }
                    }
                }
                if (const auto* items = objects.components().find_store_inventory(*object)) {
                    inventory(items->armor, Collection::store_armor);
                    inventory(items->miscellaneous, Collection::store_miscellaneous);
                    inventory(items->potions, Collection::store_potions);
                    inventory(items->rings, Collection::store_rings);
                    inventory(items->weapons, Collection::store_weapons);
                }
            }
            require_with_context(values.size() == layout.objects.size(), "Legacy area dropped objects");
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nwn1
