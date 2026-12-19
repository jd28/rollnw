#include "ObjectComponentSystem.hpp"
#include "scale.hpp"

#include "../kernel/Kernel.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/GffBuilder.hpp"
#include "ObjectBase.hpp"
#include "ObjectManager.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace nw {

namespace {

constexpr uint32_t object_visual_model_known_flags = static_cast<uint32_t>(ObjectVisualModelFlags::requires_wearer)
    | static_cast<uint32_t>(ObjectVisualModelFlags::hidden_in_game)
    | static_cast<uint32_t>(ObjectVisualModelFlags::hidden_in_toolset);
constexpr uint32_t object_visual_plt_color_known_mask = (1u << plt_layer_size) - 1u;
constexpr uint8_t object_item_icon_known_flags = ObjectItemIconFlags::plt
    | ObjectItemIconFlags::allow_default;

bool is_finite(glm::vec3 value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool is_finite(ObjectSpawnPoint value) noexcept
{
    return is_finite(value.position) && std::isfinite(value.orientation);
}

bool has_geometry_payload(const ObjectGeometryState& row) noexcept
{
    return !row.points.empty() || !row.spawn_points.empty() || row.highlight_height != 0.0f;
}

void expand_creature_bound(AreaSpatialIndex& index, const ObjectSpatialState& row)
{
    if (horizontal_scale(row.scale) <= 1.0f || !(spatial_type_bit(row.owner.type) & spatial_type_mask_creatures)) { return; }
    if (auto* bucket = index.find_area(row.area)) {
        bucket->max_creature_scale = std::max(bucket->max_creature_scale, horizontal_scale(row.scale));
    }
}

bool read_scale(const nlohmann::json& archive, glm::vec3& out)
{
    const auto it = archive.find("scale");
    if (it == archive.end()) {
        out = glm::vec3{1.0f};
        return true;
    }
    if (!it->is_array() || it->size() != 3) {
        return false;
    }

    glm::vec3 parsed;
    for (glm::length_t i = 0; i < parsed.length(); ++i) {
        if (!(*it)[i].is_number()) {
            return false;
        }
        parsed[i] = (*it)[i].get<float>();
    }
    if (!is_valid_scale(parsed)) {
        return false;
    }
    out = parsed;
    return true;
}

bool use_handle_key(const ObjectBase& obj) noexcept
{
    return obj.handle().type != ObjectType::invalid
        && obj.handle().id != object_invalid;
}

uintptr_t ptr_key(const ObjectBase& obj) noexcept
{
    return reinterpret_cast<uintptr_t>(&obj);
}

void destroy(StoreInventory& inventory)
{
    inventory.armor.destroy();
    inventory.miscellaneous.destroy();
    inventory.potions.destroy();
    inventory.rings.destroy();
    inventory.weapons.destroy();
}

} // namespace

bool object_visual_model_flags_valid(uint32_t flags) noexcept
{
    return (flags & ~object_visual_model_known_flags) == 0;
}

bool object_visual_plt_color_mask_valid(uint32_t mask) noexcept
{
    return (mask & ~object_visual_plt_color_known_mask) == 0;
}

bool object_visual_model_visible_in_mode(const ObjectVisualModel& model, ObjectVisualRenderMode mode) noexcept
{
    switch (mode) {
    case ObjectVisualRenderMode::game:
        return (model.flags & ObjectVisualModelFlags::hidden_in_game) == 0;
    case ObjectVisualRenderMode::toolset:
        return (model.flags & ObjectVisualModelFlags::hidden_in_toolset) == 0;
    }
    return true;
}

ObjectSpatialState* ObjectComponentSystem::get_or_create_spatial(ObjectHandle obj)
{
    if (auto* existing = find_spatial(obj)) {
        return existing;
    }

    auto* base = kernel::objects().get_object_base(obj);
    if (!base) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = spatial_index_.emplace(key, spatial_.size()).first;
    spatial_.push_back(ObjectSpatialState{.owner = obj});
    return &spatial_[index->second];
}

ObjectSpatialState* ObjectComponentSystem::find_spatial(ObjectHandle obj) noexcept
{
    auto it = spatial_index_.find(obj.to_ull());
    return it != spatial_index_.end() ? &spatial_[it->second] : nullptr;
}

const ObjectSpatialState* ObjectComponentSystem::find_spatial(ObjectHandle obj) const noexcept
{
    auto it = spatial_index_.find(obj.to_ull());
    return it != spatial_index_.end() ? &spatial_[it->second] : nullptr;
}

Location ObjectComponentSystem::location(ObjectHandle obj) const noexcept
{
    Location result;
    if (const ObjectSpatialState* row = find_spatial(obj)) {
        result.area = row->area;
        result.position = row->position;
        result.orientation = row->orientation;
    }
    return result;
}

bool ObjectComponentSystem::deserialize_spatial(ObjectHandle obj, const GffStruct& archive, SerializationProfile profile)
{
    if (profile != SerializationProfile::any
        && profile != SerializationProfile::instance) {
        remove_spatial(obj);
        return true;
    }

    Location parsed;
    if (!deserialize(parsed, archive, profile)) {
        remove_spatial(obj);
        return true;
    }

    return set_location(obj, parsed);
}

bool ObjectComponentSystem::from_json_spatial(ObjectHandle obj, const nlohmann::json& component_archive, SerializationProfile profile)
{
    if (profile != SerializationProfile::instance
        && profile != SerializationProfile::savegame) {
        remove_spatial(obj);
        return true;
    }

    auto it = component_archive.find("location");
    if (it == component_archive.end()) {
        return false;
    }

    Location parsed = it->get<Location>();
    glm::vec3 scale;
    if (!read_scale(component_archive, scale)) {
        return false;
    }

    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }
    const ObjectID old_area = row->area;
    row->area = parsed.area;
    row->position = parsed.position;
    row->orientation = parsed.orientation;
    if (row->scale != scale) { ++dimension_revision_; }
    row->scale = scale;
    spatial_index_table_.on_area_changed(old_area, parsed.area, obj, parsed.position);
    expand_creature_bound(spatial_index_table_, *row);
    return true;
}

bool ObjectComponentSystem::serialize_position(ObjectHandle obj, GffBuilderStruct& archive, SerializationProfile profile) const
{
    if (profile == SerializationProfile::blueprint) {
        return true;
    }

    const Location loc = location(obj);
    archive.add_field("PositionX", loc.position.x)
        .add_field("PositionY", loc.position.y)
        .add_field("PositionZ", loc.position.z);
    return true;
}

