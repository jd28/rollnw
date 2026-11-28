#include "workspace_intents.hpp"

#include "../i18n/Language.hpp"
#include "../objects/AreaMembership.hpp"
#include "../resources/assets.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "protocol.hpp"
#include "view_data.hpp"
#include "workspace_files.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <type_traits>

namespace nw::server {
namespace {

void valid_version(uint64_t version)
{
    require_with_context(version && version <= INT64_MAX, "Invalid intent slot version");
}

struct Owners {
    std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> rows{};
    size_t count = 0;
    void add(ObjectHandle owner)
    {
        require_with_context(owner.id != object_invalid && owner.version != ObjectHandle::max_version
                && owner.type > ObjectType::invalid && owner.type <= ObjectType::player,
            "Invalid intent owner handle shape");
        const auto present = std::span{rows}.first(count);
        if (std::ranges::find(present, owner) != present.end()) { return; }
        require_with_context(count < rows.size(), "Intent exceeds 16 combined owners");
        rows[count++] = owner;
    }
};

template <typename Columns>
size_t validate_primitives(const Columns& input, Owners& owners)
{
    require_with_context(input.fields.size() <= smalls::propset_snapshot_fields_limit
            && input.versions.size() <= propset_assignment_elements_limit
            && input.elements.size() <= propset_assignment_elements_limit,
        "Intent primitive selections exceed limits");
    const std::array before{input.expected.integers.size(), input.expected.reals.size(), input.expected.booleans.size()};
    const auto& desired = [&]() -> const PropsetAssignmentValues& {
        if constexpr (requires { input.desired; }) {
            return input.desired;
        } else {
            return input.expected;
        }
    }();
    const std::array after{desired.integers.size(), desired.reals.size(), desired.booleans.size()};
    require_with_context(input.expected.resources.empty() && desired.resources.empty(),
        "Primitive intents do not accept resource columns");
    require_with_context(before == after && std::ranges::all_of(before, [](size_t size) { return size <= propset_assignment_elements_limit; }),
        "Intent primitive columns differ or exceed limits");
    std::array<size_t, 3> used{};
    size_t total = 0;
    for (size_t i = 0; i < input.fields.size(); ++i) {
        const auto& row = input.fields[i];
        ERRARE("[server/intents] primitive row={} owner={} schema={} field={}", i, row.target.owner.to_ull(), row.target.schema, row.target.field);
        owners.add(row.target.owner);
        const auto column = static_cast<size_t>(row.primitive);
        require_with_context(row.target.schema && row.target.field && column < used.size()
                && row.present && row.count && row.total <= smalls::propset_snapshot_array_limit
                && row.first <= row.total && row.count <= row.total - row.first
                && row.count <= propset_assignment_elements_limit - total,
            "Invalid intent primitive field shape");
        if (input.elements.empty()) {
            require_with_context(row.count <= smalls::propset_snapshot_page_limit, "Intent range exceeds 128 elements");
        } else {
            require_with_context(row.first == 0 && total <= input.elements.size() && row.count <= input.elements.size() - total,
                "Intent indexed groups must use packed indices and first=0");
            const auto indices = std::span{input.elements}.subspan(total, row.count);
            for (size_t index = 0; index < indices.size(); ++index) {
                require_with_context(indices[index] < row.total && (!index || indices[index - 1] < indices[index]),
                    "Intent indices must be increasing and within extent");
            }
        }
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = input.fields[j];
            require_with_context(prior.target != row.target || (input.elements.empty() && (prior.first + prior.count <= row.first || row.first + row.count <= prior.first)),
                "Repeated or overlapping intent primitive selection");
        }
        require_with_context(row.offset == used[column] && used[column] <= before[column] && row.count <= before[column] - used[column],
            "Intent primitive columns must be packed in row order");
        used[column] += row.count;
        total += row.count;
    }
    require_with_context(used == before && input.versions.size() == total
            && (input.elements.empty() || input.elements.size() == total),
        "Intent has unused primitive columns or mismatched versions/indices");
    for (const auto version : input.versions) {
        valid_version(version);
    }
    for (const auto* values : {&input.expected, &desired}) {
        require_with_context(std::ranges::all_of(values->reals, [](float value) { return std::isfinite(value); }), "Intent float values must be finite");
        require_with_context(std::ranges::all_of(values->booleans, [](uint8_t value) { return value <= 1; }), "Intent boolean values must be 0 or 1");
    }
    return 64 * input.fields.size() + 24 * total;
}

size_t validate_dependencies(const ObjectAssignmentBatch& input, Owners& owners)
{
    const auto& reads = input.dependencies;
    if (reads == PropsetReadDependencies{}) { return 0; }
    require_with_context(!reads.fields.empty() && reads.world == input.propsets.world && reads.generation == input.propsets.generation
            && input.arrays.fields.empty() && input.placements.empty() && input.tiles.fields.empty(),
        "Invalid dependency epochs or mutation families");
    const auto bytes = validate_primitives(reads, owners);
    require_with_context(reads.fields.size() <= smalls::propset_snapshot_fields_limit - input.propsets.fields.size()
            && reads.versions.size() <= propset_assignment_elements_limit - input.propsets.versions.size(),
        "Combined dependency/write limits exceeded");
    for (size_t i = 0; i < reads.fields.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            require_with_context(reads.fields[i].target != reads.fields[j].target, "Repeated dependency field");
        }
        for (const auto& write : input.propsets.fields) {
            require_with_context(reads.fields[i].target != write.target, "Dependency overlaps written field");
        }
    }
    return bytes + 32;
}

size_t validate_records(const ObjectAssignmentBatch& input, Owners& owners)
{
    const auto& records = input.records;
    if (records.fields.empty()) {
        require_with_context(!records.world && !records.generation, "Empty record assignments contain unused epoch");
        return 0;
    }
    require_with_context(records.world == input.propsets.world && records.generation == input.propsets.generation,
        "Record assignment epoch differs from intent");
    require_with_context(records.fields.size() <= smalls::record_snapshot_batch_limit
            && records.fields.size() + input.propsets.fields.size() + input.arrays.fields.size() + input.dependencies.fields.size() <= smalls::propset_snapshot_fields_limit,
        "Record assignments exceed combined field limit");
    require_with_context(input.tiles.fields.empty() && input.placements.empty(), "Records cannot mix with tile or inventory placement edits");
    size_t cells = input.propsets.versions.size() * 2 + input.dependencies.versions.size();
    for (const auto* side : {&input.arrays.expected, &input.arrays.desired}) {
        cells += side->integers.size() + side->reals.size() + side->booleans.size() + side->resources.size();
    }
    require_with_context(cells <= propset_assignment_elements_limit, "Record combined value limit exceeded");
    size_t bytes = 4;
    const auto text = [&](std::string_view value, size_t limit, bool empty = false) {
        require_with_context((empty || !value.empty()) && value.size() <= limit && value.find('\0') == value.npos && string::valid_utf8(value), "Invalid record assignment text");
        require_with_context(value.size() + 4 <= workspace_operation_limit - bytes, "Record assignment byte limit exceeded");
        bytes += value.size() + 4;
    };
    for (size_t i = 0; i < records.fields.size(); ++i) {
        const auto& row = records.fields[i];
        owners.add(row.target.owner);
        valid_version(row.version);
        require_with_context(row.target.schema && row.target.field, "Invalid record assignment target");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(records.fields[j].target != row.target, "Repeated record assignment target");
        }
        for (const auto& field : input.propsets.fields) {
            require_with_context(field.target != row.target, "Record overlaps primitive assignment");
        }
        for (const auto& field : input.arrays.fields) {
            require_with_context(field.target != row.target, "Record overlaps array assignment");
        }
        for (const auto& field : input.dependencies.fields) {
            require_with_context(field.target != row.target, "Record overlaps dependency");
        }
        const auto& layout = row.expected;
        require_with_context(!layout.columns.empty() && layout.columns.size() <= smalls::record_snapshot_fields_limit
                && row.desired.schema == layout.schema && row.desired.columns.size() == layout.columns.size(),
            "Record assignment layouts differ");
        text(layout.schema, 256);
        bytes += 28;
        for (size_t c = 0; c < layout.columns.size(); ++c) {
            const auto& column = layout.columns[c];
            text(column.name, 256);
            text(column.declared_type, 256);
            text(column.element_type, 256);
            require_with_context(column.extent && column.extent <= smalls::record_snapshot_page_limit
                    && (column.fixed_array || column.extent == 1)
                    && (column.type == smalls::DataValueType::integer || column.type == smalls::DataValueType::floating
                        || column.type == smalls::DataValueType::boolean || column.type == smalls::DataValueType::resref
                        || column.type == smalls::DataValueType::string),
                "Invalid record column type or extent");
            for (size_t j = 0; j < c; ++j) {
                require_with_context(layout.columns[j].name != column.name, "Repeated record column name");
            }
            bytes += 6;
        }
        for (const auto* page : {&row.expected, &row.desired}) {
            require_with_context(page->first == 0 && page->total == page->count && page->count <= smalls::record_snapshot_rows_limit && page->objects.empty(), "Record assignments require complete flat pages");
            std::array<size_t, 4> used{};
            const std::array sizes{page->integers.size(), page->reals.size(), page->booleans.size(), page->strings.size()};
            for (size_t c = 0; c < layout.columns.size(); ++c) {
                const auto& expected = layout.columns[c];
                const auto& actual = page->columns[c];
                require_with_context(actual.name == expected.name && actual.declared_type == expected.declared_type && actual.element_type == expected.element_type
                        && actual.type == expected.type && actual.extent == expected.extent && actual.fixed_array == expected.fixed_array,
                    "Record column layout changed");
                const size_t kind = actual.type == smalls::DataValueType::integer ? 0 : actual.type == smalls::DataValueType::floating ? 1
                    : actual.type == smalls::DataValueType::boolean                                                                    ? 2
                                                                                                                                       : 3;
                const size_t count = size_t(page->count) * actual.extent;
                require_with_context(actual.offset == used[kind] && count <= sizes[kind] - used[kind]
                        && count <= propset_assignment_elements_limit - cells,
                    "Record column buffer or combined value limit mismatch");
                if (kind == 3) {
                    for (size_t s = 0; s < count; ++s) {
                        const auto& value = page->strings[actual.offset + s];
                        if (actual.type == smalls::DataValueType::resref) {
                            text(value, Resref::maximum_size, true);
                            require_with_context(Resref{value}.view() == value, "Record resource reference is not canonical");
                        } else {
                            text(value, object_item_property_tag_limit, true);
                        }
                    }
                }
                used[kind] += count;
                cells += count;
            }
            require_with_context(used == sizes, "Unused record assignment values");
            require_with_context(std::ranges::all_of(page->reals, [](float v) { return std::isfinite(v); })
                    && std::ranges::all_of(page->booleans, [](uint8_t v) { return v <= 1; }),
                "Invalid record scalar values");
            bytes += 20 + page->integers.size() * 4 + page->reals.size() * 4 + page->booleans.size();
            require_with_context(bytes <= workspace_operation_limit, "Record assignment byte limit exceeded");
        }
    }
    return bytes;
}

