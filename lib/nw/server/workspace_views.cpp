#include "workspace_views.hpp"

#include "../formats/Tileset.hpp"
#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../objects/AreaTileValidation.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Item.hpp"
#include "../objects/ObjectList.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Placeable.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "browser_protocol.hpp"
#include "view_interest.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nw::server {
namespace {
bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}
const ObjectBase& native(ObjectManager& objects, ObjectHandle handle)
{
    const auto* object = objects.get_object_base(handle);
    require_with_context(handle.id != object_invalid && handle.version != ObjectHandle::max_version
            && object && object->handle() == handle,
        "Stale or mismatched workspace view handle");
    return *object;
}

// Charges owned capacity, including conservative double-counting of inline
// string storage. Scratch native borrows and profile results have separate row
// bounds; old published output remains alive until the staged batch succeeds.
struct Budget {
    size_t limit, used = 0;

    void add(size_t count, size_t size = 1)
    {
        ERRARE("[server/views] storage used={} count={} width={} limit={}", used, count, size, limit);
        require_with_context(count <= (limit - used) / size, "Workspace view storage budget exceeded");
        used += count * size;
    }
    template <typename T>
    void reserve(std::vector<T>& rows, size_t count)
    {
        add(count, sizeof(T));
        rows.reserve(count);
        add(rows.capacity() - count, sizeof(T));
    }
    void copy(std::string& output, std::string_view input, size_t maximum = Resref::maximum_size)
    {
        ERRARE("[server/views] string actual_bytes={} limit={}", input.size(), maximum);
        require_with_context(input.size() <= maximum, "Workspace view string limit exceeded");
        add(input.size() + 1);
        output.assign(input);
        add(output.capacity() - input.size());
    }
};

bool has_models(ObjectType type)
{
    return type == ObjectType::creature || type == ObjectType::door
        || type == ObjectType::item || type == ObjectType::placeable;
}
bool has_shape(ObjectType type)
{
    return type == ObjectType::encounter || type == ObjectType::trigger;
}

// Native areas already own typed pointer arrays. Resolve once during this
// owner-thread call; all output references are indices into owned flat arrays.
std::vector<ObjectHandle> placed_objects(ObjectManager& objects, const Area& area)
{
    std::vector<ObjectHandle> result;
    const auto append = [&](const auto& rows) {
        require_with_context(rows.size() <= view_objects_limit - result.size(), "Workspace placed-object limit exceeded");
        for (const auto* object : rows) {
            require_with_context(object != nullptr, "Missing placed object");
            const auto handle = object->handle();
            require_with_context(handle.type == object->object_type && &native(objects, handle) == object, "Mismatched placed-object category");
            result.push_back(handle);
        }
    };
    append(area.creatures);
    append(area.doors);
    append(area.encounters);
    append(area.items);
    append(area.placeables);
    append(area.sounds);
    append(area.stores);
    append(area.triggers);
    append(area.waypoints);
    auto sorted = result;
    std::ranges::sort(sorted, {}, &ObjectHandle::to_ull);
    require_with_context(std::ranges::adjacent_find(sorted) == sorted.end(), "Duplicate placed-object ownership");
    return result;
}

struct PreparedDisplay {
    std::vector<ObjectHandle> members;
    std::vector<ObjectHandle> items;
    std::vector<int32_t> item_poses;
    std::vector<Resref> animations;
    std::vector<ObjectMarkerDisplay> markers;
    std::vector<ObjectSoundDisplay> sounds;
};

