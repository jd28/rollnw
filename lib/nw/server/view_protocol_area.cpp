#include "view_protocol_internal.hpp"

#include "../objects/AreaTileValidation.hpp"

namespace nw::server {
using namespace view_wire;

namespace view_wire {
namespace {
bool has_liquids(std::span<const AreaTileDeltaRow> rows)
{
    return std::ranges::any_of(rows, [](const auto& row) { return row.tile.liquid != 0; });
}
void tile(Writer& w, const AreaTile& row, bool liquids)
{
    w.i32(row.id);
    w.i32(row.height);
    w.i32(row.orientation);
    w.u8(row.animloop1);
    w.u8(row.animloop2);
    w.u8(row.animloop3);
    w.u8(row.mainlight1);
    w.u8(row.mainlight2);
    w.u8(row.srclight1);
    w.u8(row.srclight2);
    if (liquids) { w.u32(row.liquid); }
}
void tile(Reader& r, AreaTile& row, bool liquids)
{
    row.id = r.i32();
    row.height = r.i32();
    row.orientation = r.i32();
    row.animloop1 = r.u8();
    row.animloop2 = r.u8();
    row.animloop3 = r.u8();
    row.mainlight1 = r.u8();
    row.mainlight2 = r.u8();
    row.srclight1 = r.u8();
    row.srclight2 = r.u8();
    row.liquid = liquids ? r.u32() : 0;
}
void validate_tile_metadata(const AreaViewSnapshot& snapshot)
{
    require_with_context(snapshot.tile_fields.size() <= area_tile_field_count
            && (snapshot.tile_fields.empty() ? snapshot.tile_generation == 0 : snapshot.tile_generation != 0),
        "Invalid area tile metadata count/generation");
    for (size_t i = 0; i < snapshot.tile_fields.size(); ++i) {
        const auto& row = snapshot.tile_fields[i];
        ERRARE("[server/view-wire] tile field={} schema='{}' field='{}'", i + 1, std::string_view{row.schema}, std::string_view{row.field});
        require_with_context(!row.schema.empty() && !row.field.empty() && row.domain.minimum <= row.domain.maximum,
            "Invalid area tile field name/domain");
        if (i) {
            const auto& previous = snapshot.tile_fields[i - 1];
            require_with_context(previous.schema < row.schema || (previous.schema == row.schema && previous.field < row.field),
                "Area tile fields must be sorted and unique");
        }
    }
}
} // namespace

void validate_tile_delta_rows(std::span<const AreaTileDeltaRow> rows)
{
    require_with_context(!rows.empty() && rows.size() <= area_tile_delta_rows_limit, "Invalid tile delta row count");
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        ERRARE("[server/tile-delta] row={} cell={}", i, row.index);
        require_with_context(row.index < view_cells_limit && (!i || rows[i - 1].index < row.index), "Tile delta indices must be sorted, unique and bounded");
        require_with_context(valid_area_tile_view(row.tile), "Invalid tile delta row");
    }
}

void validate_tile_delta_grid(std::span<const AreaTileDeltaRow> rows, const ViewArea& view)
{
    require_with_context(view.width > 0 && view.height > 0 && view.width <= INT16_MAX && view.height <= INT16_MAX
            && view.tiles.size() <= view_cells_limit && uint64_t(view.width) * uint64_t(view.height) == view.tiles.size(),
        "Installed tile grid shape is invalid");
    require_with_context(!rows.empty() && rows.back().index < view.tiles.size(), "Tile delta exceeds installed grid");
}

void validate(const AreaTileDelta& value)
{
    context(value.context);
    require_with_context(value.baseline < value.context.sequence, "Tile delta does not advance its baseline");
    require_with_context(valid_handle(value.area) && value.area.type == ObjectType::area, "Invalid tile delta area");
    validate_tile_delta_rows(value.tiles);
}
void write(Writer& w, const AreaTileDelta& value)
{
    validate(value);
    const bool liquids = has_liquids(value.tiles);
    header(w, 17, liquids ? 1 : 0, value.context);
    w.u64(value.baseline);
    w.u64(value.area.to_ull());
    w.rows(value.tiles);
    for (const auto& row : value.tiles) {
        w.u32(row.index);
        tile(w, row.tile, liquids);
    }
}
void read(Reader& r, AreaTileDelta& value)
{
    const bool liquids = (header(r, 17, value.context) & 1) != 0;
    value.baseline = r.u64();
    value.area = ObjectHandle::from_ull(r.u64());
    r.rows(value.tiles, area_tile_delta_rows_limit, liquids ? 27 : 23, [&](auto& row) { row.index = r.u32(); tile(r, row.tile, liquids); });
    validate(value);
}

void validate(const AreaSpatialDelta& value)
{
    context(value.context);
    require_with_context(value.baseline < value.context.sequence, "Area delta does not advance its baseline");
    require_with_context(valid_handle(value.area) && value.area.type == ObjectType::area, "Invalid area delta scope");
    require_with_context(!value.objects.empty() && value.objects.size() <= area_spatial_delta_rows_limit, "Invalid area delta row count");
    const auto finite = [](glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    for (size_t i = 0; i < value.objects.size(); ++i) {
        const auto& row = value.objects[i];
        ERRARE("[server/area-delta] area={} row={} object={}", value.area.to_ull(), i, row.object.to_ull());
        require_with_context(valid_handle(row.object) && placed_type(row.object.type), "Invalid area delta owner");
        require_with_context(finite(row.position) && finite(row.orientation) && finite(row.scale)
                && row.scale.x > 0 && row.scale.y > 0 && row.scale.z > 0,
            "Invalid area delta transform");
        const auto prior = std::span{value.objects}.first(i);
        require_with_context(std::ranges::find(prior, row.object, &AreaSpatialRow::object) == prior.end(), "Repeated area delta owner");
    }
}

void write(Writer& w, const AreaSpatialDelta& value)
{
    validate(value);
    header(w, 16, 0, value.context);
    w.u64(value.baseline);
    w.u64(value.area.to_ull());
    w.rows(value.objects);
    for (const auto& row : value.objects) {
        w.u64(row.object.to_ull());
        w.vector(row.position);
        w.vector(row.orientation);
        w.vector(row.scale);
    }
}

void read(Reader& r, AreaSpatialDelta& value)
{
    (void)header(r, 16, value.context);
    value.baseline = r.u64();
    value.area = ObjectHandle::from_ull(r.u64());
    r.rows(value.objects, area_spatial_delta_rows_limit, 44, [&](auto& row) {
        row.object = ObjectHandle::from_ull(r.u64());
        row.position = r.vector();
        row.orientation = r.vector();
        row.scale = r.vector();
    });
    validate(value);
}

void validate(const ObjectViewSnapshot& value)
{
    ERRARE("[server/view-wire] object={} document={} revision={}", value.object.to_ull(), value.document, value.revision);
    require_with_context(standalone_view_scope(value.object) && value.document && value.document <= browser_catalog_limit
            && value.revision && value.revision <= INT64_MAX,
        "Invalid object-root identity");
}

void write(Writer& w, const ObjectViewSnapshot& value)
{
    validate(value);
    header(w, 15, 0, value.context);
    w.u64(value.object.to_ull());
    w.u32(value.document);
    w.u64(value.revision);
}

void read(Reader& r, ObjectViewSnapshot& value)
{
    (void)header(r, 15, value.context);
    value.object = ObjectHandle::from_ull(r.u64());
    value.document = r.u32();
    value.revision = r.u64();
    validate(value);
}

void range(ViewRange value, size_t size, size_t& cursor)
{
    require_with_context(value.first == cursor && value.count <= size - cursor, "Invalid or overlapping view range");
    cursor += value.count;
}

template <typename Rows>
void validate_rows(const Rows& value)
{
    require_with_context(value.objects.size() <= view_objects_limit && value.models.size() <= view_models_limit && value.lights.size() <= view_models_limit,
        "View row limit exceeded");
    size_t models = 0, lights = 0;
    std::vector<uint64_t> handles;
    handles.reserve(value.objects.size());
    for (const auto& row : value.objects) {
        require_with_context(valid_handle(row.object) && placed_type(row.object.type), "Invalid placed view handle/type");
        handles.push_back(row.object.to_ull());
        require_with_context(row.scale.x > 0 && row.scale.y > 0 && row.scale.z > 0
                && row.appearance >= -1 && (row.object.type != ObjectType::creature || row.appearance >= 0)
                && row.body_variant >= 0 && row.ground_rotation >= 0 && row.ground_rotation <= 2
                && (row.object.type == ObjectType::item || row.ground_rotation == 0)
                && object_visual_plt_color_mask_valid(row.base_plt_color_mask),
            "Invalid view appearance/scale/palette");
        range(row.models, value.models.size(), models);
        range(row.lights, value.lights.size(), lights);
    }
    require_with_context(models == value.models.size() && lights == value.lights.size(), "Unreferenced view visual rows");
    std::ranges::sort(handles);
    require_with_context(std::ranges::adjacent_find(handles) == handles.end(), "Duplicate view object");
    for (const auto& row : value.models) {
        require_with_context(row.kind >= ObjectVisualModelKind::root && row.kind <= ObjectVisualModelKind::creature_attachment
                && row.slot >= -1 && row.source_part >= 0 && row.model_part >= 0
                && object_visual_model_flags_valid(row.flags) && object_visual_plt_color_mask_valid(row.plt_color_mask),
            "Invalid view model row");
    }
    for (const auto& row : value.lights) {
        require_with_context(row.light_color >= 0, "Invalid view light color");
    }
    const auto& toolset = value.toolset;
    require_with_context(toolset.objects.size() <= value.objects.size() && toolset.sounds.size() <= value.objects.size()
            && toolset.points.size() <= view_points_limit && toolset.spawns.size() <= view_points_limit - toolset.points.size(),
        "View toolset row limit exceeded");
    size_t points = 0, spawns = 0, sounds = 0;
    uint32_t previous = 0;
    bool first = true;
    for (const auto& row : toolset.objects) {
        require_with_context(row.object < value.objects.size() && (first || row.object > previous), "Invalid toolset object index/order");
        previous = row.object;
        first = false;
        const auto& object = value.objects[row.object];
        const auto type = object.object.type;
        const bool shape = type == ObjectType::encounter || type == ObjectType::trigger;
        require_with_context(shape || type == ObjectType::sound || type == ObjectType::waypoint, "Invalid toolset object type");
        require_with_context(shape || (row.points.count == 0 && row.spawns.count == 0 && row.highlight_height == 0), "Unexpected toolset shape");
        require_with_context(row.visual_error.empty() || (type == ObjectType::waypoint && object.models.count == 0), "Unexpected toolset visual error");
        range(row.points, toolset.points.size(), points);
        range(row.spawns, toolset.spawns.size(), spawns);
        if (type == ObjectType::sound) {
            require_with_context(row.sound == sounds && sounds < toolset.sounds.size(), "Invalid toolset sound index");
            ++sounds;
        } else {
            require_with_context(row.sound == UINT32_MAX, "Unexpected toolset sound");
        }
    }
    require_with_context(points == toolset.points.size() && spawns == toolset.spawns.size() && sounds == toolset.sounds.size(), "Unreferenced toolset rows");
    for (const auto& sound : toolset.sounds) {
        require_with_context(sound.distance_min >= 0 && sound.distance_max >= sound.distance_min, "Invalid toolset sound radius");
    }
}

void validate_object_rows(const ViewArea& value)
{
    if (!value.item_names.empty()) {
        const auto items = std::ranges::count_if(value.objects, [](const auto& row) { return row.object.type == ObjectType::item; });
        require_with_context(value.item_names.size() == static_cast<size_t>(items),
            "Ground item name count does not match area items");
        for (const auto& name : value.item_names) {
            require_with_context(!name.empty() && name.size() <= object_inspection_text_limit, "Invalid ground item name");
        }
    }
    validate_rows(value);
}
void validate_object_rows(const ViewObjectRows& value) { validate_rows(value); }

void validate(const ViewArea& value)
{
    require_with_context(valid_handle(value.area) && value.area.type == ObjectType::area, "Invalid view area handle");
    require_with_context(value.width > 0 && value.height > 0 && value.width <= INT16_MAX && value.height <= INT16_MAX,
        "Invalid view dimensions");
    require_with_context(value.tiles.size() <= view_cells_limit && value.tiles.size() == static_cast<size_t>(value.width) * static_cast<size_t>(value.height)
            && !value.tileset.empty() && (static_cast<uint32_t>(value.flags) & ~7u) == 0,
        "Invalid view cells/tileset/flags");
    for (const auto& tile : value.tiles) {
        require_with_context(valid_area_tile_view(tile), "Invalid view tile");
    }
    require_with_context(valid_weather_keys(value.weather_track), "Invalid area weather track");
    if (!value.interaction_flags.empty()) {
        require_with_context(value.interaction_flags.size() == value.objects.size(),
            "Invalid view object interaction flags length");
        for (const uint8_t f : value.interaction_flags) {
            require_with_context((f & ~object_interact_mask) == 0,
                "Invalid view object interaction flag bits");
        }
    }
    validate_object_rows(value);
}

void weather(Writer& w, const AreaWeather& v)
{
    w.i32(v.chance_lightning);
    w.i32(v.chance_rain);
    w.i32(v.chance_snow);
    w.u32(v.color_moon_ambient);
    w.u32(v.color_moon_diffuse);
    w.u32(v.color_moon_fog);
    w.u32(v.color_sun_ambient);
    w.u32(v.color_sun_diffuse);
    w.u32(v.color_sun_fog);
    w.f32(v.fog_clip_distance);
    w.i32(v.wind_power);
    w.u8(v.day_night_cycle);
    w.u8(v.is_night);
    w.u8(v.lighting_scheme);
    w.u8(v.fog_moon_amount);
    w.u8(v.moon_shadows);
    w.u8(v.fog_sun_amount);
    w.u8(v.sun_shadows);
}

void weather(Reader& r, AreaWeather& v)
{
    v.chance_lightning = r.i32();
    v.chance_rain = r.i32();
    v.chance_snow = r.i32();
    v.color_moon_ambient = r.u32();
    v.color_moon_diffuse = r.u32();
    v.color_moon_fog = r.u32();
    v.color_sun_ambient = r.u32();
    v.color_sun_diffuse = r.u32();
    v.color_sun_fog = r.u32();
    v.fog_clip_distance = r.f32();
    v.wind_power = r.i32();
    v.day_night_cycle = r.u8();
    v.is_night = r.u8();
    v.lighting_scheme = r.u8();
    v.fog_moon_amount = r.u8();
    v.moon_shadows = r.u8();
    v.fog_sun_amount = r.u8();
    v.sun_shadows = r.u8();
}

template <typename Rows>
void write_object_rows(Writer& w, const Rows& v, bool overlays)
{
    w.rows(v.objects);
    for (const auto& row : v.objects) {
        w.u64(row.object.to_ull());
        w.vector(row.position);
        w.vector(row.orientation);
        w.vector(row.scale);
        w.range(row.models);
        w.range(row.lights);
        w.i32(row.appearance);
        w.i32(row.body_variant);
        w.i32(row.ground_rotation);
        w.u32(row.base_plt_color_mask);
        w.colors(row.base_plt_colors);
        w.string(row.hold_animation);
    }
    w.rows(v.models);
    for (const auto& row : v.models) {
        w.string(row.model);
        w.string(row.plt_texture);
        w.string(row.attach_to);
        w.string(row.attach_from);
        w.i32(row.kind);
        w.i32(row.slot);
        w.i32(row.part);
        w.i32(row.source_part);
        w.i32(row.model_part);
        w.u32(row.flags);
        w.u32(row.plt_color_mask);
        w.colors(row.plt_colors);
    }
    w.rows(v.lights);
    for (const auto& row : v.lights) {
        w.vector(row.light_offset);
        w.i32(row.light_color);
    }
    if (overlays) {
        const auto& t = v.toolset;
        w.rows(t.objects);
        for (const auto& row : t.objects) {
            w.u32(row.object);
            w.range(row.points);
            w.range(row.spawns);
            w.u32(row.sound);
            w.f32(row.highlight_height);
            w.string(row.visual_error, Resref::maximum_size, false);
        }
        w.rows(t.points);
        for (auto point : t.points) {
            w.vector(point);
        }
        w.rows(t.spawns);
        for (const auto& row : t.spawns) {
            w.vector(row.position);
            w.f32(row.orientation);
        }
        w.rows(t.sounds);
        for (const auto& row : t.sounds) {
            w.f32(row.distance_min);
            w.f32(row.distance_max);
            w.f32(row.elevation);
            w.boolean(row.positional);
            w.boolean(row.random_position);
        }
    }
}

template <typename Rows>
void read_object_rows(Reader& r, Rows& v, bool overlays, size_t object_limit)
{
    r.rows(v.objects, object_limit, 80 + plt_layer_size, [&](auto& row) {
        row.object = ObjectHandle::from_ull(r.u64());
        row.position = r.vector();
        row.orientation = r.vector();
        row.scale = r.vector();
        row.models = r.range();
        row.lights = r.range();
        row.appearance = r.i32();
        row.body_variant = r.i32();
        row.ground_rotation = r.i32();
        row.base_plt_color_mask = r.u32();
        row.base_plt_colors = r.colors();
        r.string(row.hold_animation);
    });
    r.rows(v.models, view_models_limit, 44 + plt_layer_size, [&](auto& row) {
        r.string(row.model);
        r.string(row.plt_texture);
        r.string(row.attach_to);
        r.string(row.attach_from);
        row.kind = r.i32();
        row.slot = r.i32();
        row.part = r.i32();
        row.source_part = r.i32();
        row.model_part = r.i32();
        row.flags = r.u32();
        row.plt_color_mask = r.u32();
        row.plt_colors = r.colors();
    });
    r.rows(v.lights, view_models_limit, 16, [&](auto& row) { row.light_offset = r.vector(); row.light_color = r.i32(); });
    if (overlays) {
        auto& t = v.toolset;
        r.rows(t.objects, object_limit, 32, [&](auto& row) {
            row.object = r.u32();
            row.points = r.range();
            row.spawns = r.range();
            row.sound = r.u32();
            row.highlight_height = r.f32();
            r.string(row.visual_error, Resref::maximum_size, false);
        });
        require_with_context(!t.objects.empty(), "Empty flagged toolset extension");
        r.rows(t.points, view_points_limit, 12, [&](auto& row) { row = r.vector(); });
        r.rows(t.spawns, view_points_limit - t.points.size(), 16, [&](auto& row) { row.position = r.vector(); row.orientation = r.f32(); });
        r.rows(t.sounds, object_limit, 14, [&](auto& row) {
            row.distance_min = r.f32();
            row.distance_max = r.f32();
            row.elevation = r.f32();
            row.positional = r.boolean();
            row.random_position = r.boolean();
        });
    }
}

// Area payload order: handle/dimensions/flags/weather/tileset, then counted
void validate_visual_scope(ObjectHandle scope)
{
    ERRARE("[server/view-wire] visual scope={}", scope.to_ull());
    require_with_context(valid_handle(scope) && (scope.type == ObjectType::area || placed_type(scope.type)),
        "Invalid object visual scope");
}

void write_ground_items(Writer& w, const ViewObjectRows& rows, std::span<const std::string> names)
{
    validate_object_rows(rows);
    write_object_rows(w, rows, false);
    for (const auto& name : names) {
        w.string(name, object_inspection_text_limit);
    }
}

void read_ground_items(Reader& r, ViewObjectRows& rows, std::vector<std::string>& names, size_t limit)
{
    read_object_rows(r, rows, false, limit);
    validate_object_rows(rows);
    names.resize(rows.objects.size());
    for (auto& name : names) {
        r.string(name, object_inspection_text_limit);
    }
}

void write(Writer& w, const ObjectVisualSnapshot& value)
{
    validate_visual_scope(value.scope);
    require_with_context(!value.view.objects.empty() && value.view.objects.size() <= 128,
        "Invalid selected object visual count");
    validate_object_rows(value.view);
    const bool overlays = !value.view.toolset.objects.empty();
    header(w, 19, overlays ? 1 : 0, value.context);
    w.u64(value.scope.to_ull());
    write_object_rows(w, value.view, overlays);
}

void read(Reader& r, ObjectVisualSnapshot& value)
{
    const auto flags = header(r, 19, value.context);
    value.scope = ObjectHandle::from_ull(r.u64());
    validate_visual_scope(value.scope);
    read_object_rows(r, value.view, flags & 1, 128);
    require_with_context(!value.view.objects.empty(), "Missing selected object visuals");
    validate_object_rows(value.view);
}

// tiles, objects, models, lights; optional toolset objects, points, spawns, sounds.
// Each row's field order is spelled out symmetrically below, never sizeof(row).
void write(Writer& w, const AreaViewSnapshot& snapshot)
{
    ERRARE("[server/view-wire] AreaViewSnapshot world={} subscription={} sequence={}", snapshot.context.world, snapshot.context.subscription, snapshot.context.sequence);
    const auto& v = snapshot.view;
    validate(v);
    validate_tile_metadata(snapshot);
    const bool overlays = !v.toolset.objects.empty();
    const bool metadata = !snapshot.tile_fields.empty();
    const bool interactions = !v.interaction_flags.empty();
    const bool liquids = std::ranges::any_of(v.tiles, [](const auto& row) { return row.liquid != 0; });
    header(w, 1, (v.item_names.empty() ? 0 : 32) | (liquids ? 16 : 0) | (overlays ? 1 : 0) | (metadata ? 2 : 0) | (interactions ? 4 : 0) | (v.weather_track.empty() ? 0 : 8), snapshot.context);
    w.u64(v.area.to_ull());
    w.i32(v.width);
    w.i32(v.height);
    w.u32(static_cast<uint32_t>(v.flags));
    weather(w, v.weather);
    if (!v.weather_track.empty()) {
        w.rows(v.weather_track);
        for (const auto& [seconds, s] : v.weather_track) {
            w.f32(seconds);
            w.f32(s.rain);
            w.f32(s.snow);
            w.f32(s.wind_x);
            w.f32(s.wind_y);
            w.f32(s.cloud_cover);
            w.f32(s.haze);
            w.f32(s.lightning);
            w.f32(s.wetness);
        }
    }
    w.string(v.tileset);
    w.rows(v.tiles);
    for (const auto& row : v.tiles) {
        tile(w, row, liquids);
    }
    write_object_rows(w, v, overlays);
    if (metadata) {
        w.u64(snapshot.tile_generation);
        w.rows(snapshot.tile_fields);
        for (const auto& row : snapshot.tile_fields) {
            w.string(row.schema, 256);
            w.string(row.field, 256);
            w.i32(row.domain.minimum);
            w.i32(row.domain.maximum);
        }
    }
    if (interactions) {
        w.rows(v.interaction_flags);
        for (const uint8_t row : v.interaction_flags) {
            w.u8(row);
        }
    }
    if (!v.item_names.empty()) {
        w.rows(v.item_names);
        for (const auto& name : v.item_names) {
            w.string(name, object_inspection_text_limit);
        }
    }
}

void read(Reader& r, AreaViewSnapshot& snapshot)
{
    const auto flags = header(r, 1, snapshot.context);
    auto& v = snapshot.view;
    v.area = ObjectHandle::from_ull(r.u64());
    v.width = r.i32();
    v.height = r.i32();
    v.flags = static_cast<AreaFlags>(r.u32());
    weather(r, v.weather);
    if (flags & 8) {
        r.rows(v.weather_track, max_weather_keys, 36, [&](WeatherKey& key) {
            key.seconds = r.f32();
            key.state = {r.f32(), r.f32(), r.f32(), r.f32(), r.f32(), r.f32(), r.f32(), r.f32()};
        });
        require_with_context(!v.weather_track.empty(), "Empty area weather track extension");
    }
    r.string(v.tileset);
    const bool liquids = (flags & 16) != 0;
    r.rows(v.tiles, view_cells_limit, liquids ? 23 : 19, [&](auto& row) { tile(r, row, liquids); });
    read_object_rows(r, v, flags & 1, view_objects_limit);
    if (flags & 2) {
        snapshot.tile_generation = r.u64();
        r.rows(snapshot.tile_fields, area_tile_field_count, 18, [&](auto& row) {
            r.string(row.schema, 256);
            r.string(row.field, 256);
            row.domain.minimum = r.i32();
            row.domain.maximum = r.i32();
        });
        require_with_context(!snapshot.tile_fields.empty(), "Empty area tile metadata extension");
    }
    if (flags & 4) {
        r.rows(v.interaction_flags, view_objects_limit, 1, [&](uint8_t& row) { row = r.u8(); });
        require_with_context(!v.interaction_flags.empty(), "Empty area interaction flags extension");
    }
    if (flags & 32) {
        r.rows(v.item_names, view_objects_limit, 4, [&](auto& name) { r.string(name, object_inspection_text_limit); });
        require_with_context(!v.item_names.empty(), "Empty ground item names extension");
    }
    validate_tile_metadata(snapshot);
    validate(v);
}
void validate(const AreaMembershipDelta& value)
{
    context(value.context);
    require_with_context(value.baseline < value.context.sequence && valid_handle(value.area)
            && value.area.type == ObjectType::area,
        "Invalid membership delta baseline/area");
    require_with_context(value.removed.size() <= area_membership_delta_rows_limit
            && value.inserted.objects.size() <= area_membership_delta_rows_limit - value.removed.size()
            && (!value.removed.empty() || !value.inserted.objects.empty()),
        "Invalid membership delta changed-owner count");
    uint64_t previous = 0;
    for (size_t i = 0; i < value.removed.size(); ++i) {
        const auto object = value.removed[i];
        ERRARE("[server/membership-delta] removed row={} object={}", i, object.to_ull());
        require_with_context(standalone_view_scope(object) && (!i || previous < object.to_ull()),
            "Membership removals must be valid sorted unique handles");
        previous = object.to_ull();
    }
    validate_rows(value.inserted);
    if (!value.tiles.empty()) { validate_tile_delta_rows(value.tiles); }
    for (const auto& row : value.inserted.objects) {
        require_with_context(!std::ranges::binary_search(value.removed, row.object.to_ull(), {}, &ObjectHandle::to_ull),
            "Membership insertion overlaps a removal");
    }
}

void write(Writer& w, const AreaMembershipDelta& value)
{
    validate(value);
    const bool overlays = !value.inserted.toolset.objects.empty();
    const bool liquids = has_liquids(value.tiles);
    header(w, 18, (overlays ? 1 : 0) | (liquids ? 2 : 0), value.context);
    w.u64(value.baseline);
    w.u64(value.area.to_ull());
    w.rows(value.removed);
    for (auto object : value.removed) {
        w.u64(object.to_ull());
    }
    write_object_rows(w, value.inserted, overlays);
    w.rows(value.tiles);
    for (const auto& row : value.tiles) {
        w.u32(row.index);
        tile(w, row.tile, liquids);
    }
}

void read(Reader& r, AreaMembershipDelta& value)
{
    const auto flags = header(r, 18, value.context);
    const bool liquids = (flags & 2) != 0;
    value.baseline = r.u64();
    value.area = ObjectHandle::from_ull(r.u64());
    r.rows(value.removed, area_membership_delta_rows_limit, 8,
        [&](auto& object) { object = ObjectHandle::from_ull(r.u64()); });
    read_object_rows(r, value.inserted, flags & 1, area_membership_delta_rows_limit - value.removed.size());
    r.rows(value.tiles, area_tile_delta_rows_limit, liquids ? 27 : 23, [&](auto& row) { row.index = r.u32(); tile(r, row.tile, liquids); });
    validate(value);
}

} // namespace view_wire

} // namespace nw::server
