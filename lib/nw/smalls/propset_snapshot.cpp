#include "propset_snapshot.hpp"
#include "propset_records.hpp"

#include "../objects/ObjectManager.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "PropsetPool.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace nw::smalls {
namespace {

TypeID primitive_storage(const Runtime& rt, TypeID id)
{
    for (size_t depth = 0; depth < 8; ++depth) {
        const Type* type = rt.get_type(id);
        require_with_context(type != nullptr, "Unknown propset value type");
        if (type->type_kind != TK_newtype && type->type_kind != TK_alias) { return id; }
        require_with_context(type->type_params[0].is<TypeID>(), "Invalid propset underlying type");
        id = type->type_params[0].as<TypeID>();
    }
    require_with_context(false, "Propset type nesting exceeds 8");
    return invalid_type_id;
}

std::string copy_name(std::string_view name)
{
    require_with_context(!name.empty() && name.size() <= 256, "Propset identifier must contain 1..256 bytes");
    return std::string{name};
}

template <typename T, typename Reader>
void append_values(std::vector<T>& output, uint32_t first, uint32_t count, Reader&& read)
{
    for (uint32_t i = 0; i < count; ++i) {
        ERRARE("[smalls/snapshot] element {}", first + i);
        const Value value = read(first + i);
        require_with_context(value.storage == ValueStorage::immediate
                && value.type_id != invalid_type_id,
            "Cannot read propset primitive");
        if constexpr (std::is_same_v<T, int32_t>) {
            output.push_back(value.data.ival);
        } else if constexpr (std::is_same_v<T, float>) {
            require_with_context(std::isfinite(value.data.fval), "Propset float must be finite");
            output.push_back(value.data.fval);
        } else {
            output.push_back(value.data.bval ? 1 : 0);
        }
    }
}

} // namespace

bool resolve_native_propset_field(std::string_view schema, std::string_view field, PropsetFieldRequest& output) noexcept
{
    if (schema == item_properties_schema_name && field == item_properties_field_name) {
        output = {invalid_type_id, 0, PropsetNativeStorage::item_properties};
        return true;
    }
    if (schema == area_fields_schema_name) {
        ObjectAreaField resolved{};
        if (find_object_area_field(field, resolved)) {
            output = {invalid_type_id, static_cast<uint32_t>(resolved), PropsetNativeStorage::area_fields};
            return true;
        }
        return false;
    }
    if (schema == module_fields_schema_name) {
        ObjectModuleField resolved{};
        if (find_object_module_field(field, resolved)) {
            output = {invalid_type_id, static_cast<uint32_t>(resolved), PropsetNativeStorage::module_fields};
            return true;
        }
        return false;
    }
    if (schema != item_visuals_schema_name) { return false; }
    if (field == "model_colors") {
        output = {invalid_type_id, static_cast<uint32_t>(ObjectItemVisualField::model_color), PropsetNativeStorage::item_visuals};
        return true;
    }
    if (field == "model_parts") {
        output = {invalid_type_id, static_cast<uint32_t>(ObjectItemVisualField::model_part), PropsetNativeStorage::item_visuals};
        return true;
    }
    if (field == "part_colors") {
        output = {invalid_type_id, static_cast<uint32_t>(ObjectItemVisualField::part_color), PropsetNativeStorage::item_visuals};
        return true;
    }
    return false;
}