PreparedDisplay prepare_display(std::vector<ObjectHandle> members, bool toolset)
{
    ERRARE("[server/views] prepare selected objects count={}", members.size());
    PreparedDisplay result;
    result.members = std::move(members);
    auto& items = result.items;
    std::vector<ObjectHandle> markers, sounds;
    for (const auto handle : result.members) {
        if (handle.type == ObjectType::item) { items.push_back(handle); }
        if (handle.type == ObjectType::waypoint) { markers.push_back(handle); }
        if (toolset && handle.type == ObjectType::sound) { sounds.push_back(handle); }
    }
    result.animations.resize(result.members.size());
    result.item_poses.resize(items.size());
    result.markers.resize(markers.size());
    result.sounds.resize(sounds.size());
    auto& profile = kernel::runtime();
    std::string error;
    if (!profile.profile_object_animations(result.members, result.animations, error)
        || !profile.profile_item_displays(items, result.item_poses, error)
        || !profile.profile_marker_displays(markers, result.markers, error)
        || !profile.profile_sound_displays(sounds, result.sounds, error)) {
        throw std::runtime_error(error_with_context(error));
    }
    return result;
}

template <typename Rows>
void capture_objects(ObjectManager& objects, ObjectID area, Rows& out, Budget& budget, const PreparedDisplay& prepared, bool toolset)
{
    const auto& members = prepared.members;
    const auto& components = objects.components();
    size_t models = prepared.markers.size(), lights = 0, points = 0, spawns = 0, overlays = 0;
    for (const auto handle : members) {
        ERRARE("[server/views] object handle={}", handle.to_ull());
        if (toolset && !has_models(handle.type) && handle.type != ObjectType::store) { ++overlays; }
        if (has_models(handle.type)) {
            const auto* visual = components.find_visual(handle);
            require_with_context(visual && visual->owner == handle, "Required workspace visual is not prepared");
            require_with_context(visual->models.size() <= view_models_limit - models
                    && visual->lights.size() <= view_models_limit - lights,
                "Workspace visual row limit exceeded");
            models += visual->models.size();
            lights += visual->lights.size();
        } else if (toolset && has_shape(handle.type)) {
            if (const auto* shape = components.find_geometry(handle)) {
                require_with_context(shape->owner == handle && shape->points.size() <= view_points_limit - points - spawns,
                    "Workspace geometry row limit exceeded");
                points += shape->points.size();
                require_with_context(shape->spawn_points.size() <= view_points_limit - points - spawns, "Workspace spawn row limit exceeded");
                spawns += shape->spawn_points.size();
            }
        }
    }
    budget.reserve(out.objects, members.size());
    if (toolset) { budget.reserve(out.toolset.objects, overlays); }
    budget.reserve(out.models, models);
    budget.reserve(out.lights, lights);
    budget.reserve(out.toolset.points, points);
    budget.reserve(out.toolset.spawns, spawns);
    if (toolset) { budget.reserve(out.toolset.sounds, prepared.sounds.size()); }

    out.toolset.sounds.assign(prepared.sounds.begin(), prepared.sounds.end());
    size_t waypoint_index = 0, sound_index = 0, item_index = 0;
    for (const auto handle : members) {
        ERRARE("[server/views] object handle={}", handle.to_ull());
        const auto* spatial = components.find_spatial(handle);
        require_with_context(spatial && spatial->owner == handle && (area == object_invalid || spatial->area == area)
                && finite(spatial->position) && finite(spatial->orientation) && finite(spatial->scale)
                && spatial->scale.x > 0 && spatial->scale.y > 0 && spatial->scale.z > 0,
            "Workspace object placement is invalid");
        auto& row = out.objects.emplace_back();
        row.object = handle;
        row.position = spatial->position;
        row.orientation = spatial->orientation;
        row.scale = spatial->scale;
        row.models.first = static_cast<uint32_t>(out.models.size());
        row.lights.first = static_cast<uint32_t>(out.lights.size());
        if (has_models(handle.type)) {
            const auto& visual = *components.find_visual(handle);
            require_with_context(visual.appearance >= -1 && visual.body_variant >= 0
                    && (handle.type != ObjectType::creature || visual.appearance >= 0)
                    && object_visual_plt_color_mask_valid(visual.base_plt_color_mask),
                "Workspace visual appearance or palette is invalid");
            row.appearance = visual.appearance;
            row.body_variant = visual.body_variant;
            row.base_plt_color_mask = visual.base_plt_color_mask;
            row.base_plt_colors = visual.base_plt_colors;
            budget.copy(row.hold_animation, prepared.animations[out.objects.size() - 1].view());
            for (const auto& model : visual.models) {
                ERRARE("[server/views] model '{}' index={} kind={} slot={}", model.model.view(), &model - visual.models.data(), static_cast<int>(model.kind), model.slot);
                require_with_context(model.kind >= ObjectVisualModelKind::root && model.kind <= ObjectVisualModelKind::creature_attachment
                        && model.slot >= -1 && model.source_part >= 0 && model.model_part >= 0
                        && object_visual_model_flags_valid(model.flags) && object_visual_plt_color_mask_valid(model.plt_color_mask),
                    "Workspace model row is invalid");
                auto& target = out.models.emplace_back();
                budget.copy(target.model, model.model.view());
                budget.copy(target.plt_texture, model.plt_texture.view());
                budget.copy(target.attach_to, model.attach_to.view());
                budget.copy(target.attach_from, model.attach_from.view());
                target.kind = model.kind;
                target.slot = model.slot;
                target.part = model.part;
                target.source_part = model.source_part;
                target.model_part = model.model_part;
                target.flags = model.flags;
                target.plt_color_mask = model.plt_color_mask;
                target.plt_colors = model.plt_colors;
            }
            for (const auto& light : visual.lights) {
                require_with_context(finite(light.light_offset) && light.light_color >= 0, "Workspace visual light is invalid");
                out.lights.push_back(light);
            }
            if (handle.type == ObjectType::item) {
                row.ground_rotation = prepared.item_poses[item_index++];
            }
        }
        if (handle.type == ObjectType::waypoint) {
            const auto& waypoint = prepared.markers[waypoint_index++];
            row.appearance = waypoint.appearance;
            if (waypoint.valid()) { budget.copy(out.models.emplace_back().model, waypoint.model); }
        }
        if (toolset && !has_models(handle.type) && handle.type != ObjectType::store) {
            auto& overlay = out.toolset.objects.emplace_back();
            overlay.object = static_cast<uint32_t>(out.objects.size() - 1);
            overlay.points.first = static_cast<uint32_t>(out.toolset.points.size());
            overlay.spawns.first = static_cast<uint32_t>(out.toolset.spawns.size());
            if (has_shape(handle.type)) {
                if (const auto* shape = components.find_geometry(handle)) {
                    require_with_context(std::isfinite(shape->highlight_height), "Workspace highlight height is invalid");
                    overlay.highlight_height = shape->highlight_height;
                    for (const auto& point : shape->points) {
                        require_with_context(finite(point), "Workspace geometry point is invalid");
                        out.toolset.points.push_back(point);
                    }
                    for (const auto& spawn : shape->spawn_points) {
                        require_with_context(finite(spawn.position) && std::isfinite(spawn.orientation), "Workspace spawn point is invalid");
                        out.toolset.spawns.push_back(spawn);
                    }
                }
            } else if (handle.type == ObjectType::waypoint) {
                const auto& waypoint = prepared.markers[waypoint_index - 1];
                if (!waypoint.valid()) { budget.copy(overlay.visual_error, waypoint.error); } // Existing marker fallback.
            } else if (handle.type == ObjectType::sound) {
                overlay.sound = static_cast<uint32_t>(sound_index++);
            }
            overlay.points.count = static_cast<uint32_t>(out.toolset.points.size()) - overlay.points.first;
            overlay.spawns.count = static_cast<uint32_t>(out.toolset.spawns.size()) - overlay.spawns.first;
        }
        row.models.count = static_cast<uint32_t>(out.models.size()) - row.models.first;
        row.lights.count = static_cast<uint32_t>(out.lights.size()) - row.lights.first;
    }
}