size_t validate_arrays(const ObjectAssignmentBatch& input, Owners& owners)
{
    const auto& arrays = input.arrays;
    const auto empty_values = [](const auto& values) { return values.integers.empty() && values.reals.empty() && values.booleans.empty() && values.resources.empty(); };
    if (arrays.fields.empty()) {
        require_with_context(!arrays.world && !arrays.generation && empty_values(arrays.expected) && empty_values(arrays.desired),
            "Empty array assignments contain unused epoch or values");
        return 0;
    }
    require_with_context(arrays.world == input.propsets.world && arrays.generation == input.propsets.generation,
        "Array assignment epoch differs from intent");
    require_with_context(arrays.fields.size() <= smalls::propset_snapshot_fields_limit - input.propsets.fields.size(),
        "Combined array and primitive fields exceed 128");
    require_with_context(input.tiles.fields.empty() && input.placements.empty(), "Arrays cannot mix with tile or inventory placement edits");
    const std::array before{arrays.expected.integers.size(), arrays.expected.reals.size(), arrays.expected.booleans.size(), arrays.expected.resources.size()};
    const std::array after{arrays.desired.integers.size(), arrays.desired.reals.size(), arrays.desired.booleans.size(), arrays.desired.resources.size()};
    size_t total = input.propsets.versions.size() * 2;
    for (const auto& counts : {before, after}) {
        for (const auto count : counts) {
            require_with_context(total <= propset_assignment_elements_limit && count <= propset_assignment_elements_limit - total,
                "Combined array and primitive values exceed 16384");
            total += count;
        }
    }
    std::array<size_t, 4> used_before{}, used_after{};
    for (size_t i = 0; i < arrays.fields.size(); ++i) {
        const auto& row = arrays.fields[i];
        owners.add(row.target.owner);
        const auto column = static_cast<size_t>(row.primitive);
        require_with_context(row.target.schema && row.target.field && column < before.size(), "Invalid array field identity or primitive");
        valid_version(row.version);
        require_with_context(row.before_offset == used_before[column] && row.after_offset == used_after[column]
                && row.before_count <= before[column] - used_before[column] && row.after_count <= after[column] - used_after[column],
            "Array columns must be complete and packed in row order");
        used_before[column] += row.before_count;
        used_after[column] += row.after_count;
        for (size_t j = 0; j < i; ++j) {
            require_with_context(arrays.fields[j].target != row.target, "Repeated whole-array target");
        }
        for (const auto& field : input.propsets.fields) {
            require_with_context(field.target != row.target, "Whole-array and element targets overlap");
        }
    }
    require_with_context(used_before == before && used_after == after, "Unused array value columns");
    for (const auto* values : {&arrays.expected, &arrays.desired}) {
        require_with_context(std::ranges::all_of(values->reals, [](float value) { return std::isfinite(value); }), "Array float values must be finite");
        require_with_context(std::ranges::all_of(values->booleans, [](uint8_t value) { return value <= 1; }), "Array boolean values must be 0 or 1");
    }
    size_t owned = arrays.fields.size() * sizeof(PropsetArrayAssignmentField);
    size_t text_bytes = 0;
    const auto charge = [&](size_t count, size_t width) {
        require_with_context(count <= (smalls::propset_snapshot_bytes_limit - owned) / width, "Array intent values exceed 1 MiB");
        owned += count * width;
    };
    for (const auto* values : {&arrays.expected, &arrays.desired}) {
        charge(values->integers.size(), sizeof(int32_t));
        charge(values->reals.size(), sizeof(float));
        charge(values->booleans.size(), sizeof(uint8_t));
        charge(values->resources.size(), sizeof(std::string));
        for (const auto& value : values->resources) {
            require_with_context(value.size() <= Resref::maximum_size && value.find('\0') == std::string::npos
                    && string::valid_utf8(value),
                "Invalid array intent resource reference");
            charge(value.size() + 1, 1);
            text_bytes += value.size() + 4;
        }
    }
    return 64 + arrays.fields.size() * 41 + total * 4 + text_bytes;
}

size_t validate_texts(const ObjectAssignmentBatch& input, Owners& owners)
{
    require_with_context(input.localized.size() <= object_locstring_batch_limit
            && input.strrefs.size() <= object_locstring_batch_limit - input.localized.size()
            && input.strings.size() <= object_locstring_batch_limit - input.localized.size() - input.strrefs.size(),
        "Intent text selectors exceed limit");
    size_t before = 0, after = 0;
    for (size_t i = 0; i < input.localized.size(); ++i) {
        const auto& row = input.localized[i];
        ERRARE("[server/intents] text row={} owner={} field={} translation={}", i, row.target.owner.to_ull(), row.target.field, row.target.translation);
        owners.add(row.target.owner);
        require_with_context(row.target.field && row.target.translation != UINT32_MAX, "Invalid intent localized selector");
        const auto [language, feminine] = Language::to_base_id(row.target.translation);
        require_with_context(!Language::to_string(language).empty() && (!feminine || Language::has_feminine(language))
                && Language::to_runtime_id(language, feminine) == row.target.translation,
            "Invalid intent translation selector");
        valid_version(row.version);
        require_with_context((row.expected_present || row.expected.empty()) && (row.desired_present || row.desired.empty()),
            "Absent intent text must contain empty bytes");
        for (const auto value : {std::string_view{row.expected}, std::string_view{row.desired}}) {
            require_with_context(value.size() <= object_locstring_text_limit && value.find('\0') == std::string_view::npos && string::valid_utf8(value),
                "Intent text must be UTF-8 without NUL and at most 16 KiB");
        }
        require_with_context(row.expected.size() <= object_locstring_bytes_limit - before && row.desired.size() <= object_locstring_bytes_limit - after,
            "Intent text bytes exceed 1 MiB per side");
        before += row.expected.size();
        after += row.desired.size();
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input.localized[j].target != row.target, "Repeated intent localized selector");
        }
    }
    for (size_t i = 0; i < input.strrefs.size(); ++i) {
        const auto& row = input.strrefs[i];
        owners.add(row.target.owner);
        require_with_context(row.target.field, "Invalid intent StrRef field");
        valid_version(row.version);
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input.strrefs[j].target != row.target, "Repeated intent StrRef selector");
        }
    }
    for (size_t i = 0; i < input.strings.size(); ++i) {
        const auto& row = input.strings[i];
        ERRARE("[server/intents] plain text row={} owner={} field={}", i, row.target.owner.to_ull(), row.target.field);
        owners.add(row.target.owner);
        require_with_context(row.target.field, "Invalid intent plain-string field");
        valid_version(row.version);
        for (const auto value : {std::string_view{row.expected}, std::string_view{row.desired}}) {
            require_with_context(value.size() <= object_locstring_text_limit && value.find('\0') == value.npos && string::valid_utf8(value),
                "Intent plain string must be UTF-8 without NUL and at most 16 KiB");
        }
        require_with_context(row.expected.size() <= object_locstring_bytes_limit - before && row.desired.size() <= object_locstring_bytes_limit - after,
            "Intent text bytes exceed 1 MiB per side");
        before += row.expected.size();
        after += row.desired.size();
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input.strings[j].target != row.target, "Repeated intent plain-string selector");
        }
        for (const auto& other : input.localized) {
            require_with_context(other.target.owner != row.target.owner || other.target.field != row.target.field,
                "Intent field mixes plain and localized storage");
        }
        for (const auto& other : input.strrefs) {
            require_with_context(other.target != row.target, "Intent field mixes plain and StrRef storage");
        }
    }
    return before + after + 64 * (input.localized.size() + input.strrefs.size() + input.strings.size());
}

size_t validate_spatial(const ObjectAssignmentBatch& input, Owners& owners)
{
    require_with_context(input.spatial.size() <= object_spatial_slots_limit, "Intent spatial selectors exceed limit");
    for (size_t i = 0; i < input.spatial.size(); ++i) {
        const auto& row = input.spatial[i];
        ERRARE("[server/intents] spatial={} owner={} field={}", i, row.target.owner.to_ull(), uint32_t(row.target.field));
        owners.add(row.target.owner);
        require_with_context(row.target.field <= ObjectSpatialField::scale, "Invalid intent spatial field");
        valid_version(row.version);
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.target != input.spatial[j].target, "Repeated intent spatial selector");
        }
        for (int component = 0; component < 3; ++component) {
            require_with_context(std::isfinite(row.expected[component]) && std::isfinite(row.desired[component]), "Intent spatial values must be finite");
            require_with_context(row.target.field != ObjectSpatialField::scale || (row.expected[component] > 0 && row.desired[component] > 0),
                "Intent spatial scale must be positive");
        }
    }
    return 4 + 41 * input.spatial.size();
}

size_t validate_spawns(const ObjectAssignmentBatch& input, Owners& owners)
{
    require_with_context(input.spawns.size() <= object_spawn_owners_limit, "Intent spawn owners exceed limit");
    size_t bytes = 4;
    for (size_t i = 0; i < input.spawns.size(); ++i) {
        const auto& row = input.spawns[i];
        ERRARE("[server/intents] spawn={} owner={}", i, row.target.to_ull());
        owners.add(row.target);
        require_with_context(row.version && row.version <= INT64_MAX, "Invalid spawn slot version");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.target != input.spawns[j].target, "Repeated intent spawn owner");
        }
        bytes += 24;
        for (const auto* side : {&row.expected, &row.desired}) {
            require_with_context(side->size() <= object_spawn_points_limit, "Intent spawn points exceed limit");
            bytes += side->size() * 16;
            for (const auto& point : *side) {
                require_with_context(std::isfinite(point.position.x) && std::isfinite(point.position.y)
                        && std::isfinite(point.position.z) && std::isfinite(point.orientation),
                    "Intent spawn values must be finite");
            }
        }
    }
    return bytes;
}

size_t validate_variables(const ObjectAssignmentBatch& input, Owners& owners)
{
    require_with_context(input.variables.size() <= scalar_variable_page_limit, "Intent variable slots exceed limit");
    size_t bytes = 4;
    for (size_t i = 0; i < input.variables.size(); ++i) {
        const auto& row = input.variables[i];
        const auto& values = row.values;
        ERRARE("[server/intents] variable={} owner={} name='{}'", i, row.owner.to_ull(), std::string_view{values.expected.name});
        owners.add(row.owner);
        valid_version(row.version);
        require_with_context(valid_scalar_variable_selection({row.owner})
                && values.expected.name == values.desired.name && values.expected.type == values.desired.type
                && values.expected.type >= ScalarVariableType::integer && values.expected.type <= ScalarVariableType::string,
            "Invalid intent variable identity");
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = input.variables[j];
            require_with_context(prior.owner != row.owner || prior.values.expected.name != values.expected.name
                    || prior.values.expected.type != values.expected.type,
                "Repeated intent variable slot");
        }
        for (const auto* side : {&values.expected, &values.desired}) {
            const bool present = side == &values.expected ? values.expected_present : values.desired_present;
            for (const auto text : {std::string_view{side->name}, std::string_view{side->string}}) {
                require_with_context(text.size() <= scalar_variable_text_limit && text.find('\0') == text.npos && string::valid_utf8(text),
                    "Intent variable text must be UTF-8 without NUL and at most 16 KiB");
                require_with_context(text.size() <= scalar_variable_bytes_limit - bytes, "Intent variable bytes exceed limit");
                bytes += text.size();
            }
            require_with_context((present && side->type == ScalarVariableType::integer) || side->integer == 0,
                "Inactive intent variable integer must be zero");
            require_with_context(std::isfinite(side->floating)
                    && ((present && side->type == ScalarVariableType::floating) || std::bit_cast<uint32_t>(side->floating) == 0),
                "Invalid intent variable float");
            require_with_context((present && side->type == ScalarVariableType::string) || side->string.empty(),
                "Inactive intent variable string must be empty");
        }
        require_with_context(40 <= scalar_variable_bytes_limit - bytes, "Intent variable bytes exceed limit");
        bytes += 40;
    }
    return bytes;
}

size_t validate_placements(const ObjectAssignmentBatch& input, Owners& owners)
{
    require_with_context(input.placements.size() <= inventory_placement_rows_limit, "Intent placement rows exceed limit");
    require_with_context(input.placements.empty() || (input.propsets.fields.empty() && input.localized.empty() && input.strrefs.empty() && input.strings.empty() && input.spatial.empty() && input.spawns.empty() && input.variables.empty()),
        "Mixed placement intents are unsupported");
    for (size_t i = 0; i < input.placements.size(); ++i) {
        const auto& row = input.placements[i];
        owners.add(row.target.owner);
        valid_version(row.version);
        require_with_context((row.target.owner.type == ObjectType::creature || row.target.owner.type == ObjectType::item || row.target.owner.type == ObjectType::placeable)
                && row.target.item.id != object_invalid && row.target.item.version != ObjectHandle::max_version
                && row.target.item.type == ObjectType::item && row.target.owner != row.target.item
                && row.expected.valid() && row.desired.valid()
                && ((!row.expected.equipped() && !row.desired.equipped()) || row.target.owner.type == ObjectType::creature),
            "Invalid placement intent owner/item");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input.placements[j].target.item != row.target.item, "Repeated placement intent item");
        }
    }
    return input.placements.size() * 34;
}

template <typename Rows, typename Target>
size_t validate_tile_targets(std::span<const TileGridIdentity> grids, const Rows& fields, Owners& owners, Target target)
{
    require_with_context(fields.size() <= tile_assignment_fields_limit && !fields.empty()
            && !grids.empty() && grids.size() <= area_tile_field_owners_limit,
        "Tile selection counts are invalid");
    std::array<bool, area_tile_field_owners_limit> used{};
    size_t bytes = 8 + fields.size() * 12;
    for (size_t i = 0; i < grids.size(); ++i) {
        const auto& grid = grids[i];
        owners.add(grid.owner);
        require_with_context(grid.owner.type == ObjectType::area && grid.width > 0 && grid.height > 0
                && uint64_t(grid.width) * uint64_t(grid.height) <= view_cells_limit
                && (i == 0 || grids[i - 1].owner < grid.owner),
            "Invalid or unordered tile grid");
        const auto name = grid.tileset.view();
        require_with_context(name.size() <= Resref::maximum_size && name.find('\0') == name.npos && string::valid_utf8(name),
            "Tile grid tileset must be bounded UTF-8 without NUL");
        bytes += 20 + name.size();
    }
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto row = target(fields[i]);
        const auto grid = std::ranges::lower_bound(grids, row.owner, {}, &TileGridIdentity::owner);
        require_with_context(grid != grids.end() && grid->owner == row.owner && row.field
                && row.tile < uint64_t(grid->width) * uint64_t(grid->height)
                && (i == 0 || target(fields[i - 1]) < row),
            "Invalid or unordered tile field target");
        used[grid - grids.begin()] = true;
    }
    require_with_context(std::ranges::all_of(std::span{used}.first(grids.size()), [](bool value) { return value; }),
        "Unused tile grid");
    return bytes;
}

