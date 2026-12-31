#include "../stdlib.hpp"

#include "../../gameplay/ground_target.hpp"
#include "../../objects/AreaSpatialIndex.hpp"
#include "../../objects/ObjectManager.hpp"

#include <vector>

namespace nw::smalls {

namespace {

Value query_area_handles(Runtime& rt, nw::ObjectHandle area_handle,
    float x, float y, float z, float radius, uint32_t type_mask, TypeID elem_type, bool ground = false)
{
    if (elem_type == invalid_type_id) {
        return {};
    }

    auto& objects = nw::kernel::objects();
    const auto* base = objects.get_object_base(area_handle);
    const auto* area = base ? base->as_area() : nullptr;

    std::vector<nw::ObjectHandle> matched;
    if (area && (!ground || (radius > 0.f && radius <= 100.f))) {
        const nw::SpatialRadiusQuery query{
            .area = area->handle().id,
            .center = {x, y, z},
            .radius = radius,
            .type_mask = type_mask,
        };
        nw::query_spatial_radius(objects.components().spatial_index(), query, matched);
    }

    if (ground && !matched.empty()) {
        gameplay::GroundPatch patch;
        if (!gameplay::prepare_ground_patch(gameplay::ScopedGroundQuery::mesh(area_handle), {x, y, z}, radius, patch)) {
            matched.clear();
        } else {
            std::vector<gameplay::GroundRay> rays;
            rays.reserve(matched.size());
            for (auto target : matched) {
                const auto* spatial = objects.components().find_spatial(target);
                rays.push_back({spatial ? spatial->position : glm::vec3{INFINITY}});
            }
            gameplay::trace_ground_rays(patch, rays);
            size_t write = 0;
            for (size_t i = 0; i < rays.size(); ++i) {
                if (rays[i].reached) { matched[write++] = matched[i]; }
            }
            matched.resize(write);
        }
    }
    const HeapPtr array_ptr = rt.create_array_typed(elem_type, matched.size());
    auto* arr = rt.get_array_typed(array_ptr);
    if (!arr) {
        return {};
    }

    for (const auto handle : matched) {
        if (!objects.valid(handle)) {
            continue;
        }
        Value elem = Value::make_object(handle);
        elem.type_id = elem_type;
        arr->append_value(elem, rt);
    }

    return Value::make_heap(array_ptr, rt.heap_.get_header(array_ptr)->type_id);
}

} // namespace

void register_core_area(Runtime& rt)
{
    if (rt.get_native_module("core.area")) { return; }

    rt.module("core.area")
        .function("get_width", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->width : 0; })
        .function("get_height", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->height : 0; })
        .function("get_tile_count", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? static_cast<int32_t>(area->tiles.size()) : 0; })
        .function("get_day_night_cycle", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.day_night_cycle : 0; })
        .function("get_is_night", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.is_night : 0; })
        .function("get_sun_shadows", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.sun_shadows : 0; })
        .function("get_moon_shadows", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.moon_shadows : 0; })
        .function("get_chance_rain", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.chance_rain : 0; })
        .function("get_chance_snow", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.chance_snow : 0; })
        .function("get_chance_lightning", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.chance_lightning : 0; })
        .function("get_wind_power", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.wind_power : 0; })
        .function("get_fog_sun_amount", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.fog_sun_amount : 0; })
        .function("get_fog_moon_amount", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.fog_moon_amount : 0; })
        .function("get_fog_clip_distance", +[](nw::ObjectHandle obj) -> float {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.fog_clip_distance : 0.0f; })
        .function("get_lighting_scheme", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->weather.lighting_scheme : 0; })
        .function("get_color_sun_ambient", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? static_cast<int32_t>(area->weather.color_sun_ambient & 0xFFFFFFu) : 0; })
        .function("get_color_sun_diffuse", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? static_cast<int32_t>(area->weather.color_sun_diffuse & 0xFFFFFFu) : 0; })
        .function("get_color_sun_fog", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? static_cast<int32_t>(area->weather.color_sun_fog & 0xFFFFFFu) : 0; })
        .function("get_color_moon_ambient", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? static_cast<int32_t>(area->weather.color_moon_ambient & 0xFFFFFFu) : 0; })
        .function("get_color_moon_diffuse", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? static_cast<int32_t>(area->weather.color_moon_diffuse & 0xFFFFFFu) : 0; })
        .function("get_color_moon_fog", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? static_cast<int32_t>(area->weather.color_moon_fog & 0xFFFFFFu) : 0; })
        .function("get_no_rest", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->no_rest : 0; })
        .function("get_pvp", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->pvp : 0; })
        .function("get_shadow_opacity", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->shadow_opacity : 0; })
        .function("get_skybox", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->skybox : 0; })
        .function("get_loadscreen", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->loadscreen : 0; })
        .function("get_listen_check_mod", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->listen_check_mod : 0; })
        .function("get_spot_check_mod", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->spot_check_mod : 0; })
        .function("get_flag_interior", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return (area && (area->flags & nw::AreaFlags::interior) != nw::AreaFlags::none) ? 1 : 0; })
        .function("get_flag_underground", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return (area && (area->flags & nw::AreaFlags::underground) != nw::AreaFlags::none) ? 1 : 0; })
        .function("get_flag_natural", +[](nw::ObjectHandle obj) -> int32_t {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return (area && (area->flags & nw::AreaFlags::natural) != nw::AreaFlags::none) ? 1 : 0; })
        .function("get_on_enter", +[](nw::ObjectHandle obj) -> nw::Resref {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->scripts.on_enter : nw::Resref{}; })
        .function("get_on_exit", +[](nw::ObjectHandle obj) -> nw::Resref {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->scripts.on_exit : nw::Resref{}; })
        .function("get_on_heartbeat", +[](nw::ObjectHandle obj) -> nw::Resref {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->scripts.on_heartbeat : nw::Resref{}; })
        .function("get_on_user_defined", +[](nw::ObjectHandle obj) -> nw::Resref {
            auto* base = nw::kernel::objects().get_object_base(obj);
            auto* area = base ? base->as_area() : nullptr;
            return area ? area->scripts.on_user_defined : nw::Resref{}; })
        .function("max_creature_scale", +[](nw::ObjectHandle area_h) -> float {
            const auto* bucket = nw::kernel::objects().components().spatial_index().find_area(area_h.id);
            return bucket ? bucket->max_creature_scale : 1.0f; })
        .function("ground_visible", +[](ObjectHandle area, ObjectHandle caster, float x, float y, float z, float radius) -> bool {
            const auto* spatial = kernel::objects().components().find_spatial(caster);
            if (!spatial || spatial->area != area.id) { return false; }
            gameplay::GroundPatch patch;
            return gameplay::prepare_ground_aim(gameplay::ScopedGroundQuery::mesh(area), {x, y, z}, spatial->position, radius, patch); })
        .function("ground_creatures_within", +[](ObjectHandle area, float x, float y, float z, float radius) -> Value {
            auto& runtime = kernel::runtime();
            return query_area_handles(runtime, area, x, y, z, radius, spatial_type_mask_creatures,
                runtime.object_subtype_for_tag(ObjectType::creature), true); })
        .function("creatures_within", +[](nw::ObjectHandle area_h, float x, float y, float z, float radius) -> Value {
            auto& runtime = nw::kernel::runtime();
            return query_area_handles(runtime, area_h, x, y, z, radius,
                nw::spatial_type_mask_creatures,
                runtime.object_subtype_for_tag(nw::ObjectType::creature)); })
        .function("objects_within", +[](nw::ObjectHandle area_h, float x, float y, float z, float radius, int32_t type_mask) -> Value {
            auto& runtime = nw::kernel::runtime();
            return query_area_handles(runtime, area_h, x, y, z, radius,
                static_cast<uint32_t>(type_mask),
                runtime.object_type()); })
        .function("find_by_tag", +[](nw::ObjectHandle area_h, ScriptString tag, int32_t nth) -> nw::ObjectHandle {
            auto& runtime = nw::kernel::runtime();
            auto& objects = nw::kernel::objects();
            const auto* base = objects.get_object_base(area_h);
            const auto* area = base ? base->as_area() : nullptr;
            if (!area || nth < 0) { return nw::ObjectHandle{}; }
            auto* found = objects.get_by_tag_in_area(area->handle().id, runtime.get_string_view(tag.ptr), nth);
            return found ? found->handle() : nw::ObjectHandle{}; })
        .function("objects_by_tag", +[](nw::ObjectHandle area_h, ScriptString tag) -> Value {
            auto& runtime = nw::kernel::runtime();
            auto& objects = nw::kernel::objects();
            const auto* base = objects.get_object_base(area_h);
            const auto* area = base ? base->as_area() : nullptr;

            std::vector<nw::ObjectHandle> matched;
            if (area) {
                objects.find_by_tag_in_area(area->handle().id, runtime.get_string_view(tag.ptr), matched);
            }

            const TypeID elem_type = runtime.object_type();
            const HeapPtr array_ptr = runtime.create_array_typed(elem_type, matched.size());
            auto* arr = runtime.get_array_typed(array_ptr);
            if (!arr) { return {}; }
            for (const auto handle : matched) {
                Value elem = Value::make_object(handle);
                elem.type_id = elem_type;
                arr->append_value(elem, runtime);
            }
            return Value::make_heap(array_ptr, runtime.heap_.get_header(array_ptr)->type_id); })
        .finalize();
}

} // namespace nw::smalls