void capture_area(ObjectManager& objects, const Area& area, ViewArea& out, Budget& budget, const PreparedDisplay& prepared, bool toolset)
{
    ERRARE("[server/views] area '{}' handle={} width={} height={} actual_tiles={}", area.resref.view(), area.handle().to_ull(), area.width, area.height, area.tiles.size());
    require_with_context(area.width > 0 && area.height > 0 && area.width <= INT16_MAX && area.height <= INT16_MAX,
        "Workspace area dimensions are invalid");
    const auto cells = static_cast<size_t>(area.width) * static_cast<size_t>(area.height);
    ERRARE("[server/views] expected_tiles={} actual_tiles={} limit={}", cells, area.tiles.size(), view_cells_limit);
    require_with_context(cells <= view_cells_limit && cells == area.tiles.size(), "Workspace area tile count is invalid");
    require_with_context(!area.tileset_resref.empty() && area.tileset
            && std::isfinite(area.tileset->tile_height) && area.tileset->tile_height > 0,
        "Workspace area tileset is not prepared");
    require_with_context((static_cast<uint32_t>(area.flags) & ~7u) == 0 && std::isfinite(area.weather.fog_clip_distance) && valid_weather_keys(area.weather_track),
        "Workspace area environment is invalid");
    for (size_t i = 0; i < area.tiles.size(); ++i) {
        const auto& tile = area.tiles[i];
        ERRARE("[server/views] tile index={} x={} y={} id={} orientation={} tileset_count={}", i, i % area.width, i / area.width, tile.id, tile.orientation, area.tileset->tiles.size());
        require_with_context(valid_area_tile_view(tile)
                && (area_tile_is_void(tile) || static_cast<size_t>(tile.id) < area.tileset->tiles.size()),
            "Workspace area tile is invalid");
    }
    out.width = area.width;
    out.height = area.height;
    out.flags = area.flags;
    out.weather = area.weather;
    if (!area.weather_track.empty()) {
        budget.reserve(out.weather_track, area.weather_track.size());
        out.weather_track.assign(area.weather_track.begin(), area.weather_track.end());
    }
    budget.copy(out.tileset, area.tileset_resref.view());
    budget.reserve(out.tiles, cells);
    out.tiles.assign(area.tiles.begin(), area.tiles.end());

    capture_objects(objects, area.handle().id, out, budget, prepared, toolset);
    if (!prepared.items.empty() && kernel::runtime().profile_information_available()) {
        budget.reserve(out.item_names, prepared.items.size());
        out.item_names.resize(prepared.items.size());
        require_with_context(capture_game_item_names(prepared.items, out.item_names),
            "Failed to project ground item names");
        for (const auto& name : out.item_names) {
            budget.add(name.capacity() + 1);
        }
    }
    if (!prepared.members.empty()) {
        budget.reserve(out.interaction_flags, prepared.members.size());
        out.interaction_flags.assign(prepared.members.size(), uint8_t{0});
        (void)kernel::runtime().profile_object_interaction_flags(prepared.members, out.interaction_flags);
    }
}

} // namespace