size_t validate_tiles(const ObjectAssignmentBatch& input, Owners& owners)
{
    const auto& tiles = input.tiles;
    if (tiles.fields.empty()) {
        require_with_context(!tiles.world && !tiles.generation && tiles.grids.empty(), "Empty tile batch carries metadata");
        return 0;
    }
    require_with_context(tiles.world == input.propsets.world && tiles.generation == input.propsets.generation
            && tiles.fields.size() <= tile_assignment_fields_limit && !tiles.grids.empty()
            && tiles.grids.size() <= area_tile_field_owners_limit,
        "Tile batch epochs or counts are invalid");
    require_with_context(input.propsets.fields.empty() && input.localized.empty() && input.strrefs.empty()
            && input.strings.empty() && input.spatial.empty() && input.spawns.empty() && input.variables.empty() && input.placements.empty(),
        "Mixed tile assignment families are unsupported");
    for (const auto& row : tiles.fields) {
        valid_version(row.version);
    }
    return validate_tile_targets(tiles.grids, tiles.fields, owners, [](const auto& row) { return row.target; })
        + tiles.fields.size() * 16;
}

template <typename Row>
void validate_member_targets(std::span<const Row> input, Owners& owners)
{
    require_with_context(!input.empty() && input.size() <= 128, "Removal requires 1..128 targets");
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& row = input[i];
        owners.add(row.area);
        require_with_context(row.area.type == ObjectType::area
                && row.object.id != object_invalid && row.object.version != ObjectHandle::max_version
                && area_membership_index(row.object.type) < area_membership_types.size(),
            "Invalid removal target");
        if (i) {
            const auto& prior = input[i - 1];
            require_with_context(prior.area < row.area || (prior.area == row.area && prior.object < row.object),
                "Removal targets must be sorted and unique");
        }
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input[j].object != row.object, "Repeated removal child");
        }
    }
}

void validate_removals(std::span<const WorkspaceMemberComparison> input, Owners& owners)
{
    validate_member_targets(input, owners);
    for (const auto& row : input) {
        require_with_context(row.version > 0 && row.version < UINT64_MAX, "Invalid removal collection revision");
        require_with_context(row.digest.size() == 64 && std::ranges::all_of(row.digest, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }),
            "Removal subtree digest is not canonical SHA-256");
    }
}

size_t validate(const WorkspaceIntent& input)
{
    require_with_context(input.kind == WorkspaceIntentKind::assign || input.assignments.records == PropsetRecordAssignmentBatch{}, "Only assignment intents can carry records");
    require_with_context(input.kind == WorkspaceIntentKind::assign || input.assignments.dependencies == PropsetReadDependencies{}, "Only assignment intents can carry dependencies");
    require_with_context(input.store_token.size() == 64 && std::ranges::all_of(input.store_token, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })
            && input.stream > 0 && input.sequence > 0 && input.sequence < INT64_MAX,
        "Invalid intent workspace identity");
    require_with_context(input.assignments.propsets.world && input.assignments.propsets.generation, "Intent requires world and schema generation");
    Owners owners;
    size_t bytes = 256 + validate_primitives(input.assignments.propsets, owners) + validate_dependencies(input.assignments, owners) + validate_arrays(input.assignments, owners) + validate_records(input.assignments, owners) + validate_texts(input.assignments, owners) + validate_spatial(input.assignments, owners) + validate_spawns(input.assignments, owners) + validate_variables(input.assignments, owners) + validate_placements(input.assignments, owners) + validate_tiles(input.assignments, owners);
    require_with_context(input.discards.size() <= object_history_entries_limit, "Intent history discards exceed limit");
    const auto& selected = input.compensation;
    if (input.kind == WorkspaceIntentKind::assign || input.kind == WorkspaceIntentKind::remove_members || input.kind == WorkspaceIntentKind::duplicate_members || input.kind == WorkspaceIntentKind::place_members || input.kind == WorkspaceIntentKind::resource_records || input.kind == WorkspaceIntentKind::equip_items || input.kind == WorkspaceIntentKind::remove_container_items || input.kind == WorkspaceIntentKind::place_container_items) {
        require_with_context(selected.reference.stream == 0 && selected.reference.operation == 0 && selected.transition == 0
                && selected.phase == ObjectHistoryPhase::applied,
            "Assignment intent cannot carry compensation");
        for (size_t i = 0; i < input.discards.size(); ++i) {
            const auto& discard = input.discards[i];
            require_with_context(discard.stream == input.stream && discard.operation > 0 && discard.operation < input.sequence,
                "Intent discard must select an earlier operation in its stream");
            require_with_context(std::ranges::find(std::span{input.discards}.first(i), discard) == std::span{input.discards}.first(i).end(),
                "Repeated intent history discard");
        }
    } else {
        require_with_context(input.kind == WorkspaceIntentKind::compensate && owners.count == 0 && input.discards.empty(),
            "Invalid compensation intent payload");
        require_with_context(selected.reference.stream == input.stream && selected.reference.operation > 0
                && selected.reference.operation <= selected.transition && selected.transition < input.sequence
                && (selected.phase == ObjectHistoryPhase::applied || selected.phase == ObjectHistoryPhase::undone),
            "Invalid compensation intent selection");
    }
    if (input.kind == WorkspaceIntentKind::remove_members || input.kind == WorkspaceIntentKind::duplicate_members) {
        const auto& a = input.assignments;
        require_with_context(a.arrays.fields.empty() && a.propsets.fields.empty() && a.localized.empty() && a.strrefs.empty() && a.strings.empty()
                && a.spatial.empty() && a.spawns.empty() && a.variables.empty() && a.placements.empty()
                && !input.members.empty() && input.members.size() <= 128,
            "Removal requires 1..128 members and only optional tile assignments");
        if (input.kind == WorkspaceIntentKind::duplicate_members) {
            require_with_context(a.tiles.fields.empty() && a.tiles.grids.empty(), "Duplicate cannot carry tile assignments");
            require_with_context(std::ranges::all_of(input.members, [&](const auto& row) { return row.area == input.members.front().area; }),
                "Duplicate requires one Area");
            auto ordered = input.members;
            std::ranges::sort(ordered, {}, [](const auto& row) { return std::tie(row.area, row.object); });
            validate_removals(ordered, owners);
        } else {
            validate_removals(input.members, owners);
        }
    } else {
        require_with_context(input.members.empty(), "Non-lifecycle intent carries membership rows");
    }
    if (input.kind == WorkspaceIntentKind::place_members) {
        require_with_context(owners.count == 0 && input.drop.preview > 0 && input.drop.preview <= INT64_MAX
                && input.drop.area.type == ObjectType::area && !input.drop.poses.empty() && input.drop.poses.size() <= 4,
            "Placement requires a preview, Area and 1..4 exclusive poses");
        owners.add(input.drop.area);
        const auto finite = [](glm::vec3 value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
        for (const auto& pose : input.drop.poses) {
            require_with_context(finite(pose.position) && finite(pose.orientation) && finite(pose.scale)
                    && pose.scale.x > 0 && pose.scale.y > 0 && pose.scale.z > 0,
                "Placement pose requires finite values and positive scale");
            require_with_context(pose.points.empty() || (pose.points.size() >= 3 && pose.points.size() <= 1024),
                "Placement polygon requires 3..1024 points");
            for (const auto point : pose.points) {
                require_with_context(finite(point), "Placement polygon requires finite points");
            }
            bytes += 4 + pose.points.size() * 12;
        }
        bytes += 20 + input.drop.poses.size() * 36;
    } else {
        require_with_context(input.drop.preview == 0 && input.drop.area == ObjectHandle{} && input.drop.poses.empty(),
            "Non-placement intent carries a preview drop");
    }
    if (input.kind == WorkspaceIntentKind::resource_records) {
        require_with_context(owners.count == 0 && !input.resource_records.empty() && input.resource_records.size() <= 4
                && !input.resources.empty() && input.resources.size() <= 4,
            "Resource records require 1..4 exclusive destinations and sources");
        uint32_t consumed = 0;
        for (size_t i = 0; i < input.resource_records.size(); ++i) {
            const auto& row = input.resource_records[i];
            owners.add(row.target.owner);
            valid_version(row.version);
            require_with_context(row.target.schema && row.target.field && !row.action.empty() && row.action.size() <= 256
                    && row.action.find('\0') == std::string::npos && string::valid_utf8(row.action),
                "Invalid resource record target or action name");
            require_with_context(row.first == consumed && row.count && row.count <= input.resources.size() - consumed,
                "Invalid resource record source partition");
            consumed += row.count;
            require_with_context(std::ranges::none_of(std::span{input.resource_records}.first(i), [&](const auto& prior) {
                return prior.target == row.target;
            }),
                "Duplicate resource record destination");
            bytes += 36 + row.action.size();
        }
        require_with_context(consumed == input.resources.size(), "Unconsumed resource record sources");
        for (const auto& row : input.resources) {
            require_with_context(!row.name.empty() && row.name.size() <= Resref::maximum_size
                    && row.name.find_first_of(std::string_view{"/\\\0", 3}) == std::string::npos && string::valid_utf8(row.name),
                "Invalid resource record source key");
            bytes += 8 + row.name.size();
        }
    } else {
        require_with_context(input.resource_records.empty() && input.resources.empty(), "Non-resource intent carries preparation rows");
    }
    if (input.kind == WorkspaceIntentKind::equip_items) {
        require_with_context(owners.count == 0 && !input.equipment.empty() && input.equipment.size() <= 18,
            "Equipment intent requires 1..18 exclusive actions");
        for (size_t i = 0; i < input.equipment.size(); ++i) {
            const auto& row = input.equipment[i];
            owners.add(row.creature);
            require_with_context(row.creature.type == ObjectType::creature && row.creature.id != object_invalid
                    && row.creature.version != ObjectHandle::max_version
                    && row.item.type == ObjectType::item && row.item.id != object_invalid
                    && row.item.version != ObjectHandle::max_version
                    && row.slot < 18
                    && (row.expected_equipped == ObjectHandle{}
                        || (row.expected_equipped.type == ObjectType::item && row.expected_equipped.id != object_invalid
                            && row.expected_equipped.version != ObjectHandle::max_version))
                    && (row.equip ? !row.has_cell : (row.expected_equipped == row.item && (row.has_cell || (!row.x && !row.y)))),
                "Invalid equipment intent action");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(input.equipment[j].creature != row.creature || input.equipment[j].slot != row.slot,
                    "Duplicate equipment intent slot");
                require_with_context(input.equipment[j].item != row.item, "Duplicate equipment intent item");
            }
        }
        bytes += 4 + input.equipment.size() * 31;
    } else {
        require_with_context(input.equipment.empty(), "Non-equipment intent carries equipment actions");
    }
    const auto valid_container_collection = [](ObjectType owner_type, WorkspaceCollection collection) {
        if (collection == WorkspaceCollection::inventory) {
            return owner_type == ObjectType::creature || owner_type == ObjectType::item || owner_type == ObjectType::placeable;
        }
        if (collection == WorkspaceCollection::equipment) {
            return owner_type == ObjectType::creature;
        }
        return collection >= WorkspaceCollection::store_armor && collection <= WorkspaceCollection::store_weapons
            && owner_type == ObjectType::store;
    };
    if (input.kind == WorkspaceIntentKind::remove_container_items) {
        require_with_context(owners.count == 0 && !input.container_removals.empty() && input.container_removals.size() <= inventory_placement_rows_limit,
            "Container removal intent requires 1..128 exclusive rows");
        for (size_t i = 0; i < input.container_removals.size(); ++i) {
            const auto& row = input.container_removals[i];
            owners.add(row.owner);
            const bool store_auto = row.owner.type == ObjectType::store && row.collection == WorkspaceCollection::root;
            require_with_context(row.owner.id != object_invalid && row.owner.version != ObjectHandle::max_version
                    && (store_auto || valid_container_collection(row.owner.type, row.collection))
                    && row.item.type == ObjectType::item && row.item.id != object_invalid
                    && row.item.version != ObjectHandle::max_version
                    && (row.collection == WorkspaceCollection::equipment
                            ? (row.equip_slot < 18 && row.x == 0 && row.y == 0)
                            : row.equip_slot == inventory_slot_grid),
                "Invalid container removal row");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(input.container_removals[j].item != row.item, "Repeated item in container removal intent");
            }
            bytes += 22;
        }
    } else {
        require_with_context(input.container_removals.empty(), "Non-container-removal intent carries removal rows");
    }
    if (input.kind == WorkspaceIntentKind::place_container_items) {
        require_with_context(owners.count == 0 && !input.container_placements.empty() && input.container_placements.size() <= inventory_placement_rows_limit,
            "Container placement intent requires 1..128 exclusive rows");
        for (const auto& row : input.container_placements) {
            owners.add(row.owner);
            require_with_context(row.owner.id != object_invalid && row.owner.version != ObjectHandle::max_version
                    && valid_container_collection(row.owner.type, row.collection)
                    && (row.collection == WorkspaceCollection::equipment
                            ? (row.equip_slot < 18 && row.x == 0 && row.y == 0 && !row.infinite)
                            : (row.equip_slot == inventory_slot_grid
                                  && (row.collection >= WorkspaceCollection::store_armor || !row.infinite)))
                    && !row.resref.empty() && row.resref.size() <= Resref::maximum_size
                    && Resref{row.resref}.view() == row.resref,
                "Invalid container placement row");
            bytes += 20 + row.resref.size();
        }
    } else {
        require_with_context(input.container_placements.empty(), "Non-container-placement intent carries placement rows");
    }
    bytes += 96 * input.members.size();
    bytes += 16 * input.discards.size();
    require_with_context(bytes <= workspace_operation_limit, "Canonical intent exceeds 4 MiB");
    return bytes;
}

