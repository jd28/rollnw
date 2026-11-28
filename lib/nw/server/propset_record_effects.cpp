#include "propset_assignments.hpp"

#include "../util/error_context.hpp"
#include "../util/utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace nw::server {
namespace {
void validate_pages(const PropsetManifest::RecordSchema& schema, const smalls::RecordPage& page,
    uint32_t limit, size_t& cells, size_t& bytes)
{
    require_with_context(page.schema == schema.name && page.columns.size() == schema.columns.size()
            && page.first == 0 && page.count == page.total && page.total <= limit && page.objects.empty(),
        "Record effect page differs from complete declared schema");
    const auto add = [&](size_t count) {
        require_with_context(count <= smalls::propset_snapshot_bytes_limit - bytes, "Record effects exceed 1 MiB");
        bytes += count;
    };
    add(sizeof(page) + page.schema.capacity() + page.columns.capacity() * sizeof(smalls::RecordColumn));
    std::array<size_t, 4> used{};
    const std::array sizes{page.integers.size(), page.reals.size(), page.booleans.size(), page.strings.size()};
    for (size_t i = 0; i < page.columns.size(); ++i) {
        const auto& actual = page.columns[i];
        const auto& declared = schema.columns[i];
        require_with_context(actual.name == declared.name && actual.declared_type == declared.declared_type
                && actual.element_type == declared.element_type && actual.type == declared.type
                && actual.fixed_array == declared.fixed_array && actual.extent == declared.extent,
            "Record effect column differs from declared schema");
        add(actual.name.capacity() + actual.declared_type.capacity() + actual.element_type.capacity() + 3);
        size_t index = 0;
        switch (actual.type) {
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
            require_with_context(false, "Unsupported record effect column");
        }
        const size_t count = size_t(page.count) * actual.extent;
        require_with_context(count <= propset_assignment_elements_limit - cells, "Record effects exceed 16384 combined cells");
        cells += count;
        require_with_context(actual.offset == used[index] && count <= sizes[index] - used[index], "Record effect column buffer mismatch");
        if (index == 3) {
            for (size_t s = 0; s < count; ++s) {
                const auto& text = page.strings[actual.offset + s];
                add(text.capacity() + 1);
                if (actual.type == smalls::DataValueType::resref) {
                    require_with_context(text.size() <= Resref::maximum_size && text.find('\0') == std::string::npos
                            && string::valid_utf8(text) && std::ranges::all_of(text, [](unsigned char c) { return ::tolower(c) == c; }),
                        "Invalid record effect resource reference");
                } else {
                    require_with_context(text.size() <= object_item_property_tag_limit
                            && text.find('\0') == std::string::npos && string::valid_utf8(text),
                        "Invalid record effect string");
                }
            }
        }
        used[index] += count;
    }
    require_with_context(used == sizes, "Unused record effect values");
    add(page.integers.capacity() * sizeof(int32_t) + page.reals.capacity() * sizeof(float)
        + page.booleans.capacity() + page.strings.capacity() * sizeof(std::string));
    require_with_context(std::ranges::all_of(page.reals, [](float v) { return std::isfinite(v); })
            && std::ranges::all_of(page.booleans, [](uint8_t v) { return v <= 1; }),
        "Invalid record effect numeric values");
}

bool pack_records(const PropsetBindings& bindings, const PropsetRecordAssignmentBatch& input,
    PropsetRecordAssignmentBatch& output, std::string& error, bool reverse)
{
    ERRARE("[server/record-effects] world={} generation={} fields={} inverse={}", input.world, input.generation, input.fields.size(), reverse);
    try {
        const auto& manifest = bindings.manifest();
        require_with_context(input.world && input.generation && input.world == manifest.world && input.generation == manifest.generation,
            "Record effects have stale epoch");
        require_with_context(input.fields.size() <= smalls::record_snapshot_batch_limit, "Record effects exceed 16 fields");
        size_t cells = 0, bytes = 0;
        for (size_t i = 0; i < input.fields.size(); ++i) {
            const auto& row = input.fields[i];
            const auto& target = row.target;
            ERRARE("[server/record-effects] row={} owner={} schema={} field={}", i, target.owner.to_ull(), target.schema, target.field);
            require_with_context(target.schema && target.schema <= manifest.schemas.size(), "Unknown record effect schema");
            const auto& schema = manifest.schemas[target.schema - 1];
            require_with_context(target.field && target.field <= schema.fields.size() && target.owner.id != object_invalid
                    && target.owner.version != ObjectHandle::max_version && target.owner.type > ObjectType::invalid && target.owner.type <= ObjectType::player,
                "Invalid record effect field or owner");
            require_with_context(schema.object_type == ObjectType::invalid || schema.object_type == target.owner.type
                    || (schema.object_type == ObjectType::creature && target.owner.type == ObjectType::player),
                "Record effect owner restriction mismatch");
            const auto& field = schema.fields[target.field - 1];
            require_with_context(field.shape == smalls::PropsetFieldShape::record_array && field.record && field.record <= manifest.record_schemas.size()
                    && bindings.assignment_allowed(target.schema, target.field),
                "Record effect field is not assignable");
            require_with_context(row.version && row.version < INT64_MAX, "Record effect revision cannot advance");
            require_with_context(std::ranges::none_of(std::span{input.fields}.first(i), [&](const auto& prior) { return prior.target == target; }),
                "Repeated record effect target");
            for (const auto* page : {&row.expected, &row.desired}) {
                validate_pages(manifest.record_schemas[field.record - 1], *page, field.total_limit, cells, bytes);
            }
            require_with_context(row.expected != row.desired
                    || !std::ranges::equal(std::as_bytes(std::span{row.expected.reals}), std::as_bytes(std::span{row.desired.reals})),
                "Record effects must contain changed fields only");
        }
        auto staged = input;
        if (reverse) {
            for (auto& row : staged.fields) {
                std::swap(row.expected, row.desired);
                ++row.version;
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
} // namespace

bool forward_propset_record_assignments(const PropsetBindings& bindings, const PropsetRecordAssignmentBatch& input,
    PropsetRecordAssignmentBatch& output, std::string& error)
{
    return pack_records(bindings, input, output, error, false);
}
bool reverse_propset_record_assignments(const PropsetBindings& bindings, const PropsetRecordAssignmentBatch& input,
    PropsetRecordAssignmentBatch& output, std::string& error)
{
    return pack_records(bindings, input, output, error, true);
}
} // namespace nw::server
