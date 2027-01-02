#include "../propset_snapshot.hpp"
#include "../stdlib.hpp"
#include "core_text_values.hpp"

#include "../../kernel/Kernel.hpp"
#include "../../kernel/Strings.hpp"
#include "../../objects/ObjectAreaModuleEdits.hpp"
#include "../../objects/ObjectBase.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../rules/effects.hpp"

#include <array>
#include <cstring>

namespace nw::smalls {

namespace {

bool apply_linked_effects(ObjectHandle obj, IArray* members)
{
    auto* target = kernel::objects().get_object_base(obj);
    if (!target || !members || members->size() == 0) { return false; }
    auto& rt = kernel::runtime();
    auto& effects = kernel::effects();
    Vector<Effect*> rows;
    rows.reserve(members->size());
    for (size_t i = 0; i < members->size(); ++i) {
        Value element;
        if (!members->get_value(i, element, rt)) { return false; }
        const auto handle = detail::value_cast<TypedHandle>(&rt, element);
        auto* effect = effects.get(handle);
        if (!effect || rt.handle_ownership(handle) != OwnershipMode::VM_OWNED) { return false; }
        rows.push_back(effect);
    }
    if (!effects.apply_linked_to(target, rows)) { return false; }
    if (rows.size() == 1) {
        rt.set_handle_ownership(rows.front()->handle().runtime_handle, OwnershipMode::ENGINE_OWNED);
    }
    return true;
}

Value find_propsets(IArray* objects, ScriptString schema)
{
    auto& runtime = nw::kernel::runtime();
    if (!objects || objects->element_type() != runtime.object_type() || objects->size() > 4096) {
        return {}; // Invalid native result rejects the script call.
    }
    const auto type = runtime.type_id(runtime.get_string_view(schema.ptr), false);
    const bool is_propset = runtime.is_propset_type(type);
    const auto pointer = runtime.create_array_typed(runtime.bool_type(), objects->size());
    auto* output = runtime.get_array_typed(pointer);
    if (!output) { return {}; }
    const auto result = Value::make_heap(pointer, runtime.type_id("array!(bool)", false));
    Runtime::ScopedRoots roots{runtime, 1};
    roots.add(result);
    for (size_t i = 0; i < objects->size(); ++i) {
        Value object;
        if (!objects->get_value(i, object, runtime)) { return {}; }
        const bool present = is_propset && nw::kernel::objects().valid(object.data.oval)
            && runtime.find_propset_ref(type, object.data.oval).storage == ValueStorage::propset;
        output->append_value(Value::make_bool(present), runtime);
    }
    return result;
}

Value describe_edit_fields(IArray* schemas, IArray* fields)
{
    auto& runtime = nw::kernel::runtime();
    if (!schemas || !fields || schemas->element_type() != runtime.string_type()
        || fields->element_type() != runtime.string_type() || schemas->size() != fields->size()
        || schemas->size() > 128) { return {}; }
    const auto type = runtime.type_id("core.object.FieldEdit", false);
    const auto array_type = runtime.type_id("array!(core.object.FieldEdit)", false);
    const auto* definition = runtime.get_struct_def(type);
    if (!definition || !definition->is_value_type || definition->field_count != 4 || array_type == invalid_type_id
        || definition->fields[0].name.view() != "editable" || definition->fields[0].type_id != runtime.bool_type()
        || definition->fields[1].name.view() != "minimum" || definition->fields[1].type_id != runtime.int_type()
        || definition->fields[2].name.view() != "maximum" || definition->fields[2].type_id != runtime.int_type()
        || definition->fields[3].name.view() != "whole_array" || definition->fields[3].type_id != runtime.bool_type()) { return {}; }
    const auto pointer = runtime.create_array_typed(type, schemas->size());
    auto* output = dynamic_cast<StructArray*>(runtime.get_array_typed(pointer));
    if (!output) { return {}; }
    const std::array<size_t, 4> sizes{sizeof(bool), sizeof(int32_t), sizeof(int32_t), sizeof(bool)};
    for (size_t i = 0; i < sizes.size(); ++i) {
        if (definition->fields[i].offset > output->elem_size
            || sizes[i] > output->elem_size - definition->fields[i].offset) { return {}; }
    }
    output->resize(schemas->size());
    const auto result = Value::make_heap(pointer, array_type);
    Runtime::ScopedRoots roots{runtime, 1};
    roots.add(result);
    for (size_t i = 0; i < schemas->size(); ++i) {
        Value schema, name;
        if (!schemas->get_value(i, schema, runtime) || !fields->get_value(i, name, runtime)) { return {}; }
        const auto schema_name = runtime.get_string_view(schema.data.hptr);
        const auto field_name = runtime.get_string_view(name.data.hptr);
        if (schema_name.size() > 256 || field_name.size() > 256) { return {}; }
        bool editable = false;
        bool whole_array = false;
        int32_t minimum = 0;
        int32_t maximum = 0;
        if (schema_name == area_fields_schema_name) {
            ObjectAreaField field{};
            if (find_object_area_field(field_name, field)) {
                const auto* spec = object_native_field_spec(ObjectNativeFieldKind::area, static_cast<uint32_t>(field));
                editable = true;
                minimum = spec->min_value;
                maximum = spec->max_value;
            }
        } else if (schema_name == module_fields_schema_name) {
            ObjectModuleField field{};
            if (find_object_module_field(field_name, field)) {
                const auto* spec = object_native_field_spec(ObjectNativeFieldKind::module, static_cast<uint32_t>(field));
                editable = true;
                minimum = spec->min_value;
                maximum = spec->max_value;
            }
        } else {
            const auto* source = runtime.get_struct_def(runtime.type_id(schema_name, false));
            const FieldDef* member = nullptr;
            if (source && source->is_propset) {
                const auto index = source->field_index(field_name);
                if (index < source->field_count) { member = &source->fields[index]; }
            }
            editable = member && member->is_editable;
            whole_array = member && member->is_object_component_array;
            minimum = editable ? member->edit_min : 0;
            maximum = editable ? member->edit_max : 0;
        }
        auto* destination = output->buffer.data() + i * output->elem_size;
        std::memcpy(destination + definition->fields[0].offset, &editable, sizeof(editable));
        std::memcpy(destination + definition->fields[1].offset, &minimum, sizeof(minimum));
        std::memcpy(destination + definition->fields[2].offset, &maximum, sizeof(maximum));
        std::memcpy(destination + definition->fields[3].offset, &whole_array, sizeof(whole_array));
    }
    return result;
}

nw::Resref get_resref(nw::ObjectHandle obj)
{
    const auto* base = nw::kernel::objects().get_object_base(obj);
    return base ? base->resref : nw::Resref{};
}

ScriptString get_name(nw::ObjectHandle obj)
{
    auto& rt = nw::kernel::runtime();
    const auto* base = nw::kernel::objects().get_object_base(obj);
    return ScriptString{rt.alloc_string(
        base ? nw::kernel::strings().get(base->name) : nw::String{})};
}

template <bool Authored>
Value get_names(IArray* objects, IArray* languages)
{
    auto& rt = nw::kernel::runtime();
    if (!objects || !languages || objects->element_type() != rt.object_type()
        || languages->element_type() != rt.int_type() || objects->size() != languages->size()
        || objects->size() > 4096) { return {}; }
    const auto pointer = rt.create_array_typed(rt.string_type(), objects->size());
    auto* output = rt.get_array_typed(pointer);
    if (!output) { return {}; }
    const auto result = Value::make_heap(pointer, rt.type_id("array!(string)", false));
    Runtime::ScopedRoots roots{rt, 1};
    roots.add(result);
    for (size_t i = 0; i < objects->size(); ++i) {
        Value owner, locale;
        if (!objects->get_value(i, owner, rt) || !languages->get_value(i, locale, rt)) { return {}; }
        const auto language = static_cast<LanguageID>(locale.data.ival);
        const auto* base = nw::kernel::objects().get_object_base(owner.data.oval);
        if (!base || Language::to_string(language).empty()) { return {}; }
        const auto& text = base->as_area() ? base->as_area()->name
            : base->as_module()            ? base->as_module()->name
                                           : base->name;
        const auto name = [&] {
            if constexpr (Authored) {
                return nw::kernel::strings().get_authored(text, language);
            } else {
                return text.contains(language) ? text.get(language) : nw::kernel::strings().get(text.strref());
            }
        }();
        output->append_value(Value::make_heap(rt.alloc_string(name), rt.string_type()), rt);
    }
    return result;
}

ScriptString get_authored_name(nw::ObjectHandle obj, int32_t language)
{
    auto& rt = nw::kernel::runtime();
    const auto* base = nw::kernel::objects().get_object_base(obj);
    const auto* text = !base ? nullptr : base->as_area() ? &base->as_area()->name
        : base->as_module()                              ? &base->as_module()->name
                                                         : &base->name;
    return ScriptString{rt.alloc_string(text ? nw::kernel::strings().get_authored(*text, static_cast<LanguageID>(language)) : nw::String{})};
}

ScriptString get_tag(nw::ObjectHandle obj)
{
    auto& rt = nw::kernel::runtime();
    const auto* base = nw::kernel::objects().get_object_base(obj);
    return ScriptString{rt.alloc_string(base ? base->tag.view() : nw::StringView{})};
}

ScriptString get_comment(nw::ObjectHandle obj)
{
    auto& rt = nw::kernel::runtime();
    const auto* base = nw::kernel::objects().get_object_base(obj);
    return ScriptString{rt.alloc_string(base ? nw::StringView{base->comment} : nw::StringView{})};
}

} // namespace

void register_core_object(Runtime& rt)
{
    if (rt.get_native_module("core.object")) {
        return;
    }

    rt.module("core.object")
        .function("make_invalid", +[]() -> nw::ObjectHandle { return nw::ObjectHandle{}; })
        .function("is_valid", +[](nw::ObjectHandle obj) -> bool { return nw::kernel::objects().get_object_base(obj) != nullptr; })
        .function("find_propsets", &find_propsets)
        .function("describe_edit_fields", &describe_edit_fields)
        .function("get_resref", &get_resref)
        .function("get_name", &get_name)
        .function("get_names", &get_names<false>)
        .function("get_authored_names", &get_names<true>)
        .function("read_authored_names", &read_authored_names)
        .function("text_read_selectors", &text_read_selectors)
        .function("read_authored_fields", &read_authored_fields)
        .function("get_authored_name", &get_authored_name)
        .function("get_tag", &get_tag)
        .function("get_comment", &get_comment)
        .function("apply_linked_effects", &apply_linked_effects)
        .function("apply_effect", +[](nw::ObjectHandle obj, nw::TypedHandle eff) -> bool {
            auto* target = nw::kernel::objects().get_object_base(obj);
            auto* effect = nw::kernel::effects().get(eff);
            if (!target || !effect) {
                return false;
            }

            bool applied = nw::kernel::effects().apply_to(target, effect);
            if (applied) {
                nw::kernel::runtime().set_handle_ownership(eff, OwnershipMode::ENGINE_OWNED);
            }
            return applied; })
        .function("has_effect_applied", +[](nw::ObjectHandle obj, nw::TypedHandle eff) -> bool {
            auto* target = nw::kernel::objects().get_object_base(obj);
            auto* effect = nw::kernel::effects().get(eff);
            if (!target || !effect) {
                return false;
            }

            for (const auto& applied : target->effects()) {
                if (applied.type == effect->handle().type && applied.subtype == effect->handle().subtype) {
                    return true;
                }
            }
            return false; })
        .function("remove_effect", +[](nw::ObjectHandle obj, nw::TypedHandle eff) -> bool {
            auto* target = nw::kernel::objects().get_object_base(obj);
            auto* effect = nw::kernel::effects().get(eff);
            if (!target || !effect) {
                return false;
            }

            if (effect->link_root.is_valid()) {
                return nw::kernel::effects().remove_from(target, Vector<Effect*>{effect}, true) != 0;
            }
            bool removed = nw::kernel::effects().remove_from(target, effect);
            if (removed) {
                nw::kernel::runtime().set_handle_ownership(eff, OwnershipMode::VM_OWNED);
            }
            return removed; })
        .function("is_creature", +[](nw::ObjectHandle obj) -> bool {
            auto* base = nw::kernel::objects().get_object_base(obj);
            return base && base->as_creature(); })
        .function("get_area", +[](nw::ObjectHandle obj) -> nw::ObjectHandle {
            auto& objects = nw::kernel::objects();
            const auto* row = objects.components().find_spatial(obj);
            if (!row || row->area == nw::object_invalid) {
                return nw::ObjectHandle{};
            }
            return objects.find_handle(row->area, nw::ObjectType::area); })
        .function("get_position", +[](nw::ObjectHandle obj) -> glm::vec3 {
            const auto* row = nw::kernel::objects().components().find_spatial(obj);
            return row ? row->position : glm::vec3{0.0f}; })
        .function("set_position", +[](nw::ObjectHandle obj, glm::vec3 position) -> bool { return nw::kernel::objects().components().set_position(obj, position); })
        .function("get_orientation", +[](nw::ObjectHandle obj) -> glm::vec3 {
            const auto* row = nw::kernel::objects().components().find_spatial(obj);
            return row ? row->orientation : glm::vec3{0.0f}; })
        .function("set_orientation", +[](nw::ObjectHandle obj, glm::vec3 orientation) -> bool { return nw::kernel::objects().components().set_orientation(obj, orientation); })
        .function("get_scale", +[](nw::ObjectHandle obj) -> glm::vec3 {
            const auto* row = nw::kernel::objects().components().find_spatial(obj);
            return row ? row->scale : glm::vec3{1.0f}; })
        .function("set_scale", +[](nw::ObjectHandle obj, glm::vec3 scale) -> bool { return nw::kernel::objects().components().set_scale(obj, scale); })
        .function("get_velocity", +[](nw::ObjectHandle obj) -> glm::vec3 {
            const auto* row = nw::kernel::objects().components().find_spatial(obj);
            return row ? row->velocity : glm::vec3{0.0f}; })
        .function("set_velocity", +[](nw::ObjectHandle obj, glm::vec3 velocity) -> bool { return nw::kernel::objects().components().set_velocity(obj, velocity); })
        .function("get_angular_velocity", +[](nw::ObjectHandle obj) -> glm::vec3 {
            const auto* row = nw::kernel::objects().components().find_spatial(obj);
            return row ? row->angular_velocity : glm::vec3{0.0f}; })
        .function("set_angular_velocity", +[](nw::ObjectHandle obj, glm::vec3 velocity) -> bool { return nw::kernel::objects().components().set_angular_velocity(obj, velocity); })
        .function("get_script_param", +[](ScriptString key) -> ScriptString {
            auto& runtime = nw::kernel::runtime();
            const StringView val = runtime.get_script_param(runtime.get_string_view(key.ptr));
            return ScriptString{runtime.alloc_string(val)}; })
        .finalize();
}

} // namespace nw::smalls