// Identity and peer messages share this representation and shape validation.
struct Encoding {
    std::string bytes;
    size_t limit = workspace_operation_limit;
    void integer(uint64_t value, unsigned width)
    {
        require_with_context(width <= limit - bytes.size(), "Workspace intent exceeds encoding byte limit");
        for (unsigned i = 0; i < width; ++i) {
            bytes.push_back(static_cast<char>((value >> (i * 8)) & 0xff));
        }
    }
    void text(std::string_view value)
    {
        integer(value.size(), 4);
        require_with_context(value.size() <= limit - bytes.size(), "Workspace intent exceeds encoding byte limit");
        bytes.append(value);
    }
    template <typename Values>
    void values(const Values& input)
    {
        integer(input.integers.size(), 4);
        for (const auto value : input.integers) {
            integer(static_cast<uint32_t>(value), 4);
        }
        integer(input.reals.size(), 4);
        for (const auto value : input.reals) {
            integer(std::bit_cast<uint32_t>(value), 4);
        }
        integer(input.booleans.size(), 4);
        for (const auto value : input.booleans) {
            integer(value, 1);
        }
    }
};

void encode_removals(Encoding& writer, std::span<const WorkspaceMemberComparison> input)
{
    writer.integer(input.size(), 4);
    for (const auto& row : input) {
        writer.integer(row.area.to_ull(), 8);
        writer.integer(row.object.to_ull(), 8);
        writer.integer(row.version, 8);
        writer.integer(row.index, 4);
        writer.text(row.digest);
    }
}

void encode_tile_grids(Encoding& writer, std::span<const TileGridIdentity> grids)
{
    writer.integer(grids.size(), 4);
    for (const auto& grid : grids) {
        writer.integer(grid.owner.to_ull(), 8);
        writer.integer(static_cast<uint32_t>(grid.width), 4);
        writer.integer(static_cast<uint32_t>(grid.height), 4);
        writer.text(grid.tileset.view());
    }
}

template <typename Columns>
void encode_primitive_columns(Encoding& result, const Columns& primitives)
{
    result.integer(primitives.fields.size(), 4);
    for (const auto& row : primitives.fields) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(row.target.schema, 4);
        result.integer(row.target.field, 4);
        result.integer(static_cast<uint8_t>(row.primitive), 1);
        result.integer(row.present, 1);
        result.integer(row.total, 4);
        result.integer(row.first, 4);
        result.integer(row.offset, 4);
        result.integer(row.count, 4);
    }
    result.values(primitives.expected);
    if constexpr (requires { primitives.desired; }) { result.values(primitives.desired); }
    result.integer(primitives.versions.size(), 4);
    for (const auto version : primitives.versions) {
        result.integer(version, 8);
    }
    result.integer(primitives.elements.size(), 4);
    for (const auto element : primitives.elements) {
        result.integer(element, 4);
    }
}

void encode_tiles(Encoding& result, const TileAssignmentBatch& tiles)
{
    encode_tile_grids(result, tiles.grids);
    result.integer(tiles.fields.size(), 4);
    for (const auto& row : tiles.fields) {
        const auto grid = std::ranges::lower_bound(tiles.grids, row.target.owner, {}, &TileGridIdentity::owner);
        result.integer(grid - tiles.grids.begin(), 4);
        result.integer(row.target.tile, 4);
        result.integer(row.target.field, 4);
        result.integer(row.version, 8);
        result.integer(static_cast<uint32_t>(row.expected), 4);
        result.integer(static_cast<uint32_t>(row.desired), 4);
    }
}

void encode_assignments(Encoding& result, const ObjectAssignmentBatch& input)
{
    encode_primitive_columns(result, input.propsets);
    result.integer(input.localized.size(), 4);
    for (const auto& row : input.localized) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(row.target.field, 4);
        result.integer(row.target.translation, 4);
        result.integer(row.version, 8);
        result.integer(row.expected_present, 1);
        result.integer(row.desired_present, 1);
        result.text(row.expected);
        result.text(row.desired);
    }
    result.integer(input.strrefs.size(), 4);
    for (const auto& row : input.strrefs) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(row.target.field, 4);
        result.integer(row.version, 8);
        result.integer(row.expected, 4);
        result.integer(row.desired, 4);
    }
    result.integer(input.strings.size(), 4);
    for (const auto& row : input.strings) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(row.target.field, 4);
        result.integer(row.version, 8);
        result.text(row.expected);
        result.text(row.desired);
    }
    result.integer(input.spatial.size(), 4);
    for (const auto& row : input.spatial) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(static_cast<uint8_t>(row.target.field), 1);
        result.integer(row.version, 8);
        for (const auto value : {row.expected, row.desired}) {
            for (int component = 0; component < 3; ++component) {
                result.integer(std::bit_cast<uint32_t>(value[component]), 4);
            }
        }
    }
    result.integer(input.spawns.size(), 4);
    for (const auto& row : input.spawns) {
        result.integer(row.target.to_ull(), 8);
        result.integer(row.version, 8);
        for (const auto* side : {&row.expected, &row.desired}) {
            result.integer(side->size(), 4);
            for (const auto& point : *side) {
                for (int component = 0; component < 3; ++component) {
                    result.integer(std::bit_cast<uint32_t>(point.position[component]), 4);
                }
                result.integer(std::bit_cast<uint32_t>(point.orientation), 4);
            }
        }
    }
    result.integer(input.variables.size(), 4);
    for (const auto& row : input.variables) {
        result.integer(row.owner.to_ull(), 8);
        result.integer(row.version, 8);
        result.text(row.values.expected.name);
        result.integer(static_cast<uint8_t>(row.values.expected.type), 1);
        result.integer(row.values.expected_present, 1);
        result.integer(row.values.desired_present, 1);
        for (const auto* side : {&row.values.expected, &row.values.desired}) {
            if (!(side == &row.values.expected ? row.values.expected_present : row.values.desired_present)) { continue; }
            switch (side->type) {
            case ScalarVariableType::integer:
                result.integer(std::bit_cast<uint32_t>(side->integer), 4);
                break;
            case ScalarVariableType::floating:
                result.integer(std::bit_cast<uint32_t>(side->floating), 4);
                break;
            case ScalarVariableType::string:
                result.text(side->string);
                break;
            }
        }
    }
    result.integer(input.placements.size(), 4);
    for (const auto& row : input.placements) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(row.target.item.to_ull(), 8);
        result.integer(row.version, 8);
        result.integer(row.expected.x, 2);
        result.integer(row.expected.y, 2);
        result.integer(row.expected.equip_slot, 1);
        result.integer(row.desired.x, 2);
        result.integer(row.desired.y, 2);
        result.integer(row.desired.equip_slot, 1);
    }
    encode_tiles(result, input.tiles);
    result.integer(input.arrays.fields.size(), 4);
    for (const auto& row : input.arrays.fields) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(row.target.schema, 4);
        result.integer(row.target.field, 4);
        result.integer(static_cast<uint8_t>(row.primitive), 1);
        result.integer(row.version, 8);
        result.integer(row.before_offset, 4);
        result.integer(row.before_count, 4);
        result.integer(row.after_offset, 4);
        result.integer(row.after_count, 4);
    }
    result.values(input.arrays.expected);
    result.values(input.arrays.desired);
    for (const auto* side : {&input.arrays.expected, &input.arrays.desired}) {
        result.integer(side->resources.size(), 4);
        for (const auto& value : side->resources) {
            result.text(value);
        }
    }
    encode_primitive_columns(result, input.dependencies);
    result.integer(input.records.fields.size(), 4);
    for (const auto& row : input.records.fields) {
        result.integer(row.target.owner.to_ull(), 8);
        result.integer(row.target.schema, 4);
        result.integer(row.target.field, 4);
        result.integer(row.version, 8);
        result.text(row.expected.schema);
        result.integer(row.expected.columns.size(), 4);
        for (const auto& column : row.expected.columns) {
            result.text(column.name);
            result.text(column.declared_type);
            result.text(column.element_type);
            result.integer(uint8_t(column.type), 1);
            result.integer(column.fixed_array, 1);
            result.integer(column.extent, 4);
        }
        for (const auto* page : {&row.expected, &row.desired}) {
            result.integer(page->count, 4);
            result.values(*page);
            result.integer(page->strings.size(), 4);
            for (const auto& text : page->strings) {
                result.text(text);
            }
        }
    }
}

std::string encode(const WorkspaceIntent& input, size_t capacity, size_t limit = workspace_operation_limit)
{
    Encoding result;
    result.limit = limit;
    result.bytes.reserve(std::min(capacity, limit));
    result.bytes = "RNWI";
    result.integer(1, 4);
    result.integer(static_cast<uint8_t>(input.kind), 1);
    result.text(input.store_token);
    result.integer(input.stream, 8);
    result.integer(input.sequence, 8);
    const auto& primitives = input.assignments.propsets;
    result.integer(primitives.world, 8);
    result.integer(primitives.generation, 8);
    if (input.kind == WorkspaceIntentKind::compensate) {
        result.integer(input.compensation.reference.stream, 8);
        result.integer(input.compensation.reference.operation, 8);
        result.integer(input.compensation.transition, 8);
        result.integer(static_cast<uint8_t>(input.compensation.phase), 1);
    } else {
        if (input.kind == WorkspaceIntentKind::equip_items) {
            result.integer(input.equipment.size(), 4);
            for (const auto& row : input.equipment) {
                result.integer(row.creature.to_ull(), 8);
                result.integer(row.item.to_ull(), 8);
                result.integer(row.slot, 1);
                result.integer(row.equip ? 1u : 0u, 1);
                result.integer(row.has_cell ? 1u : 0u, 1);
                result.integer(row.x, 2);
                result.integer(row.y, 2);
                result.integer(row.expected_equipped.to_ull(), 8);
            }
        } else if (input.kind == WorkspaceIntentKind::remove_container_items) {
            result.integer(input.container_removals.size(), 4);
            for (const auto& row : input.container_removals) {
                result.integer(row.owner.to_ull(), 8);
                result.integer(row.item.to_ull(), 8);
                result.integer(static_cast<uint8_t>(row.collection), 1);
                result.integer(row.x, 2);
                result.integer(row.y, 2);
                result.integer(row.equip_slot, 1);
            }
        } else if (input.kind == WorkspaceIntentKind::place_container_items) {
            result.integer(input.container_placements.size(), 4);
            for (const auto& row : input.container_placements) {
                result.integer(row.owner.to_ull(), 8);
                result.integer(static_cast<uint8_t>(row.collection), 1);
                result.integer(row.x, 2);
                result.integer(row.y, 2);
                result.integer(row.equip_slot, 1);
                result.integer(row.infinite ? 1u : 0u, 1);
                result.text(row.resref);
            }
        } else if (input.kind == WorkspaceIntentKind::resource_records) {
            result.integer(input.resource_records.size(), 4);
            for (const auto& row : input.resource_records) {
                result.integer(row.target.owner.to_ull(), 8);
                result.integer(row.target.schema, 4);
                result.integer(row.target.field, 4);
                result.integer(row.version, 8);
                result.text(row.action);
                result.integer(row.first, 4);
                result.integer(row.count, 4);
            }
            result.integer(input.resources.size(), 4);
            for (const auto& row : input.resources) {
                result.text(row.name);
                result.integer(row.type, 4);
            }
        } else if (input.kind == WorkspaceIntentKind::place_members) {
            result.integer(input.drop.preview, 8);
            result.integer(input.drop.area.to_ull(), 8);
            result.integer(input.drop.poses.size(), 4);
            for (const auto& pose : input.drop.poses) {
                for (const auto vector : {pose.position, pose.orientation, pose.scale}) {
                    for (int axis = 0; axis < 3; ++axis) {
                        result.integer(std::bit_cast<uint32_t>(vector[axis]), 4);
                    }
                }
                result.integer(pose.points.size(), 4);
                for (const auto point : pose.points) {
                    for (int axis = 0; axis < 3; ++axis) {
                        result.integer(std::bit_cast<uint32_t>(point[axis]), 4);
                    }
                }
            }
        } else if (input.kind == WorkspaceIntentKind::remove_members) {
            encode_tiles(result, input.assignments.tiles);
            encode_removals(result, input.members);
        } else if (input.kind == WorkspaceIntentKind::duplicate_members) {
            encode_removals(result, input.members);
        } else {
            encode_assignments(result, input.assignments);
        }
        result.integer(input.discards.size(), 4);
        for (const auto& row : input.discards) {
            result.integer(row.stream, 8);
            result.integer(row.operation, 8);
        }
    }
    return std::move(result.bytes);
}

