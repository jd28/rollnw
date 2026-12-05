#include "propset_snapshot.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "PropsetPool.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <tuple>
#include <utility>

namespace nw::smalls {
namespace {

void validate_payload(const PropsetSnapshot& snapshot, std::span<const uint32_t> elements, std::string_view role, bool arrays = false)
{
    ERRARE("[smalls/edits] validating {} snapshot", role);
    require_with_context(snapshot.fields.size() <= propset_snapshot_fields_limit, "Propset edits exceed 128 fields");
    require_with_context(elements.size() <= propset_edit_elements_limit, "Propset edits exceed 16384 indexed elements");
    size_t bytes = snapshot.fields.size() * sizeof(PropsetSnapshotField);
    const auto charge = [&](size_t count, size_t stride) {
        require_with_context(count <= (propset_snapshot_bytes_limit - bytes) / stride, "Propset edit snapshot exceeds 1 MiB");
        bytes += count * stride;
    };
    charge(snapshot.integers.size(), sizeof(int32_t));
    charge(snapshot.reals.size(), sizeof(float));
    charge(snapshot.booleans.size(), sizeof(uint8_t));
    charge(snapshot.resources.size(), sizeof(std::string));
    require_with_context(arrays || snapshot.resources.empty(), "Resource references require whole-array replacement");
    for (const auto& text : snapshot.resources) {
        require_with_context(text.size() <= Resref::maximum_size && text.find('\0') == std::string::npos
                && string::valid_utf8(text),
            "Invalid resource-reference array value");
        charge(text.size(), 1);
    }
    charge(elements.size(), sizeof(uint32_t));
    const std::array sizes{snapshot.integers.size(), snapshot.reals.size(), snapshot.booleans.size(), snapshot.resources.size()};
    std::array<size_t, 4> used{};
    size_t indexed = 0;
    for (size_t i = 0; i < snapshot.fields.size(); ++i) {
        const auto& row = snapshot.fields[i];
        ERRARE("[smalls/edits] payload row={} owner={} binding={} first={} count={} total={}",
            i, row.owner.to_ull(), row.binding, row.first, row.count, row.total);
        const size_t column = static_cast<size_t>(row.primitive);
        require_with_context(column < used.size(), "Invalid propset edit primitive");
        require_with_context(arrays || row.primitive != PropsetPrimitive::resref, "Resource references require whole-array replacement");
        require_with_context(row.present && (arrays || (row.count && (!elements.empty() || row.count <= propset_snapshot_page_limit)))
                && row.total <= propset_snapshot_array_limit && row.first <= row.total
                && row.count <= row.total - row.first,
            arrays ? "Array replacements require present bounded fields" : "Propset edits require present nonempty exact ranges");
        if (arrays) {
            require_with_context(row.first == 0 && row.count == row.total, "Array replacements require whole fields");
            for (size_t prior = 0; prior < i; ++prior) {
                require_with_context(snapshot.fields[prior].owner != row.owner || snapshot.fields[prior].binding != row.binding,
                    "Array replacement fields must be unique");
            }
        }
        if (!elements.empty()) {
            require_with_context(row.first == 0 && indexed <= elements.size() && row.count <= elements.size() - indexed,
                "Indexed propset rows require first=0 and packed indices");
            const auto selected = elements.subspan(indexed, row.count);
            for (size_t j = 0; j < selected.size(); ++j) {
                ERRARE("[smalls/edits] selected={} element={} total={}", j, selected[j], row.total);
                require_with_context(selected[j] < row.total && (!j || selected[j - 1] < selected[j]),
                    "Indexed propset elements must be strictly increasing and within extent");
            }
            for (size_t prior = 0; prior < i; ++prior) {
                const auto& other = snapshot.fields[prior];
                require_with_context(other.owner != row.owner || other.binding != row.binding,
                    "Indexed propset groups must be unique");
            }
            indexed += row.count;
        }
        require_with_context(row.offset == used[column] && used[column] <= sizes[column]
                && row.count <= sizes[column] - used[column],
            "Propset edit columns must be packed in row order");
        used[column] += row.count;
    }
    require_with_context(used == sizes, "Unused propset edit values");
    require_with_context(indexed == elements.size(), "Unused propset edit indices");
    const auto real = std::ranges::find_if(snapshot.reals, [](float value) { return !std::isfinite(value); });
    if (real != snapshot.reals.end()) {
        ERRARE("[smalls/edits] real column index={} value={}", real - snapshot.reals.begin(), *real);
        require_with_context(false, "Propset edit floats must be finite");
    }
    const auto boolean = std::ranges::find_if(snapshot.booleans, [](uint8_t value) { return value > 1; });
    if (boolean != snapshot.booleans.end()) {
        ERRARE("[smalls/edits] boolean column index={} value={}", boolean - snapshot.booleans.begin(), *boolean);
        require_with_context(false, "Propset edit booleans must be 0 or 1");
    }
}

bool same_binding(const PropsetFieldDescription& a, const PropsetFieldDescription& b)
{
    const auto fields = [](const PropsetFieldDescription& row) {
        return std::tie(row.schema, row.field, row.native_storage, row.field_type, row.element_type, row.storage_type,
            row.schema_name, row.field_name, row.type_name, row.element_name,
            row.primitive, row.shape, row.extent);
    };
    return fields(a) == fields(b);
}

std::span<const uint8_t> values(const PropsetSnapshotField& row, std::span<const int32_t> integers,
    std::span<const float> reals, std::span<const uint8_t> booleans)
{
    if (!row.count) { return {}; }
    switch (row.primitive) {
    case PropsetPrimitive::integer:
        return {reinterpret_cast<const uint8_t*>(integers.data() + row.offset), row.count * sizeof(int32_t)};
    case PropsetPrimitive::real:
        return {reinterpret_cast<const uint8_t*>(reals.data() + row.offset), row.count * sizeof(float)};
    case PropsetPrimitive::boolean:
        return {booleans.data() + row.offset, row.count};
    case PropsetPrimitive::resref:
        require_with_context(false, "Resource references require native array packing");
        break;
    }
    return {};
}

std::span<const uint8_t> values(const PropsetSnapshot& snapshot, const PropsetSnapshotField& row)
{
    return values(row, snapshot.integers, snapshot.reals, snapshot.booleans);
}

std::vector<uint8_t> pack_resource_values(const PropsetSnapshot& snapshot, const PropsetSnapshotField& row)
{
    std::vector<uint8_t> result(row.count * sizeof(Resref));
    for (uint32_t i = 0; i < row.count; ++i) {
        const auto& text = snapshot.resources[row.offset + i];
        const Resref value{text};
        require_with_context(value.view() == text, "Resource-reference array value is not canonical");
        static_assert(std::is_trivially_copyable_v<Resref>);
        std::memcpy(result.data() + i * sizeof(Resref), &value, sizeof(value));
    }
    return result;
}

} // namespace

PreparedPropsetFields::PreparedPropsetFields(PreparedPropsetFields&& other) noexcept
{
    *this = std::move(other);
}

PreparedPropsetFields& PreparedPropsetFields::operator=(PreparedPropsetFields&& other) noexcept
{
    if (this != &other) {
        runtime_ = std::exchange(other.runtime_, nullptr);
        generation_ = std::exchange(other.generation_, 0);
        ready_ = std::exchange(other.ready_, false);
        count_ = std::exchange(other.count_, 0);
        destinations_ = other.destinations_;
        // std::vector transfers these allocations. Replacement and index spans
        // keep referring to the same owned bytes after the token moves.
        integers_ = std::move(other.integers_);
        reals_ = std::move(other.reals_);
        booleans_ = std::move(other.booleans_);
        elements_ = std::move(other.elements_);
        item_visuals_ = std::move(other.item_visuals_);
        has_item_visuals_ = std::exchange(other.has_item_visuals_, false);
        area_module_ = std::move(other.area_module_);
        has_area_module_ = std::exchange(other.has_area_module_, false);
    }
    return *this;
}

bool Runtime::prepare_propset_fields(const PropsetFieldBindings& bindings,
    const PropsetSnapshot& expected, const PropsetSnapshot& desired,
    PreparedPropsetFields& prepared, std::string& error, FieldEditFailure* failure)
{
    return prepare_propset_fields(bindings, expected, desired, {}, prepared, error, failure);
}

bool Runtime::prepare_propset_fields(const PropsetFieldBindings& bindings,
    const PropsetSnapshot& expected, const PropsetSnapshot& desired,
    std::span<const uint32_t> elements, PreparedPropsetFields& prepared, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[smalls/edits] preparing {} primitive fields", expected.fields.size());
    error.clear();
    FieldEditFailure reason = FieldEditFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        require_with_context(this == &kernel::runtime(), "Propset edits require the active kernel Runtime");
        require_with_context(propsets_ && bindings.generation() == propsets_->generation(), "Stale or missing propset edit bindings");
        validate_payload(expected, elements, "expected");
        validate_payload(desired, elements, "desired");
        require_with_context(expected.fields == desired.fields, "Propset edit selection metadata differs");

        std::array<uint32_t, propset_snapshot_fields_limit> selected_bindings{};
        std::array<PropsetFieldRequest, propset_snapshot_fields_limit> requests{};
        std::array<PropsetFieldSelection, propset_snapshot_fields_limit> selections{};
        std::array<ObjectHandle, propset_snapshot_objects_limit> owners{};
        size_t owner_count = 0;
        size_t selected_count = 0;
        for (size_t i = 0; i < expected.fields.size(); ++i) {
            const auto& row = expected.fields[i];
            ERRARE("[smalls/edits] row={} owner={} binding={}", i, row.owner.to_ull(), row.binding);
            require_with_context(row.binding < bindings.fields().size(), "Propset edit binding index is out of range");
            const auto& field = bindings.fields()[row.binding];
            require_with_context(row.primitive == field.primitive, "Propset edit primitive differs from binding");
            if (!elements.empty()) {
                require_with_context(field.shape == PropsetFieldShape::scalar || field.shape == PropsetFieldShape::fixed_array,
                    "Indexed propset edits require scalar or fixed storage");
                const auto admitted = std::span{owners}.first(owner_count);
                if (std::ranges::find(admitted, row.owner) == admitted.end()) {
                    require_with_context(owner_count < owners.size(), "Propset edits exceed 16 objects");
                    owners[owner_count++] = row.owner;
                }
            }
            const auto used = std::span{selected_bindings}.first(selected_count);
            if (std::ranges::find(used, row.binding) == used.end()) {
                selected_bindings[selected_count] = row.binding;
                requests[selected_count++] = {field.schema, field.field, field.native_storage};
            }
            selections[i] = {row.owner, row.binding, row.first, row.count};
        }

        // Validate the current descriptions and backing allocations before
        // capture can read a reflected offset. Only selected bindings are visited.
        PropsetFieldBindings current_bindings;
        const bool described = describe_propset_fields(std::span{requests}.first(selected_count), current_bindings, error);
        require_with_context(described, error);
        for (size_t i = 0; i < selected_count; ++i) {
            require_with_context(same_binding(current_bindings.fields()[i], bindings.fields()[selected_bindings[i]]),
                "Propset edit binding layout changed");
        }
        std::array<PropsetPoolManager::FieldStorage, propset_snapshot_fields_limit> destinations{};
        std::array<ObjectItemVisualAssignment, object_item_visual_slots_limit> visual_rows{};
        size_t visual_count = 0;
        std::array<ObjectAreaModuleAssignment, object_area_module_slots_limit> area_module_rows{};
        size_t area_module_count = 0;
        size_t visual_element_offset = 0;
        for (size_t i = 0; i < expected.fields.size(); ++i) {
            const auto& row = expected.fields[i];
            const auto& binding = bindings.fields()[row.binding];
            ERRARE("[smalls/edits] prepare owner={} schema='{}' field='{}' first={} count={} total={}",
                row.owner.to_ull(), std::string_view{binding.schema_name}, std::string_view{binding.field_name},
                row.first, row.count, row.total);
            if (binding.native_storage == PropsetNativeStorage::item_visuals) {
                require_with_context(row.primitive == PropsetPrimitive::integer && row.total == binding.extent,
                    "Native item visual edit shape mismatch");
                const auto visual_field = static_cast<ObjectItemVisualField>(binding.field);
                const int32_t max_value = visual_field == ObjectItemVisualField::model_part ? UINT16_MAX : UINT8_MAX;
                for (uint32_t j = 0; j < row.count; ++j) {
                    const uint32_t slot = elements.empty() ? (row.first + j) : elements[visual_element_offset + j];
                    const int32_t before_val = expected.integers[row.offset + j];
                    const int32_t after_val = desired.integers[row.offset + j];
                    require_with_context(slot < binding.extent && before_val >= 0 && before_val <= max_value
                            && after_val >= 0 && after_val <= max_value,
                        "Native item visual slot or value is out of range");
                    require_with_context(visual_count < visual_rows.size(),
                        "Native item visual edits exceed 128 slots");
                    visual_rows[visual_count++] = {{row.owner, visual_field, static_cast<uint8_t>(slot)},
                        static_cast<uint16_t>(before_val), static_cast<uint16_t>(after_val)};
                }
                visual_element_offset += row.count;
                continue;
            }
            if (binding.native_storage == PropsetNativeStorage::area_fields
                || binding.native_storage == PropsetNativeStorage::module_fields) {
                const auto kind = binding.native_storage == PropsetNativeStorage::area_fields
                    ? ObjectNativeFieldKind::area
                    : ObjectNativeFieldKind::module;
                require_with_context(row.total == binding.extent, "Native Area/Module edit shape mismatch");
                for (uint32_t j = 0; j < row.count; ++j) {
                    const uint32_t slot = elements.empty() ? (row.first + j) : elements[visual_element_offset + j];
                    require_with_context(slot < binding.extent, "Native Area/Module slot is out of range");
                    require_with_context(area_module_count < area_module_rows.size(),
                        "Native Area/Module edits exceed 128 slots");
                    ObjectNativeScalarValue before_val{};
                    ObjectNativeScalarValue after_val{};
                    if (row.primitive == PropsetPrimitive::real) {
                        before_val.is_real = true;
                        before_val.real = expected.reals[row.offset + j];
                        after_val.is_real = true;
                        after_val.real = desired.reals[row.offset + j];
                    } else {
                        require_with_context(row.primitive == PropsetPrimitive::integer,
                            "Native Area/Module edit primitive mismatch");
                        before_val.integer = expected.integers[row.offset + j];
                        after_val.integer = desired.integers[row.offset + j];
                    }
                    area_module_rows[area_module_count++] = {
                        {row.owner, kind, static_cast<uint8_t>(binding.field), static_cast<uint8_t>(slot)},
                        before_val, after_val};
                }
                visual_element_offset += row.count;
                continue;
            }
            visual_element_offset += row.count;
            auto storage = row;
            if (!elements.empty()) { storage.count = storage.total; }
            require_with_context(propsets_->prepare_primitive_field(*this, binding, storage, destinations[i], reason),
                "Propset edit storage is absent, changed or incompatible");
        }

        if (elements.empty()) {
            PropsetSnapshot current;
            const bool captured = capture_propset_fields(bindings, std::span{selections}.first(expected.fields.size()), current, error);
            require_with_context(captured, error);
            reason = FieldEditFailure::value_changed;
            require_with_context(current.fields == expected.fields && current.integers == expected.integers
                    && current.booleans == expected.booleans && current.reals.size() == expected.reals.size()
                    && std::equal(current.reals.begin(), current.reals.end(), expected.reals.begin(), [](float a, float b) {
                           return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
                       }),
                "Propset edit expected values or extents changed");
            reason = FieldEditFailure::unavailable;
        } else {
            size_t first = 0;
            for (size_t i = 0; i < expected.fields.size(); ++i) {
                const auto& row = expected.fields[i];
                if (bindings.fields()[row.binding].native_storage != PropsetNativeStorage::propset) {
                    first += row.count;
                    continue;
                }
                const auto before = values(expected, row);
                const auto stride = before.size() / row.count;
                const auto selected = elements.subspan(first, row.count);
                require_with_context(destinations[i].values.size() == row.total * stride, "Indexed propset storage width mismatch");
                for (size_t j = 0; j < selected.size(); ++j) {
                    ERRARE("[smalls/edits] indexed row={} owner={} binding={} element={}", i, row.owner.to_ull(), row.binding, selected[j]);
                    reason = FieldEditFailure::value_changed;
                    require_with_context(std::memcmp(destinations[i].values.data() + selected[j] * stride,
                                             before.data() + j * stride, stride)
                            == 0,
                        "Indexed propset expected value changed");
                    reason = FieldEditFailure::unavailable;
                }
                first += row.count;
            }
        }

        PreparedPropsetFields staged;
        if (visual_count > 0) {
            const bool visuals_ready = prepare_object_item_visual_fields(
                std::span{visual_rows}.first(visual_count), kernel::services().generation(),
                staged.item_visuals_, error, &reason);
            require_with_context(visuals_ready, error);
            staged.has_item_visuals_ = true;
        }
        if (area_module_count > 0) {
            const bool native_ready = prepare_object_area_module_fields(
                std::span{area_module_rows}.first(area_module_count), kernel::services().generation(),
                staged.area_module_, error, &reason);
            require_with_context(native_ready, error);
            staged.has_area_module_ = true;
        }
        staged.integers_ = desired.integers;
        staged.reals_ = desired.reals;
        staged.booleans_ = desired.booleans;
        staged.elements_.assign(elements.begin(), elements.end());
        size_t bytes = expected.fields.size() * sizeof(PropsetSnapshotField);
        const auto charge = [&](size_t count, size_t stride) {
            require_with_context(count <= (propset_snapshot_bytes_limit - bytes) / stride, "Prepared propset values exceed 1 MiB");
            bytes += count * stride;
        };
        charge(staged.integers_.capacity(), sizeof(int32_t));
        charge(staged.reals_.capacity(), sizeof(float));
        charge(staged.booleans_.capacity(), sizeof(uint8_t));
        charge(staged.elements_.capacity(), sizeof(uint32_t));
        size_t first = 0;
        for (size_t i = 0; i < expected.fields.size(); ++i) {
            const auto& row = expected.fields[i];
            if (bindings.fields()[row.binding].native_storage != PropsetNativeStorage::propset) {
                first += row.count;
                continue;
            }
            const auto before = values(expected, row);
            const auto after = values(desired, row);
            if (elements.empty()) {
                require_with_context(destinations[i].values.size() == after.size(), "Propset edit storage width mismatch");
            }
            if (std::memcmp(before.data(), after.data(), after.size()) != 0) {
                const auto replacement = values(row, staged.integers_, staged.reals_, staged.booleans_);
                const auto selected = elements.empty() ? std::span<const uint32_t>{} : std::span<const uint32_t>{staged.elements_}.subspan(first, row.count);
                staged.destinations_[staged.count_++] = {destinations[i].header, destinations[i].values,
                    replacement, selected, bindings.fields()[row.binding].field, static_cast<uint32_t>(after.size() / row.count)};
            }
            first += row.count;
        }
        staged.runtime_ = this;
        staged.generation_ = propsets_->generation();
        staged.ready_ = true;
        prepared = std::move(staged);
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

bool Runtime::can_publish_propset_fields(const PreparedPropsetFields& prepared) const noexcept
{
    // Inspect only the explicit live receiver and token metadata before touching
    // any borrowed destination. Pool generation also rejects reused addresses.
    return prepared.ready_ && prepared.runtime_ == this && propsets_
        && prepared.generation_ == propsets_->generation()
        && (!prepared.has_item_visuals_ || prepared.item_visuals_.can_publish())
        && (!prepared.has_area_module_ || prepared.area_module_.can_publish());
}

void Runtime::publish_propset_fields_unchecked(PreparedPropsetFields&& prepared) noexcept
{
    prepared.ready_ = false;
    if (prepared.has_item_visuals_) {
        prepared.item_visuals_.publish_unchecked();
        prepared.has_item_visuals_ = false;
    }
    if (prepared.has_area_module_) {
        prepared.area_module_.publish_unchecked();
        prepared.has_area_module_ = false;
    }
    for (size_t i = 0; i < prepared.count_; ++i) {
        const auto& row = prepared.destinations_[i];
        if (row.elements.empty()) {
            std::memcpy(row.values.data(), row.replacement.data(), row.replacement.size());
        } else {
            for (size_t j = 0; j < row.elements.size(); ++j) {
                std::memcpy(row.values.data() + row.elements[j] * row.stride,
                    row.replacement.data() + j * row.stride, row.stride);
            }
        }
    }
    for (size_t i = 0; i < prepared.count_; ++i) {
        const auto& row = prepared.destinations_[i];
        propsets_->mark_entry_dirty(row.header, row.field);
    }
}

bool Runtime::publish_propset_fields(PreparedPropsetFields&& prepared) noexcept
{
    if (!can_publish_propset_fields(prepared)) { return false; }
    publish_propset_fields_unchecked(std::move(prepared));
    return true;
}

bool Runtime::apply_propset_fields(const PropsetFieldBindings& bindings,
    const PropsetSnapshot& expected, const PropsetSnapshot& desired, std::string& error)
{
    PreparedPropsetFields prepared;
    if (!prepare_propset_fields(bindings, expected, desired, prepared, error)) { return false; }
    if (!publish_propset_fields(std::move(prepared))) {
        error = error_with_context("Invalid prepared propset publication receiver");
        return false;
    }
    return true;
}

PreparedPropsetArrays::PreparedPropsetArrays(PreparedPropsetArrays&& other) noexcept
{
    *this = std::move(other);
}

PreparedPropsetArrays& PreparedPropsetArrays::operator=(PreparedPropsetArrays&& other) noexcept
{
    if (this != &other) {
        runtime_ = std::exchange(other.runtime_, nullptr);
        generation_ = std::exchange(other.generation_, 0);
        ready_ = std::exchange(other.ready_, false);
        destinations_ = std::move(other.destinations_);
        item_properties_ = std::move(other.item_properties_);
        has_item_properties_ = std::exchange(other.has_item_properties_, false);
    }
    return *this;
}

bool Runtime::prepare_propset_arrays(const PropsetFieldBindings& bindings,
    const PropsetSnapshot& expected, const PropsetSnapshot& desired,
    PreparedPropsetArrays& prepared, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[smalls/edits] preparing {} whole primitive arrays", expected.fields.size());
    error.clear();
    auto reason = FieldEditFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        require_with_context(this == &kernel::runtime() && propsets_ && bindings.generation() == propsets_->generation(),
            "Array replacements require current kernel Runtime bindings");
        validate_payload(expected, {}, "expected arrays", true);
        validate_payload(desired, {}, "desired arrays", true);
        require_with_context(expected.fields.size() == desired.fields.size(), "Array replacement row counts differ");
        require_with_context(expected.integers.size() + expected.reals.size() + expected.booleans.size()
                    + desired.integers.size() + desired.reals.size() + desired.booleans.size()
                    + expected.resources.size() + desired.resources.size()
                <= propset_edit_elements_limit,
            "Array replacements exceed 16384 combined elements");
        std::array<uint32_t, propset_snapshot_fields_limit> selected{};
        std::array<PropsetFieldRequest, propset_snapshot_fields_limit> requests{};
        size_t selected_count = 0;
        for (const auto& row : expected.fields) {
            require_with_context(row.binding < bindings.fields().size(), "Array replacement binding is out of range");
            const auto used = std::span{selected}.first(selected_count);
            if (std::ranges::find(used, row.binding) == used.end()) {
                const auto& binding = bindings.fields()[row.binding];
                selected[selected_count] = row.binding;
                requests[selected_count++] = {binding.schema, binding.field};
            }
        }
        PropsetFieldBindings current;
        const bool described = describe_propset_fields(std::span{requests}.first(selected_count), current, error);
        require_with_context(described, error);
        for (size_t i = 0; i < selected_count; ++i) {
            require_with_context(same_binding(current.fields()[i], bindings.fields()[selected[i]]), "Array replacement binding layout changed");
        }
        PreparedPropsetArrays staged;
        staged.destinations_.reserve(expected.fields.size());
        std::array<ObjectHandle, propset_snapshot_objects_limit> owners{};
        size_t owner_count = 0;
        for (size_t i = 0; i < expected.fields.size(); ++i) {
            const auto& before = expected.fields[i];
            const auto& after = desired.fields[i];
            ERRARE("[smalls/edits] array row={} owner={} binding={} before={} after={}",
                i, before.owner.to_ull(), before.binding, before.count, after.count);
            require_with_context(before.owner == after.owner && before.binding == after.binding && before.primitive == after.primitive,
                "Array replacement identities differ");
            const auto& binding = bindings.fields()[before.binding];
            require_with_context(binding.shape == PropsetFieldShape::dynamic_array && binding.primitive == before.primitive,
                "Array replacements require matching dynamic primitive fields");
            if (std::ranges::find(std::span{owners}.first(owner_count), before.owner) == std::span{owners}.first(owner_count).end()) {
                require_with_context(owner_count < owners.size(), "Array replacements exceed 16 owners");
                owners[owner_count++] = before.owner;
            }
            PropsetPoolManager::FieldStorage storage;
            require_with_context(propsets_->prepare_primitive_field(*this, binding, before, storage, reason),
                "Array replacement storage is absent, changed or incompatible");
            std::vector<uint8_t> before_resources, after_resources;
            std::span<const uint8_t> before_bytes, after_bytes;
            if (before.primitive == PropsetPrimitive::resref) {
                before_resources = pack_resource_values(expected, before);
                after_resources = pack_resource_values(desired, after);
                before_bytes = before_resources;
                after_bytes = after_resources;
            } else {
                before_bytes = values(expected, before);
                after_bytes = values(desired, after);
            }
            reason = FieldEditFailure::value_changed;
            require_with_context(std::ranges::equal(storage.values, before_bytes), "Array replacement expected values changed");
            reason = FieldEditFailure::unavailable;
            if (!std::ranges::equal(before_bytes, after_bytes)) {
                PreparedPropsetArrays::Destination row{storage.header, storage.array, binding.field, after.count, {}};
                row.bytes.assign(after_bytes.begin(), after_bytes.end());
                staged.destinations_.push_back(std::move(row));
            }
        }
        staged.runtime_ = this;
        staged.generation_ = propsets_->generation();
        staged.ready_ = true;
        prepared = std::move(staged);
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

bool Runtime::can_publish_propset_arrays(const PreparedPropsetArrays& prepared) const noexcept
{
    return prepared.ready_ && prepared.runtime_ == this && propsets_ && prepared.generation_ == propsets_->generation()
        && (!prepared.has_item_properties_ || can_publish_object_item_properties(prepared.item_properties_));
}

void Runtime::publish_propset_arrays_unchecked(PreparedPropsetArrays&& prepared) noexcept
{
    prepared.ready_ = false;
    for (auto& row : prepared.destinations_) {
        propsets_->publish_flat_array(row.array, row.bytes, row.count);
        propsets_->mark_entry_dirty(row.header, row.field);
    }
    if (prepared.has_item_properties_) {
        prepared.has_item_properties_ = false;
        publish_object_item_properties_unchecked(std::move(prepared.item_properties_));
    }
}

bool Runtime::publish_propset_arrays(PreparedPropsetArrays&& prepared) noexcept
{
    if (!can_publish_propset_arrays(prepared)) { return false; }
    publish_propset_arrays_unchecked(std::move(prepared));
    return true;
}

} // namespace nw::smalls