bool ObjectComponentSystem::serialize_position_orientation(ObjectHandle obj, GffBuilderStruct& archive, SerializationProfile profile) const
{
    if (!serialize_position(obj, archive, profile)) {
        return false;
    }

    if (profile == SerializationProfile::blueprint) {
        return true;
    }

    const Location loc = location(obj);
    archive.add_field("OrientationX", loc.orientation.x)
        .add_field("OrientationY", loc.orientation.y);
    return true;
}

void ObjectComponentSystem::to_json_spatial(ObjectHandle obj, nlohmann::json& component_archive, SerializationProfile profile) const
{
    if (profile == SerializationProfile::instance
        || profile == SerializationProfile::savegame) {
        component_archive["location"] = location(obj);
        if (const auto* row = find_spatial(obj); row && row->scale != glm::vec3{1.0f}) {
            component_archive["scale"] = {row->scale.x, row->scale.y, row->scale.z};
        }
    }
}

bool ObjectComponentSystem::set_location(ObjectHandle obj, Location location)
{
    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    const ObjectID old_area = row->area;
    row->area = location.area;
    row->position = location.position;
    row->orientation = location.orientation;
    spatial_index_table_.on_area_changed(old_area, location.area, obj, location.position);
    expand_creature_bound(spatial_index_table_, *row);
    return true;
}

bool ObjectComponentSystem::set_area(ObjectHandle obj, ObjectID area)
{
    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    const ObjectID old_area = row->area;
    row->area = area;
    spatial_index_table_.on_area_changed(old_area, area, obj, row->position);
    expand_creature_bound(spatial_index_table_, *row);
    return true;
}

void ObjectComponentSystem::reserve_locals(size_t count)
{
    local_data_.reserve(local_data_.size() + count);
    local_data_index_.reserve(local_data_index_.size() + count);
}

LocalData* ObjectComponentSystem::get_or_create_locals(ObjectHandle obj)
{
    if (auto* existing = find_locals(obj)) {
        return existing;
    }

    if (!kernel::objects().get_object_base(obj)) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = local_data_index_.emplace(key, local_data_.size()).first;
    local_data_.push_back(ObjectLocalDataState{.owner = obj});
    return &local_data_[index->second].locals;
}

LocalData* ObjectComponentSystem::find_locals(ObjectHandle obj) noexcept
{
    auto it = local_data_index_.find(obj.to_ull());
    return it != local_data_index_.end() ? &local_data_[it->second].locals : nullptr;
}

const LocalData* ObjectComponentSystem::find_locals(ObjectHandle obj) const noexcept
{
    auto it = local_data_index_.find(obj.to_ull());
    return it != local_data_index_.end() ? &local_data_[it->second].locals : nullptr;
}

bool ObjectComponentSystem::deserialize_locals(ObjectHandle obj, const GffStruct& archive)
{
    if (!archive["VarTable"].valid()) {
        remove_locals(obj);
        return true;
    }

    LocalData parsed;
    if (!deserialize(parsed, archive)) {
        return false;
    }

    if (!parsed.size()) {
        remove_locals(obj);
        return true;
    }

    LocalData* row = get_or_create_locals(obj);
    if (!row) {
        return false;
    }

    *row = std::move(parsed);
    return true;
}

bool ObjectComponentSystem::from_json_locals(ObjectHandle obj, const nlohmann::json& component_archive)
{
    auto it = component_archive.find("locals");
    if (it == component_archive.end()) {
        remove_locals(obj);
        return true;
    }

    LocalData parsed;
    if (!parsed.from_json(*it)) {
        return false;
    }

    if (!parsed.size()) {
        remove_locals(obj);
        return true;
    }

    LocalData* row = get_or_create_locals(obj);
    if (!row) {
        return false;
    }

    *row = std::move(parsed);
    return true;
}

bool ObjectComponentSystem::serialize_locals(ObjectHandle obj, GffBuilderStruct& archive, SerializationProfile profile) const
{
    const LocalData* row = find_locals(obj);
    return !row || !row->size() || serialize(*row, archive, profile);
}

void ObjectComponentSystem::to_json_locals(ObjectHandle obj, nlohmann::json& component_archive, SerializationProfile profile) const
{
    if (const LocalData* row = find_locals(obj)) {
        component_archive["locals"] = row->to_json(profile);
    } else {
        component_archive["locals"] = nlohmann::json::object();
    }
}

ObjectVitalsState* ObjectComponentSystem::get_or_create_vitals(ObjectHandle obj)
{
    if (auto* existing = find_vitals(obj)) {
        return existing;
    }

    auto* base = kernel::objects().get_object_base(obj);
    if (!base || !base->as_creature()) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = vitals_index_.emplace(key, vitals_.size()).first;
    vitals_.push_back(ObjectVitalsState{.owner = obj});
    return &vitals_[index->second];
}

ObjectVitalsState* ObjectComponentSystem::find_vitals(ObjectHandle obj) noexcept
{
    auto it = vitals_index_.find(obj.to_ull());
    return it != vitals_index_.end() ? &vitals_[it->second] : nullptr;
}

const ObjectVitalsState* ObjectComponentSystem::find_vitals(ObjectHandle obj) const noexcept
{
    auto it = vitals_index_.find(obj.to_ull());
    return it != vitals_index_.end() ? &vitals_[it->second] : nullptr;
}

bool ObjectComponentSystem::set_vitals(ObjectHandle obj, int32_t hp_current, int32_t hp_max)
{
    if (hp_max <= 0) {
        return false;
    }

    ObjectVitalsState* row = get_or_create_vitals(obj);
    if (!row) {
        return false;
    }

    row->hp_current = hp_current;
    row->hp_max = hp_max;
    return true;
}

ObjectGeometryState* ObjectComponentSystem::get_or_create_geometry(ObjectHandle obj)
{
    if (auto* existing = find_geometry(obj)) {
        return existing;
    }

    if (!kernel::objects().get_object_base(obj)) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = geometry_index_.emplace(key, geometry_.size()).first;
    geometry_.push_back(ObjectGeometryState{.owner = obj});
    return &geometry_[index->second];
}

ObjectGeometryState* ObjectComponentSystem::find_geometry(ObjectHandle obj) noexcept
{
    auto it = geometry_index_.find(obj.to_ull());
    return it != geometry_index_.end() ? &geometry_[it->second] : nullptr;
}