struct Decoding {
    std::string_view bytes;
    uint64_t integer(unsigned width)
    {
        require_with_context(width <= bytes.size(), "Truncated workspace intent integer");
        uint64_t value = 0;
        for (unsigned i = 0; i < width; ++i) {
            value |= uint64_t(static_cast<uint8_t>(bytes[i])) << (8 * i);
        }
        bytes.remove_prefix(width);
        return value;
    }
    bool boolean()
    {
        const auto value = integer(1);
        require_with_context(value <= 1, "Workspace intent boolean must be 0 or 1");
        return value != 0;
    }
    size_t count(size_t limit, size_t stride)
    {
        const auto value = integer(4);
        require_with_context(value <= limit && value <= bytes.size() / stride,
            "Workspace intent count exceeds limit or remaining bytes");
        return static_cast<size_t>(value);
    }
    std::string text(size_t limit)
    {
        const auto size = count(limit, 1);
        std::string result{bytes.substr(0, size)};
        bytes.remove_prefix(size);
        return result;
    }
    template <typename Values>
    void values(Values& result)
    {
        result.integers.resize(count(propset_assignment_elements_limit, 4));
        for (auto& value : result.integers) {
            value = std::bit_cast<int32_t>(static_cast<uint32_t>(integer(4)));
        }
        result.reals.resize(count(propset_assignment_elements_limit, 4));
        for (auto& value : result.reals) {
            value = std::bit_cast<float>(static_cast<uint32_t>(integer(4)));
        }
        result.booleans.resize(count(propset_assignment_elements_limit, 1));
        for (auto& value : result.booleans) {
            value = boolean();
        }
    }
};

void decode_tile_grids(Decoding& reader, std::vector<TileGridIdentity>& grids)
{
    grids.resize(reader.count(area_tile_field_owners_limit, 20));
    for (auto& grid : grids) {
        grid.owner = ObjectHandle::from_ull(reader.integer(8));
        grid.width = std::bit_cast<int32_t>(static_cast<uint32_t>(reader.integer(4)));
        grid.height = std::bit_cast<int32_t>(static_cast<uint32_t>(reader.integer(4)));
        const auto name = reader.text(Resref::maximum_size);
        grid.tileset = Resref{name};
        require_with_context(grid.tileset.view() == name, "Noncanonical tile grid tileset");
    }
}

template <typename Columns>
void decode_primitive_columns(Decoding& reader, Columns& primitives)
{
    primitives.fields.resize(reader.count(smalls::propset_snapshot_fields_limit, 34));
    for (auto& row : primitives.fields) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.schema = static_cast<uint32_t>(reader.integer(4));
        row.target.field = static_cast<uint32_t>(reader.integer(4));
        row.primitive = static_cast<smalls::PropsetPrimitive>(reader.integer(1));
        row.present = reader.boolean();
        row.total = static_cast<uint32_t>(reader.integer(4));
        row.first = static_cast<uint32_t>(reader.integer(4));
        row.offset = static_cast<uint32_t>(reader.integer(4));
        row.count = static_cast<uint32_t>(reader.integer(4));
    }
    reader.values(primitives.expected);
    if constexpr (requires { primitives.desired; }) { reader.values(primitives.desired); }
    primitives.versions.resize(reader.count(propset_assignment_elements_limit, 8));
    for (auto& value : primitives.versions) {
        value = reader.integer(8);
    }
    primitives.elements.resize(reader.count(propset_assignment_elements_limit, 4));
    for (auto& value : primitives.elements) {
        value = static_cast<uint32_t>(reader.integer(4));
    }
}

void decode_tiles(Decoding& reader, TileAssignmentBatch& tiles, uint64_t world, uint64_t generation)
{
    decode_tile_grids(reader, tiles.grids);
    tiles.fields.resize(reader.count(tile_assignment_fields_limit, 28));
    if (!tiles.fields.empty()) {
        tiles.world = world;
        tiles.generation = generation;
    }
    for (auto& row : tiles.fields) {
        const auto grid = reader.integer(4);
        require_with_context(grid < tiles.grids.size(), "Tile row grid index is invalid");
        row.target.owner = tiles.grids[grid].owner;
        row.target.tile = static_cast<uint32_t>(reader.integer(4));
        row.target.field = static_cast<uint32_t>(reader.integer(4));
        row.version = reader.integer(8);
        row.expected = std::bit_cast<int32_t>(static_cast<uint32_t>(reader.integer(4)));
        row.desired = std::bit_cast<int32_t>(static_cast<uint32_t>(reader.integer(4)));
    }
}

void decode_assignments(Decoding& reader, ObjectAssignmentBatch& result)
{
    decode_primitive_columns(reader, result.propsets);
    result.localized.resize(reader.count(object_locstring_batch_limit, 34));
    for (auto& row : result.localized) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.field = static_cast<uint32_t>(reader.integer(4));
        row.target.translation = static_cast<uint32_t>(reader.integer(4));
        row.version = reader.integer(8);
        row.expected_present = reader.boolean();
        row.desired_present = reader.boolean();
        row.expected = reader.text(object_locstring_text_limit);
        row.desired = reader.text(object_locstring_text_limit);
    }
    result.strrefs.resize(reader.count(object_locstring_batch_limit - result.localized.size(), 28));
    for (auto& row : result.strrefs) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.field = static_cast<uint32_t>(reader.integer(4));
        row.version = reader.integer(8);
        row.expected = static_cast<uint32_t>(reader.integer(4));
        row.desired = static_cast<uint32_t>(reader.integer(4));
    }
    result.strings.resize(reader.count(object_locstring_batch_limit - result.localized.size() - result.strrefs.size(), 28));
    for (auto& row : result.strings) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.field = static_cast<uint32_t>(reader.integer(4));
        row.version = reader.integer(8);
        row.expected = reader.text(object_locstring_text_limit);
        row.desired = reader.text(object_locstring_text_limit);
    }
    result.spatial.resize(reader.count(object_spatial_slots_limit, 41));
    for (auto& row : result.spatial) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.field = static_cast<ObjectSpatialField>(reader.integer(1));
        row.version = reader.integer(8);
        for (auto* value : {&row.expected, &row.desired}) {
            for (int component = 0; component < 3; ++component) {
                (*value)[component] = std::bit_cast<float>(static_cast<uint32_t>(reader.integer(4)));
            }
        }
    }
    result.spawns.resize(reader.count(object_spawn_owners_limit, 24));
    for (auto& row : result.spawns) {
        row.target = ObjectHandle::from_ull(reader.integer(8));
        row.version = reader.integer(8);
        for (auto* side : {&row.expected, &row.desired}) {
            side->resize(reader.count(object_spawn_points_limit, 16));
            for (auto& point : *side) {
                for (int component = 0; component < 3; ++component) {
                    point.position[component] = std::bit_cast<float>(static_cast<uint32_t>(reader.integer(4)));
                }
                point.orientation = std::bit_cast<float>(static_cast<uint32_t>(reader.integer(4)));
            }
        }
    }
    result.variables.resize(reader.count(scalar_variable_page_limit, 23));
    for (auto& row : result.variables) {
        row.owner = ObjectHandle::from_ull(reader.integer(8));
        row.version = reader.integer(8);
        auto& values = row.values;
        values.expected.name = reader.text(scalar_variable_text_limit);
        values.desired.name = values.expected.name;
        values.expected.type = static_cast<ScalarVariableType>(reader.integer(1));
        values.desired.type = values.expected.type;
        require_with_context(values.expected.type >= ScalarVariableType::integer && values.expected.type <= ScalarVariableType::string,
            "Invalid intent variable type");
        values.expected_present = reader.boolean();
        values.desired_present = reader.boolean();
        for (auto* side : {&values.expected, &values.desired}) {
            if (!(side == &values.expected ? values.expected_present : values.desired_present)) { continue; }
            switch (side->type) {
            case ScalarVariableType::integer:
                side->integer = std::bit_cast<int32_t>(static_cast<uint32_t>(reader.integer(4)));
                break;
            case ScalarVariableType::floating:
                side->floating = std::bit_cast<float>(static_cast<uint32_t>(reader.integer(4)));
                break;
            case ScalarVariableType::string:
                side->string = reader.text(scalar_variable_text_limit);
                break;
            }
        }
    }
    result.placements.resize(reader.count(inventory_placement_rows_limit, 34));
    for (auto& row : result.placements) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.item = ObjectHandle::from_ull(reader.integer(8));
        row.version = reader.integer(8);
        row.expected = {static_cast<uint16_t>(reader.integer(2)), static_cast<uint16_t>(reader.integer(2)), static_cast<uint8_t>(reader.integer(1))};
        row.desired = {static_cast<uint16_t>(reader.integer(2)), static_cast<uint16_t>(reader.integer(2)), static_cast<uint8_t>(reader.integer(1))};
    }
    decode_tiles(reader, result.tiles, result.propsets.world, result.propsets.generation);
    {
        auto& arrays = result.arrays;
        arrays.fields.resize(reader.count(smalls::propset_snapshot_fields_limit, 41));
        if (!arrays.fields.empty()) {
            arrays.world = result.propsets.world;
            arrays.generation = result.propsets.generation;
        }
        for (auto& row : arrays.fields) {
            row.target.owner = ObjectHandle::from_ull(reader.integer(8));
            row.target.schema = static_cast<uint32_t>(reader.integer(4));
            row.target.field = static_cast<uint32_t>(reader.integer(4));
            row.primitive = static_cast<smalls::PropsetPrimitive>(reader.integer(1));
            require_with_context(uint8_t(row.primitive) <= 3, "Invalid array primitive");
            row.version = reader.integer(8);
            row.before_offset = static_cast<uint32_t>(reader.integer(4));
            row.before_count = static_cast<uint32_t>(reader.integer(4));
            row.after_offset = static_cast<uint32_t>(reader.integer(4));
            row.after_count = static_cast<uint32_t>(reader.integer(4));
        }
        reader.values(arrays.expected);
        reader.values(arrays.desired);
        if (!arrays.fields.empty()) {
            size_t owned = arrays.fields.size() * sizeof(PropsetArrayAssignmentField);
            const auto charge = [&](size_t count, size_t width) {
                require_with_context(count <= (smalls::propset_snapshot_bytes_limit - owned) / width, "Array intent values exceed 1 MiB");
                owned += count * width;
            };
            size_t elements = result.propsets.versions.size() * 2;
            for (const auto* side : {&arrays.expected, &arrays.desired}) {
                charge(side->integers.size(), sizeof(int32_t));
                charge(side->reals.size(), sizeof(float));
                charge(side->booleans.size(), sizeof(uint8_t));
                elements += side->integers.size() + side->reals.size() + side->booleans.size();
            }
            require_with_context(elements <= propset_assignment_elements_limit, "Combined array values exceed 16384");
            for (auto* side : {&arrays.expected, &arrays.desired}) {
                const auto count = reader.count(propset_assignment_elements_limit - elements, 4);
                elements += count;
                charge(count, sizeof(std::string));
                side->resources.resize(count);
                for (auto& value : side->resources) {
                    const auto size = reader.count(Resref::maximum_size, 1);
                    charge(size + 1, 1);
                    value.assign(reader.bytes.substr(0, size));
                    reader.bytes.remove_prefix(size);
                }
            }
        } else {
            require_with_context(reader.integer(4) == 0 && reader.integer(4) == 0, "Unused array resource values");
        }
    }
    {
        auto& reads = result.dependencies;
        decode_primitive_columns(reader, reads);
        if (!reads.fields.empty()) {
            reads.world = result.propsets.world;
            reads.generation = result.propsets.generation;
        }
    }
    {
        auto& records = result.records;
        records.fields.resize(reader.count(smalls::record_snapshot_batch_limit, 64));
        if (!records.fields.empty()) {
            records.world = result.propsets.world;
            records.generation = result.propsets.generation;
        }
        for (auto& row : records.fields) {
            row.target.owner = ObjectHandle::from_ull(reader.integer(8));
            row.target.schema = uint32_t(reader.integer(4));
            row.target.field = uint32_t(reader.integer(4));
            row.version = reader.integer(8);
            row.expected.schema = reader.text(256);
            row.expected.columns.resize(reader.count(smalls::record_snapshot_fields_limit, 18));
            for (auto& column : row.expected.columns) {
                column.name = reader.text(256);
                column.declared_type = reader.text(256);
                column.element_type = reader.text(256);
                column.type = static_cast<smalls::DataValueType>(reader.integer(1));
                column.fixed_array = reader.boolean();
                column.extent = uint32_t(reader.integer(4));
            }
            row.desired.schema = row.expected.schema;
            row.desired.columns = row.expected.columns;
            for (auto* page : {&row.expected, &row.desired}) {
                page->total = page->count = uint32_t(reader.integer(4));
                require_with_context(page->count <= smalls::record_snapshot_rows_limit, "Record row count exceeds limit");
                reader.values(*page);
                page->strings.resize(reader.count(propset_assignment_elements_limit, 4));
                for (auto& value : page->strings) {
                    value = reader.text(object_item_property_tag_limit);
                }
                std::array<uint64_t, 4> offsets{};
                for (auto& column : page->columns) {
                    const size_t kind = column.type == smalls::DataValueType::integer ? 0 : column.type == smalls::DataValueType::floating ? 1
                        : column.type == smalls::DataValueType::boolean                                                                    ? 2
                                                                                                                                           : 3;
                    require_with_context(offsets[kind] <= propset_assignment_elements_limit, "Record column offset exceeds limit");
                    column.offset = uint32_t(offsets[kind]);
                    offsets[kind] += uint64_t(page->count) * column.extent;
                }
            }
        }
    }
}

