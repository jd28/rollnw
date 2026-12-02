#include "../stdlib.hpp"

#include "../../objects/AreaSpatialIndex.hpp"
#include "../../objects/ObjectManager.hpp"

#include <vector>

namespace nw::smalls {

namespace {

Value query_area_handles(Runtime& rt, nw::ObjectHandle area_handle,
    float x, float y, float z, float radius, uint32_t type_mask, TypeID elem_type)
{
    if (elem_type == invalid_type_id) {
        return {};
    }

    auto& objects = nw::kernel::objects();
    const auto* base = objects.get_object_base(area_handle);
    const auto* area = base ? base->as_area() : nullptr;

    std::vector<nw::ObjectHandle> matched;
    if (area) {
        const nw::SpatialRadiusQuery query{
            .area = area->handle().id,
            .center = {x, y, z},
            .radius = radius,
            .type_mask = type_mask,
        };
        nw::query_spatial_radius(objects.components().spatial_index(), query, matched);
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