const ObjectGeometryState* ObjectComponentSystem::find_geometry(ObjectHandle obj) const noexcept
{
    auto it = geometry_index_.find(obj.to_ull());
    return it != geometry_index_.end() ? &geometry_[it->second] : nullptr;
}

bool ObjectComponentSystem::set_geometry(ObjectHandle obj, std::span<const glm::vec3> points)
{
    for (const glm::vec3 point : points) {
        if (!is_finite(point)) {
            return false;
        }
    }

    ObjectGeometryState* row = find_geometry(obj);
    if (points.empty()) {
        if (!row) {
            return true;
        }
        row->points.clear();
        if (!has_geometry_payload(*row)) {
            remove_geometry(obj);
        }
        return true;
    }

    if (!row) {
        row = get_or_create_geometry(obj);
    }
    if (!row) {
        return false;
    }

    row->points.assign(points.begin(), points.end());
    return true;
}

bool ObjectComponentSystem::set_spawn_points(ObjectHandle obj, std::span<const ObjectSpawnPoint> spawn_points)
{
    for (const ObjectSpawnPoint point : spawn_points) {
        if (!is_finite(point)) {
            return false;
        }
    }

    ObjectGeometryState* row = find_geometry(obj);
    // An explicit empty array remains an assignable destination, including after
    // deleting its last point. Component removal is a separate operation.
    if (!row) {
        row = get_or_create_geometry(obj);
    }
    if (!row) {
        return false;
    }

    row->spawn_points.assign(spawn_points.begin(), spawn_points.end());
    return true;
}

bool ObjectComponentSystem::set_highlight_height(ObjectHandle obj, float value)
{
    if (!std::isfinite(value)) { return false; }

    ObjectGeometryState* row = find_geometry(obj);
    if (value == 0.0f) {
        if (!row) { return true; }
        row->highlight_height = 0.0f;
        if (!has_geometry_payload(*row)) {
            remove_geometry(obj);
        }
        return true;
    }

    if (!row) {
        row = get_or_create_geometry(obj);
    }
    if (!row) { return false; }

    row->highlight_height = value;
    return true;
}

ObjectVisualState* ObjectComponentSystem::get_or_create_visual(ObjectHandle obj)
{
    if (auto* existing = find_visual(obj)) {
        return existing;
    }

    if (!kernel::objects().get_object_base(obj)) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = visual_index_.emplace(key, visual_.size()).first;
    visual_.push_back(ObjectVisualState{.owner = obj});
    return &visual_[index->second];
}

ObjectVisualState* ObjectComponentSystem::find_visual(ObjectHandle obj) noexcept
{
    auto it = visual_index_.find(obj.to_ull());
    return it != visual_index_.end() ? &visual_[it->second] : nullptr;
}

const ObjectVisualState* ObjectComponentSystem::find_visual(ObjectHandle obj) const noexcept
{
    auto it = visual_index_.find(obj.to_ull());
    return it != visual_index_.end() ? &visual_[it->second] : nullptr;
}

bool ObjectComponentSystem::clear_visual(ObjectHandle obj, int32_t appearance)
{
    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    if (row->appearance != appearance) { ++dimension_revision_; }
    row->appearance = appearance;
    row->body_variant = 0;
    row->hold_animation = {};
    row->base_plt_colors = {};
    row->base_plt_color_mask = 0;
    row->models.clear();
    row->lights.clear();
    return true;
}

bool ObjectComponentSystem::clear_visual_slot(ObjectHandle obj, int32_t slot)
{
    if (slot < 0) { return false; }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    auto tail = std::remove_if(row->models.begin(), row->models.end(),
        [slot](const ObjectVisualModel& model) {
            return model.slot == slot;
        });
    row->models.erase(tail, row->models.end());
    return true;
}

bool ObjectComponentSystem::set_visual_hold_animation(ObjectHandle obj, Resref animation)
{
    if (animation.empty()) { return false; }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    row->hold_animation = animation;
    return true;
}

bool ObjectComponentSystem::set_visual_body_variant(ObjectHandle obj, int32_t body_variant)
{
    if (body_variant < 0) { return false; }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    row->body_variant = body_variant;
    return true;
}

bool ObjectComponentSystem::set_visual_base_plt_colors(ObjectHandle obj, uint32_t mask, PltColors colors)
{
    if (!object_visual_plt_color_mask_valid(mask)) {
        return false;
    }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    row->base_plt_colors = colors;
    row->base_plt_color_mask = mask;
    return true;
}

bool ObjectComponentSystem::add_visual_model(ObjectHandle obj, ObjectVisualModel model)
{
    if (model.model.empty()
        || model.slot < -1
        || !object_visual_model_flags_valid(model.flags)
        || !object_visual_plt_color_mask_valid(model.plt_color_mask)) {
        return false;
    }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    row->models.push_back(model);
    return true;
}

bool ObjectComponentSystem::add_visual_model_row(ObjectHandle obj, ObjectVisualModel model)
{
    if (model.model.empty()
        || model.slot < -1
        || model.source_part < 0
        || model.model_part < 0
        || !object_visual_model_flags_valid(model.flags)
        || !object_visual_plt_color_mask_valid(model.plt_color_mask)) {
        return false;
    }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    row->models.push_back(model);
    return true;
}

bool ObjectComponentSystem::add_visual_part(ObjectHandle obj, ObjectVisualModel model)
{
    if (model.slot < 0
        || model.source_part < 0
        || model.model_part < 0
        || !object_visual_model_flags_valid(model.flags)
        || !object_visual_plt_color_mask_valid(model.plt_color_mask)) {
        return false;
    }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    row->models.push_back(model);
    return true;
}

bool ObjectComponentSystem::set_visual_plt_colors(ObjectHandle obj, int32_t slot, int32_t kind, int32_t part,
    uint32_t mask, PltColors colors)
{
    if (slot < -1 || !object_visual_plt_color_mask_valid(mask)) {
        return false;
    }

    ObjectVisualState* row = find_visual(obj);
    if (!row) {
        return false;
    }

    for (auto it = row->models.rbegin(); it != row->models.rend(); ++it) {
        if (it->slot == slot && it->kind == kind && it->part == part) {
            it->plt_colors = colors;
            it->plt_color_mask = mask;
            return true;
        }
    }
    return false;
}

bool ObjectComponentSystem::add_visual_light(ObjectHandle obj, int32_t light_color, glm::vec3 light_offset)
{
    if (light_color < 0 || !is_finite(light_offset)) {
        return false;
    }

    ObjectVisualState* row = get_or_create_visual(obj);
    if (!row) {
        return false;
    }

    row->lights.push_back(ObjectVisualLight{
        .light_offset = light_offset,
        .light_color = light_color,
    });
    return true;
}

