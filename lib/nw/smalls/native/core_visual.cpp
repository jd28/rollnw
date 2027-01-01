#include "../Array.hpp"
#include "../runtime.hpp"

#include "../../gameplay/visual_effects.hpp"
#include "../../kernel/Kernel.hpp"
#include "../../objects/ObjectComponentSystem.hpp"
#include "../../objects/ObjectHandle.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../util/error_context.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace nw {
namespace {
thread_local std::vector<VisualCue>* visual_cues = nullptr;
}

void append_effect_visuals(std::vector<EffectVisual>& output, ObjectHandle actor, ObjectHandle model)
{
    if (output.size() >= effect_visual_limit || model.type != ObjectType::creature) { return; }
    const auto* obj = kernel::objects().get_object_base(actor);
    if (!obj) { return; }

    const auto first = output.size();
    for (const auto& effect : obj->effects()) {
        if (effect.visual < 0) { continue; }
        const EffectVisual row{model, effect.visual};
        if (std::find(output.begin() + first, output.end(), row) != output.end()) { continue; }
        output.push_back(row);
        if (output.size() == effect_visual_limit) { break; }
    }
}

std::vector<VisualCue>* bind_visual_cues(std::vector<VisualCue>* outputs) noexcept
{
    return std::exchange(visual_cues, outputs);
}
} // namespace nw