bool capture_game_item_names(std::span<const ObjectHandle> items, std::span<std::string> names)
{
    if (items.size() != names.size()) { return false; }
    for (size_t first = 0; first < items.size(); first += object_inspection_batch_limit) {
        const auto count = std::min(object_inspection_batch_limit, items.size() - first);
        std::vector<NamedInspectionSelection> selected;
        selected.reserve(count);
        for (auto item : items.subspan(first, count)) {
            selected.push_back({item, "inventory_item", 1, LanguageID::english});
        }
        std::vector<NamedInspection> rows(count);
        String diagnostic;
        if (!kernel::runtime().profile_information(selected, rows, diagnostic)) {
            LOG_F(WARNING, "Ground item name projection failed: {}", diagnostic);
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            if (rows[i].selection != selected[i] || rows[i].rows.size() != 3
                || rows[i].rows[0].value.size() > object_inspection_text_limit) { return false; }
            auto& name = names[first + i];
            name = rows[i].rows[0].value;
            if (name.empty()) { name = "Item"; }
        }
    }
    return true;
}

bool capture_workspace_areas(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceAreaSource> input, std::vector<WorkspaceAreaView>& output, std::string& error)
{
    ERRARE("[server/views] capture areas world={} count={} limit={}", world, input.size(), view_batch_limit);
    error.clear();
    try {
        require_with_context(&objects == &kernel::objects(), "Workspace views require the active native owner");
        require_with_context(world && input.size() <= view_batch_limit, "Invalid workspace area batch/incarnation");
        Budget budget{view_bytes_limit};
        std::vector<WorkspaceAreaView> next;
        budget.reserve(next, input.size());
        for (const auto& source : input) {
            ERRARE("[server/views] batch row={} area={} document={} revision={}", &source - input.data(), source.area.to_ull(), source.document, source.revision);
            require_with_context(source.document && source.document <= browser_catalog_limit && source.revision && source.revision <= INT64_MAX,
                "Invalid workspace view document/revision");
            require_with_context(std::ranges::none_of(next, [&](const auto& row) { return row.document == source.document || row.view.area == source.area; }),
                "Repeated workspace area/document");
            const auto* area = native(objects, source.area).as_area();
            require_with_context(source.area.type == ObjectType::area && area, "Workspace view root is not an area");
            auto& row = next.emplace_back();
            row.world = world;
            row.revision = source.revision;
            row.document = source.document;
            row.view.area = source.area;
            const size_t before = budget.used;
            const auto prepared = prepare_display(placed_objects(objects, *area), source.toolset);
            capture_area(objects, *area, row.view, budget, prepared, source.toolset);
            row.storage_bytes = sizeof(WorkspaceAreaView) + budget.used - before;
        }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_object_visuals(ObjectManager& objects, uint64_t world,
    std::span<const ObjectHandle> input, bool toolset, ViewObjectRows& output, std::string& error, size_t* storage_bytes)
{
    ERRARE("[server/views] capture selected visuals world={} count={}", world, input.size());
    error.clear();
    try {
        require_with_context(&objects == &kernel::objects() && world && input.size() <= 128,
            "Invalid selected visual owner/incarnation/count");
        std::vector<ObjectHandle> selected(input.begin(), input.end());
        auto sorted = selected;
        std::ranges::sort(sorted);
        require_with_context(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end(), "Duplicate selected visual owner");
        for (const auto handle : selected) {
            require_with_context(standalone_view_scope(handle), "Selected visual owner is not a placed category");
            native(objects, handle);
        }
        const auto prepared = prepare_display(std::move(selected), toolset);
        Budget budget{view_bytes_limit};
        ViewObjectRows staged;
        budget.add(sizeof(staged));
        capture_objects(objects, object_invalid, staged, budget, prepared, toolset);
        output = std::move(staged);
        if (storage_bytes) { *storage_bytes = budget.used; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_item_icons(ObjectManager& objects, uint64_t world,
    std::span<const ObjectHandle> items, uint8_t variant,
    WorkspaceItemIcons& output, std::string& error)
{
    ERRARE("[server/icons] capture world={} items={} variant={}", world, items.size(), uint32_t(variant));
    error.clear();
    try {
        require_with_context(&objects == &kernel::objects(), "Icon capture requires the active native owner");
        require_with_context(world && !items.empty() && items.size() <= object_list_page_limit
                && variant < ObjectItemIconState::variant_count,
            "Icon capture world, selected page or variant is invalid");
        WorkspaceItemIcons next;
        next.world = world;
        next.variant = variant;
        Budget budget{view_bytes_limit};
        budget.add(sizeof(next));
        budget.reserve(next.items, items.size());
        size_t total_layers = 0;
        for (size_t index = 0; index < items.size(); ++index) {
            const auto item = items[index];
            ERRARE("[server/icons] item index={} handle={}", index, item.to_ull());
            require_with_context(item.type == ObjectType::item && native(objects, item).as_item(),
                "Selected icon owner is not a live Item");
            const auto* state = objects.components().find_item_icons(item);
            const auto layers = state ? state->variant(variant) : std::span<const ObjectItemIconLayer>{};
            if (state) {
                require_with_context(state->owner == item && state->layer_counts[variant] == layers.size()
                        && state->layer_counts[0] + state->layer_counts[1] == state->layers.size(),
                    "Materialized icon state does not match its Item/layer counts");
            }
            require_with_context(layers.size() <= ObjectItemIconState::max_layers_per_variant,
                "Materialized icon exceeds the layer limit");
            for (size_t layer_index = 0; layer_index < layers.size(); ++layer_index) {
                const auto& layer = layers[layer_index];
                ERRARE("[server/icons] item index={} layer={} resource='{}' fallback='{}' flags={} part={}",
                    index, layer_index, layer.resource.view(), layer.fallback.view(), uint32_t(layer.flags), layer.part);
                require_with_context(layer.part >= 0 && layer.part < static_cast<int32_t>(ObjectItemVisualState::model_part_count)
                        && (layer.flags & ~(ObjectItemIconFlags::plt | ObjectItemIconFlags::allow_default)) == 0
                        && (!layer.resource.empty()
                            || ((layer.flags & ObjectItemIconFlags::allow_default) != 0 && !layer.fallback.empty())),
                    "Materialized icon layer is invalid");
            }
            next.items.push_back({item, {static_cast<uint32_t>(total_layers), static_cast<uint32_t>(layers.size())}});
            total_layers += layers.size();
        }
        budget.reserve(next.layers, total_layers);
        for (const auto& row : next.items) {
            const auto* state = objects.components().find_item_icons(row.item);
            if (!state) { continue; }
            for (const auto& source : state->variant(variant)) {
                auto& layer = next.layers.emplace_back();
                budget.copy(layer.resource, source.resource.view());
                budget.copy(layer.fallback, source.fallback.view());
                layer.plt_colors = source.plt_colors;
                layer.part = source.part;
                layer.flags = source.flags;
            }
        }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_inventory_pages(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceInventorySelection> input,
    std::vector<WorkspaceInventoryPage>& output, std::string& error)
{
    ERRARE("[server/inventory] capture world={} pages={}", world, input.size());
    error.clear();
    try {
        require_with_context(&objects == &kernel::objects(), "Inventory capture requires the active native owner");
        require_with_context(world && !input.empty() && input.size() <= view_batch_limit,
            "Inventory capture world or page batch is invalid");
        Budget budget{view_bytes_limit};
        std::vector<WorkspaceInventoryPage> next;
        budget.reserve(next, input.size());
        for (size_t selection_index = 0; selection_index < input.size(); ++selection_index) {
            const auto& selection = input[selection_index];
            ERRARE("[server/inventory] selection={} owner={} page={}",
                selection_index, selection.owner.to_ull(), uint32_t(selection.page));
            const auto& owner = native(objects, selection.owner);
            const auto* creature = selection.owner.type == ObjectType::creature ? owner.as_creature() : nullptr;
            require_with_context(creature || owner.as_item() || owner.as_placeable(), "Inventory owner is not a live grid owner");
            const auto* inventory = objects.components().find_inventory(owner);
            auto& page = next.emplace_back();
            page.world = world;
            page.selection = selection;
            if (inventory) {
                require_with_context(inventory->owner == &owner, "Inventory component belongs to a different owner");
                require_with_context(inventory->pages() > 0 && inventory->pages() <= UINT8_MAX
                        && inventory->rows() > 0 && inventory->rows() <= Inventory::max_rows
                        && inventory->columns() > 0 && inventory->columns() <= Inventory::max_columns
                        && selection.page < inventory->pages() && inventory->items.size() <= UINT32_MAX,
                    "Inventory dimensions, selected page or source count are invalid");
                page.page_count = static_cast<uint8_t>(inventory->pages());
                page.row_count = static_cast<uint8_t>(inventory->rows());
                page.column_count = static_cast<uint8_t>(inventory->columns());
                budget.reserve(page.items, std::min(inventory->items.size(), static_cast<size_t>(page.row_count) * page.column_count));
            } else {
                require_with_context(selection.page == 0, "Absent inventory only accepts page zero");
            }
            if (creature) {
                for (size_t slot = 0; slot < page.equipment.size(); ++slot) {
                    const auto& equipped = creature->equipment.equips[slot];
                    ERRARE("[server/inventory] equipment slot={}", slot);
                    if (equipped.empty()) { continue; }
                    const auto* equipped_item = equip_item_ptr(equipped);
                    require_with_context(equipped.is<ObjectHandle>() && equipped_item
                            && equipped_item->handle() == equipped.as<ObjectHandle>(),
                        "Equipped Item is unavailable or stale");
                    page.equipment[slot] = equipped_item->handle();
                }
            }
            if (!inventory) { continue; }
            for (size_t source_index = 0; source_index < inventory->items.size(); ++source_index) {
                const auto& entry = inventory->items[source_index];
                ERRARE("[server/inventory] source={} x={} y={} selected_page={}",
                    source_index, entry.pos_x, entry.pos_y, uint32_t(selection.page));
                const auto slot = inventory->xy_to_slot(entry.pos_x, entry.pos_y);
                require_with_context(slot.page >= 0 && slot.page < inventory->pages()
                        && slot.row >= 0 && slot.row < inventory->rows()
                        && slot.col >= 0 && slot.col < inventory->columns(),
                    "Inventory source coordinate is outside the grid");
                if (slot.page != selection.page) { continue; }
                require_with_context(page.items.size() < static_cast<size_t>(page.row_count) * page.column_count,
                    "Selected inventory page exceeds its cell count");
                const auto* member = inventory_item_ptr(entry);
                require_with_context(entry.item.is<ObjectHandle>() && member
                        && member->handle() == entry.item.as<ObjectHandle>(),
                    "Selected inventory Item is unavailable or stale");
                const auto* layout = objects.components().find_item_layout(member->handle());
                require_with_context(layout && layout->owner == member->handle()
                        && layout->inventory_width > 0 && layout->inventory_width <= inventory->columns()
                        && layout->inventory_height > 0 && layout->inventory_height <= inventory->rows()
                        && slot.row >= layout->inventory_height - 1
                        && slot.col + layout->inventory_width <= inventory->columns(),
                    "Selected inventory Item footprint is outside the grid");
                page.items.push_back({member->handle(), static_cast<uint32_t>(source_index),
                    static_cast<uint8_t>(slot.row), static_cast<uint8_t>(slot.col),
                    static_cast<uint8_t>(layout->inventory_width), static_cast<uint8_t>(layout->inventory_height), entry.infinite});
            }
        }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
bool capture_workspace_information_records(const PropsetManifest& manifest,
    const ViewInterestMessage& request, ViewContext context, InformationRecordsView& output, std::string& error,
    std::span<const ObjectHandle> parents, std::span<const ObjectHandle> container_roots,
    std::span<const smalls::ProfilePreviewContext> previews)
{
    ERRARE("[server/records] capture world {} sequence {} schema {} rules {} selections {} parents {} roots {}", context.world,
        context.sequence, request.propset_generation, request.catalogue_generation, request.records.size(), parents.size(), container_roots.size());
    try {
        require_with_context(request.op == ViewInterestOp::open && request.key.kind == ViewKind::information_records,
            "Expected a record open request");
        if (!valid_view_interest(request, error)) { return false; }
        require_with_context(parents.empty() || parents.size() == request.records.size(), "Record parent count differs from selected records");
        require_with_context(container_roots.empty() || (container_roots.size() == request.records.size() && parents.size() == container_roots.size()),
            "Record container root count differs from selected records or parents");
        require_with_context(previews.empty() || previews.size() == request.records.size(), "Record preview count differs from selected records");
        require_with_context(context.world == manifest.world && context.world == request.key.context.world
                && context.sequence == request.source_sequence && manifest.generation == request.propset_generation
                && context.subscription > request.manifest_subscription && context.subscription <= INT64_MAX,
            "Record capture context differs from its request or metadata");
        if (!validate_record_selections(manifest, request.records, error)) { return false; }
        auto& rt = kernel::runtime();
        std::vector<smalls::ProfileRecordView> declarations;
        if (!rt.profile_record_views(declarations, error)) { return false; }
        const auto matches = [](const smalls::ProfileRecordView& actual, const PropsetInformationView& expected) {
            return actual.name == expected.name && uint8_t(actual.clients) == expected.records.clients
                && actual.schema.schema == expected.records.schema && actual.schema.columns == expected.records.columns
                && actual.parameters == expected.records.parameters;
        };
        std::vector<smalls::ProfileRecordSelection> selections;
        selections.reserve(request.records.size());
        for (const auto& selected : request.records) {
            const auto& view = manifest.views[selected.view - 1];
            ERRARE("[server/records] owner {} view {} '{}'", selected.owner.to_ull(), selected.view, std::string_view{view.name});
            const auto declared = std::ranges::find(declarations, view.name, &smalls::ProfileRecordView::name);
            require_with_context(declared != declarations.end() && matches(*declared, view), "Record declaration changed; new information generation required");
            selections.push_back({selected.owner, view.name, static_cast<smalls::PropsetClient>(selected.client), selected.arguments,
                parents.empty() ? ObjectHandle{} : parents[selections.size()],
                container_roots.empty() ? ObjectHandle{} : container_roots[selections.size()],
                previews.empty() ? smalls::ProfilePreviewContext{} : previews[selections.size()]});
        }
        smalls::Runtime::ScopedRoots roots{rt, request.records.size() * 5};
        std::vector<smalls::Value> sources;
        if (!rt.profile_record_sources(selections, declarations, sources, roots, error)) { return false; }
        std::vector<smalls::ProfileRecordView> current_declarations;
        if (!rt.profile_record_views(current_declarations, error)) { return false; }
        for (const auto& selected : request.records) {
            const auto& expected = manifest.views[selected.view - 1];
            const auto current = std::ranges::find(current_declarations, expected.name, &smalls::ProfileRecordView::name);
            require_with_context(current != current_declarations.end() && matches(*current, expected),
                "Record declaration changed during evaluation; new information generation required");
        }
        InformationRecordsView staged{context, view_scope(request),
            request.propset_generation, request.manifest_subscription, request.catalogue_generation, {}};
        Budget budget{information_records_bytes_limit};
        budget.add(sizeof(staged));
        budget.reserve(staged.results, request.records.size());
        staged.results.resize(request.records.size());
        for (size_t i = 0; i < request.records.size(); ++i) {
            const auto& expected = manifest.views[request.records[i].view - 1];
            ERRARE("[server/records] capture result {} owner {} view '{}'", i,
                request.records[i].owner.to_ull(), std::string_view{expected.name});
            require_with_context(matches(declarations[i], expected), "Record declaration changed during evaluation");
            auto& result = staged.results[i];
            result.selection = request.records[i];
            budget.add(result.selection.arguments.capacity(), sizeof(int32_t));
            smalls::RecordPageSelection selected{uint32_t(i), declarations[i].fields};
            smalls::RecordPage page;
            if (!smalls::capture_record_pages(rt, sources, {&selected, 1}, {&page, 1}, error)) { return false; }
            result.total = page.total;
            const auto count = std::max(1u, (page.total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
            budget.reserve(result.pages, count);
            result.pages.resize(count);
            for (uint32_t p = 0; p < count; ++p) {
                ERRARE("[server/records] result {} page {} of {} rows {} retained {}", i, p, count, result.total, budget.used);
                if (p) {
                    selected.first = p * smalls::record_snapshot_page_limit;
                    if (!smalls::capture_record_pages(rt, sources, {&selected, 1}, {&page, 1}, error)) { return false; }
                }
                budget.add(page.integers.capacity(), sizeof(int32_t));
                budget.add(page.reals.capacity(), sizeof(float));
                budget.add(page.booleans.capacity());
                budget.add(page.objects.capacity(), sizeof(ObjectHandle));
                budget.add(page.strings.capacity(), sizeof(std::string));
                for (const auto& text : page.strings) {
                    budget.add(text.capacity() + 1);
                }
                result.pages[p] = {std::move(page.integers), std::move(page.reals), std::move(page.booleans), std::move(page.strings), std::move(page.objects)};
            }
        }
        if (!validate_information_records(manifest, request, staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::server