ObjectItemLayoutState* ObjectComponentSystem::get_or_create_item_layout(ObjectHandle obj)
{
    if (auto* existing = find_item_layout(obj)) {
        return existing;
    }

    auto* base = kernel::objects().get_object_base(obj);
    if (!base || !base->as_item()) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = item_layout_index_.emplace(key, item_layouts_.size()).first;
    item_layouts_.push_back(ObjectItemLayoutState{.owner = obj});
    return &item_layouts_[index->second];
}

ObjectItemLayoutState* ObjectComponentSystem::find_item_layout(ObjectHandle obj) noexcept
{
    auto it = item_layout_index_.find(obj.to_ull());
    return it != item_layout_index_.end() ? &item_layouts_[it->second] : nullptr;
}

const ObjectItemLayoutState* ObjectComponentSystem::find_item_layout(ObjectHandle obj) const noexcept
{
    auto it = item_layout_index_.find(obj.to_ull());
    return it != item_layout_index_.end() ? &item_layouts_[it->second] : nullptr;
}

bool ObjectComponentSystem::set_item_layout(ObjectHandle obj,
    int32_t inventory_width, int32_t inventory_height)
{
    if (inventory_width <= 0 || inventory_height <= 0) {
        return false;
    }

    ObjectItemLayoutState* row = get_or_create_item_layout(obj);
    if (!row) {
        return false;
    }

    row->inventory_width = inventory_width;
    row->inventory_height = inventory_height;
    return true;
}

ObjectItemPropertyState* ObjectComponentSystem::get_or_create_item_properties(ObjectHandle obj)
{
    if (auto* existing = find_item_properties(obj)) {
        return existing;
    }

    auto* base = kernel::objects().get_object_base(obj);
    if (!base || !base->as_item()) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = item_property_index_.emplace(key, item_properties_.size()).first;
    item_properties_.push_back(ObjectItemPropertyState{.owner = obj});
    return &item_properties_[index->second];
}

ObjectItemPropertyState* ObjectComponentSystem::find_item_properties(ObjectHandle obj) noexcept
{
    auto it = item_property_index_.find(obj.to_ull());
    return it != item_property_index_.end() ? &item_properties_[it->second] : nullptr;
}

const ObjectItemPropertyState* ObjectComponentSystem::find_item_properties(ObjectHandle obj) const noexcept
{
    auto it = item_property_index_.find(obj.to_ull());
    return it != item_property_index_.end() ? &item_properties_[it->second] : nullptr;
}

bool ObjectComponentSystem::set_item_properties(
    ObjectHandle obj, std::span<const ItemProperty> properties)
{
    ObjectItemPropertyState* row = get_or_create_item_properties(obj);
    if (!row) {
        return false;
    }

    row->entries.assign(properties.begin(), properties.end());
    return true;
}

bool ObjectComponentSystem::from_json_item_properties(
    ObjectHandle obj, const nlohmann::json& archive)
{
    if (!archive.is_array()) {
        return false;
    }

    Vector<ItemProperty> parsed;
    parsed.reserve(archive.size());
    for (const auto& entry : archive) {
        if (!entry.is_object()
            || !entry.contains("type") || !entry["type"].is_number_unsigned()
            || !entry.contains("subtype") || !entry["subtype"].is_number_unsigned()
            || !entry.contains("cost_table") || !entry["cost_table"].is_number_unsigned()
            || !entry.contains("cost_value") || !entry["cost_value"].is_number_unsigned()
            || !entry.contains("param_table") || !entry["param_table"].is_number_unsigned()
            || !entry.contains("param_value") || !entry["param_value"].is_number_unsigned()
            || !entry.contains("tag") || !entry["tag"].is_string()) {
            return false;
        }

        const uint64_t type = entry["type"].get<uint64_t>();
        const uint64_t subtype = entry["subtype"].get<uint64_t>();
        const uint64_t cost_table = entry["cost_table"].get<uint64_t>();
        const uint64_t cost_value = entry["cost_value"].get<uint64_t>();
        const uint64_t param_table = entry["param_table"].get<uint64_t>();
        const uint64_t param_value = entry["param_value"].get<uint64_t>();
        if (type > std::numeric_limits<uint16_t>::max()
            || subtype > std::numeric_limits<uint16_t>::max()
            || cost_table > std::numeric_limits<uint8_t>::max()
            || cost_value > std::numeric_limits<uint16_t>::max()
            || param_table > std::numeric_limits<uint8_t>::max()
            || param_value > std::numeric_limits<uint8_t>::max()) {
            return false;
        }

        parsed.push_back(ItemProperty{
            .type = static_cast<uint16_t>(type),
            .subtype = static_cast<uint16_t>(subtype),
            .cost_table = static_cast<uint8_t>(cost_table),
            .cost_value = static_cast<uint16_t>(cost_value),
            .param_table = static_cast<uint8_t>(param_table),
            .param_value = static_cast<uint8_t>(param_value),
            .tag = entry["tag"].get<std::string>(),
        });
    }

    return set_item_properties(obj, parsed);
}

nlohmann::json ObjectComponentSystem::item_properties_to_json(ObjectHandle obj) const
{
    nlohmann::json result = nlohmann::json::array();
    const ObjectItemPropertyState* row = find_item_properties(obj);
    if (!row) {
        return result;
    }

    for (const auto& property : row->entries) {
        result.push_back({
            {"type", property.type},
            {"subtype", property.subtype},
            {"cost_table", property.cost_table},
            {"cost_value", property.cost_value},
            {"param_table", property.param_table},
            {"param_value", property.param_value},
            {"tag", property.tag},
        });
    }
    return result;
}

ObjectItemVisualState* ObjectComponentSystem::get_or_create_item_visuals(ObjectHandle obj)
{
    if (auto* existing = find_item_visuals(obj)) {
        return existing;
    }

    auto* base = kernel::objects().get_object_base(obj);
    if (!base || !base->as_item()) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = item_visual_index_.emplace(key, item_visuals_.size()).first;
    item_visuals_.push_back(ObjectItemVisualState{.owner = obj});
    return &item_visuals_[index->second];
}

ObjectItemVisualState* ObjectComponentSystem::find_item_visuals(ObjectHandle obj) noexcept
{
    auto it = item_visual_index_.find(obj.to_ull());
    return it != item_visual_index_.end() ? &item_visuals_[it->second] : nullptr;
}

