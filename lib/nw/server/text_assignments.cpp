#include "text_assignments.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <tuple>

namespace nw::server {
namespace {
bool owner_type_matches(ObjectType restriction, ObjectType owner) noexcept
{
    return restriction == ObjectType::invalid || restriction == owner
        || (restriction == ObjectType::creature && owner == ObjectType::player);
}

void text_type(smalls::Runtime& runtime, smalls::TypeID type)
{
    const auto* value = runtime.get_type(type);
    require_with_context(type == runtime.type_id("core.types.TextRef", false)
            && value && value->type_kind == smalls::TK_opaque && runtime.is_native_value_type(type)
            && value->size == sizeof(TextRef) && value->alignment == alignof(TextRef) && !value->contains_heap_refs,
        "Text assignment requires exact scalar native TextRef storage");
}

void resref_type(smalls::Runtime& runtime, smalls::TypeID type)
{
    const auto* value = runtime.get_type(type);
    require_with_context(type == runtime.type_id("core.types.ResRef", false)
            && value && value->type_kind == smalls::TK_opaque && runtime.is_native_value_type(type)
            && value->size == sizeof(Resref) && value->alignment == alignof(Resref) && !value->contains_heap_refs,
        "ResRef assignment requires exact scalar native ResRef storage");
}

void string_type_check(smalls::Runtime& runtime, smalls::TypeID type)
{
    const auto* value = runtime.get_type(type);
    require_with_context(type == runtime.string_type() && value
            && value->type_kind == smalls::TK_primitive && value->primitive_kind == smalls::PK_string,
        "String assignment requires exact scalar string storage");
}

ObjectStringSlot plain_slot_for_storage(ObjectTextStorage storage) noexcept
{
    switch (storage) {
    case ObjectTextStorage::object_tag:
        return ObjectStringSlot::tag;
    case ObjectTextStorage::object_comment:
        return ObjectStringSlot::comment;
    case ObjectTextStorage::propset_string:
        return ObjectStringSlot::propset_string;
    case ObjectTextStorage::propset_resref:
        return ObjectStringSlot::propset_resref;
    case ObjectTextStorage::area_script:
        return ObjectStringSlot::area_script;
    case ObjectTextStorage::module_string:
        return ObjectStringSlot::module_string;
    case ObjectTextStorage::module_resref:
        return ObjectStringSlot::module_resref;
    case ObjectTextStorage::module_script:
        return ObjectStringSlot::module_script;
    default:
        return ObjectStringSlot::comment;
    }
}
} // namespace

bool current_text_bindings(smalls::Runtime& runtime, const TextBindings& bindings, std::string& error)
{
    ERRARE("[server/text-bindings] current world={} generation={} runtime={}", bindings.world_, bindings.generation_, bindings.runtime_generation_);
    try {
        require_with_context(kernel::services().get<smalls::Runtime>() == &runtime,
            "Text bindings require the active kernel Runtime");
        require_with_context(bindings.world_ && bindings.generation_ && bindings.runtime_generation_, "Missing text assignment bindings");
        smalls::PropsetFieldBindings epoch;
        const bool described = runtime.describe_propset_fields({}, epoch, error);
        require_with_context(described, error);
        require_with_context(epoch.generation() == bindings.runtime_generation_, "Stale text assignment Runtime");
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool declare_text_assignments(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const smalls::TextAssignmentDefinition> input, TextBindings& output, std::string& error)
{
    ERRARE("[server/text-bindings] declare world={} generation={} fields={}", world, generation, input.size());
    try {
        require_with_context(kernel::services().get<smalls::Runtime>() == &runtime && world && generation,
            "Text declarations require the active Runtime and nonzero world/generation");
        const bool valid = smalls::validate_text_assignments(input, error);
        require_with_context(valid, error);
        smalls::PropsetFieldBindings epoch;
        const bool described = runtime.describe_propset_fields({}, epoch, error);
        require_with_context(described, error);
        TextBindings staged;
        staged.world_ = world;
        staged.generation_ = generation;
        staged.runtime_generation_ = epoch.generation();
        staged.fields_.reserve(input.size());
        staged.local_.reserve(input.size());
        size_t bytes = staged.fields_.capacity() * sizeof(TextFieldDescription) + staged.local_.capacity() * sizeof(TextBindings::Local);
        require_with_context(bytes <= smalls::propset_views_bytes_limit, "Compiled text bindings exceed 1 MiB");
        const auto copy = [&](const std::string& source) {
            std::string result{source};
            require_with_context(result.capacity() < smalls::propset_views_bytes_limit - bytes, "Compiled text bindings exceed 1 MiB");
            bytes += result.capacity() + 1;
            return result;
        };
        std::vector<uint32_t> order(input.size());
        std::iota(order.begin(), order.end(), uint32_t{0});
        std::ranges::sort(order, [&](uint32_t a, uint32_t b) { return input[a].name < input[b].name; });
        std::vector<std::tuple<ObjectTextStorage, int32_t, uint32_t>> destinations;
        destinations.reserve(input.size());
        for (auto index : order) {
            const auto& declaration = input[index];
            ERRARE("[server/text-bindings] name='{}' storage={} schema='{}' field='{}'", std::string_view{declaration.name},
                int(declaration.storage), std::string_view{declaration.schema}, std::string_view{declaration.field});
            TextFieldDescription field{copy(declaration.name), declaration.storage, ObjectType::invalid};
            TextBindings::Local local;
            local.schema_name = copy(declaration.schema);
            local.field_name = copy(declaration.field);
            switch (declaration.storage) {
            case ObjectTextStorage::object_tag:
            case ObjectTextStorage::object_comment:
            case ObjectTextStorage::object_name:
                break;
            case ObjectTextStorage::area_name:
                field.object_type = ObjectType::area;
                break;
            case ObjectTextStorage::module_name:
            case ObjectTextStorage::module_description:
                field.object_type = ObjectType::module;
                break;
            case ObjectTextStorage::propset_text_ref:
            case ObjectTextStorage::propset_string:
            case ObjectTextStorage::propset_resref: {
                local.schema = runtime.type_id(declaration.schema, false);
                const auto* schema = runtime.get_type(local.schema);
                const auto* definition = runtime.get_struct_def(local.schema);
                require_with_context(schema && schema->type_kind == smalls::TK_struct && schema->name.view() == declaration.schema
                        && definition && definition->is_propset && definition->fields
                        && definition->propset_object_type <= ObjectType::player,
                    "Text assignment schema is not a concrete propset");
                local.field = definition->field_index(declaration.field);
                require_with_context(local.field < definition->field_count, "Text assignment field is unknown");
                const auto& member = definition->fields[local.field];
                if (declaration.storage == ObjectTextStorage::propset_text_ref) {
                    text_type(runtime, member.type_id);
                    require_with_context(!member.is_object_component_array && member.offset % alignof(TextRef) == 0
                            && uint64_t{member.offset} + sizeof(TextRef) <= definition->size,
                        "Text assignment field layout is incompatible");
                } else if (declaration.storage == ObjectTextStorage::propset_string) {
                    string_type_check(runtime, member.type_id);
                    require_with_context(!member.is_object_component_array && member.offset % alignof(smalls::HeapPtr) == 0
                            && uint64_t{member.offset} + sizeof(smalls::HeapPtr) <= definition->size,
                        "Propset string field layout is incompatible");
                } else {
                    resref_type(runtime, member.type_id);
                    require_with_context(!member.is_object_component_array && member.offset % alignof(Resref) == 0
                            && uint64_t{member.offset} + sizeof(Resref) <= definition->size,
                        "Propset ResRef field layout is incompatible");
                }
                local.definition = definition;
                local.type = member.type_id;
                local.offset = member.offset;
                local.size = definition->size;
                local.count = definition->field_count;
                field.object_type = definition->propset_object_type;
                break;
            }
            case ObjectTextStorage::area_script:
                field.object_type = ObjectType::area;
                require_with_context(resolve_native_string_field(declaration.storage, declaration.field, local.field),
                    "Unknown Area script assignment field");
                break;
            case ObjectTextStorage::module_string:
            case ObjectTextStorage::module_resref:
            case ObjectTextStorage::module_script:
                field.object_type = ObjectType::module;
                require_with_context(resolve_native_string_field(declaration.storage, declaration.field, local.field),
                    "Unknown Module string/ResRef assignment field");
                break;
            default:
                require_with_context(false, "Unknown text assignment storage");
            }
            destinations.emplace_back(declaration.storage, local.schema.value, local.field);
            staged.fields_.push_back(std::move(field));
            staged.local_.push_back(std::move(local));
        }
        std::ranges::sort(destinations);
        const auto duplicate = std::ranges::adjacent_find(destinations);
        if (duplicate != destinations.end()) {
            const auto& [storage, schema, field] = *duplicate;
            ERRARE("[server/text-bindings] repeated native destination storage={} schema={} field={}", int(storage), schema, field);
            require_with_context(false, "Repeated native text assignment destination");
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool valid_text_field_target(const TextBindings& bindings, const TextFieldTarget& target) noexcept
{
    if (!target.field || target.field > bindings.fields().size()
        || target.owner.id == object_invalid || target.owner.version == ObjectHandle::max_version
        || target.owner.type <= ObjectType::invalid || target.owner.type > ObjectType::player) { return false; }
    return owner_type_matches(bindings.fields()[target.field - 1].object_type, target.owner.type);
}

bool resolve_text_targets(smalls::Runtime& runtime, const TextBindings& bindings,
    std::span<const TextFieldTarget> input, std::span<ObjectLocStringTarget> output, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/text-bindings] resolve count={} output={}", input.size(), output.size());
    AdmissionFailure reason = AdmissionFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        const bool current = current_text_bindings(runtime, bindings, error);
        require_with_context(current, error);
        require_with_context(input.size() <= object_locstring_batch_limit && output.size() == input.size(), "Invalid text target batch capacity");
        std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
        std::array<uint32_t, object_locstring_batch_limit> fields{};
        size_t owner_count = 0, field_count = 0;
        for (const auto& row : input) {
            ERRARE("[server/text-bindings] admit owner={} field={}", row.owner.to_ull(), row.field);
            require_with_context(valid_text_field_target(bindings, row), "Invalid text field ID or owner type");
            require_with_context(bindings.fields()[row.field - 1].storage <= ObjectTextStorage::propset_text_ref,
                "Intrinsic strings cannot be resolved as localized text");
            const auto admitted_owners = std::span{owners}.first(owner_count);
            if (std::ranges::find(admitted_owners, row.owner) == admitted_owners.end()) {
                require_with_context(owner_count < owners.size(), "Text target batch exceeds 16 owners");
                owners[owner_count++] = row.owner;
            }
            const auto admitted_fields = std::span{fields}.first(field_count);
            if (std::ranges::find(admitted_fields, row.field) == admitted_fields.end()) {
                fields[field_count++] = row.field;
            }
        }
        for (auto id : std::span{fields}.first(field_count)) {
            const auto& field = bindings.fields_[id - 1];
            const auto& local = bindings.local_[id - 1];
            if (field.storage != ObjectTextStorage::propset_text_ref) { continue; }
            ERRARE("[server/text-bindings] check field={} schema='{}' member='{}'", id, std::string_view{local.schema_name}, std::string_view{local.field_name});
            const auto* schema = runtime.get_type(local.schema);
            const auto* definition = runtime.get_struct_def(local.schema);
            require_with_context(schema && schema->type_kind == smalls::TK_struct && schema->name.view() == local.schema_name
                    && definition && definition == local.definition && definition->is_propset && definition->fields
                    && definition->size == local.size && definition->field_count == local.count
                    && definition->propset_object_type == field.object_type && local.field < definition->field_count,
                "Compiled text schema layout changed");
            const auto& member = definition->fields[local.field];
            require_with_context(member.type_id == local.type && member.offset == local.offset
                    && member.name.view() == local.field_name && !member.is_object_component_array,
                "Compiled text field layout changed");
            text_type(runtime, member.type_id);
        }
        for (auto owner : std::span{owners}.first(owner_count)) {
            ERRARE("[server/text-bindings] live owner={}", owner.to_ull());
            const auto* object = kernel::objects().get_object_base(owner);
            reason = AdmissionFailure::conflict;
            require_with_context(object && object->handle() == owner, "Text assignment owner is no longer live or mismatches its full handle");
            reason = AdmissionFailure::unavailable;
        }
        std::array<ObjectLocStringTarget, object_locstring_batch_limit> staged{};
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[server/text-bindings] resolve row={} owner={} field={}", i, row.owner.to_ull(), row.field);
            const auto& field = bindings.fields_[row.field - 1];
            const auto& local = bindings.local_[row.field - 1];
            if (field.storage == ObjectTextStorage::propset_text_ref) {
                reason = AdmissionFailure::conflict;
                require_with_context(runtime.find_propset_ref(local.schema, row.owner).storage == smalls::ValueStorage::propset,
                    "Text assignment propset is absent");
                reason = AdmissionFailure::unavailable;
            }
            staged[i] = {row.owner, field.storage, local.schema, local.field};
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        if (failure) { *failure = AdmissionFailure::none; }
        error.clear();
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = AdmissionFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_string_targets(smalls::Runtime& runtime, const TextBindings& bindings,
    std::span<const TextFieldTarget> input, std::span<ObjectStringTarget> output,
    std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/text-bindings] resolve intrinsic count={} output={}", input.size(), output.size());
    AdmissionFailure reason = AdmissionFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        const bool current = current_text_bindings(runtime, bindings, error);
        require_with_context(current, error);
        require_with_context(input.size() <= object_locstring_batch_limit && output.size() == input.size(),
            "Invalid intrinsic string target batch capacity");
        std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
        std::array<uint32_t, object_locstring_batch_limit> fields{};
        size_t owner_count = 0, field_count = 0;
        std::array<ObjectStringTarget, object_locstring_batch_limit> staged{};
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[server/text-bindings] intrinsic row={} owner={} field={}", i, row.owner.to_ull(), row.field);
            require_with_context(valid_text_field_target(bindings, row), "Invalid intrinsic field ID or owner type");
            const auto storage = bindings.fields()[row.field - 1].storage;
            require_with_context(is_plain_text_storage(storage),
                "Localized text cannot be resolved as an intrinsic string");
            const auto admitted = std::span{owners}.first(owner_count);
            if (std::ranges::find(admitted, row.owner) == admitted.end()) {
                require_with_context(owner_count < owners.size(), "Intrinsic string targets exceed 16 owners");
                reason = AdmissionFailure::conflict;
                const auto* object = kernel::objects().get_object_base(row.owner);
                require_with_context(object && object->handle() == row.owner, "Intrinsic string owner is no longer live");
                reason = AdmissionFailure::unavailable;
                owners[owner_count++] = row.owner;
            }
            const auto admitted_fields = std::span{fields}.first(field_count);
            if (std::ranges::find(admitted_fields, row.field) == admitted_fields.end()) {
                fields[field_count++] = row.field;
            }
        }
        for (auto id : std::span{fields}.first(field_count)) {
            const auto& field = bindings.fields_[id - 1];
            const auto& local = bindings.local_[id - 1];
            if (field.storage != ObjectTextStorage::propset_string && field.storage != ObjectTextStorage::propset_resref) { continue; }
            const auto* schema = runtime.get_type(local.schema);
            const auto* definition = runtime.get_struct_def(local.schema);
            require_with_context(schema && schema->type_kind == smalls::TK_struct && schema->name.view() == local.schema_name
                    && definition && definition == local.definition && definition->is_propset && definition->fields
                    && definition->size == local.size && definition->field_count == local.count
                    && definition->propset_object_type == field.object_type && local.field < definition->field_count,
                "Compiled plain-string propset schema layout changed");
            const auto& member = definition->fields[local.field];
            require_with_context(member.type_id == local.type && member.offset == local.offset
                    && member.name.view() == local.field_name && !member.is_object_component_array,
                "Compiled plain-string propset field layout changed");
            if (field.storage == ObjectTextStorage::propset_string) {
                string_type_check(runtime, member.type_id);
            } else {
                resref_type(runtime, member.type_id);
            }
        }
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            const auto& field = bindings.fields_[row.field - 1];
            const auto& local = bindings.local_[row.field - 1];
            if (field.storage == ObjectTextStorage::propset_string || field.storage == ObjectTextStorage::propset_resref) {
                reason = AdmissionFailure::conflict;
                require_with_context(runtime.find_propset_ref(local.schema, row.owner).storage == smalls::ValueStorage::propset,
                    "Propset string/ResRef component is absent");
                reason = AdmissionFailure::unavailable;
            }
            staged[i] = {row.owner, plain_slot_for_storage(field.storage), local.schema, local.field};
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        if (failure) { *failure = AdmissionFailure::none; }
        error.clear();
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = AdmissionFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