void decode_removals(Decoding& reader, std::vector<WorkspaceMemberComparison>& output)
{
    output.resize(reader.count(128, 96));
    for (auto& row : output) {
        row.area = ObjectHandle::from_ull(reader.integer(8));
        row.object = ObjectHandle::from_ull(reader.integer(8));
        row.version = reader.integer(8);
        row.index = static_cast<uint32_t>(reader.integer(4));
        row.digest = reader.text(64);
    }
}

WorkspaceIntent decode(std::string_view bytes)
{
    require_with_context(bytes.size() <= max_message_bytes && bytes.starts_with("RNWI"), "Invalid workspace intent frame");
    Decoding reader{bytes.substr(4)};
    const auto version = reader.integer(4);
    require_with_context(version == 1, "Unsupported workspace intent version");
    WorkspaceIntent result;
    const auto kind = reader.integer(1);
    require_with_context(kind <= static_cast<uint8_t>(WorkspaceIntentKind::place_container_items), "Invalid workspace intent kind");
    result.kind = static_cast<WorkspaceIntentKind>(kind);
    result.store_token = reader.text(64);
    result.stream = std::bit_cast<int64_t>(reader.integer(8));
    result.sequence = std::bit_cast<int64_t>(reader.integer(8));
    auto& primitives = result.assignments.propsets;
    primitives.world = reader.integer(8);
    primitives.generation = reader.integer(8);
    if (result.kind == WorkspaceIntentKind::compensate) {
        auto& selected = result.compensation;
        selected.reference.stream = std::bit_cast<int64_t>(reader.integer(8));
        selected.reference.operation = std::bit_cast<int64_t>(reader.integer(8));
        selected.transition = std::bit_cast<int64_t>(reader.integer(8));
        selected.phase = static_cast<ObjectHistoryPhase>(reader.integer(1));
    } else {
        if (result.kind == WorkspaceIntentKind::equip_items) {
            result.equipment.resize(reader.count(18, 31));
            for (auto& row : result.equipment) {
                row.creature = ObjectHandle::from_ull(reader.integer(8));
                row.item = ObjectHandle::from_ull(reader.integer(8));
                row.slot = static_cast<uint8_t>(reader.integer(1));
                row.equip = reader.boolean();
                row.has_cell = reader.boolean();
                row.x = static_cast<uint16_t>(reader.integer(2));
                row.y = static_cast<uint16_t>(reader.integer(2));
                row.expected_equipped = ObjectHandle::from_ull(reader.integer(8));
            }
        } else if (result.kind == WorkspaceIntentKind::remove_container_items) {
            result.container_removals.resize(reader.count(inventory_placement_rows_limit, 22));
            for (auto& row : result.container_removals) {
                row.owner = ObjectHandle::from_ull(reader.integer(8));
                row.item = ObjectHandle::from_ull(reader.integer(8));
                row.collection = static_cast<WorkspaceCollection>(reader.integer(1));
                row.x = static_cast<uint16_t>(reader.integer(2));
                row.y = static_cast<uint16_t>(reader.integer(2));
                row.equip_slot = static_cast<uint8_t>(reader.integer(1));
            }
        } else if (result.kind == WorkspaceIntentKind::place_container_items) {
            result.container_placements.resize(reader.count(inventory_placement_rows_limit, 19));
            for (auto& row : result.container_placements) {
                row.owner = ObjectHandle::from_ull(reader.integer(8));
                row.collection = static_cast<WorkspaceCollection>(reader.integer(1));
                row.x = static_cast<uint16_t>(reader.integer(2));
                row.y = static_cast<uint16_t>(reader.integer(2));
                row.equip_slot = static_cast<uint8_t>(reader.integer(1));
                row.infinite = reader.boolean();
                row.resref = reader.text(Resref::maximum_size);
            }
        } else if (result.kind == WorkspaceIntentKind::resource_records) {
            result.resource_records.resize(reader.count(4, 36));
            for (auto& row : result.resource_records) {
                row.target.owner = ObjectHandle::from_ull(reader.integer(8));
                row.target.schema = static_cast<uint32_t>(reader.integer(4));
                row.target.field = static_cast<uint32_t>(reader.integer(4));
                row.version = reader.integer(8);
                row.action = reader.text(256);
                row.first = static_cast<uint32_t>(reader.integer(4));
                row.count = static_cast<uint32_t>(reader.integer(4));
            }
            result.resources.resize(reader.count(4, 8));
            for (auto& row : result.resources) {
                row.name = reader.text(Resref::maximum_size);
                row.type = static_cast<uint32_t>(reader.integer(4));
            }
        } else if (result.kind == WorkspaceIntentKind::place_members) {
            result.drop.preview = reader.integer(8);
            result.drop.area = ObjectHandle::from_ull(reader.integer(8));
            result.drop.poses.resize(reader.count(4, 40));
            for (auto& pose : result.drop.poses) {
                for (auto* vector : {&pose.position, &pose.orientation, &pose.scale}) {
                    for (int axis = 0; axis < 3; ++axis) {
                        (*vector)[axis] = std::bit_cast<float>(static_cast<uint32_t>(reader.integer(4)));
                    }
                }
                pose.points.resize(reader.count(1024, 12));
                for (auto& point : pose.points) {
                    for (int axis = 0; axis < 3; ++axis) {
                        point[axis] = std::bit_cast<float>(static_cast<uint32_t>(reader.integer(4)));
                    }
                }
            }
        } else if (result.kind == WorkspaceIntentKind::remove_members) {
            decode_tiles(reader, result.assignments.tiles, primitives.world, primitives.generation);
            decode_removals(reader, result.members);
        } else if (result.kind == WorkspaceIntentKind::duplicate_members) {
            decode_removals(reader, result.members);
        } else {
            decode_assignments(reader, result.assignments);
        }
        result.discards.resize(reader.count(object_history_entries_limit, 16));
        for (auto& row : result.discards) {
            row.stream = std::bit_cast<int64_t>(reader.integer(8));
            row.operation = std::bit_cast<int64_t>(reader.integer(8));
        }
    }
    require_with_context(reader.bytes.empty(), "Trailing workspace intent bytes");
    validate(result);
    return result;
}