const ObjectItemVisualState* ObjectComponentSystem::find_item_visuals(ObjectHandle obj) const noexcept
{
    auto it = item_visual_index_.find(obj.to_ull());
    return it != item_visual_index_.end() ? &item_visuals_[it->second] : nullptr;
}

bool ObjectComponentSystem::set_item_visuals(ObjectHandle obj,
    std::span<const uint8_t> model_colors,
    std::span<const uint16_t> model_parts,
    std::span<const uint8_t> part_colors)
{
    if (model_colors.size() != ObjectItemVisualState::model_color_count
        || model_parts.size() != ObjectItemVisualState::model_part_count
        || part_colors.size() != ObjectItemVisualState::part_color_count) {
        return false;
    }

    ObjectItemVisualState* row = get_or_create_item_visuals(obj);
    if (!row) {
        return false;
    }

    std::copy(model_colors.begin(), model_colors.end(), row->model_colors.begin());
    std::copy(model_parts.begin(), model_parts.end(), row->model_parts.begin());
    std::copy(part_colors.begin(), part_colors.end(), row->part_colors.begin());
    return true;
}

bool ObjectComponentSystem::from_json_item_visuals(ObjectHandle obj, const nlohmann::json& archive)
{
    if (!archive.is_object()) { return false; }

    auto parse_array = [&archive]<typename T, size_t N>(
                           const char* name, std::array<T, N>& result) {
        auto it = archive.find(name);
        if (it == archive.end() || !it->is_array() || it->size() != N) {
            return false;
        }
        for (size_t i = 0; i < N; ++i) {
            if (!(*it)[i].is_number_unsigned()) {
                return false;
            }
            const uint64_t value = (*it)[i].get<uint64_t>();
            if (value > std::numeric_limits<T>::max()) {
                return false;
            }
            result[i] = static_cast<T>(value);
        }
        return true;
    };

    ObjectItemVisualState parsed{.owner = obj};
    if (!parse_array("model_colors", parsed.model_colors)
        || !parse_array("model_parts", parsed.model_parts)
        || !parse_array("part_colors", parsed.part_colors)) {
        return false;
    }

    return set_item_visuals(obj, parsed.model_colors, parsed.model_parts, parsed.part_colors);
}

nlohmann::json ObjectComponentSystem::item_visuals_to_json(ObjectHandle obj) const
{
    ObjectItemVisualState defaults{.owner = obj};
    const ObjectItemVisualState* row = find_item_visuals(obj);
    if (!row) { row = &defaults; }

    return {
        {"model_colors", row->model_colors},
        {"model_parts", row->model_parts},
        {"part_colors", row->part_colors},
    };
}

std::span<const ObjectItemIconLayer> ObjectItemIconState::variant(uint8_t index) const noexcept
{
    if (index >= variant_count) {
        return {};
    }
    const size_t offset = index == 0 ? 0 : layer_counts[0];
    const size_t count = layer_counts[index];
    if (offset > layers.size() || count > layers.size() - offset) {
        return {};
    }
    return std::span<const ObjectItemIconLayer>{layers}.subspan(offset, count);
}

ObjectItemIconState* ObjectComponentSystem::get_or_create_item_icons(ObjectHandle obj)
{
    if (auto* existing = find_item_icons(obj)) {
        return existing;
    }
    auto* base = kernel::objects().get_object_base(obj);
    if (!base || !base->as_item()) {
        return nullptr;
    }

    const uint64_t key = obj.to_ull();
    auto index = item_icon_index_.emplace(key, item_icons_.size()).first;
    item_icons_.push_back(ObjectItemIconState{.owner = obj});
    return &item_icons_[index->second];
}

ObjectItemIconState* ObjectComponentSystem::find_item_icons(ObjectHandle obj) noexcept
{
    auto it = item_icon_index_.find(obj.to_ull());
    return it != item_icon_index_.end() ? &item_icons_[it->second] : nullptr;
}

const ObjectItemIconState* ObjectComponentSystem::find_item_icons(ObjectHandle obj) const noexcept
{
    auto it = item_icon_index_.find(obj.to_ull());
    return it != item_icon_index_.end() ? &item_icons_[it->second] : nullptr;
}

bool ObjectComponentSystem::clear_item_icons(ObjectHandle obj)
{
    auto* row = get_or_create_item_icons(obj);
    if (!row) {
        return false;
    }
    row->layers.clear();
    row->layer_counts = {};
    return true;
}

bool ObjectComponentSystem::add_item_icon_layer(
    ObjectHandle obj, uint8_t variant, ObjectItemIconLayer layer)
{
    if (variant >= ObjectItemIconState::variant_count
        || layer.part < 0 || layer.part >= 19
        || (layer.flags & ~object_item_icon_known_flags) != 0
        || (layer.resource.empty()
            && ((layer.flags & ObjectItemIconFlags::allow_default) == 0
                || layer.fallback.empty()))) {
        return false;
    }
    auto* row = get_or_create_item_icons(obj);
    if (!row || row->layer_counts[variant] >= ObjectItemIconState::max_layers_per_variant
        || (variant == 0 && row->layer_counts[1] != 0)) {
        return false;
    }

    row->layers.push_back(std::move(layer));
    ++row->layer_counts[variant];
    return true;
}

Inventory* ObjectComponentSystem::get_or_create_inventory(ObjectBase& obj, int pages, int rows, int columns)
{
    if (auto* existing = find_inventory(obj)) {
        existing->owner = &obj;
        return existing;
    }

    const size_t index = inventory_.size();
    inventory_.push_back(std::make_unique<ObjectInventoryState>(ObjectInventoryState{
        .owner = obj.handle(),
        .owner_ptr = &obj,
        .inventory = Inventory{pages, rows, columns, &obj},
    }));

    if (use_handle_key(obj)) {
        inventory_handle_index_.emplace(obj.handle().to_ull(), index);
    } else {
        inventory_ptr_index_.emplace(ptr_key(obj), index);
    }

    return &inventory_[index]->inventory;
}