bool Runtime::describe_propset_fields(std::span<const PropsetFieldRequest> input,
    PropsetFieldBindings& output, std::string& error)
{
    ERRARE("[smalls/snapshot] describing {} fields", input.size());
    try {
        require_with_context(propsets_ != nullptr, "Propset pools are unavailable");
        require_with_context(input.size() <= propset_bindings_fields_limit, "Propset bindings exceed 4096 fields");
        PropsetFieldBindings staged;
        staged.generation_ = propsets_->generation();
        staged.fields_.reserve(input.size());
        for (const auto& request : input) {
            require_with_context(std::ranges::none_of(staged.fields_, [&](const auto& prior) {
                return prior.native_storage == request.native_storage
                    && prior.schema == request.schema && prior.field == request.field;
            }),
                "Repeated propset field binding");
            if (request.native_storage == PropsetNativeStorage::item_visuals) {
                require_with_context(request.schema == invalid_type_id && request.field <= 2,
                    "Invalid native item visual field binding");
                PropsetFieldDescription row;
                row.schema = invalid_type_id;
                row.field = request.field;
                row.native_storage = PropsetNativeStorage::item_visuals;
                row.field_type = row.element_type = row.storage_type = int_type();
                row.schema_name = std::string{item_visuals_schema_name};
                row.element_name = "int";
                row.primitive = PropsetPrimitive::integer;
                row.shape = PropsetFieldShape::fixed_array;
                if (request.field == static_cast<uint32_t>(ObjectItemVisualField::model_color)) {
                    row.field_name = "model_colors";
                    row.type_name = "int[6]";
                    row.extent = static_cast<uint32_t>(ObjectItemVisualState::model_color_count);
                } else if (request.field == static_cast<uint32_t>(ObjectItemVisualField::model_part)) {
                    row.field_name = "model_parts";
                    row.type_name = "int[19]";
                    row.extent = static_cast<uint32_t>(ObjectItemVisualState::model_part_count);
                } else {
                    row.field_name = "part_colors";
                    row.type_name = "int[114]";
                    row.extent = static_cast<uint32_t>(ObjectItemVisualState::part_color_count);
                }
                staged.fields_.push_back(std::move(row));
                continue;
            }
            if (request.native_storage == PropsetNativeStorage::area_fields
                || request.native_storage == PropsetNativeStorage::module_fields) {
                const bool is_area = request.native_storage == PropsetNativeStorage::area_fields;
                const auto kind = is_area ? ObjectNativeFieldKind::area : ObjectNativeFieldKind::module;
                const auto* spec = object_native_field_spec(kind, request.field);
                require_with_context(request.schema == invalid_type_id && spec != nullptr,
                    "Invalid native Area/Module field binding");
                PropsetFieldDescription row;
                row.schema = invalid_type_id;
                row.field = request.field;
                row.native_storage = request.native_storage;
                row.field_type = row.element_type = row.storage_type = spec->is_real ? float_type() : int_type();
                row.schema_name = std::string{is_area ? area_fields_schema_name : module_fields_schema_name};
                row.field_name = std::string{spec->name};
                row.element_name = spec->is_real ? "float" : "int";
                row.type_name = spec->extent > 1
                    ? fmt::format("{}[{}]", row.element_name, spec->extent)
                    : row.element_name;
                row.primitive = spec->is_real ? PropsetPrimitive::real : PropsetPrimitive::integer;
                row.shape = spec->extent > 1 ? PropsetFieldShape::fixed_array : PropsetFieldShape::scalar;
                row.extent = spec->extent;
                staged.fields_.push_back(std::move(row));
                continue;
            }
            if (request.native_storage == PropsetNativeStorage::item_properties) {
                require_with_context(request.schema == invalid_type_id && request.field == 0,
                    "Invalid native item properties field binding");
                PropsetFieldDescription row;
                row.schema = invalid_type_id;
                row.field = 0;
                row.native_storage = PropsetNativeStorage::item_properties;
                row.schema_name = std::string{item_properties_schema_name};
                row.field_name = std::string{item_properties_field_name};
                row.type_name = "array!(core.item.ItemProperty)";
                row.element_name = std::string{item_properties_record_schema_name};
                row.shape = PropsetFieldShape::record_array;
                row.extent = 0;
                staged.fields_.push_back(std::move(row));
                continue;
            }
            ERRARE("[smalls/snapshot] schema '{}' ({}) field {}",
                type_name(request.schema), request.schema.value, request.field);
            const auto* schema = get_type(request.schema);
            const auto* def = get_struct_def(request.schema);
            require_with_context(schema && schema->type_kind == TK_struct && def && def->is_propset,
                "Snapshot schema is not a propset");
            ERRARE("[smalls/snapshot] schema fields {} storage bytes {}", def->field_count, def->size);
            require_with_context(request.field < def->field_count, "Propset field index is out of range");
            const auto& field = def->fields[request.field];
            PropsetFieldDescription row;
            row.schema = request.schema;
            row.field = request.field;
            row.field_type = row.element_type = field.type_id;
            row.schema_name = copy_name(type_name(request.schema));
            row.field_name = copy_name(field.name.view());
            row.type_name = copy_name(type_name(field.type_id));
            ERRARE("[smalls/snapshot] field '{}' type '{}'", std::string_view{row.field_name}, std::string_view{row.type_name});
            const auto* type = get_type(field.type_id);
            require_with_context(type != nullptr, "Unknown propset field type");
            if (type->type_kind == TK_array || type->type_kind == TK_fixed_array) {
                require_with_context(type->type_params[0].is<TypeID>(), "Invalid propset array element type");
                row.element_type = type->type_params[0].as<TypeID>();
                if (type->type_kind == TK_fixed_array) {
                    require_with_context(type->type_params[1].is<int32_t>(), "Invalid propset fixed array extent");
                    const int32_t extent = type->type_params[1].as<int32_t>();
                    require_with_context(extent >= 0 && extent <= int32_t(propset_snapshot_array_limit),
                        "Propset fixed array extent exceeds 0..65536");
                    row.shape = PropsetFieldShape::fixed_array;
                    row.extent = static_cast<uint32_t>(extent);
                } else {
                    row.shape = PropsetFieldShape::dynamic_array;
                    row.extent = 0;
                }
            }
            row.element_name = copy_name(type_name(row.element_type));
            row.storage_type = primitive_storage(*this, row.element_type);
            if (row.shape == PropsetFieldShape::dynamic_array && get_struct_def(row.storage_type)) {
                PropsetRecordBindings records;
                const bool described = describe_propset_records({&request, 1}, records, error);
                require_with_context(described, error);
                row.shape = PropsetFieldShape::record_array;
            } else if (row.storage_type == int_type()) {
                row.primitive = PropsetPrimitive::integer;
            } else if (row.element_type == float_type()) {
                row.primitive = PropsetPrimitive::real;
            } else if (row.element_type == bool_type()) {
                row.primitive = PropsetPrimitive::boolean;
            } else if (row.shape == PropsetFieldShape::dynamic_array
                && row.element_type == type_id("core.types.ResRef", false)) {
                row.primitive = PropsetPrimitive::resref;
            } else {
                require_with_context(false, "Unsupported propset snapshot type (expected int/newtype, float or bool)");
            }
            const auto* element = get_type(row.element_type);
            const auto* storage = get_type(row.storage_type);
            require_with_context(element && storage && element->size == storage->size,
                "Propset primitive storage layout mismatch");
            const uint64_t bytes = row.shape == PropsetFieldShape::dynamic_array || row.shape == PropsetFieldShape::record_array
                ? sizeof(HeapPtr)
                : uint64_t(row.extent) * element->size;
            require_with_context(uint64_t(field.offset) + bytes <= def->size, "Propset field exceeds schema storage");
            staged.fields_.push_back(std::move(row));
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::capture_propset_fields(const PropsetFieldBindings& bindings,
    std::span<const PropsetFieldSelection> input, PropsetSnapshot& output, std::string& error)
{
    ERRARE("[smalls/snapshot] capturing {} selections", input.size());
    try {
        require_with_context(propsets_ && bindings.generation_ == propsets_->generation(), "Stale or missing propset bindings");
        require_with_context(input.size() <= propset_snapshot_fields_limit, "Propset selections exceed 128 fields");
        PropsetSnapshot staged;
        staged.fields.reserve(input.size());
        std::vector<ObjectHandle> owners;
        owners.reserve(propset_snapshot_objects_limit);
        size_t bytes = input.size() * sizeof(PropsetSnapshotField);
        for (size_t index = 0; index < input.size(); ++index) {
            const auto& selection = input[index];
            ERRARE("[smalls/snapshot] owner {} binding {} first {} count {}",
                selection.owner.to_ull(), selection.binding, selection.first, selection.count);
            require_with_context(selection.binding < bindings.fields_.size(), "Propset binding index is out of range");
            const auto& binding = bindings.fields_[selection.binding];
            require_with_context(binding.shape != PropsetFieldShape::record_array,
                "Record arrays require record capture, not primitive capture");
            ERRARE("[smalls/snapshot] schema '{}' field '{}'",
                std::string_view{binding.schema_name}, std::string_view{binding.field_name});
            require_with_context(kernel::objects().valid(selection.owner), "Invalid or stale propset object handle");
            const StructDef* def = nullptr;
            if (binding.native_storage == PropsetNativeStorage::item_visuals) {
                require_with_context(selection.owner.type == ObjectType::item,
                    "Native item visual binding requires an Item owner");
            } else if (binding.native_storage == PropsetNativeStorage::area_fields) {
                require_with_context(selection.owner.type == ObjectType::area,
                    "Native Area field binding requires an Area owner");
            } else if (binding.native_storage == PropsetNativeStorage::module_fields) {
                require_with_context(selection.owner.type == ObjectType::module,
                    "Native Module field binding requires a Module owner");
            } else {
                def = get_struct_def(binding.schema);
                require_with_context(def && def->is_propset && binding.field < def->field_count
                        && def->fields[binding.field].type_id == binding.field_type,
                    "Propset schema binding changed");
                require_with_context(def->propset_object_type == ObjectType::invalid
                        || def->propset_object_type == selection.owner.type
                        || (def->propset_object_type == ObjectType::creature && selection.owner.type == ObjectType::player),
                    "Propset owner type does not match schema");
            }
            if (std::ranges::find(owners, selection.owner) == owners.end()) {
                require_with_context(owners.size() < propset_snapshot_objects_limit, "Propset selection exceeds 16 objects");
                owners.push_back(selection.owner);
            }
            require_with_context(selection.count > 0 && selection.count <= propset_snapshot_page_limit
                    && selection.first <= propset_snapshot_array_limit,
                "Propset page requires count 1..128 and first 0..65536");
            if (binding.shape == PropsetFieldShape::scalar) {
                require_with_context(selection.first == 0 && selection.count == 1, "Propset scalar requires first=0 count=1");
            } else if (binding.shape == PropsetFieldShape::fixed_array) {
                require_with_context(selection.first <= binding.extent, "Propset page starts past fixed array extent");
            }
            for (size_t prior = 0; prior < index; ++prior) {
                const auto& other = input[prior];
                if (other.owner == selection.owner && other.binding == selection.binding) {
                    require_with_context(selection.first >= other.first + other.count
                            || other.first >= selection.first + selection.count,
                        "Overlapping propset selections");
                }
            }

            PropsetSnapshotField row{selection.owner, selection.binding, binding.primitive,
                false, 0, selection.first, 0, 0};
            if (binding.native_storage == PropsetNativeStorage::item_visuals) {
                const auto* visuals = kernel::objects().components().find_item_visuals(selection.owner);
                if (!visuals) {
                    staged.fields.push_back(row);
                    continue;
                }
                row.present = true;
                row.total = binding.extent;
                row.count = std::min(selection.count, row.total - selection.first);
                bytes += row.count * sizeof(int32_t);
                require_with_context(bytes <= propset_snapshot_bytes_limit, "Propset snapshot exceeds 1 MiB");
                row.offset = static_cast<uint32_t>(staged.integers.size());
                for (uint32_t i = 0; i < row.count; ++i) {
                    const uint32_t slot = row.first + i;
                    if (binding.field == static_cast<uint32_t>(ObjectItemVisualField::model_color)) {
                        staged.integers.push_back(visuals->model_colors[slot]);
                    } else if (binding.field == static_cast<uint32_t>(ObjectItemVisualField::model_part)) {
                        staged.integers.push_back(visuals->model_parts[slot]);
                    } else {
                        staged.integers.push_back(visuals->part_colors[slot]);
                    }
                }
                staged.fields.push_back(row);
                continue;
            }
            if (binding.native_storage == PropsetNativeStorage::area_fields
                || binding.native_storage == PropsetNativeStorage::module_fields) {
                const auto kind = binding.native_storage == PropsetNativeStorage::area_fields
                    ? ObjectNativeFieldKind::area
                    : ObjectNativeFieldKind::module;
                row.present = true;
                row.total = binding.extent;
                row.count = std::min(selection.count, row.total - selection.first);
                const size_t value_size = row.primitive == PropsetPrimitive::real ? sizeof(float) : sizeof(int32_t);
                bytes += row.count * value_size;
                require_with_context(bytes <= propset_snapshot_bytes_limit, "Propset snapshot exceeds 1 MiB");
                std::array<ObjectAreaModuleTarget, 4> targets{};
                std::array<ObjectAreaModuleAssignment, 4> captured{};
                require_with_context(row.count <= targets.size(), "Native Area/Module extent exceeds limit");
                for (uint32_t i = 0; i < row.count; ++i) {
                    targets[i] = {selection.owner, kind, static_cast<uint8_t>(binding.field), static_cast<uint8_t>(row.first + i)};
                }
                const bool ok = capture_object_area_module_fields(
                    std::span{targets}.first(row.count), std::span{captured}.first(row.count), error);
                require_with_context(ok, error);
                if (row.primitive == PropsetPrimitive::real) {
                    row.offset = static_cast<uint32_t>(staged.reals.size());
                    for (uint32_t i = 0; i < row.count; ++i) {
                        staged.reals.push_back(captured[i].expected.real);
                    }
                } else {
                    row.offset = static_cast<uint32_t>(staged.integers.size());
                    for (uint32_t i = 0; i < row.count; ++i) {
                        staged.integers.push_back(captured[i].expected.integer);
                    }
                }
                staged.fields.push_back(row);
                continue;
            }
            const Value propset = propsets_->find(*this, binding.schema, selection.owner);
            if (propset.storage != ValueStorage::propset) {
                staged.fields.push_back(row);
                continue;
            }
            row.present = true;
            row.total = binding.extent;
            const auto& field = def->fields[binding.field];
            const IArray* array = nullptr;
            if (binding.shape == PropsetFieldShape::dynamic_array) {
                const Value value = propsets_->read_field(*this, propset, field.offset, field.type_id, false);
                array = resolve_array(value);
                require_with_context(array && array->element_type() == binding.element_type, "Invalid propset array storage");
                ERRARE("[smalls/snapshot] array elements {} limit {}", array->size(), propset_snapshot_array_limit);
                require_with_context(array->size() <= propset_snapshot_array_limit, "Propset array exceeds 65536 elements");
                row.total = static_cast<uint32_t>(array->size());
            }
            ERRARE("[smalls/snapshot] total {}", row.total);
            require_with_context(selection.first <= row.total, "Propset page starts past total");
            row.count = std::min(selection.count, row.total - selection.first);
            const uint32_t stride = get_type(binding.storage_type)->size;
            bytes += row.count * (row.primitive == PropsetPrimitive::resref ? sizeof(std::string) : stride);
            require_with_context(bytes <= propset_snapshot_bytes_limit, "Propset snapshot exceeds 1 MiB");
            const auto read = [&](uint32_t element) {
                Value value;
                if (array) {
                    require_with_context(array->get_value(element, value, *this), "Cannot read propset array element");
                    require_with_context(value.type_id == binding.element_type || value.type_id == binding.storage_type,
                        "Propset array element type mismatch");
                } else {
                    value = propsets_->read_field(*this, propset,
                        field.offset + element * stride, binding.storage_type, false);
                }
                return value;
            };
            switch (row.primitive) {
            case PropsetPrimitive::integer:
                row.offset = static_cast<uint32_t>(staged.integers.size());
                append_values(staged.integers, row.first, row.count, read);
                break;
            case PropsetPrimitive::real:
                row.offset = static_cast<uint32_t>(staged.reals.size());
                append_values(staged.reals, row.first, row.count, read);
                break;
            case PropsetPrimitive::boolean:
                row.offset = static_cast<uint32_t>(staged.booleans.size());
                append_values(staged.booleans, row.first, row.count, read);
                break;
            case PropsetPrimitive::resref:
                row.offset = static_cast<uint32_t>(staged.resources.size());
                require_with_context(array && stride == sizeof(Resref), "Resource references require flat dynamic array storage");
                for (uint32_t i = 0; i < row.count; ++i) {
                    const auto* data = array->element_data(row.first + i);
                    require_with_context(data != nullptr, "Missing resource-reference array element");
                    Resref resource;
                    std::memcpy(&resource, data, sizeof(resource));
                    const auto text = resource.view();
                    require_with_context(text.size() <= Resref::maximum_size && text.find('\0') == std::string_view::npos
                            && string::valid_utf8(text),
                        "Invalid resource-reference array element");
                    require_with_context(text.size() <= propset_snapshot_bytes_limit - bytes, "Propset snapshot exceeds 1 MiB");
                    bytes += text.size();
                    staged.resources.emplace_back(text);
                }
                break;
            }
            staged.fields.push_back(row);
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::smalls