void validate_capture(const WorkspaceCaptureQuery& input)
{
    require_with_context(input.request && input.world && input.generation, "Capture requires request and epoch");
    require_with_context(input.dependencies.empty() || (input.arrays.empty() && input.placements.empty() && input.tiles.empty() && input.tile_grids.empty() && input.removals.empty() && input.preview_area == ObjectHandle{} && input.preview_sources.empty() && input.variable_new_names.empty()),
        "Dependency capture cannot mix exclusive selectors");
    require_with_context(input.primitives.size() <= smalls::propset_snapshot_fields_limit
            && input.dependencies.size() <= smalls::propset_snapshot_fields_limit - input.primitives.size(),
        "Combined primitive capture field limit exceeded");
    require_with_context(input.records.size() <= smalls::record_snapshot_batch_limit
            && input.records.size() + input.arrays.size() + input.primitives.size() + input.dependencies.size() <= smalls::propset_snapshot_fields_limit,
        "Record capture exceeds combined field limit");
    require_with_context(input.records.empty() || (input.placements.empty() && input.tiles.empty() && input.tile_grids.empty() && input.removals.empty() && input.preview_area == ObjectHandle{} && input.preview_sources.empty() && input.variable_new_names.empty()),
        "Record capture cannot mix exclusive selectors");
    if (input.preview_area != ObjectHandle{} || !input.preview_sources.empty()) {
        Owners owners;
        owners.add(input.preview_area);
        require_with_context(input.request <= INT64_MAX && input.preview_area.type == ObjectType::area
                && !input.preview_sources.empty() && input.preview_sources.size() <= 4,
            "Invalid preview Area, request or source count");
        require_with_context(input.arrays.empty() && input.primitives.empty() && input.texts.empty() && input.spatial.empty()
                && input.spawns.empty() && input.variables.empty() && input.variable_new_names.empty()
                && input.placements.empty() && input.tile_grids.empty() && input.tiles.empty() && input.removals.empty(),
            "Preview capture cannot mix assignment selectors");
        for (const auto& row : input.preview_sources) {
            require_with_context(!row.name.empty() && row.name.size() <= Resref::maximum_size
                    && row.name.find_first_of(std::string_view{"/\\\0", 3}) == std::string::npos
                    && string::valid_utf8(row.name),
                "Invalid preview resource name");
        }
        return;
    }
    if (!input.removals.empty()) {
        require_with_context(input.arrays.empty() && input.primitives.empty() && input.texts.empty() && input.spatial.empty()
                && input.spawns.empty() && input.variables.empty() && input.variable_new_names.empty()
                && input.placements.empty(),
            "Removal capture can only mix tile selectors");
        Owners owners;
        validate_member_targets(std::span{input.removals}, owners);
        require_with_context(input.tiles.empty() == input.tile_grids.empty(), "Incomplete removal tile metadata");
        if (input.tiles.empty()) { return; }
        for (const auto& grid : input.tile_grids) {
            require_with_context(std::ranges::any_of(input.removals, [&](const auto& row) { return row.area == grid.owner; }),
                "Combined capture grid has no removal Area");
        }
    }
    require_with_context(input.primitives.size() <= smalls::propset_snapshot_fields_limit
            && input.arrays.size() <= smalls::propset_snapshot_fields_limit - input.primitives.size()
            && input.texts.size() <= object_locstring_batch_limit
            && input.spatial.size() <= object_spatial_slots_limit
            && input.spawns.size() <= object_spawn_owners_limit
            && input.variables.size() <= scalar_variable_page_limit
            && input.placements.size() <= inventory_placement_rows_limit
            && (!input.records.empty() || !input.arrays.empty() || !input.tiles.empty() || !input.placements.empty() || !input.variables.empty() || !input.primitives.empty() || !input.texts.empty() || !input.spatial.empty() || !input.spawns.empty()),
        "Capture selection count is invalid");
    require_with_context(input.variable_new_names.empty()
            || (input.variable_new_names.size() == input.variables.size()
                && std::ranges::all_of(input.variable_new_names, [](auto flag) { return flag <= 1; })
                && std::ranges::any_of(input.variable_new_names, [](auto flag) { return flag == 1; })),
        "Invalid new variable destination flags");
    require_with_context(input.placements.empty() || (input.arrays.empty() && input.primitives.empty() && input.texts.empty() && input.spatial.empty() && input.spawns.empty() && input.variables.empty()),
        "Mixed placement capture selectors are unsupported");
    Owners owners;
    require_with_context(input.tiles.empty() == input.tile_grids.empty(), "Incomplete tile capture metadata");
    if (!input.tiles.empty()) {
        require_with_context(input.arrays.empty() && input.primitives.empty() && input.texts.empty() && input.spatial.empty()
                && input.spawns.empty() && input.variables.empty() && input.placements.empty(),
            "Mixed tile capture selectors are unsupported");
        validate_tile_targets(input.tile_grids, input.tiles, owners, [](const auto& row) { return row; });
    }

    require_with_context(input.arrays.empty() || input.variable_new_names.empty(), "Array capture cannot mix with free variable names");
    for (size_t i = 0; i < input.arrays.size(); ++i) {
        const auto& row = input.arrays[i];
        owners.add(row.owner);
        require_with_context(row.schema && row.field, "Invalid whole-array capture field");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input.arrays[j] != row, "Repeated whole-array capture field");
        }
        for (const auto& field : input.primitives) {
            require_with_context(field.target != row, "Array capture overlaps an element selector");
        }
    }
    for (size_t i = 0; i < input.records.size(); ++i) {
        const auto& row = input.records[i];
        owners.add(row.owner);
        require_with_context(row.schema && row.field, "Invalid record capture field");
        require_with_context(std::ranges::find(std::span{input.records}.first(i), row) == std::span{input.records}.first(i).end(), "Repeated record capture field");
        require_with_context(std::ranges::find(input.arrays, row) == input.arrays.end(), "Record capture overlaps array selector");
        for (const auto* fields : {&input.primitives, &input.dependencies}) {
            require_with_context(std::ranges::none_of(*fields, [&](const auto& field) { return field.target == row; }), "Record capture overlaps primitive selector");
        }
    }
    size_t elements = 0;
    for (size_t i = 0; i < input.primitives.size(); ++i) {
        const auto& row = input.primitives[i];
        owners.add(row.target.owner);
        require_with_context(row.target.schema && row.target.field && row.count && row.count <= smalls::propset_snapshot_page_limit
                && row.first <= smalls::propset_snapshot_array_limit && row.count <= smalls::propset_snapshot_array_limit - row.first
                && row.count <= propset_assignment_elements_limit - elements,
            "Invalid capture primitive range");
        elements += row.count;
        for (const auto& prior : std::span{input.primitives}.first(i)) {
            require_with_context(prior.target != row.target || prior.first + prior.count <= row.first || row.first + row.count <= prior.first,
                "Overlapping capture primitive ranges");
        }
    }
    for (size_t i = 0; i < input.dependencies.size(); ++i) {
        const auto& row = input.dependencies[i];
        owners.add(row.target.owner);
        require_with_context(row.target.schema && row.target.field && row.count && row.count <= smalls::propset_snapshot_page_limit
                && row.first <= smalls::propset_snapshot_array_limit && row.count <= smalls::propset_snapshot_array_limit - row.first
                && row.count <= propset_assignment_elements_limit - elements,
            "Invalid dependency capture range");
        elements += row.count;
        for (const auto& prior : std::span{input.dependencies}.first(i)) {
            require_with_context(prior.target != row.target, "Repeated dependency capture field");
        }
        for (const auto& written : input.primitives) {
            require_with_context(written.target != row.target, "Dependency capture overlaps written field");
        }
    }
    for (size_t i = 0; i < input.texts.size(); ++i) {
        const auto& row = input.texts[i];
        owners.add(row.owner);
        require_with_context(!row.field.empty() && row.field.size() <= 256 && row.field.find('\0') == row.field.npos && string::valid_utf8(row.field),
            "Capture field name must be 1..256 UTF-8 bytes without NUL");
        if (row.translation != UINT32_MAX && row.translation != plain_text_selector) {
            const auto [language, feminine] = Language::to_base_id(row.translation);
            require_with_context(!Language::to_string(language).empty() && (!feminine || Language::has_feminine(language))
                    && Language::to_runtime_id(language, feminine) == row.translation,
                "Invalid capture translation selector");
        }
        require_with_context(std::ranges::find(std::span{input.texts}.first(i), row) == std::span{input.texts}.first(i).end(),
            "Repeated capture text selector");
    }
    for (size_t i = 0; i < input.spatial.size(); ++i) {
        const auto& row = input.spatial[i];
        owners.add(row.owner);
        require_with_context(row.field <= ObjectSpatialField::scale, "Invalid capture spatial field");
        require_with_context(std::ranges::find(std::span{input.spatial}.first(i), row) == std::span{input.spatial}.first(i).end(), "Repeated capture spatial selector");
    }
    for (size_t i = 0; i < input.spawns.size(); ++i) {
        owners.add(input.spawns[i]);
        require_with_context(std::ranges::find(std::span{input.spawns}.first(i), input.spawns[i]) == std::span{input.spawns}.first(i).end(), "Repeated capture spawn owner");
    }
    for (size_t i = 0; i < input.variables.size(); ++i) {
        const auto& row = input.variables[i];
        ERRARE("[server/intents] variable selector={} owner={} type={}", i, row.owner.to_ull(), uint32_t(row.type));
        owners.add(row.owner);
        require_with_context(valid_scalar_variable_selection({row.owner})
                && row.type >= ScalarVariableType::integer && row.type <= ScalarVariableType::string,
            "Invalid capture variable owner or type");
        require_with_context((input.variable_new_names.empty() || !input.variable_new_names[i] || !row.name.empty())
                && row.name.size() <= scalar_variable_text_limit
                && row.name.find('\0') == row.name.npos && string::valid_utf8(row.name),
            "Capture variable name must be UTF-8 without NUL and at most 16 KiB");
        require_with_context(std::ranges::find(std::span{input.variables}.first(i), row) == std::span{input.variables}.first(i).end(),
            "Repeated capture variable selector");
    }
    for (size_t i = 0; i < input.placements.size(); ++i) {
        const auto& row = input.placements[i];
        owners.add(row.owner);
        require_with_context((row.owner.type == ObjectType::creature || row.owner.type == ObjectType::item || row.owner.type == ObjectType::placeable)
                && row.item.id != object_invalid && row.item.version != ObjectHandle::max_version
                && row.item.type == ObjectType::item && row.owner != row.item,
            "Invalid placement capture owner/item");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(input.placements[j].item != row.item, "Repeated placement capture item");
        }
    }
}

size_t validate_capture(const WorkspaceCaptureReply& input)
{
    const auto& primitives = input.assignments.propsets;
    require_with_context(input.request && primitives.world && primitives.generation
            && input.status <= WorkspaceCaptureStatus::unavailable,
        "Invalid capture reply header");
    Owners owners;
    auto bytes = 64 + validate_primitives(primitives, owners) + validate_dependencies(input.assignments, owners) + validate_arrays(input.assignments, owners) + validate_records(input.assignments, owners) + validate_texts(input.assignments, owners) + validate_spatial(input.assignments, owners) + validate_spawns(input.assignments, owners) + validate_variables(input.assignments, owners) + validate_placements(input.assignments, owners) + validate_tiles(input.assignments, owners);
    if (input.preview_area != ObjectHandle{} || input.preview_sequence) {
        require_with_context(input.status == WorkspaceCaptureStatus::ready && input.request <= INT64_MAX
                && owners.count == 0 && input.removals.empty(),
            "Preview reply cannot mix failure or assignment values");
        owners.add(input.preview_area);
        require_with_context(input.preview_area.type == ObjectType::area, "Preview reply requires an Area");
        require_with_context(input.preview_sequence <= INT64_MAX, "Invalid preview view sequence");
        return bytes + 16;
    }
    if (input.status != WorkspaceCaptureStatus::ready) {
        require_with_context(owners.count == 0 && input.removals.empty(), "Failed capture reply contains values");
        return bytes;
    }
    if (!input.removals.empty()) {
        const auto& batch = input.assignments;
        require_with_context(batch.records.fields.empty() && batch.dependencies.fields.empty() && batch.arrays.fields.empty() && primitives.fields.empty() && batch.localized.empty() && batch.strrefs.empty()
                && batch.strings.empty() && batch.spatial.empty() && batch.spawns.empty()
                && batch.variables.empty() && batch.placements.empty(),
            "Removal reply can only mix tile values");
        validate_removals(input.removals, owners);
        bytes += 4 + input.removals.size() * 96;
        if (batch.tiles.fields.empty()) { return bytes; }
        for (const auto& grid : batch.tiles.grids) {
            require_with_context(std::ranges::any_of(input.removals, [&](const auto& row) { return row.area == grid.owner; }),
                "Combined capture reply grid has no removal Area");
        }
    }
    require_with_context(owners.count && primitives.elements.empty() && primitives.expected.integers == primitives.desired.integers
            && primitives.expected.booleans == primitives.desired.booleans,
        "Capture baseline contains changed values or indexed selections");
    for (size_t i = 0; i < primitives.expected.reals.size(); ++i) {
        require_with_context(std::bit_cast<uint32_t>(primitives.expected.reals[i]) == std::bit_cast<uint32_t>(primitives.desired.reals[i]),
            "Capture baseline float bits differ");
    }
    for (const auto& row : input.assignments.records.fields) {
        require_with_context(row.expected == row.desired
                && std::ranges::equal(std::as_bytes(std::span{row.expected.reals}), std::as_bytes(std::span{row.desired.reals})),
            "Record capture baseline values differ");
    }
    const auto& arrays = input.assignments.arrays;
    for (const auto& row : arrays.fields) {
        require_with_context(row.before_count == row.after_count && row.before_offset == row.after_offset,
            "Array capture baseline lengths differ");
    }
    require_with_context(arrays.expected.resources == arrays.desired.resources && arrays.expected.integers == arrays.desired.integers && arrays.expected.booleans == arrays.desired.booleans
            && std::ranges::equal(std::as_bytes(std::span{arrays.expected.reals}), std::as_bytes(std::span{arrays.desired.reals})),
        "Array capture baseline values differ");
    for (const auto& row : input.assignments.localized) {
        require_with_context(row.expected_present == row.desired_present && row.expected == row.desired,
            "Capture baseline text differs");
    }
    for (const auto& row : input.assignments.strrefs) {
        require_with_context(row.expected == row.desired, "Capture baseline reference differs");
    }
    for (const auto& row : input.assignments.strings) {
        require_with_context(row.expected == row.desired, "Capture baseline plain string differs");
    }
    for (const auto& row : input.assignments.spatial) {
        for (int component = 0; component < 3; ++component) {
            require_with_context(std::bit_cast<uint32_t>(row.expected[component]) == std::bit_cast<uint32_t>(row.desired[component]), "Capture baseline spatial bits differ");
        }
    }
    for (const auto& row : input.assignments.spawns) {
        require_with_context(row.expected.size() == row.desired.size(), "Capture spawn counts differ");
        for (size_t point = 0; point < row.expected.size(); ++point) {
            for (int component = 0; component < 3; ++component) {
                require_with_context(std::bit_cast<uint32_t>(row.expected[point].position[component]) == std::bit_cast<uint32_t>(row.desired[point].position[component]), "Capture spawn position bits differ");
            }
            require_with_context(std::bit_cast<uint32_t>(row.expected[point].orientation) == std::bit_cast<uint32_t>(row.desired[point].orientation), "Capture spawn orientation bits differ");
        }
    }
    for (const auto& row : input.assignments.tiles.fields) {
        require_with_context(row.expected == row.desired, "Capture baseline tile values differ");
    }
    for (const auto& row : input.assignments.placements) {
        require_with_context(row.expected == row.desired, "Capture baseline placement coordinates differ");
    }
    for (const auto& row : input.assignments.variables) {
        const auto& values = row.values;
        require_with_context(values.expected_present == values.desired_present && values.expected == values.desired
                && std::bit_cast<uint32_t>(values.expected.floating) == std::bit_cast<uint32_t>(values.desired.floating),
            "Capture baseline variable values differ");
    }
    return bytes;
}