Inventory* ObjectComponentSystem::find_inventory(ObjectBase& obj) noexcept
{
    if (use_handle_key(obj)) {
        const uint64_t key = obj.handle().to_ull();
        auto it = inventory_handle_index_.find(key);
        if (it != inventory_handle_index_.end()) {
            return &inventory_[it->second]->inventory;
        }

        auto ptr_it = inventory_ptr_index_.find(ptr_key(obj));
        if (ptr_it == inventory_ptr_index_.end()) {
            return nullptr;
        }

        const size_t index = ptr_it->second;
        inventory_ptr_index_.erase(ptr_it);
        inventory_handle_index_.emplace(key, index);

        ObjectInventoryState& row = *inventory_[index];
        row.owner = obj.handle();
        row.owner_ptr = &obj;
        row.inventory.owner = &obj;
        return &row.inventory;
    }

    auto it = inventory_ptr_index_.find(ptr_key(obj));
    return it != inventory_ptr_index_.end() ? &inventory_[it->second]->inventory : nullptr;
}

const Inventory* ObjectComponentSystem::find_inventory(const ObjectBase& obj) const noexcept
{
    if (use_handle_key(obj)) {
        auto it = inventory_handle_index_.find(obj.handle().to_ull());
        if (it != inventory_handle_index_.end()) {
            return &inventory_[it->second]->inventory;
        }

        auto ptr_it = inventory_ptr_index_.find(ptr_key(obj));
        return ptr_it != inventory_ptr_index_.end() ? &inventory_[ptr_it->second]->inventory : nullptr;
    }

    auto it = inventory_ptr_index_.find(ptr_key(obj));
    return it != inventory_ptr_index_.end() ? &inventory_[it->second]->inventory : nullptr;
}

StoreInventory* ObjectComponentSystem::get_or_create_store_inventory(ObjectBase& obj)
{
    if (auto* existing = find_store_inventory(obj)) {
        existing->set_owner(&obj);
        return existing;
    }

    const size_t index = store_inventory_.size();
    store_inventory_.push_back(std::make_unique<ObjectStoreInventoryState>(ObjectStoreInventoryState{
        .owner = obj.handle(),
        .owner_ptr = &obj,
        .inventory = StoreInventory{&obj, nw::kernel::global_allocator()},
    }));

    if (use_handle_key(obj)) {
        store_inventory_handle_index_.emplace(obj.handle().to_ull(), index);
    } else {
        store_inventory_ptr_index_.emplace(ptr_key(obj), index);
    }

    return &store_inventory_[index]->inventory;
}

StoreInventory* ObjectComponentSystem::find_store_inventory(ObjectBase& obj) noexcept
{
    if (use_handle_key(obj)) {
        const uint64_t key = obj.handle().to_ull();
        auto it = store_inventory_handle_index_.find(key);
        if (it != store_inventory_handle_index_.end()) {
            return &store_inventory_[it->second]->inventory;
        }

        auto ptr_it = store_inventory_ptr_index_.find(ptr_key(obj));
        if (ptr_it == store_inventory_ptr_index_.end()) {
            return nullptr;
        }

        const size_t index = ptr_it->second;
        store_inventory_ptr_index_.erase(ptr_it);
        store_inventory_handle_index_.emplace(key, index);

        ObjectStoreInventoryState& row = *store_inventory_[index];
        row.owner = obj.handle();
        row.owner_ptr = &obj;
        row.inventory.set_owner(&obj);
        return &row.inventory;
    }

    auto it = store_inventory_ptr_index_.find(ptr_key(obj));
    return it != store_inventory_ptr_index_.end() ? &store_inventory_[it->second]->inventory : nullptr;
}

const StoreInventory* ObjectComponentSystem::find_store_inventory(const ObjectBase& obj) const noexcept
{
    if (use_handle_key(obj)) {
        auto it = store_inventory_handle_index_.find(obj.handle().to_ull());
        if (it != store_inventory_handle_index_.end()) {
            return &store_inventory_[it->second]->inventory;
        }

        auto ptr_it = store_inventory_ptr_index_.find(ptr_key(obj));
        return ptr_it != store_inventory_ptr_index_.end() ? &store_inventory_[ptr_it->second]->inventory : nullptr;
    }

    auto it = store_inventory_ptr_index_.find(ptr_key(obj));
    return it != store_inventory_ptr_index_.end() ? &store_inventory_[it->second]->inventory : nullptr;
}

nlohmann::json serialize_ability_rows(std::span<const ObjectAbilityLoadoutEntry> rows)
{
    nlohmann::json result = nlohmann::json::array();
    for (const auto& entry : rows) {
        result.push_back({
            {"source", entry.source},
            {"tier", entry.tier},
            {"slot", entry.slot},
            {"ability", entry.ability},
            {"modifier", entry.modifier},
            {"flags", entry.flags},
        });
    }

    return result;
}

bool ObjectComponentSystem::set_position(ObjectHandle obj, glm::vec3 position)
{
    if (!is_finite(position)) {
        return false;
    }

    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    row->position = position;
    if (row->area != object_invalid) {
        spatial_index_table_.on_position_changed(row->area, obj, position);
    }
    return true;
}

bool ObjectComponentSystem::set_orientation(ObjectHandle obj, glm::vec3 orientation)
{
    if (!is_finite(orientation)) {
        return false;
    }

    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    row->orientation = orientation;
    return true;
}

bool ObjectComponentSystem::set_scale(ObjectHandle obj, glm::vec3 scale)
{
    if (!is_valid_scale(scale)) {
        return false;
    }

    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    if (row->scale == scale) { return true; }
    ++dimension_revision_;
    if (horizontal_scale(row->scale) > 1 && horizontal_scale(scale) < horizontal_scale(row->scale)) {
        spatial_index_table_.notify_membership_changed(row->area);
    }
    row->scale = scale;
    expand_creature_bound(spatial_index_table_, *row);
    return true;
}

bool ObjectComponentSystem::set_velocity(ObjectHandle obj, glm::vec3 velocity)
{
    if (!is_finite(velocity)) {
        return false;
    }

    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    row->velocity = velocity;
    return true;
}

bool ObjectComponentSystem::set_angular_velocity(ObjectHandle obj, glm::vec3 velocity)
{
    if (!is_finite(velocity)) {
        return false;
    }

    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    row->angular_velocity = velocity;
    return true;
}

bool ObjectComponentSystem::set_movement_rate(ObjectHandle obj, float value)
{
    if (!std::isfinite(value) || value < 0.0f) {
        return false;
    }

    ObjectSpatialState* row = get_or_create_spatial(obj);
    if (!row) {
        return false;
    }

    row->movement_rate = value;
    return true;
}

