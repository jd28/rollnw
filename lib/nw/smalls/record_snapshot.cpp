#include "record_snapshot.hpp"

#include "../util/error_context.hpp"
#include "Array.hpp"
#include "runtime.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace nw::smalls {
namespace {
struct Budget {
    size_t used = 0;
    void add(size_t bytes)
    {
        ERRARE("[smalls/records] retained {} adding {} limit {}", used, bytes, record_snapshot_bytes_limit);
        require_with_context(bytes <= record_snapshot_bytes_limit - used, "Record snapshot storage limit exceeded");
        used += bytes;
    }
    template <typename T>
    void grow(std::vector<T>& rows, size_t count)
    {
        const size_t size = rows.size() + count;
        const size_t capacity = rows.capacity();
        if (size > capacity) {
            add((size - capacity) * sizeof(T));
            rows.reserve(size);
            add((rows.capacity() - size) * sizeof(T));
        }
        rows.resize(size);
    }
    void copy(std::string& output, std::string_view value, size_t limit, bool identifier = false)
    {
        ERRARE("[smalls/records] text bytes {} limit {}", value.size(), limit);
        require_with_context(value.size() <= limit && (!identifier || !value.empty())
                && value.find('\0') == value.npos,
            "Invalid record text length or NUL");
        try {
            (void)nlohmann::json(value).dump(); // Existing strict UTF-8 check.
        } catch (const nlohmann::json::exception& ex) {
            throw std::runtime_error(error_with_context(ex.what()));
        }
        add(value.size() + 1);
        output.assign(value);
        add(output.capacity() - value.size());
    }
};

TypeID storage_type(const Runtime& runtime, TypeID id)
{
    for (size_t depth = 0; depth < 8; ++depth) {
        const auto* type = runtime.get_type(id);
        require_with_context(type, "Unknown record field type");
        if (type->type_kind != TK_alias && type->type_kind != TK_newtype) { return id; }
        require_with_context(type->type_params[0].is<TypeID>(), "Missing record underlying type");
        id = type->type_params[0].as<TypeID>();
    }
    require_with_context(false, "Record field type nesting exceeds 8");
    return invalid_type_id;
}

struct Field {
    uint32_t offset = 0, stride = 0;
};

Field describe(Runtime& runtime, const StructDef& definition, uint32_t index,
    RecordColumn& column, Budget& budget)
{
    require_with_context(index < definition.field_count, "Record field index out of range");
    const auto& field = definition.fields[index];
    ERRARE("[smalls/records] field '{}' type '{}'", field.name.view(), runtime.type_name(field.type_id));
    require_with_context(!field.is_object_component_array, "Record fields cannot address object components");
    budget.copy(column.name, field.name.view(), 256, true);
    budget.copy(column.declared_type, runtime.type_name(field.type_id), 256, true);
    auto element = field.type_id;
    auto storage = storage_type(runtime, element);
    const auto* type = runtime.get_type(storage);
    if (type->type_kind == TK_fixed_array) {
        require_with_context(type->type_params[0].is<TypeID>() && type->type_params[1].is<int32_t>(),
            "Invalid record fixed array type");
        const auto extent = type->type_params[1].as<int32_t>();
        ERRARE("[smalls/records] fixed extent {} limit {}", extent, record_snapshot_page_limit);
        require_with_context(extent > 0 && extent <= int32_t(record_snapshot_page_limit), "Record fixed extent outside 1..128");
        column.fixed_array = true;
        column.extent = uint32_t(extent);
        element = type->type_params[0].as<TypeID>();
        storage = storage_type(runtime, element);
        type = runtime.get_type(storage);
    }
    budget.copy(column.element_type, runtime.type_name(element), 256, true);
    size_t width = 0;
    if (storage == runtime.int_type()) {
        column.type = DataValueType::integer;
        width = sizeof(int32_t);
    } else if (storage == runtime.float_type()) {
        column.type = DataValueType::floating;
        width = sizeof(float);
    } else if (storage == runtime.bool_type()) {
        column.type = DataValueType::boolean;
        width = sizeof(uint8_t);
    } else if (storage == runtime.string_type()) {
        column.type = DataValueType::string;
        width = sizeof(HeapPtr);
    } else if (storage == runtime.type_id("core.types.ResRef", false)) {
        column.type = DataValueType::resref;
        width = sizeof(Resref);
    } else if (runtime.is_object_like_type(storage)) {
        column.type = DataValueType::object;
        width = sizeof(ObjectHandle);
    } else {
        require_with_context(false, "Unsupported record field: expected a flat scalar or fixed scalar array");
    }
    require_with_context(type->size == width && runtime.get_type(element)->size == width
            && uint64_t(field.offset) + uint64_t(column.extent) * width <= definition.size,
        "Record field storage exceeds its reflected layout");
    return {field.offset, uint32_t(width)};
}

template <typename T>
T copied(const uint8_t* data)
{
    static_assert(std::is_trivially_copyable_v<T>);
    T result;
    std::memcpy(&result, data, sizeof(T));
    return result;
}

std::string_view string_value(const Runtime& runtime, HeapPtr ptr)
{
    if (!ptr.value) { return {}; } // A zero-initialized script string is empty.
    const auto* header = runtime.heap_.try_get_header(ptr);
    require_with_context(header && header->type_id == runtime.string_type(), "Record string is not a live string allocation");
    return runtime.get_string_view(ptr);
}
} // namespace