std::string encode_capture(const WorkspaceCaptureQuery& input)
{
    validate_capture(input);
    Encoding writer;
    writer.limit = max_message_bytes;
    writer.bytes = "RNWQ";
    writer.integer(1, 4);
    writer.integer(input.request, 8);
    writer.integer(input.world, 8);
    writer.integer(input.generation, 8);
    writer.integer(input.preview_area.to_ull(), 8);
    writer.integer(input.preview_sources.size(), 4);
    for (const auto& row : input.preview_sources) {
        writer.text(row.name);
        writer.integer(row.type, 4);
    }
    writer.integer(input.removals.size(), 4);
    for (const auto& row : input.removals) {
        writer.integer(row.area.to_ull(), 8);
        writer.integer(row.object.to_ull(), 8);
    }
    writer.integer(input.primitives.size(), 4);
    for (const auto& row : input.primitives) {
        writer.integer(row.target.owner.to_ull(), 8);
        writer.integer(row.target.schema, 4);
        writer.integer(row.target.field, 4);
        writer.integer(row.first, 4);
        writer.integer(row.count, 4);
    }
    writer.integer(input.texts.size(), 4);
    for (const auto& row : input.texts) {
        writer.integer(row.owner.to_ull(), 8);
        writer.text(row.field);
        writer.integer(row.translation, 4);
    }
    writer.integer(input.spatial.size(), 4);
    for (const auto& row : input.spatial) {
        writer.integer(row.owner.to_ull(), 8);
        writer.integer(static_cast<uint8_t>(row.field), 1);
    }
    writer.integer(input.spawns.size(), 4);
    for (const auto owner : input.spawns) {
        writer.integer(owner.to_ull(), 8);
    }
    writer.integer(input.variables.size(), 4);
    for (const auto& row : input.variables) {
        writer.integer(row.owner.to_ull(), 8);
        writer.text(row.name);
        writer.integer(static_cast<uint8_t>(row.type), 1);
    }
    writer.integer(input.variable_new_names.size(), 4);
    for (const auto flag : input.variable_new_names) {
        writer.integer(flag, 1);
    }
    writer.integer(input.placements.size(), 4);
    for (const auto& row : input.placements) {
        writer.integer(row.owner.to_ull(), 8);
        writer.integer(row.item.to_ull(), 8);
    }
    encode_tile_grids(writer, input.tile_grids);
    writer.integer(input.tiles.size(), 4);
    for (const auto& row : input.tiles) {
        const auto grid = std::ranges::lower_bound(input.tile_grids, row.owner, {}, &TileGridIdentity::owner);
        writer.integer(grid - input.tile_grids.begin(), 4);
        writer.integer(row.tile, 4);
        writer.integer(row.field, 4);
    }
    writer.integer(input.arrays.size(), 4);
    for (const auto& row : input.arrays) {
        writer.integer(row.owner.to_ull(), 8);
        writer.integer(row.schema, 4);
        writer.integer(row.field, 4);
    }
    writer.integer(input.dependencies.size(), 4);
    for (const auto& row : input.dependencies) {
        writer.integer(row.target.owner.to_ull(), 8);
        writer.integer(row.target.schema, 4);
        writer.integer(row.target.field, 4);
        writer.integer(row.first, 4);
        writer.integer(row.count, 4);
    }
    writer.integer(input.records.size(), 4);
    for (const auto& row : input.records) {
        writer.integer(row.owner.to_ull(), 8);
        writer.integer(row.schema, 4);
        writer.integer(row.field, 4);
    }
    return std::move(writer.bytes);
}

WorkspaceCaptureQuery decode_capture_query(std::string_view input)
{
    require_with_context(input.size() <= max_message_bytes && input.starts_with("RNWQ"), "Invalid capture query frame");
    Decoding reader{input.substr(4)};
    const auto version = reader.integer(4);
    require_with_context(version == 1, "Unsupported capture query version");
    WorkspaceCaptureQuery result;
    result.request = reader.integer(8);
    result.world = reader.integer(8);
    result.generation = reader.integer(8);
    result.preview_area = ObjectHandle::from_ull(reader.integer(8));
    result.preview_sources.resize(reader.count(4, 9));
    for (auto& row : result.preview_sources) {
        row.name = reader.text(Resref::maximum_size);
        row.type = static_cast<uint32_t>(reader.integer(4));
    }
    result.removals.resize(reader.count(128, 16));
    for (auto& row : result.removals) {
        row.area = ObjectHandle::from_ull(reader.integer(8));
        row.object = ObjectHandle::from_ull(reader.integer(8));
    }
    result.primitives.resize(reader.count(smalls::propset_snapshot_fields_limit, 24));
    for (auto& row : result.primitives) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.schema = static_cast<uint32_t>(reader.integer(4));
        row.target.field = static_cast<uint32_t>(reader.integer(4));
        row.first = static_cast<uint32_t>(reader.integer(4));
        row.count = static_cast<uint32_t>(reader.integer(4));
    }
    result.texts.resize(reader.count(object_locstring_batch_limit, 17));
    for (auto& row : result.texts) {
        row.owner = ObjectHandle::from_ull(reader.integer(8));
        row.field = reader.text(256);
        row.translation = static_cast<uint32_t>(reader.integer(4));
    }
    result.spatial.resize(reader.count(object_spatial_slots_limit, 9));
    for (auto& row : result.spatial) {
        row.owner = ObjectHandle::from_ull(reader.integer(8));
        row.field = static_cast<ObjectSpatialField>(reader.integer(1));
    }
    result.spawns.resize(reader.count(object_spawn_owners_limit, 8));
    for (auto& owner : result.spawns) {
        owner = ObjectHandle::from_ull(reader.integer(8));
    }
    result.variables.resize(reader.count(scalar_variable_page_limit, 13));
    for (auto& row : result.variables) {
        row.owner = ObjectHandle::from_ull(reader.integer(8));
        row.name = reader.text(scalar_variable_text_limit);
        row.type = static_cast<ScalarVariableType>(reader.integer(1));
    }
    result.variable_new_names.resize(reader.count(scalar_variable_page_limit, 1));
    for (auto& flag : result.variable_new_names) {
        flag = static_cast<uint8_t>(reader.integer(1));
    }
    result.placements.resize(reader.count(inventory_placement_rows_limit, 16));
    for (auto& row : result.placements) {
        row.owner = ObjectHandle::from_ull(reader.integer(8));
        row.item = ObjectHandle::from_ull(reader.integer(8));
    }
    decode_tile_grids(reader, result.tile_grids);
    result.tiles.resize(reader.count(tile_assignment_fields_limit, 12));
    for (auto& row : result.tiles) {
        const auto grid = reader.integer(4);
        require_with_context(grid < result.tile_grids.size(), "Tile capture grid index is invalid");
        row.owner = result.tile_grids[grid].owner;
        row.tile = static_cast<uint32_t>(reader.integer(4));
        row.field = static_cast<uint32_t>(reader.integer(4));
    }
    result.arrays.resize(reader.count(smalls::propset_snapshot_fields_limit, 16));
    for (auto& row : result.arrays) {
        row.owner = ObjectHandle::from_ull(reader.integer(8));
        row.schema = static_cast<uint32_t>(reader.integer(4));
        row.field = static_cast<uint32_t>(reader.integer(4));
    }
    result.dependencies.resize(reader.count(smalls::propset_snapshot_fields_limit, 24));
    for (auto& row : result.dependencies) {
        row.target.owner = ObjectHandle::from_ull(reader.integer(8));
        row.target.schema = static_cast<uint32_t>(reader.integer(4));
        row.target.field = static_cast<uint32_t>(reader.integer(4));
        row.first = static_cast<uint32_t>(reader.integer(4));
        row.count = static_cast<uint32_t>(reader.integer(4));
    }
    result.records.resize(reader.count(smalls::record_snapshot_batch_limit, 16));
    for (auto& row : result.records) {
        row.owner = ObjectHandle::from_ull(reader.integer(8));
        row.schema = static_cast<uint32_t>(reader.integer(4));
        row.field = static_cast<uint32_t>(reader.integer(4));
    }
    require_with_context(reader.bytes.empty(), "Trailing capture query bytes");
    validate_capture(result);
    return result;
}

std::string encode_capture(const WorkspaceCaptureReply& input)
{
    const auto capacity = validate_capture(input);
    Encoding writer;
    writer.limit = max_message_bytes;
    writer.bytes.reserve(std::min(capacity, writer.limit));
    writer.bytes = "RNWC";
    writer.integer(1, 4);
    writer.integer(input.request, 8);
    writer.integer(static_cast<uint8_t>(input.status), 1);
    writer.integer(input.assignments.propsets.world, 8);
    writer.integer(input.assignments.propsets.generation, 8);
    writer.integer(input.preview_area.to_ull(), 8);
    writer.integer(input.preview_sequence, 8);
    encode_removals(writer, input.removals);
    encode_assignments(writer, input.assignments);
    return std::move(writer.bytes);
}

WorkspaceCaptureReply decode_capture_reply(std::string_view input)
{
    require_with_context(input.size() <= max_message_bytes && input.starts_with("RNWC"), "Invalid capture reply frame");
    Decoding reader{input.substr(4)};
    const auto version = reader.integer(4);
    require_with_context(version == 1, "Unsupported capture reply version");
    WorkspaceCaptureReply result;
    result.request = reader.integer(8);
    result.status = static_cast<WorkspaceCaptureStatus>(reader.integer(1));
    result.assignments.propsets.world = reader.integer(8);
    result.assignments.propsets.generation = reader.integer(8);
    result.preview_area = ObjectHandle::from_ull(reader.integer(8));
    result.preview_sequence = reader.integer(8);
    decode_removals(reader, result.removals);
    decode_assignments(reader, result.assignments);
    require_with_context(reader.bytes.empty(), "Trailing capture reply bytes");
    validate_capture(result);
    return result;
}

// Same all-or-nothing batch contract for the four capture codec transforms.
template <typename Input, typename Output, typename Transform>
bool transform_captures(std::span<const Input> input, std::span<Output> output, std::string& error, Transform transform)
{
    error.clear();
    try {
        require_with_context(input.size() <= 8 && input.size() == output.size(), "Invalid capture batch capacity");
        std::array<Output, 8> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/capture] message={}", i);
            staged[i] = transform(input[i]);
        }
        static_assert(std::is_nothrow_move_assignable_v<Output>);
        std::ranges::move(std::span{staged}.first(input.size()), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace

bool encode_workspace_intents(std::span<const WorkspaceIntent> input, std::span<std::string> output, std::string& error)
{
    ERRARE("[server/intents] encode requests={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() <= 8 && input.size() == output.size(), "Invalid workspace intent batch capacity");
        std::array<std::string, 8> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/intents] encode request={}", i);
            staged[i] = encode(input[i], validate(input[i]), max_message_bytes);
        }
        std::ranges::move(std::span{staged}.first(input.size()), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool decode_workspace_intents(std::span<const std::string_view> input, std::span<WorkspaceIntent> output, std::string& error)
{
    ERRARE("[server/intents] decode requests={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() <= 8 && input.size() == output.size(), "Invalid workspace intent batch capacity");
        std::array<WorkspaceIntent, 8> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/intents] decode request={} bytes={}", i, input[i].size());
            staged[i] = decode(input[i]);
        }
        static_assert(std::is_nothrow_move_assignable_v<WorkspaceIntent>);
        std::ranges::move(std::span{staged}.first(input.size()), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool encode_workspace_capture_queries(std::span<const WorkspaceCaptureQuery> input, std::span<std::string> output, std::string& error)
{
    ERRARE("[server/capture] encode queries={}", input.size());
    return transform_captures(input, output, error, [](const auto& row) { return encode_capture(row); });
}

bool decode_workspace_capture_queries(std::span<const std::string_view> input, std::span<WorkspaceCaptureQuery> output, std::string& error)
{
    ERRARE("[server/capture] decode queries={}", input.size());
    return transform_captures(input, output, error, decode_capture_query);
}

bool encode_workspace_capture_replies(std::span<const WorkspaceCaptureReply> input, std::span<std::string> output, std::string& error)
{
    ERRARE("[server/capture] encode replies={}", input.size());
    return transform_captures(input, output, error, [](const auto& row) { return encode_capture(row); });
}

bool decode_workspace_capture_replies(std::span<const std::string_view> input, std::span<WorkspaceCaptureReply> output, std::string& error)
{
    ERRARE("[server/capture] decode replies={}", input.size());
    return transform_captures(input, output, error, decode_capture_reply);
}

bool identify_workspace_intents(std::span<const WorkspaceIntent> input, std::span<WorkspaceRequest> output, std::string& error)
{
    ERRARE("[server/intents] identify requests={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() <= 8 && input.size() == output.size(), "Invalid workspace intent batch capacity");
        std::array<size_t, 8> capacities{};
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/intents] request={} stream={} sequence={}", i, input[i].stream, input[i].sequence);
            capacities[i] = validate(input[i]);
        }
        std::array<WorkspaceRequest, 8> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            staged[i] = {input[i].store_token, input[i].stream, input[i].sequence, detail::workspace_digest(encode(input[i], capacities[i]))};
        }
        static_assert(std::is_nothrow_move_assignable_v<WorkspaceRequest>);
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