void ObjectComponentSystem::remove(ObjectHandle obj) noexcept
{
    remove_spatial(obj);
    remove_locals(obj);
    remove_geometry(obj);
    remove_visual(obj);
    switch (obj.type) {
    case ObjectType::creature:
    case ObjectType::player:
        remove_vitals(obj);
        remove_inventory(obj);
        break;
    case ObjectType::item:
        remove_item_layout(obj);
        remove_item_properties(obj);
        remove_item_visuals(obj);
        remove_item_icons(obj);
        remove_inventory(obj);
        break;
    case ObjectType::placeable:
        remove_inventory(obj);
        break;
    case ObjectType::store:
        remove_store_inventory(obj);
        break;
    case ObjectType::door:
    case ObjectType::trigger:
    case ObjectType::encounter:
    case ObjectType::waypoint:
    case ObjectType::sound:
    case ObjectType::areaofeffect:
    case ObjectType::area:
    case ObjectType::module:
        break;
    default:
        remove_vitals(obj);
        remove_item_layout(obj);
        remove_item_properties(obj);
        remove_item_visuals(obj);
        remove_item_icons(obj);
        remove_inventory(obj);
        remove_store_inventory(obj);
        break;
    }
}

void ObjectComponentSystem::remove(ObjectBase& obj) noexcept
{
    if (use_handle_key(obj)) {
        remove(obj.handle());
    }

    remove_inventory(obj);
    remove_store_inventory(obj);
}

void ObjectComponentSystem::remove_spatial(ObjectHandle obj) noexcept
{
    if (spatial_index_.empty()) {
        return;
    }
    auto it = spatial_index_.find(obj.to_ull());
    if (it != spatial_index_.end()) {
        const size_t index = it->second;
        const size_t last = spatial_.size() - 1;
        ++dimension_revision_;
        spatial_index_table_.on_removed(spatial_[index].area, obj);
        spatial_index_.erase(it);

        if (index != last) {
            spatial_[index] = spatial_[last];
            auto moved = spatial_index_.find(spatial_[index].owner.to_ull());
            if (moved != spatial_index_.end()) {
                moved->second = index;
            }
        }

        spatial_.pop_back();
    }
}

void ObjectComponentSystem::remove_locals(ObjectHandle obj) noexcept
{
    if (local_data_index_.empty()) {
        return;
    }
    auto local_it = local_data_index_.find(obj.to_ull());
    if (local_it == local_data_index_.end()) {
        return;
    }

    const size_t local_index = local_it->second;
    const size_t local_last = local_data_.size() - 1;
    local_data_index_.erase(local_it);

    if (local_index != local_last) {
        local_data_[local_index] = std::move(local_data_[local_last]);
        auto moved = local_data_index_.find(local_data_[local_index].owner.to_ull());
        if (moved != local_data_index_.end()) {
            moved->second = local_index;
        }
    }

    local_data_.pop_back();
}