bool describe_record_schemas(Runtime& runtime, std::span<const RecordSchemaSelection> input,
    std::span<RecordPage> output, std::string& error)
{
    ERRARE("[smalls/records] describe schemas {} output {} limit {}", input.size(), output.size(), record_snapshot_batch_limit);
    try {
        require_with_context(input.size() <= record_snapshot_batch_limit && input.size() == output.size(), "Invalid record schema batch capacity");
        Budget budget;
        std::vector<RecordPage> staged;
        budget.grow(staged, input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& selected = input[i];
            ERRARE("[smalls/records] schema {} type '{}' fields {}", i, runtime.type_name(selected.record), selected.fields.size());
            const auto* type = runtime.get_type(selected.record);
            const auto* definition = runtime.get_struct_def(selected.record);
            require_with_context(type && type->type_kind == TK_struct && definition && !definition->is_propset,
                "Record schema requires ordinary structs, not object propsets");
            require_with_context(!selected.fields.empty() && selected.fields.size() <= record_snapshot_fields_limit, "Invalid record schema field count");
            budget.copy(staged[i].schema, runtime.type_name(selected.record), 256, true);
            budget.grow(staged[i].columns, selected.fields.size());
            for (size_t c = 0; c < selected.fields.size(); ++c) {
                require_with_context(std::find(selected.fields.begin(), selected.fields.begin() + c, selected.fields[c]) == selected.fields.begin() + c,
                    "Repeated record schema field");
                describe(runtime, *definition, selected.fields[c], staged[i].columns[c], budget);
            }
        }
        std::ranges::move(staged, output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
bool capture_records(Runtime& runtime, std::span<const Value> sources,
    std::span<const RecordPageSelection> selections, std::span<RecordPage> output,
    std::string& error, bool complete)
{
    ERRARE("[smalls/records] sources {} pages {} output {} batch limit {}",
        sources.size(), selections.size(), output.size(), record_snapshot_batch_limit);
    error.clear();
    try {
        require_with_context(sources.size() <= record_snapshot_batch_limit
                && selections.size() <= record_snapshot_batch_limit && selections.size() == output.size(),
            "Invalid record snapshot batch capacity");
        Budget budget;
        size_t cells = 0;
        std::vector<RecordPage> staged;
        budget.grow(staged, selections.size());
        Runtime::ScopedRoots roots{runtime, sources.size()};
        for (const auto& source : sources) {
            roots.add(source);
        }
        for (size_t page_index = 0; page_index < selections.size(); ++page_index) {
            const auto& selected = selections[page_index];
            ERRARE("[smalls/records] page {} source {} first {} count {} fields {}", page_index,
                selected.source, selected.first, selected.count, selected.fields.size());
            require_with_context(selected.source < sources.size() && !selected.fields.empty()
                    && selected.fields.size() <= record_snapshot_fields_limit
                    && (complete ? selected.first == 0 && selected.count == record_snapshot_rows_limit
                                 : selected.count > 0 && selected.count <= record_snapshot_page_limit),
                "Invalid record source, field count or page count");
            const auto& source = sources[selected.source];
            const auto* source_type = runtime.get_type(source.type_id);
            require_with_context(source_type && source_type->type_kind == TK_array, "Record source is not an array");
            const auto* array = runtime.resolve_array(source);
            ERRARE("[smalls/records] array rows {} row limit {}", array ? array->size() : 0, record_snapshot_rows_limit);
            require_with_context(array && array->size() <= record_snapshot_rows_limit && selected.first <= array->size(),
                "Record array missing, over 65536 rows or page starts past its end");
            require_with_context(source_type->type_params[0].is<TypeID>()
                    && array->element_type() == source_type->type_params[0].as<TypeID>(),
                "Record source value and array element types disagree");
            const auto* type = runtime.get_type(array->element_type());
            const auto* definition = runtime.get_struct_def(array->element_type());
            require_with_context(type && type->type_kind == TK_struct && definition && !definition->is_propset,
                "Record source requires ordinary structs, not object propsets");
            auto& page = staged[page_index];
            budget.copy(page.schema, runtime.type_name(array->element_type()), 256, true);
            ERRARE("[smalls/records] schema '{}' total {}", std::string_view{page.schema}, array->size());
            page.total = uint32_t(array->size());
            page.first = selected.first;
            page.count = std::min(selected.count, page.total - page.first);
            budget.grow(page.columns, selected.fields.size());
            for (size_t c = 0; c < selected.fields.size(); ++c) {
                const auto index = selected.fields[c];
                ERRARE("[smalls/records] selected field {} index {} field count {}", c, index, definition->field_count);
                require_with_context(std::find(selected.fields.begin(), selected.fields.begin() + c, index)
                        == selected.fields.begin() + c,
                    "Repeated record field selection");
                auto& column = page.columns[c];
                const auto field = describe(runtime, *definition, index, column, budget);
                const auto count = page.count * column.extent;
                if (complete) {
                    require_with_context(count <= 8192 - cells, "Complete record capture exceeds 8192 cells");
                    cells += count;
                }
                const auto allocate = [&](auto& values) {
                    column.offset = uint32_t(values.size());
                    budget.grow(values, count);
                };
                switch (column.type) {
                case DataValueType::integer:
                    allocate(page.integers);
                    break;
                case DataValueType::floating:
                    allocate(page.reals);
                    break;
                case DataValueType::boolean:
                    allocate(page.booleans);
                    break;
                case DataValueType::object:
                    allocate(page.objects);
                    break;
                default:
                    allocate(page.strings);
                    break;
                }
                for (uint32_t r = 0; r < page.count; ++r) {
                    ERRARE("[smalls/records] source row {} field '{}'", page.first + r, std::string_view{column.name});
                    // Existing VM arrays are inline or heap-reference storage. Borrow
                    // for this copy only; output addressing is entirely by indices.
                    const void* data = array->element_data(page.first + r);
                    if (!data) {
                        Value record;
                        require_with_context(array->get_value(page.first + r, record, runtime)
                                && record.type_id == array->element_type() && record.storage == ValueStorage::heap
                                && record.data.hptr.value,
                            "Record array contains an unavailable row");
                        const auto* header = runtime.heap_.try_get_header(record.data.hptr);
                        require_with_context(header && header->type_id == array->element_type(),
                            "Record row does not match its allocation type");
                        data = runtime.get_value_data_ptr(record);
                    }
                    require_with_context(data, "Record storage is unavailable");
                    for (uint32_t e = 0; e < column.extent; ++e) {
                        const auto* value = static_cast<const uint8_t*>(data) + field.offset + e * field.stride;
                        const auto target = column.offset + r * column.extent + e;
                        switch (column.type) {
                        case DataValueType::integer:
                            page.integers[target] = copied<int32_t>(value);
                            break;
                        case DataValueType::floating: {
                            const auto number = copied<float>(value);
                            require_with_context(std::isfinite(number), "Record float must be finite");
                            page.reals[target] = number;
                            break;
                        }
                        case DataValueType::boolean: {
                            const auto boolean = copied<uint8_t>(value);
                            require_with_context(boolean <= 1, "Record boolean must be 0 or 1");
                            page.booleans[target] = boolean;
                            break;
                        }
                        case DataValueType::string:
                            budget.copy(page.strings[target], string_value(runtime, copied<HeapPtr>(value)), record_snapshot_text_limit);
                            break;
                        case DataValueType::resref:
                            budget.copy(page.strings[target], copied<Resref>(value).view(), record_snapshot_text_limit);
                            break;
                        case DataValueType::object: {
                            const auto object = copied<ObjectHandle>(value);
                            ERRARE("[smalls/records] reference cell {} handle={}", e, object.to_ull());
                            require_with_context(valid_record_object(object), "Malformed record object reference");
                            page.objects[target] = object;
                            break;
                        }
                        }
                    }
                }
            }
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace

bool capture_record_pages(Runtime& runtime, std::span<const Value> sources,
    std::span<const RecordPageSelection> selections, std::span<RecordPage> output, std::string& error)
{
    return capture_records(runtime, sources, selections, output, error, false);
}

bool capture_record_arrays(Runtime& runtime, std::span<const Value> sources,
    std::span<const RecordPageSelection> selections, std::span<RecordPage> output, std::string& error)
{
    return capture_records(runtime, sources, selections, output, error, true);
}
} // namespace nw::smalls
