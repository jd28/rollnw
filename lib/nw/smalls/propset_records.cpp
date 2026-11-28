#include "propset_records.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectItemPropertyEdits.hpp"
#include "../objects/ObjectManager.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "PropsetPool.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>

namespace nw::smalls {

namespace {
RecordPage item_properties_record_layout()
{
    RecordPage layout;
    layout.schema = std::string{item_properties_record_schema_name};
    layout.columns = {
        {"prop_type", "int", "int", DataValueType::integer, false, 1, 0},
        {"subtype", "int", "int", DataValueType::integer, false, 1, 0},
        {"cost_table", "int", "int", DataValueType::integer, false, 1, 0},
        {"cost_value", "int", "int", DataValueType::integer, false, 1, 0},
        {"param_table", "int", "int", DataValueType::integer, false, 1, 0},
        {"param_value", "int", "int", DataValueType::integer, false, 1, 0},
        {"tag", "string", "string", DataValueType::string, false, 1, 0},
    };
    return layout;
}

RecordPage capture_item_properties_page(const RecordPage& layout, std::span<const ItemProperty> entries,
    uint32_t first, uint32_t count, bool complete)
{
    require_with_context(entries.size() <= object_item_property_rows_limit,
        "Native item properties exceed 1024 entries");
    const uint32_t total = static_cast<uint32_t>(entries.size());
    require_with_context(first <= total, "Item property page offset exceeds row count");
    const uint32_t taken = complete ? total : std::min(count, total - first);
    RecordPage page;
    page.schema = layout.schema;
    page.columns = layout.columns;
    page.first = complete ? 0 : first;
    page.count = taken;
    page.total = total;
    page.integers.reserve(size_t(taken) * 6);
    page.strings.reserve(taken);
    for (size_t c = 0; c < 6; ++c) {
        page.columns[c].offset = static_cast<uint32_t>(c * taken);
    }
    page.columns[6].offset = 0;
    for (uint32_t r = 0; r < taken; ++r) {
        page.integers.push_back(static_cast<int32_t>(entries[first + r].type));
    }
    for (uint32_t r = 0; r < taken; ++r) {
        page.integers.push_back(static_cast<int32_t>(entries[first + r].subtype));
    }
    for (uint32_t r = 0; r < taken; ++r) {
        page.integers.push_back(static_cast<int32_t>(entries[first + r].cost_table));
    }
    for (uint32_t r = 0; r < taken; ++r) {
        page.integers.push_back(static_cast<int32_t>(entries[first + r].cost_value));
    }
    for (uint32_t r = 0; r < taken; ++r) {
        page.integers.push_back(static_cast<int32_t>(entries[first + r].param_table));
    }
    for (uint32_t r = 0; r < taken; ++r) {
        page.integers.push_back(static_cast<int32_t>(entries[first + r].param_value));
    }
    for (uint32_t r = 0; r < taken; ++r) {
        page.strings.push_back(entries[first + r].tag);
    }
    return page;
}

Vector<ItemProperty> unpack_item_properties(const PropsetRecordDescription& binding, const RecordPage& page)
{
    require_with_context(page.schema == binding.layout.schema && page.columns.size() == 7
            && page.first == 0 && page.total == page.count && page.count <= object_item_property_rows_limit
            && page.reals.empty() && page.booleans.empty() && page.objects.empty()
            && page.integers.size() == size_t(page.count) * 6 && page.strings.size() == page.count,
        "Item property replacement requires complete matching 7-column layout");
    for (size_t c = 0; c < 7; ++c) {
        const auto& actual = page.columns[c];
        const auto& expected = binding.layout.columns[c];
        const uint32_t expected_offset = c < 6 ? static_cast<uint32_t>(c * page.count) : 0u;
        require_with_context(actual.name == expected.name && actual.declared_type == expected.declared_type
                && actual.element_type == expected.element_type && actual.type == expected.type
                && actual.extent == expected.extent && actual.fixed_array == expected.fixed_array
                && actual.offset == expected_offset,
            "Item property column metadata or offset mismatch");
    }
    Vector<ItemProperty> result;
    result.reserve(page.count);
    for (uint32_t r = 0; r < page.count; ++r) {
        const int32_t prop_type = page.integers[size_t(0) * page.count + r];
        const int32_t subtype = page.integers[size_t(1) * page.count + r];
        const int32_t cost_table = page.integers[size_t(2) * page.count + r];
        const int32_t cost_value = page.integers[size_t(3) * page.count + r];
        const int32_t param_table = page.integers[size_t(4) * page.count + r];
        const int32_t param_value = page.integers[size_t(5) * page.count + r];
        require_with_context(prop_type >= 0 && prop_type <= std::numeric_limits<uint16_t>::max()
                && subtype >= 0 && subtype <= std::numeric_limits<uint16_t>::max()
                && cost_table >= 0 && cost_table <= std::numeric_limits<uint8_t>::max()
                && cost_value >= 0 && cost_value <= std::numeric_limits<uint16_t>::max()
                && param_table >= 0 && param_table <= std::numeric_limits<uint8_t>::max()
                && param_value >= 0 && param_value <= std::numeric_limits<uint8_t>::max(),
            "Item property integer field is out of native range");
        const auto& tag = page.strings[r];
        require_with_context(tag.size() <= object_item_property_tag_limit
                && tag.find('\0') == std::string::npos && string::valid_utf8(tag),
            "Invalid item property tag");
        result.push_back(ItemProperty{
            .type = static_cast<uint16_t>(prop_type),
            .subtype = static_cast<uint16_t>(subtype),
            .cost_table = static_cast<uint8_t>(cost_table),
            .cost_value = static_cast<uint16_t>(cost_value),
            .param_table = static_cast<uint8_t>(param_table),
            .param_value = static_cast<uint8_t>(param_value),
            .tag = tag,
        });
    }
    return result;
}

struct RecordBudget {
    size_t cells = 0, bytes = 0;
    void add_bytes(size_t count)
    {
        require_with_context(count <= record_snapshot_bytes_limit - bytes, "Record staging exceeds 1 MiB");
        bytes += count;
    }
};

std::vector<uint8_t> pack_records(const PropsetRecordDescription& binding, const StructDef& definition,
    const RecordPage& page, RecordBudget& budget)
{
    require_with_context(page.schema == binding.layout.schema && page.columns.size() == binding.layout.columns.size()
            && page.columns.size() == definition.field_count && page.first == 0 && page.total == page.count
            && page.count <= record_snapshot_rows_limit && page.objects.empty(),
        "Record replacement requires complete matching flat columns");
    const uint64_t bytes = uint64_t{page.count} * definition.size;
    require_with_context(bytes <= record_snapshot_bytes_limit, "Record native storage exceeds 1 MiB");
    budget.add_bytes(size_t(bytes));
    std::vector<uint8_t> result(size_t(bytes), 0);
    size_t integers = 0, reals = 0, booleans = 0, strings = 0;
    for (size_t c = 0; c < page.columns.size(); ++c) {
        const auto& column = page.columns[c];
        const auto& expected = binding.layout.columns[c];
        ERRARE("[smalls/records] pack column {} '{}' rows {}", c, std::string_view{column.name}, page.count);
        require_with_context(column.name == expected.name && column.declared_type == expected.declared_type
                && column.element_type == expected.element_type && column.type == expected.type
                && column.extent == expected.extent && column.fixed_array == expected.fixed_array,
            "Record column metadata differs from reflected schema");
        const uint64_t count = uint64_t{page.count} * column.extent;
        require_with_context(count <= propset_edit_elements_limit - budget.cells, "Record replacement exceeds 16384 combined cells");
        budget.cells += size_t(count);
        size_t width = 0, available = 0;
        size_t* offset = nullptr;
        switch (column.type) {
        case DataValueType::integer:
            width = sizeof(int32_t);
            offset = &integers;
            available = page.integers.size();
            break;
        case DataValueType::floating:
            width = sizeof(float);
            offset = &reals;
            available = page.reals.size();
            break;
        case DataValueType::boolean:
            width = sizeof(bool);
            offset = &booleans;
            available = page.booleans.size();
            break;
        case DataValueType::resref:
            width = sizeof(Resref);
            offset = &strings;
            available = page.strings.size();
            break;
        default:
            require_with_context(false, "Unsupported authored record value type");
        }
        require_with_context(offset && column.offset == *offset && *offset <= available && count <= available - *offset,
            "Record column offsets or value counts are invalid");
        const auto& field = definition.fields[c];
        require_with_context(uint64_t{field.offset} + uint64_t{column.extent} * width <= definition.size,
            "Record column exceeds native stride");
        for (uint32_t r = 0; r < page.count; ++r) {
            for (uint32_t e = 0; e < column.extent; ++e) {
                const auto index = column.offset + size_t(r) * column.extent + e;
                auto* destination = result.data() + size_t(r) * definition.size + field.offset + e * width;
                switch (column.type) {
                case DataValueType::integer:
                    std::memcpy(destination, &page.integers[index], width);
                    break;
                case DataValueType::floating:
                    require_with_context(std::isfinite(page.reals[index]), "Record float must be finite");
                    std::memcpy(destination, &page.reals[index], width);
                    break;
                case DataValueType::boolean:
                    require_with_context(page.booleans[index] <= 1, "Record boolean must be zero or one");
                    std::memcpy(destination, &page.booleans[index], width);
                    break;
                case DataValueType::resref: {
                    const auto& text = page.strings[index];
                    require_with_context(text.size() <= Resref::maximum_size && text.find('\0') == std::string::npos
                            && string::valid_utf8(text),
                        "Invalid record resource reference");
                    budget.add_bytes(text.size());
                    const Resref value{text};
                    require_with_context(value.view() == text, "Record resource reference is not canonical");
                    static_assert(std::is_trivially_copyable_v<Resref>);
                    std::memcpy(destination, &value, width);
                    break;
                }
                default:
                    break;
                }
            }
        }
        *offset += size_t(count);
    }
    require_with_context(integers == page.integers.size() && reals == page.reals.size()
            && booleans == page.booleans.size() && strings == page.strings.size(),
        "Record replacement contains unused values");
    return result;
}

bool same_record_fields(const StructDef& definition, uint32_t count,
    std::span<const uint8_t> left, std::span<const uint8_t> right, const Runtime& runtime)
{
    if (left.size() != right.size()) { return false; }
    for (uint32_t r = 0; r < count; ++r) {
        for (uint32_t f = 0; f < definition.field_count; ++f) {
            const auto& field = definition.fields[f];
            const auto width = runtime.get_type(field.type_id)->size;
            const size_t offset = size_t(r) * definition.size + field.offset;
            if (std::memcmp(left.data() + offset, right.data() + offset, width) != 0) { return false; }
        }
    }
    return true;
}
} // namespace

bool Runtime::describe_propset_records(std::span<const PropsetFieldRequest> input,
    PropsetRecordBindings& output, std::string& error)
{
    ERRARE("[smalls/records] bind {} propset record arrays", input.size());
    try {
        require_with_context(propsets_ && input.size() <= record_snapshot_batch_limit,
            "Record bindings require current propset storage and at most 16 fields");
        PropsetRecordBindings staged;
        staged.generation_ = propsets_->generation();
        staged.fields_.reserve(input.size());
        std::array<uint32_t, record_snapshot_fields_limit> fields;
        std::iota(fields.begin(), fields.end(), 0u);
        std::array<RecordSchemaSelection, record_snapshot_batch_limit> requests;
        std::array<size_t, record_snapshot_batch_limit> propset_indices{};
        std::array<RecordPage, record_snapshot_batch_limit> layouts;
        size_t propset_count = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& request = input[i];
            require_with_context(std::ranges::none_of(staged.fields_, [&](const auto& row) {
                return row.native_storage == request.native_storage
                    && row.schema == request.schema && row.field == request.field;
            }),
                "Duplicate propset record binding");
            if (request.native_storage == PropsetNativeStorage::item_properties) {
                require_with_context(request.schema == invalid_type_id && request.field == 0,
                    "Invalid native item properties record binding");
                staged.fields_.push_back({invalid_type_id, 0, PropsetNativeStorage::item_properties,
                    invalid_type_id, invalid_type_id, item_properties_record_layout()});
                continue;
            }
            ERRARE("[smalls/records] schema '{}' field {}", type_name(request.schema), request.field);
            const auto* definition = get_struct_def(request.schema);
            require_with_context(definition && definition->is_propset && !definition->is_transient
                    && request.field < definition->field_count,
                "Record binding requires a persistent propset field");
            const auto& field = definition->fields[request.field];
            const auto* array = get_type(field.type_id);
            require_with_context(field.is_object_component_array && array && array->type_kind == TK_array
                    && array->type_params[0].is<TypeID>()
                    && uint64_t{field.offset} + sizeof(HeapPtr) <= definition->size,
                "Record binding requires an owned dynamic component array");
            const auto record_type = array->type_params[0].as<TypeID>();
            const auto* record = get_struct_def(record_type);
            require_with_context(record && record->is_value_type && !record->is_propset
                    && record->field_count > 0 && record->field_count <= record_snapshot_fields_limit,
                "Record array requires a flat value record with 1..64 fields");
            propset_indices[propset_count] = i;
            requests[propset_count++] = {record_type, std::span{fields}.first(record->field_count)};
            staged.fields_.push_back({request.schema, request.field, PropsetNativeStorage::propset, field.type_id, record_type, {}});
        }
        if (propset_count > 0) {
            const bool described = describe_record_schemas(*this, std::span{requests}.first(propset_count),
                std::span{layouts}.first(propset_count), error);
            require_with_context(described, error);
            for (size_t k = 0; k < propset_count; ++k) {
                for (const auto& column : layouts[k].columns) {
                    ERRARE("[smalls/records] record '{}' column '{}'", std::string_view{layouts[k].schema}, std::string_view{column.name});
                    require_with_context(column.type == DataValueType::integer || column.type == DataValueType::floating
                            || column.type == DataValueType::boolean || column.type == DataValueType::resref,
                        "Authored record columns require numeric, boolean or resource-reference values");
                }
                staged.fields_[propset_indices[k]].layout = std::move(layouts[k]);
            }
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::capture_propset_record_values(const PropsetRecordBindings& bindings,
    std::span<const PropsetFieldSelection> input, std::span<RecordPage> output, std::string& error, bool complete)
{
    ERRARE("[smalls/records] capture {} propset record pages", input.size());
    try {
        require_with_context(propsets_ && bindings.generation_ == propsets_->generation()
                && input.size() <= record_snapshot_batch_limit && output.size() == input.size(),
            "Stale record bindings or invalid record page capacity");
        std::array<uint32_t, record_snapshot_fields_limit> fields;
        std::iota(fields.begin(), fields.end(), 0u);
        std::array<Value, record_snapshot_batch_limit> sources;
        std::array<RecordPageSelection, record_snapshot_batch_limit> pages;
        std::array<size_t, record_snapshot_batch_limit> propset_out_indices{};
        std::array<RecordPage, record_snapshot_batch_limit> staged;
        size_t propset_count = 0;
        const auto& components = kernel::objects().components();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& selected = input[i];
            ERRARE("[smalls/records] owner {} binding {} first {} count {}", selected.owner.to_ull(), selected.binding, selected.first, selected.count);
            require_with_context(selected.binding < bindings.fields_.size() && kernel::objects().valid(selected.owner)
                    && (complete ? selected.first == 0 && selected.count == record_snapshot_rows_limit
                                 : selected.count > 0 && selected.count <= record_snapshot_page_limit && selected.first <= record_snapshot_rows_limit),
                "Invalid record owner, binding or page range");
            for (size_t j = 0; j < i; ++j) {
                const auto& prior = input[j];
                require_with_context(prior.owner != selected.owner || prior.binding != selected.binding
                        || selected.first >= prior.first + prior.count || prior.first >= selected.first + selected.count,
                    "Overlapping propset record pages");
            }
            const auto& binding = bindings.fields_[selected.binding];
            if (binding.native_storage == PropsetNativeStorage::item_properties) {
                require_with_context(selected.owner.type == ObjectType::item,
                    "Item property record owner must be an Item");
                const auto* state = components.find_item_properties(selected.owner);
                const std::span<const ItemProperty> entries = state
                    ? std::span<const ItemProperty>{state->entries}
                    : std::span<const ItemProperty>{};
                staged[i] = capture_item_properties_page(binding.layout, entries, selected.first, selected.count, complete);
                continue;
            }
            const auto* definition = get_struct_def(binding.schema);
            require_with_context(definition && definition->is_propset && !definition->is_transient
                    && binding.field < definition->field_count && definition->fields[binding.field].type_id == binding.array_type
                    && definition->fields[binding.field].is_object_component_array,
                "Propset record layout changed");
            require_with_context(definition->propset_object_type == ObjectType::invalid
                    || definition->propset_object_type == selected.owner.type
                    || (definition->propset_object_type == ObjectType::creature && selected.owner.type == ObjectType::player),
                "Record owner does not match propset object type");
            const auto propset = propsets_->find(*this, binding.schema, selected.owner);
            require_with_context(propset.storage == ValueStorage::propset, "Propset record storage is absent");
            const auto& field = definition->fields[binding.field];
            sources[propset_count] = propsets_->read_field(*this, propset, field.offset, field.type_id, false);
            const auto* array = resolve_array(sources[propset_count]);
            require_with_context(array && array->element_type() == binding.record_type, "Record component storage changed");
            pages[propset_count] = {uint32_t(propset_count), std::span{fields}.first(binding.layout.columns.size()), selected.first, selected.count};
            propset_out_indices[propset_count++] = i;
        }
        if (propset_count > 0) {
            std::array<RecordPage, record_snapshot_batch_limit> captured_propsets;
            const auto capture = complete ? capture_record_arrays : capture_record_pages;
            if (!capture(*this, std::span{sources}.first(propset_count),
                    std::span{pages}.first(propset_count), std::span{captured_propsets}.first(propset_count), error)) {
                return false;
            }
            for (size_t k = 0; k < propset_count; ++k) {
                staged[propset_out_indices[k]] = std::move(captured_propsets[k]);
            }
        }
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::capture_propset_records(const PropsetRecordBindings& bindings,
    std::span<const PropsetFieldSelection> input, std::span<RecordPage> output, std::string& error)
{
    return capture_propset_record_values(bindings, input, output, error, false);
}

bool Runtime::capture_propset_record_arrays(const PropsetRecordBindings& bindings,
    std::span<const PropsetRecordTarget> input, std::span<RecordPage> output, std::string& error)
{
    if (input.size() > record_snapshot_batch_limit) {
        error = "Complete record capture exceeds 16 targets";
        return false;
    }
    std::array<PropsetFieldSelection, record_snapshot_batch_limit> selected{};
    for (size_t i = 0; i < input.size(); ++i) {
        selected[i] = {input[i].owner, input[i].binding, 0, record_snapshot_rows_limit};
    }
    return capture_propset_record_values(bindings, std::span{selected}.first(input.size()), output, error, true);
}

bool Runtime::prepare_propset_record_arrays(const PropsetRecordBindings& bindings,
    std::span<const PropsetRecordAssignment> input, PreparedPropsetArrays& output,
    std::string& error, FieldEditFailure* failure)
{
    ERRARE("[smalls/records] prepare {} record arrays", input.size());
    auto reason = FieldEditFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        require_with_context(this == &kernel::runtime() && propsets_ && bindings.generation_ == propsets_->generation()
                && input.size() <= record_snapshot_batch_limit,
            "Record preparation requires current Runtime and at most 16 arrays");
        std::array<PropsetFieldRequest, record_snapshot_batch_limit> requests;
        require_with_context(bindings.fields_.size() <= requests.size(), "Record binding count changed");
        for (size_t i = 0; i < bindings.fields_.size(); ++i) {
            requests[i] = {bindings.fields_[i].schema, bindings.fields_[i].field, bindings.fields_[i].native_storage};
        }
        PropsetRecordBindings current;
        const bool described = describe_propset_records(std::span{requests}.first(bindings.fields_.size()), current, error);
        require_with_context(described, error);
        for (size_t i = 0; i < bindings.fields_.size(); ++i) {
            require_with_context(current.fields_[i].native_storage == bindings.fields_[i].native_storage
                    && current.fields_[i].array_type == bindings.fields_[i].array_type
                    && current.fields_[i].record_type == bindings.fields_[i].record_type
                    && current.fields_[i].layout == bindings.fields_[i].layout,
                "Record replacement binding changed");
        }
        PreparedPropsetArrays staged;
        staged.destinations_.reserve(input.size());
        std::vector<ObjectItemPropertyAssignment> item_property_rows;
        RecordBudget budget;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[smalls/records] assignment {} owner {} binding {}", i, row.owner.to_ull(), row.binding);
            require_with_context(row.binding < bindings.fields_.size(), "Record replacement binding is out of range");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(input[j].owner != row.owner || input[j].binding != row.binding,
                    "Duplicate record replacement target");
            }
            const auto& binding = bindings.fields_[row.binding];
            if (binding.native_storage == PropsetNativeStorage::item_properties) {
                auto expected_entries = unpack_item_properties(binding, row.expected);
                auto desired_entries = unpack_item_properties(binding, row.desired);
                item_property_rows.push_back({row.owner, std::move(expected_entries), std::move(desired_entries)});
                continue;
            }
            const auto* definition = get_struct_def(binding.record_type);
            require_with_context(definition != nullptr, "Record replacement schema is unavailable");
            const auto before = pack_records(binding, *definition, row.expected, budget);
            auto after = pack_records(binding, *definition, row.desired, budget);
            PropsetPoolManager::FieldStorage storage;
            require_with_context(propsets_->prepare_record_array(*this, binding, row.owner, row.expected.count, storage, reason),
                "Record replacement storage is absent, stale or changed");
            reason = FieldEditFailure::value_changed;
            require_with_context(same_record_fields(*definition, row.expected.count, storage.values, before, *this),
                "Record replacement expected values changed");
            reason = FieldEditFailure::unavailable;
            if (before != after) {
                staged.destinations_.push_back({storage.header, storage.array, binding.field, row.desired.count, std::move(after)});
            }
        }
        if (!item_property_rows.empty()) {
            FieldEditFailure item_failure = FieldEditFailure::unavailable;
            if (!prepare_object_item_properties(item_property_rows, kernel::services().generation(),
                    staged.item_properties_, error, &item_failure)) {
                if (failure) { *failure = item_failure; }
                return false;
            }
            staged.has_item_properties_ = true;
        }
        staged.runtime_ = this;
        staged.generation_ = propsets_->generation();
        staged.ready_ = true;
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = FieldEditFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::smalls