void ObjectComponentSystem::remove_vitals(ObjectHandle obj) noexcept
{
    if (vitals_index_.empty()) {
        return;
    }
    auto it = vitals_index_.find(obj.to_ull());
    if (it == vitals_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = vitals_.size() - 1;
    vitals_index_.erase(it);

    if (index != last) {
        vitals_[index] = vitals_[last];
        auto moved = vitals_index_.find(vitals_[index].owner.to_ull());
        if (moved != vitals_index_.end()) {
            moved->second = index;
        }
    }

    vitals_.pop_back();
}

void ObjectComponentSystem::remove_geometry(ObjectHandle obj) noexcept
{
    if (geometry_index_.empty()) {
        return;
    }
    auto geometry_it = geometry_index_.find(obj.to_ull());
    if (geometry_it == geometry_index_.end()) {
        return;
    }

    const size_t index = geometry_it->second;
    const size_t last = geometry_.size() - 1;
    geometry_index_.erase(geometry_it);

    if (index != last) {
        geometry_[index] = std::move(geometry_[last]);
        auto moved = geometry_index_.find(geometry_[index].owner.to_ull());
        if (moved != geometry_index_.end()) {
            moved->second = index;
        }
    }

    geometry_.pop_back();
}

void ObjectComponentSystem::remove_visual(ObjectHandle obj) noexcept
{
    if (visual_index_.empty()) {
        return;
    }
    auto visual_it = visual_index_.find(obj.to_ull());
    if (visual_it == visual_index_.end()) {
        return;
    }

    ++dimension_revision_;
    const size_t index = visual_it->second;
    const size_t last = visual_.size() - 1;
    visual_index_.erase(visual_it);

    if (index != last) {
        visual_[index] = std::move(visual_[last]);
        auto moved = visual_index_.find(visual_[index].owner.to_ull());
        if (moved != visual_index_.end()) {
            moved->second = index;
        }
    }

    visual_.pop_back();
}

void ObjectComponentSystem::remove_item_layout(ObjectHandle obj) noexcept
{
    if (item_layout_index_.empty()) {
        return;
    }
    auto it = item_layout_index_.find(obj.to_ull());
    if (it == item_layout_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = item_layouts_.size() - 1;
    item_layout_index_.erase(it);

    if (index != last) {
        item_layouts_[index] = item_layouts_[last];
        auto moved = item_layout_index_.find(item_layouts_[index].owner.to_ull());
        if (moved != item_layout_index_.end()) {
            moved->second = index;
        }
    }

    item_layouts_.pop_back();
}

void ObjectComponentSystem::remove_item_properties(ObjectHandle obj) noexcept
{
    if (item_property_index_.empty()) {
        return;
    }
    auto it = item_property_index_.find(obj.to_ull());
    if (it == item_property_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = item_properties_.size() - 1;
    item_property_index_.erase(it);

    if (index != last) {
        item_properties_[index] = std::move(item_properties_[last]);
        auto moved = item_property_index_.find(item_properties_[index].owner.to_ull());
        if (moved != item_property_index_.end()) {
            moved->second = index;
        }
    }

    item_properties_.pop_back();
}

void ObjectComponentSystem::remove_item_visuals(ObjectHandle obj) noexcept
{
    if (item_visual_index_.empty()) {
        return;
    }
    auto it = item_visual_index_.find(obj.to_ull());
    if (it == item_visual_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = item_visuals_.size() - 1;
    item_visual_index_.erase(it);

    if (index != last) {
        item_visuals_[index] = item_visuals_[last];
        auto moved = item_visual_index_.find(item_visuals_[index].owner.to_ull());
        if (moved != item_visual_index_.end()) {
            moved->second = index;
        }
    }

    item_visuals_.pop_back();
}

void ObjectComponentSystem::remove_item_icons(ObjectHandle obj) noexcept
{
    if (item_icon_index_.empty()) {
        return;
    }
    auto it = item_icon_index_.find(obj.to_ull());
    if (it == item_icon_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = item_icons_.size() - 1;
    item_icon_index_.erase(it);
    if (index != last) {
        item_icons_[index] = std::move(item_icons_[last]);
        auto moved = item_icon_index_.find(item_icons_[index].owner.to_ull());
        if (moved != item_icon_index_.end()) {
            moved->second = index;
        }
    }
    item_icons_.pop_back();
}

void ObjectComponentSystem::remove_inventory(ObjectHandle obj) noexcept
{
    if (inventory_handle_index_.empty()) {
        return;
    }
    auto it = inventory_handle_index_.find(obj.to_ull());
    if (it == inventory_handle_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = inventory_.size() - 1;
    auto removed = std::move(inventory_[index]);
    inventory_handle_index_.erase(it);
    if (removed->owner_ptr) {
        inventory_ptr_index_.erase(ptr_key(*removed->owner_ptr));
    }

    if (index != last) {
        inventory_[index] = std::move(inventory_[last]);
        if (use_handle_key(*inventory_[index]->owner_ptr)) {
            auto moved = inventory_handle_index_.find(inventory_[index]->owner.to_ull());
            if (moved != inventory_handle_index_.end()) {
                moved->second = index;
            }
        } else {
            auto moved = inventory_ptr_index_.find(ptr_key(*inventory_[index]->owner_ptr));
            if (moved != inventory_ptr_index_.end()) {
                moved->second = index;
            }
        }
    }

    inventory_.pop_back();
    removed->inventory.destroy();
}

void ObjectComponentSystem::remove_inventory(ObjectBase& obj) noexcept
{
    if (use_handle_key(obj)) {
        remove_inventory(obj.handle());
    }

    auto it = inventory_ptr_index_.find(ptr_key(obj));
    if (it == inventory_ptr_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = inventory_.size() - 1;
    auto removed = std::move(inventory_[index]);
    inventory_ptr_index_.erase(it);

    if (index != last) {
        inventory_[index] = std::move(inventory_[last]);
        if (use_handle_key(*inventory_[index]->owner_ptr)) {
            auto moved = inventory_handle_index_.find(inventory_[index]->owner.to_ull());
            if (moved != inventory_handle_index_.end()) {
                moved->second = index;
            }
        } else {
            auto moved = inventory_ptr_index_.find(ptr_key(*inventory_[index]->owner_ptr));
            if (moved != inventory_ptr_index_.end()) {
                moved->second = index;
            }
        }
    }

    inventory_.pop_back();
    removed->inventory.destroy();
}

void ObjectComponentSystem::remove_store_inventory(ObjectHandle obj) noexcept
{
    if (store_inventory_handle_index_.empty()) {
        return;
    }
    auto it = store_inventory_handle_index_.find(obj.to_ull());
    if (it == store_inventory_handle_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = store_inventory_.size() - 1;
    auto removed = std::move(store_inventory_[index]);
    store_inventory_handle_index_.erase(it);
    if (removed->owner_ptr) {
        store_inventory_ptr_index_.erase(ptr_key(*removed->owner_ptr));
    }

    if (index != last) {
        store_inventory_[index] = std::move(store_inventory_[last]);
        if (use_handle_key(*store_inventory_[index]->owner_ptr)) {
            auto moved = store_inventory_handle_index_.find(store_inventory_[index]->owner.to_ull());
            if (moved != store_inventory_handle_index_.end()) {
                moved->second = index;
            }
        } else {
            auto moved = store_inventory_ptr_index_.find(ptr_key(*store_inventory_[index]->owner_ptr));
            if (moved != store_inventory_ptr_index_.end()) {
                moved->second = index;
            }
        }
    }

    store_inventory_.pop_back();
    destroy(removed->inventory);
}

void ObjectComponentSystem::remove_store_inventory(ObjectBase& obj) noexcept
{
    if (use_handle_key(obj)) {
        remove_store_inventory(obj.handle());
    }

    auto it = store_inventory_ptr_index_.find(ptr_key(obj));
    if (it == store_inventory_ptr_index_.end()) {
        return;
    }

    const size_t index = it->second;
    const size_t last = store_inventory_.size() - 1;
    auto removed = std::move(store_inventory_[index]);
    store_inventory_ptr_index_.erase(it);

    if (index != last) {
        store_inventory_[index] = std::move(store_inventory_[last]);
        if (use_handle_key(*store_inventory_[index]->owner_ptr)) {
            auto moved = store_inventory_handle_index_.find(store_inventory_[index]->owner.to_ull());
            if (moved != store_inventory_handle_index_.end()) {
                moved->second = index;
            }
        } else {
            auto moved = store_inventory_ptr_index_.find(ptr_key(*store_inventory_[index]->owner_ptr));
            if (moved != store_inventory_ptr_index_.end()) {
                moved->second = index;
            }
        }
    }

    store_inventory_.pop_back();
    destroy(removed->inventory);
}

void ObjectComponentSystem::clear() noexcept
{
    spatial_index_.clear();
    spatial_.clear();
    spatial_index_table_.clear();
    local_data_index_.clear();
    local_data_.clear();
    vitals_index_.clear();
    vitals_.clear();
    geometry_index_.clear();
    geometry_.clear();
    visual_index_.clear();
    visual_.clear();
    item_layout_index_.clear();
    item_layouts_.clear();
    item_property_index_.clear();
    item_properties_.clear();
    item_visual_index_.clear();
    item_visuals_.clear();
    item_icon_index_.clear();
    item_icons_.clear();
    inventory_handle_index_.clear();
    inventory_ptr_index_.clear();
    inventory_.clear();
    store_inventory_handle_index_.clear();
    store_inventory_ptr_index_.clear();
    store_inventory_.clear();
}

nlohmann::json ObjectComponentSystem::stats() const
{
    return {
        {"spatial", spatial_.size()},
        {"local_data", local_data_.size()},
        {"vitals", vitals_.size()},
        {"geometry", geometry_.size()},
        {"visual", visual_.size()},
        {"item_layout", item_layouts_.size()},
        {"item_property", item_properties_.size()},
        {"item_visual", item_visuals_.size()},
        {"item_icon", item_icons_.size()},
        {"inventory", inventory_.size()},
        {"store_inventory", store_inventory_.size()},
    };
}

} // namespace nw
