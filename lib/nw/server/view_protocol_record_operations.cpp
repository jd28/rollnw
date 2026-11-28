#include "view_protocol_internal.hpp"

#include <cctype>

namespace nw::server::view_wire {
namespace {
void record_values(Writer& w, const WorkspaceRecordDescriptor& field,
    const WorkspaceRecordValues& values, size_t& cells)
{
    require_with_context(values.count <= field.total_limit, "Durable record count exceeds declared limit");
    std::array<size_t, 4> expected{};
    for (const auto& column : field.columns) {
        size_t index = 0;
        switch (column.type) {
        case smalls::DataValueType::integer:
            index = 0;
            break;
        case smalls::DataValueType::floating:
            index = 1;
            break;
        case smalls::DataValueType::boolean:
            index = 2;
            break;
        case smalls::DataValueType::resref:
        case smalls::DataValueType::string:
            index = 3;
            break;
        default:
            require_with_context(false, "Unsupported durable record column");
        }
        const size_t count = size_t(values.count) * column.extent;
        require_with_context(count <= propset_assignment_elements_limit - cells, "Durable records exceed 16384 combined cells");
        cells += count;
        if (index == 3) {
            require_with_context(expected[3] <= values.strings.size() && count <= values.strings.size() - expected[3],
                "Durable record values do not match reflected columns");
            for (size_t s = 0; s < count; ++s) {
                const auto& text = values.strings[expected[3] + s];
                if (column.type == smalls::DataValueType::resref) {
                    require_with_context(text.size() <= Resref::maximum_size && text.find('\0') == std::string::npos,
                        "Invalid durable record resource reference");
                    require_with_context(std::ranges::none_of(text, [](unsigned char c) { return ::tolower(c) != c; }),
                        "Durable record resource references must be canonical");
                } else {
                    require_with_context(text.size() <= object_item_property_tag_limit
                            && text.find('\0') == std::string::npos,
                        "Invalid durable record string");
                }
            }
        }
        expected[index] += count;
    }
    require_with_context(expected == std::array{values.integers.size(), values.reals.size(), values.booleans.size(), values.strings.size()},
        "Durable record values do not match reflected columns");
    w.u32(values.count);
    write_record_values(w, values, propset_assignment_elements_limit);
}
} // namespace

void write_workspace_records(Writer& w, const WorkspaceObjectOperations& value,
    std::span<bool> used_owners, size_t prior_cells)
{
    require_with_context(!value.records.empty() && value.records.size() <= smalls::record_snapshot_batch_limit
            && !value.record_fields.empty() && value.record_fields.size() <= smalls::record_snapshot_batch_limit,
        "Durable records require 1..16 fields and operations");
    w.rows(value.record_fields);
    for (size_t i = 0; i < value.record_fields.size(); ++i) {
        const auto& field = value.record_fields[i];
        ERRARE("[server/record-operation-wire] descriptor={} schema='{}' field='{}'", i,
            std::string_view{field.schema}, std::string_view{field.field});
        require_with_context(!field.schema.empty() && !field.field.empty() && !field.record_schema.empty()
                && uint32_t(field.object_type) <= uint32_t(ObjectType::player)
                && field.total_limit && field.total_limit <= smalls::record_snapshot_rows_limit,
            "Invalid durable record descriptor");
        for (const auto& prior : value.primitive_fields) {
            require_with_context(prior.schema != field.schema || prior.field.name != field.field,
                "Record descriptor overlaps primitive field");
            require_with_context(prior.schema != field.schema || prior.object_type == field.object_type,
                "Inconsistent durable record schema restriction");
        }
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = value.record_fields[j];
            require_with_context(prior.schema != field.schema || prior.field != field.field, "Repeated durable record descriptor");
            require_with_context(prior.schema != field.schema || prior.object_type == field.object_type,
                "Inconsistent durable record schema restriction");
            require_with_context(prior.record_schema != field.record_schema || prior.columns == field.columns,
                "Inconsistent durable record columns");
        }
        for (const auto& column : field.columns) {
            require_with_context(column.type == smalls::DataValueType::integer || column.type == smalls::DataValueType::floating
                    || column.type == smalls::DataValueType::boolean || column.type == smalls::DataValueType::resref
                    || column.type == smalls::DataValueType::string,
                "Unsupported durable record column");
        }
        w.string(field.schema, 256);
        w.string(field.field, 256);
        w.string(field.record_schema, 256);
        w.u8(uint8_t(field.object_type));
        w.u32(field.total_limit);
        write_record_columns(w, field.columns, smalls::DataValueType::resref);
    }
    std::array<bool, smalls::record_snapshot_batch_limit> used{};
    require_with_context(prior_cells <= propset_assignment_elements_limit, "Durable record combined cell budget exceeded");
    w.rows(value.records);
    for (size_t i = 0; i < value.records.size(); ++i) {
        const auto& row = value.records[i];
        ERRARE("[server/record-operation-wire] row={} owner={} field={}", i, row.owner, row.field);
        require_with_context(row.owner < value.owners.size() && row.field < value.record_fields.size(), "Unknown durable record owner/field");
        const auto& field = value.record_fields[row.field];
        require_with_context(operation_owner_type(value.owners[row.owner].type, field.object_type), "Durable record owner type mismatch");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.owner != value.records[j].owner || row.field != value.records[j].field, "Repeated durable record target");
        }
        require_with_context(row.expected != row.desired
                || !std::ranges::equal(std::as_bytes(std::span{row.expected.reals}), std::as_bytes(std::span{row.desired.reals})),
            "Unchanged durable record operation");
        used[row.field] = true;
        used_owners[row.owner] = true;
        w.u32(row.owner);
        w.u32(row.field);
        record_values(w, field, row.expected, prior_cells);
        record_values(w, field, row.desired, prior_cells);
    }
    require_with_context(std::ranges::all_of(std::span{used}.first(value.record_fields.size()), [](bool present) { return present; }),
        "Unused durable record descriptor");
}

void read_workspace_records(Reader& r, WorkspaceObjectOperations& value)
{
    r.rows(value.record_fields, smalls::record_snapshot_batch_limit, 21, [&](auto& field) {
        r.string(field.schema, 256);
        r.string(field.field, 256);
        r.string(field.record_schema, 256);
        field.object_type = static_cast<ObjectType>(r.u8());
        field.total_limit = r.u32();
        read_record_columns(r, field.columns, smalls::DataValueType::resref);
    });
    r.rows(value.records, smalls::record_snapshot_batch_limit, 48, [&](auto& row) {
        row.owner = r.u32();
        row.field = r.u32();
        row.expected.count = r.u32();
        read_record_values(r, row.expected, propset_assignment_elements_limit);
        row.desired.count = r.u32();
        read_record_values(r, row.desired, propset_assignment_elements_limit);
    });
}
} // namespace nw::server::view_wire