namespace nw::smalls {

namespace {

enum class VisualRows { states,
    models,
    lights };

// Components are borrowed only during this synchronous owner-thread call.
// The VM owns the returned arrays and records; no component pointers escape.
template <VisualRows Kind>
Value read_visual_rows(IArray* objects)
{
    auto& rt = kernel::runtime();
    constexpr auto name = Kind == VisualRows::states ? "core.visual.VisualStateRow"
        : Kind == VisualRows::models                 ? "core.visual.VisualModelState"
                                                     : "core.visual.VisualLightRow";
    ERRARE("[core/visual] reading {} owners {}", name, objects ? objects->size() : 0);
    try {
        require_with_context(objects && rt.is_object_like_type(objects->element_type()) && objects->size() <= 4096,
            "Visual reads require at most 4096 object handles");
        const auto type = rt.type_id(name, false);
        const auto array_type = rt.type_id(fmt::format("array!({})", name), false);
        const auto* def = rt.get_struct_def(type);
        constexpr auto names = [] {
            if constexpr (Kind == VisualRows::states) {
                return std::array{"available", "appearance", "body_variant", "hold_animation", "palette_mask", "colors"};
            } else if constexpr (Kind == VisualRows::models) {
                return std::array{"model", "plt_texture", "attach_to", "attach_from", "kind", "slot", "part", "source_part", "model_part", "flags", "palette_mask", "colors"};
            } else {
                return std::array{"color", "offset_x", "offset_y", "offset_z"};
            }
        }();
        require_with_context(def && array_type != invalid_type_id && def->field_count == names.size(),
            "Visual read row layout is unavailable");
        for (size_t i = 0; i < names.size(); ++i) {
            require_with_context(def->fields[i].name.view() == names[i], "Visual read row fields differ from their declaration");
        }
        if constexpr (Kind != VisualRows::lights) {
            const auto* colors = rt.get_type(def->fields[names.size() - 1].type_id);
            require_with_context(colors && colors->type_kind == TK_fixed_array
                    && colors->type_params[0].template as<TypeID>() == rt.int_type() && colors->type_params[1].template as<int32_t>() == 10,
                "Visual palette requires ten inline integer entries");
        }
        std::vector<const ObjectVisualState*> sources;
        sources.reserve(objects->size());
        size_t rows = 0;
        for (size_t i = 0; i < objects->size(); ++i) {
            Value owner;
            require_with_context(objects->get_value(i, owner, rt), "Visual input handle is unavailable");
            ERRARE("[core/visual] input {} owner {}", i, owner.data.oval.to_ull());
            require_with_context(kernel::objects().valid(owner.data.oval), "Visual input handle is stale or invalid");
            const auto* visual = kernel::objects().components().find_visual(owner.data.oval);
            require_with_context(!visual || visual->owner == owner.data.oval, "Visual component belongs to another owner");
            size_t count = 1;
            if constexpr (Kind == VisualRows::models) { count = visual ? visual->models.size() : 0; }
            if constexpr (Kind == VisualRows::lights) { count = visual ? visual->lights.size() : 0; }
            ERRARE("[core/visual] rows {} used {} limit 16384", count, rows);
            require_with_context(count <= 16384 - rows, "Visual read row limit exceeded");
            rows += count;
            sources.push_back(visual);
        }
        const auto pointer = rt.create_array_typed(array_type, sources.size());
        require_with_context(pointer.value != 0, "Visual result allocation failed");
        const auto result = Value::make_heap(pointer, rt.heap_.get_header(pointer)->type_id);
        Runtime::ScopedRoots roots{rt, 1};
        roots.add(result);
        auto* output = rt.get_array_typed(pointer);
        require_with_context(output, "Visual result array is unavailable");
        for (size_t i = 0; i < sources.size(); ++i) {
            const auto* visual = sources[i];
            size_t count = 1;
            if constexpr (Kind == VisualRows::models) { count = visual ? visual->models.size() : 0; }
            if constexpr (Kind == VisualRows::lights) { count = visual ? visual->lights.size() : 0; }
            ERRARE("[core/visual] output {} rows {}", i, count);
            const auto page = rt.create_array_typed(type, count);
            require_with_context(page.value != 0, "Visual row array allocation failed");
            Runtime::ScopedRoots page_roots{rt, 1};
            const auto page_value = Value::make_heap(page, array_type);
            page_roots.add(page_value);
            auto* values = rt.get_array_typed(page);
            require_with_context(values, "Visual row array is unavailable");
            for (size_t row = 0; row < count; ++row) {
                ERRARE("[core/visual] copying row {}", row);
                const auto record = Value::make_heap(rt.alloc_struct(type), type);
                Runtime::ScopedRoots record_roots{rt, 1};
                record_roots.add(record);
                require_with_context(record.data.hptr.value != 0, "Visual record allocation failed");
                const auto write = [&](uint32_t field, auto value) {
                    ERRARE("[core/visual] field {}", names[field]);
                    require_with_context(rt.write_struct_field_by_index(record.data.hptr, def, field, detail::make_value(&rt, value)),
                        "Visual record field write failed");
                };
                const auto colors = [&](const PltColors& palette) {
                    const auto offset = def->fields[names.size() - 1].offset;
                    for (uint32_t c = 0; c < 10; ++c) {
                        require_with_context(rt.write_value_field_at_offset(record, offset + c * uint32_t(sizeof(int32_t)),
                                                 rt.int_type(), Value::make_int(palette.data[c])),
                            "Visual palette entry write failed");
                    }
                };
                if constexpr (Kind == VisualRows::states) {
                    require_with_context(!visual || visual->base_plt_color_mask <= INT32_MAX, "Visual base palette mask exceeds integer range");
                    write(0, visual != nullptr);
                    write(1, visual ? visual->appearance : -1);
                    write(2, visual ? visual->body_variant : 0);
                    write(3, visual ? visual->hold_animation : Resref{});
                    write(4, visual ? int32_t(visual->base_plt_color_mask) : 0);
                    colors(visual ? visual->base_plt_colors : PltColors{});
                } else if constexpr (Kind == VisualRows::models) {
                    const auto& model = visual->models[row];
                    require_with_context(model.flags <= INT32_MAX && model.plt_color_mask <= INT32_MAX,
                        "Visual model flags or palette mask exceed integer range");
                    write(0, model.model);
                    write(1, model.plt_texture);
                    write(2, model.attach_to);
                    write(3, model.attach_from);
                    write(4, model.kind);
                    write(5, model.slot);
                    write(6, model.part);
                    write(7, model.source_part);
                    write(8, model.model_part);
                    write(9, int32_t(model.flags));
                    write(10, int32_t(model.plt_color_mask));
                    colors(model.plt_colors);
                } else {
                    const auto& light = visual->lights[row];
                    write(0, light.light_color);
                    write(1, light.light_offset.x);
                    write(2, light.light_offset.y);
                    write(3, light.light_offset.z);
                }
                values->append_value(record, rt);
                require_with_context(values->size() == row + 1, "Visual row append failed");
            }
            output->append_value(page_value, rt);
            require_with_context(output->size() == i + 1, "Visual result append failed");
        }
        return result;
    } catch (const std::exception& ex) {
        rt.fail(error_with_context(ex.what()));
        return {};
    }
}

bool valid_object(nw::ObjectHandle obj) noexcept
{
    return nw::kernel::objects().valid(obj);
}

bool play_visual_at(ObjectHandle source, ObjectHandle area, float x, float y, float z, int32_t visual, int32_t flight_ticks)
{
    if (!visual_cues || visual_cues->size() >= 4096 || visual < 0 || flight_ticks < 0 || flight_ticks > UINT16_MAX
        || area.type != ObjectType::area || !valid_object(area)
        || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) { return false; }
    const glm::vec3 point{x, y, z};
    auto origin = point;
    if (flight_ticks) {
        const auto* from = kernel::objects().components().find_spatial(source);
        if (!from || source.type != ObjectType::creature || from->area != area.id) { return false; }
        origin = from->position;
    } else {
        source = area;
    }
    visual_cues->push_back({source, area, origin, point, visual, static_cast<uint16_t>(flight_ticks)});
    return true;
}

bool play_visual(ObjectHandle source, ObjectHandle target, int32_t visual, int32_t flight_ticks)
{
    if (!visual_cues || visual_cues->size() >= 4096 || visual < 0 || flight_ticks < 0 || flight_ticks > UINT16_MAX
        || target.type != ObjectType::creature || !valid_object(target)) { return false; }
    if (!flight_ticks) { source = target; }
    if (source.type != ObjectType::creature || !valid_object(source)) { return false; }
    auto& components = kernel::objects().components();
    const auto* from = components.find_spatial(source);
    const auto* to = components.find_spatial(target);
    const auto finite = [](glm::vec3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
    if (!from || !to || from->area == object_invalid || from->area != to->area
        || !finite(from->position) || !finite(to->position)) { return false; }
    visual_cues->push_back({source, target, from->position, to->position, visual, static_cast<uint16_t>(flight_ticks)});
    return true;
}

bool set_plt_color(nw::PltColors& colors, nw::PltLayer layer, int32_t value) noexcept
{
    if (value < 0 || value > 255) {
        return false;
    }
    colors.data[layer] = static_cast<uint8_t>(value);
    return true;
}

bool set_plt_colors(nw::PltColors& colors,
    int32_t skin,
    int32_t hair,
    int32_t metal1,
    int32_t metal2,
    int32_t cloth1,
    int32_t cloth2,
    int32_t leather1,
    int32_t leather2,
    int32_t tattoo1,
    int32_t tattoo2) noexcept
{
    return set_plt_color(colors, nw::plt_layer_skin, skin)
        && set_plt_color(colors, nw::plt_layer_hair, hair)
        && set_plt_color(colors, nw::plt_layer_metal1, metal1)
        && set_plt_color(colors, nw::plt_layer_metal2, metal2)
        && set_plt_color(colors, nw::plt_layer_cloth1, cloth1)
        && set_plt_color(colors, nw::plt_layer_cloth2, cloth2)
        && set_plt_color(colors, nw::plt_layer_leather1, leather1)
        && set_plt_color(colors, nw::plt_layer_leather2, leather2)
        && set_plt_color(colors, nw::plt_layer_tattoo1, tattoo1)
        && set_plt_color(colors, nw::plt_layer_tattoo2, tattoo2);
}

} // namespace

void register_core_visual(Runtime& rt)
{
    if (rt.get_native_module("core.visual")) {
        return;
    }

    rt.module("core.visual")
        .function("play_visual", &play_visual)
        .function("play_visual_at", &play_visual_at)
        .function("get_visual_states", &read_visual_rows<VisualRows::states>)
        .function("get_visual_models", &read_visual_rows<VisualRows::models>)
        .function("get_visual_lights", &read_visual_rows<VisualRows::lights>)
        .function("clear_visual", +[](nw::ObjectHandle obj, int32_t appearance) -> bool {
            if (!valid_object(obj)) { return false; }
            return nw::kernel::objects().components().clear_visual(obj, appearance); })
        .function("clear_visual_slot", +[](nw::ObjectHandle obj, int32_t slot) -> bool {
            if (!valid_object(obj)) { return false; }
            return nw::kernel::objects().components().clear_visual_slot(obj, slot); })
        .function("set_visual_hold_animation", +[](nw::ObjectHandle obj, nw::Resref animation) -> bool {
            if (!valid_object(obj) || animation.empty()) { return false; }
            return nw::kernel::objects().components().set_visual_hold_animation(obj, animation); })
        .function("set_visual_body_variant", +[](nw::ObjectHandle obj, int32_t body_variant) -> bool {
            if (!valid_object(obj) || body_variant < 0) { return false; }
            return nw::kernel::objects().components().set_visual_body_variant(obj, body_variant); })
        .function("add_visual_model", +[](nw::ObjectHandle obj, nw::Resref model, nw::Resref attach_to, nw::Resref attach_from, int32_t kind, int32_t slot, int32_t part, int32_t flags) -> bool {
            if (!valid_object(obj) || flags < 0) { return false; }
            return nw::kernel::objects().components().add_visual_model(obj, nw::ObjectVisualModel{
                                                                                .model = model,
                                                                                .attach_to = attach_to,
                                                                                .attach_from = attach_from,
                                                                                .kind = kind,
                                                                                .slot = slot,
                                                                                .part = part,
                                                                                .flags = static_cast<uint32_t>(flags),
                                                                            }); })
        .function("add_visual_model_row", +[](nw::ObjectHandle obj, nw::Resref model, nw::Resref plt_texture, nw::Resref attach_to, nw::Resref attach_from, int32_t kind, int32_t slot, int32_t part, int32_t source_part, int32_t model_part, int32_t flags) -> bool {
            if (!valid_object(obj) || slot < -1 || source_part < 0 || model_part < 0 || flags < 0) { return false; }
            return nw::kernel::objects().components().add_visual_model_row(obj, nw::ObjectVisualModel{
                                                                                   .model = model,
                                                                                   .plt_texture = plt_texture,
                                                                                   .attach_to = attach_to,
                                                                                   .attach_from = attach_from,
                                                                                   .kind = kind,
                                                                                   .slot = slot,
                                                                                   .part = part,
                                                                                   .source_part = source_part,
                                                                                   .model_part = model_part,
                                                                                   .flags = static_cast<uint32_t>(flags),
                                                                               }); })
        .function("add_visual_part", +[](nw::ObjectHandle obj, nw::Resref attach_to, nw::Resref attach_from, int32_t kind, int32_t slot, int32_t part, int32_t source_part, int32_t model_part, int32_t flags) -> bool {
            if (!valid_object(obj) || flags < 0) { return false; }
            return nw::kernel::objects().components().add_visual_part(obj, nw::ObjectVisualModel{
                                                                               .attach_to = attach_to,
                                                                               .attach_from = attach_from,
                                                                               .kind = kind,
                                                                               .slot = slot,
                                                                               .part = part,
                                                                               .source_part = source_part,
                                                                               .model_part = model_part,
                                                                               .flags = static_cast<uint32_t>(flags),
                                                                           }); })
        .function("set_visual_plt_colors", +[](nw::ObjectHandle obj, int32_t slot, int32_t kind, int32_t part, int32_t mask, int32_t skin, int32_t hair, int32_t metal1, int32_t metal2, int32_t cloth1, int32_t cloth2, int32_t leather1, int32_t leather2, int32_t tattoo1, int32_t tattoo2) -> bool {
            if (!valid_object(obj) || slot < -1 || mask < 0) { return false; }
            nw::PltColors colors{};
            if (!set_plt_colors(colors, skin, hair, metal1, metal2, cloth1, cloth2, leather1, leather2, tattoo1, tattoo2)) {
                return false;
            }
            return nw::kernel::objects().components().set_visual_plt_colors(
                obj, slot, kind, part, static_cast<uint32_t>(mask), colors); })
        .function("set_visual_base_plt_colors", +[](nw::ObjectHandle obj, int32_t mask, int32_t skin, int32_t hair, int32_t metal1, int32_t metal2, int32_t cloth1, int32_t cloth2, int32_t leather1, int32_t leather2, int32_t tattoo1, int32_t tattoo2) -> bool {
            if (!valid_object(obj) || mask < 0) { return false; }
            nw::PltColors colors{};
            if (!set_plt_colors(colors, skin, hair, metal1, metal2, cloth1, cloth2, leather1, leather2, tattoo1, tattoo2)) {
                return false;
            }
            return nw::kernel::objects().components().set_visual_base_plt_colors(
                obj, static_cast<uint32_t>(mask), colors); })
        .function("add_visual_light", +[](nw::ObjectHandle obj, int32_t color, float offset_x, float offset_y, float offset_z) -> bool {
            if (!valid_object(obj)) { return false; }
            return nw::kernel::objects().components().add_visual_light(obj, color, glm::vec3{offset_x, offset_y, offset_z}); })
        .function("clear_item_icons", +[](nw::ObjectHandle obj) -> bool {
            if (!valid_object(obj) || obj.type != nw::ObjectType::item) { return false; }
            return nw::kernel::objects().components().clear_item_icons(obj); })
        .function("add_item_icon_layer", +[](nw::ObjectHandle obj, int32_t variant, nw::Resref resource, nw::Resref fallback, int32_t part, int32_t flags, int32_t metal1, int32_t metal2, int32_t cloth1, int32_t cloth2, int32_t leather1, int32_t leather2) -> bool {
            if (!valid_object(obj) || obj.type != nw::ObjectType::item
                || variant < 0 || variant >= nw::ObjectItemIconState::variant_count
                || flags < 0 || flags > std::numeric_limits<uint8_t>::max()) {
                return false;
            }
            nw::PltColors colors{};
            if (!set_plt_color(colors, nw::plt_layer_metal1, metal1)
                || !set_plt_color(colors, nw::plt_layer_metal2, metal2)
                || !set_plt_color(colors, nw::plt_layer_cloth1, cloth1)
                || !set_plt_color(colors, nw::plt_layer_cloth2, cloth2)
                || !set_plt_color(colors, nw::plt_layer_leather1, leather1)
                || !set_plt_color(colors, nw::plt_layer_leather2, leather2)) {
                return false;
            }
            return nw::kernel::objects().components().add_item_icon_layer(
                obj, static_cast<uint8_t>(variant), nw::ObjectItemIconLayer{
                    .resource = resource,
                    .fallback = fallback,
                    .plt_colors = colors,
                    .part = part,
                    .flags = static_cast<uint8_t>(flags),
                }); })
        .finalize();
}

} // namespace nw::smalls
