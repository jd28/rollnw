#include "core_text_values.hpp"

#include "../Array.hpp"
#include "../record_snapshot.hpp"
#include "../runtime.hpp"

#include "../../kernel/Kernel.hpp"
#include "../../kernel/Strings.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../objects/ObjectText.hpp"
#include "../../util/error_context.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <tuple>

namespace nw::smalls {
namespace {
enum class Source { references,
    names,
    descriptions,
    selected };

struct TextValue {
    std::string reference, text, resolved;
    bool present = false;
};

void validate_text(std::string_view text)
{
    ERRARE("[core/text] bytes {} limit {}", text.size(), record_snapshot_text_limit);
    require_with_context(text.size() <= record_snapshot_text_limit && text.find('\0') == text.npos,
        "Authored or resolved text exceeds 16 KiB or contains NUL");
    try {
        (void)nlohmann::json(text).dump(); // Same strict UTF-8 check as record capture.
    } catch (const nlohmann::json::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}

const LocString* selected_text(Runtime& runtime, ObjectHandle owner, int32_t selector)
{
    ERRARE("[core/text] owner {} selector {}", owner.to_ull(), selector);
    const auto sources = runtime.profile_text_sources();
    require_with_context(selector > 0 && size_t(selector) <= sources.size(), "Unknown authored text selector");
    const auto& source = sources[selector - 1];
    const auto* object = kernel::objects().get_object_base(owner);
    require_with_context(object && (source.object_type == ObjectType::invalid || source.object_type == owner.type),
        "Authored text owner is stale or has the wrong type");
    switch (source.storage) {
    case ObjectTextStorage::object_name:
        return &object->name;
    case ObjectTextStorage::area_name:
        return &object->as_area()->name;
    case ObjectTextStorage::module_name:
        return &object->as_module()->name;
    case ObjectTextStorage::module_description:
        return &object->as_module()->description;
    case ObjectTextStorage::propset_text_ref: {
        const auto propset = runtime.find_propset_ref(source.propset_type, owner);
        const auto* definition = runtime.get_struct_def(source.propset_type);
        const auto text_type = runtime.type_id("core.types.TextRef", false);
        require_with_context(propset.storage == ValueStorage::propset && definition
                && source.field_index < definition->field_count
                && definition->fields[source.field_index].type_id == text_type,
            "Authored text propset field is absent or incompatible");
        const auto value = runtime.read_struct_value_field(propset, definition, source.field_index);
        const auto* reference = value.type_id == text_type ? static_cast<const TextRef*>(runtime.get_value_data_ptr(value)) : nullptr;
        require_with_context(reference, "Authored text field value is unavailable");
        const auto* authored = kernel::strings().authored_text(*reference);
        require_with_context(!reference->valid() || authored, "Authored text reference is stale");
        return authored;
    }
    default:
        throw std::runtime_error(error_with_context("Invalid compiled authored text storage"));
    }
}

template <Source Kind>
Value read_values(IArray* sources, IArray* languages, IArray* feminine, IArray* selectors = nullptr)
{
    auto& rt = kernel::runtime();
    ERRARE("[core/text] source {} count {}", int(Kind), sources ? sources->size() : 0);
    try {
        const auto source_type = rt.type_id("core.types.TextRef", false);
        require_with_context(sources && languages && feminine && sources->size() <= record_snapshot_batch_limit
                && sources->size() == languages->size() && sources->size() == feminine->size()
                && languages->element_type() == rt.int_type() && feminine->element_type() == rt.bool_type(),
            "Authored text reads require matching 0..16 source, language and feminine arrays");
        require_with_context(Kind == Source::references ? sources->element_type() == source_type
                                                        : rt.is_object_like_type(sources->element_type()),
            "Authored text source array has the wrong type");
        if constexpr (Kind == Source::selected) {
            require_with_context(selectors && selectors->element_type() == rt.int_type()
                    && selectors->size() == sources->size(),
                "Authored text selectors must match the owner batch");
        }
        const auto type = rt.type_id("core.types.AuthoredText", false);
        const auto* definition = rt.get_struct_def(type);
        constexpr std::array names{"reference", "text", "resolved", "present"};
        require_with_context(definition && definition->field_count == names.size(), "Authored text result layout is unavailable");
        for (size_t i = 0; i < names.size(); ++i) {
            require_with_context(definition->fields[i].name.view() == names[i]
                    && definition->fields[i].type_id == (i == 3 ? rt.bool_type() : rt.string_type()),
                "Authored text result fields differ from their declaration");
        }

        // Cold native borrows end in this loop; staging owns the selected strings.
        // No source component, text entry or runtime override is created/changed.
        std::vector<TextValue> staging;
        staging.reserve(sources->size());
        for (size_t i = 0; i < sources->size(); ++i) {
            Value source, locale, gender;
            require_with_context(sources->get_value(i, source, rt) && languages->get_value(i, locale, rt)
                    && feminine->get_value(i, gender, rt),
                "Authored text input row is unavailable");
            const auto language = static_cast<LanguageID>(locale.data.ival);
            ERRARE("[core/text] row {} language {} feminine {}", i, locale.data.ival, gender.data.bval);
            require_with_context(!Language::to_string(language).empty(), "Authored text language is invalid");
            const LocString* authored = nullptr;
            if constexpr (Kind == Source::selected) {
                Value selector;
                require_with_context(selectors->get_value(i, selector, rt), "Authored text selector is unavailable");
                authored = selected_text(rt, source.data.oval, selector.data.ival);
            } else if constexpr (Kind == Source::references) {
                const auto* reference = static_cast<const TextRef*>(rt.get_value_data_ptr(source));
                require_with_context(reference, "Authored text reference is unavailable");
                authored = kernel::strings().authored_text(*reference);
                ERRARE("[core/text] reference {}", reference->value);
                require_with_context(!reference->valid() || authored, "Authored text reference is stale or invalid");
            } else {
                const auto* object = kernel::objects().get_object_base(source.data.oval);
                ERRARE("[core/text] owner {}", source.data.oval.to_ull());
                require_with_context(object, "Authored text owner is stale or invalid");
                if constexpr (Kind == Source::descriptions) {
                    const auto* module = object->as_module();
                    require_with_context(module, "Authored description owner must be a Module");
                    authored = &module->description;
                } else {
                    authored = object->as_area() ? &object->as_area()->name
                        : object->as_module()    ? &object->as_module()->name
                                                 : &object->name;
                }
            }
            auto& row = staging.emplace_back();
            if (authored) {
                const auto entry = std::ranges::find(*authored, Language::to_runtime_id(language, gender.data.bval), &LocString::LocStringPair::first);
                row.present = entry != authored->end();
                if (row.present) {
                    validate_text(entry->second);
                    row.text = entry->second;
                }
                if (authored->strref() != UINT32_MAX) {
                    row.reference = std::to_string(authored->strref());
                    row.resolved = kernel::strings().get(authored->strref(), gender.data.bval);
                }
            }
            validate_text(row.resolved);
        }

        const auto pointer = rt.create_array_typed(type, staging.size());
        require_with_context(pointer.value != 0, "Authored text result allocation failed");
        const auto result = Value::make_heap(pointer, rt.heap_.get_header(pointer)->type_id);
        Runtime::ScopedRoots roots{rt, 1};
        roots.add(result);
        auto* output = rt.get_array_typed(pointer);
        require_with_context(output, "Authored text result array is unavailable");
        for (size_t i = 0; i < staging.size(); ++i) {
            ERRARE("[core/text] output row {}", i);
            const auto record = Value::make_heap(rt.alloc_struct(type), type);
            Runtime::ScopedRoots record_roots{rt, 1};
            record_roots.add(record);
            require_with_context(record.data.hptr.value != 0, "Authored text record allocation failed");
            const auto& row = staging[i];
            const std::array<std::string_view, 3> strings{row.reference, row.text, row.resolved};
            for (uint32_t field = 0; field < strings.size(); ++field) {
                const auto value = Value::make_heap(rt.alloc_string(strings[field]), rt.string_type());
                require_with_context(rt.write_struct_field_by_index(record.data.hptr, definition, field, value),
                    "Authored text field write failed");
            }
            require_with_context(rt.write_struct_field_by_index(record.data.hptr, definition, 3, Value::make_bool(row.present)),
                "Authored text presence write failed");
            output->append_value(record, rt);
            require_with_context(output->size() == i + 1, "Authored text result append failed");
        }
        return result;
    } catch (const std::exception& ex) {
        rt.fail(error_with_context(ex.what()));
        return {};
    }
}
} // namespace

Value read_authored_texts(IArray* references, IArray* languages, IArray* feminine)
{
    return read_values<Source::references>(references, languages, feminine);
}
Value read_authored_names(IArray* objects, IArray* languages, IArray* feminine)
{
    return read_values<Source::names>(objects, languages, feminine);
}
Value read_authored_descriptions(IArray* modules, IArray* languages, IArray* feminine)
{
    return read_values<Source::descriptions>(modules, languages, feminine);
}

Value text_read_selectors(IArray* storage, IArray* schemas, IArray* fields)
{
    auto& runtime = kernel::runtime();
    ERRARE("[core/text] resolve read-source descriptors");
    try {
        require_with_context(storage && schemas && fields && storage->element_type() == runtime.int_type()
                && schemas->element_type() == runtime.string_type() && fields->element_type() == runtime.string_type()
                && storage->size() == schemas->size() && storage->size() == fields->size() && storage->size() <= 128,
            "Text source lookup requires matching 0..128 descriptor rows");
        std::array<int32_t, 128> staged{};
        const auto sources = runtime.profile_text_sources();
        const auto key = [](const ProfileTextSource& row) {
            return std::tuple{row.storage, StringView{row.schema}, StringView{row.field}};
        };
        for (size_t i = 0; i < storage->size(); ++i) {
            ERRARE("[core/text] descriptor row {}", i);
            Value kind, schema, field;
            require_with_context(storage->get_value(i, kind, runtime) && schemas->get_value(i, schema, runtime)
                    && fields->get_value(i, field, runtime),
                "Text source descriptor is unavailable");
            const auto schema_name = runtime.get_string_view(schema.data.hptr);
            const auto field_name = runtime.get_string_view(field.data.hptr);
            require_with_context(kind.data.ival >= 0 && kind.data.ival <= int32_t(ObjectTextStorage::propset_text_ref)
                    && schema_name.size() <= 256 && field_name.size() <= 256,
                "Invalid text source storage or oversized identifier");
            const auto requested = std::tuple{static_cast<ObjectTextStorage>(kind.data.ival), schema_name, field_name};
            const auto found = std::ranges::lower_bound(sources, requested, {}, key);
            if (found != sources.end() && key(*found) == requested) {
                staged[i] = static_cast<int32_t>(found - sources.begin() + 1);
            }
        }
        const auto pointer = runtime.create_array_typed(runtime.int_type(), storage->size());
        require_with_context(pointer.value != 0, "Text source selector allocation failed");
        const auto result = Value::make_heap(pointer, runtime.heap_.get_header(pointer)->type_id);
        Runtime::ScopedRoots roots{runtime, 1};
        roots.add(result);
        auto* output = runtime.get_array_typed(pointer);
        require_with_context(output, "Text source selector array is unavailable");
        for (size_t i = 0; i < storage->size(); ++i) {
            output->append_value(Value::make_int(staged[i]), runtime);
        }
        require_with_context(output->size() == storage->size(), "Text source selector append failed");
        return result;
    } catch (const std::exception& ex) {
        runtime.fail(error_with_context(ex.what()));
        return {};
    }
}

Value read_authored_fields(IArray* objects, IArray* selectors, IArray* languages, IArray* feminine)
{
    return read_values<Source::selected>(objects, languages, feminine, selectors);
}
} // namespace nw::smalls
