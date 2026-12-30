#include "runtime.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../log.hpp"
#include "../util/macros.hpp"
#include "../util/platform.hpp"
#include "../util/profile.hpp"
#include "../util/scope_exit.hpp"
#include "AstCompiler.hpp"
#include "AstResolver.hpp"
#include "Context.hpp"
#include "NullVisitor.hpp"
#include "ObjectValueComponent.hpp"
#include "PropsetPool.hpp"
#include "Smalls.hpp"
#include "Token.hpp"
#include "TypeResolver.hpp"
#include "Validator.hpp"
#include "VirtualMachine.hpp"
#include "data_transform.hpp"

#include "xxhash/xxh3.h"
#include <absl/hash/hash.h>
#include <absl/strings/str_cat.h>
#include <fmt/core.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace nw::smalls {

// == Value ===================================================================
// ============================================================================

Value Value::make_heap(HeapPtr ptr, TypeID tid)
{
    Value val(tid);
    val.storage = ValueStorage::heap;
    val.data.hptr = ptr;
    return val;
}

Value Value::make_bool(bool v)
{
    Value val(nw::kernel::runtime().bool_type());
    val.data.bval = v;
    return val;
}

Value Value::make_int(int32_t v)
{
    Value val(nw::kernel::runtime().int_type());
    val.data.ival = v;
    return val;
}

Value Value::make_float(float v)
{
    Value val(nw::kernel::runtime().float_type());
    val.data.fval = v;
    return val;
}

Value Value::make_string(HeapPtr ptr)
{
    Value val(nw::kernel::runtime().string_type());
    val.storage = ValueStorage::heap;
    val.data.hptr = ptr;
    return val;
}

Value Value::make_object(ObjectHandle obj)
{
    Value val(nw::kernel::runtime().object_type());
    val.data.oval = obj;
    return val;
}

Value Value::make_stack(uint32_t offset, TypeID tid)
{
    Value val(tid);
    val.storage = ValueStorage::stack;
    val.data.stack_offset = offset;
    return val;
}

Value Value::make_unmanaged_array(TypedHandle h, TypeID array_type_id)
{
    Value val(array_type_id);
    // Unmanaged arrays use immediate storage (GC doesn't trace them)
    val.data.handle = h.to_ull();
    return val;
}

Value Value::make_object_component_array(HeapPtr ptr, TypeID array_type_id)
{
    Value val(array_type_id);
    val.data.handle = ptr.value;
    return val;
}

// == Value Hashing/Equality ==================================================
// ============================================================================

size_t ValueHash::operator()(const Value& v) const noexcept
{
    auto& rt = nw::kernel::runtime();
    if (rt.is_object_like_type(v.type_id)) {
        return absl::HashOf(v.data.oval.to_ull());
    }
    if (rt.is_handle_type(v.type_id) && v.storage == ValueStorage::heap && v.data.hptr.value != 0) {
        if (auto* handle = rt.get_handle(v.data.hptr)) {
            return absl::HashOf(handle->to_ull());
        }
    }
    const Type* type = rt.get_type(v.type_id);

    if (!type) {
        return 0;
    }

    switch (type->primitive_kind) {
    case PK_int:
        return absl::HashOf(v.data.ival);
    case PK_string:
        if (v.data.hptr.value != 0) {
            return absl::HashOf(rt.get_string_view(v.data.hptr));
        }
        return 0;
    default:
        try {
            Value result = rt.execute_hash_op(v);
            if (result.type_id == rt.int_type()) {
                return static_cast<size_t>(static_cast<uint32_t>(result.data.ival));
            }
        } catch (...) {
        }
        return 0;
    }
}

bool ValueEq::operator()(const Value& a, const Value& b) const noexcept
{
    if (a.type_id != b.type_id) {
        return false;
    }

    auto& rt = nw::kernel::runtime();
    if (rt.is_object_like_type(a.type_id)) {
        return a.data.oval == b.data.oval;
    }
    if (rt.is_handle_type(a.type_id)) {
        if (a.storage != ValueStorage::heap || b.storage != ValueStorage::heap) {
            return false;
        }
        if (a.data.hptr.value == 0 || b.data.hptr.value == 0) {
            return a.data.hptr.value == b.data.hptr.value;
        }
        auto* ah = rt.get_handle(a.data.hptr);
        auto* bh = rt.get_handle(b.data.hptr);
        return ah && bh && *ah == *bh;
    }
    const Type* type = rt.get_type(a.type_id);

    if (!type) {
        return false;
    }

    switch (type->primitive_kind) {
    case PK_int:
        return a.data.ival == b.data.ival;
    case PK_string:
        if (a.data.hptr.value == 0 && b.data.hptr.value == 0) {
            return true;
        }
        if (a.data.hptr.value == 0 || b.data.hptr.value == 0) {
            return false;
        }
        return rt.get_string_view(a.data.hptr) == rt.get_string_view(b.data.hptr);
    default:
        try {
            Value result = rt.execute_binary_op(TokenType::EQEQ, a, b);
            if (result.type_id == rt.bool_type()) {
                return result.data.ival != 0;
            }
        } catch (...) {
        }
        return false;
    }
}

// -- Script Heap -------------------------------------------------------------

HeapPtr Runtime::alloc_string(StringView str)
{
    HeapPtr backing = heap_.allocate(str.size(), 1, string_backing_id_);
    ScopedRoots roots{*this, 1};
    roots.add(Value::make_heap(backing, string_backing_id_));
    char* data = static_cast<char*>(heap_.get_ptr(backing));
    if (!str.empty()) {
        memcpy(data, str.data(), str.size());
    }

    HeapPtr repr = heap_.allocate(sizeof(StringRepr), alignof(StringRepr), string_id_);
    StringRepr* sr = static_cast<StringRepr*>(heap_.get_ptr(repr));
    sr->backing = backing;
    sr->offset = 0;
    sr->length = static_cast<uint32_t>(str.size());

    return repr;
}

HeapPtr Runtime::alloc_string_view(HeapPtr backing, uint32_t offset, uint32_t length)
{
    HeapPtr repr = heap_.allocate(sizeof(StringRepr), alignof(StringRepr), string_id_);
    StringRepr* sr = static_cast<StringRepr*>(heap_.get_ptr(repr));
    sr->backing = backing;
    sr->offset = offset;
    sr->length = length;
    return repr;
}

bool Runtime::measure_strings(std::span<const HeapPtr> input, std::span<size_t> output) const noexcept
{
    if (input.size() != output.size() || input.size() > 128) { return false; }
    std::array<size_t, 128> staged{};
    auto available = [](HeapPtr ptr, const ScriptHeap::ObjectHeader& header) -> uint64_t {
        const uint64_t end = uint64_t{header.alloc.offset} + header.alloc_size;
        return ptr.value <= end ? end - ptr.value : 0;
    };
    for (size_t i = 0; i < input.size(); ++i) {
        if (!input[i].value) { continue; }
        const auto* header = heap_.try_get_header(input[i]);
        if (!header || header->type_id != string_id_
            || available(input[i], *header) < sizeof(StringRepr)) { return false; }
        const auto* repr = static_cast<const StringRepr*>(heap_.get_ptr(input[i]));
        const auto* backing = heap_.try_get_header(repr->backing);
        if (!backing || backing->type_id != string_backing_id_
            || uint64_t{repr->offset} + repr->length > available(repr->backing, *backing)
            || backing->alloc_size > std::numeric_limits<size_t>::max() - size_t{header->alloc_size}) { return false; }
        staged[i] = size_t{header->alloc_size} + backing->alloc_size;
    }
    std::copy_n(staged.begin(), input.size(), output.begin());
    return true;
}

const char* Runtime::get_string_data(HeapPtr str_ptr) const
{
    StringRepr* sr = static_cast<StringRepr*>(heap_.get_ptr(str_ptr));
    return static_cast<const char*>(heap_.get_ptr(sr->backing)) + sr->offset;
}

uint32_t Runtime::get_string_length(HeapPtr str_ptr) const
{
    StringRepr* sr = static_cast<StringRepr*>(heap_.get_ptr(str_ptr));
    return sr->length;
}

StringView Runtime::get_string_view(HeapPtr str_ptr) const
{
    return StringView(get_string_data(str_ptr), get_string_length(str_ptr));
}

StringView ScriptString::view(const Runtime& rt) const
{
    if (ptr.value == 0) { return {}; }
    return rt.get_string_view(ptr);
}

HeapPtr Runtime::alloc_struct(TypeID type_id)
{
    const Type* type = get_type(type_id);
    CHECK_F(!!type, "Unknown type: {}", type_id.to_u64());
    HeapPtr ptr = heap_.allocate(type->size, type->alignment, type_id);
    ScopedRoots roots{*this, 1};
    roots.add(Value::make_heap(ptr, type_id));
    void* data = heap_.get_ptr(ptr);
    memset(data, 0, type->size);
    this->initialize_zero_defaults(type_id, static_cast<uint8_t*>(data));
    return ptr;
}

HeapPtr Runtime::alloc_tuple(TypeID type_id)
{
    const Type* type = get_type(type_id);
    CHECK_F(!!type, "Unknown type: {}", type_id.to_u64());
    HeapPtr ptr = heap_.allocate(type->size, type->alignment, type_id);
    ScopedRoots roots{*this, 1};
    roots.add(Value::make_heap(ptr, type_id));
    void* data = heap_.get_ptr(ptr);
    memset(data, 0, type->size);
    this->initialize_zero_defaults(type_id, static_cast<uint8_t*>(data));
    return ptr;
}

HeapPtr Runtime::alloc_sum(TypeID type_id)
{
    const Type* type = get_type(type_id);
    CHECK_F(!!type, "Unknown type: {}", type_id.to_u64());
    CHECK_F(type->type_kind == TK_sum, "alloc_sum called with non-sum type");
    HeapPtr ptr = heap_.allocate(type->size, type->alignment, type_id);
    void* data = heap_.get_ptr(ptr);
    memset(data, 0, type->size);
    return ptr;
}

HeapPtr Runtime::alloc_struct_literal(const BraceInitLiteral* expr)
{
    if (!expr || expr->type_id_ == invalid_type_id) {
        LOG_F(ERROR, "[runtime] Invalid struct literal expression");
        return HeapPtr{0};
    }

    const Type* type = get_type(expr->type_id_);
    if (!type || type->type_kind != TK_struct) {
        LOG_F(ERROR, "[runtime] Struct literal has invalid type");
        return HeapPtr{0};
    }

    HeapPtr struct_ptr = heap_.allocate(type->size, type->alignment, expr->type_id_);
    ScopedRoots roots{*this, 1};
    roots.add(Value::make_heap(struct_ptr, expr->type_id_));
    void* struct_data = heap_.get_ptr(struct_ptr);
    memset(struct_data, 0, type->size);
    this->initialize_zero_defaults(expr->type_id_, static_cast<uint8_t*>(struct_data));
    return struct_ptr;
}

namespace {

TypeID unwrap_newtype(TypeID type_id, const Runtime& rt)
{
    const Type* type = rt.get_type(type_id);
    while (type && type->type_kind == TK_newtype) {
        TypeID wrapped = type->type_params[0].as<TypeID>();
        if (wrapped == invalid_type_id || wrapped == type_id) {
            return invalid_type_id;
        }
        type_id = wrapped;
        type = rt.get_type(type_id);
    }
    return type_id;
}

Value read_field_as_value(void* ptr, TypeID type_id, const Runtime& rt)
{
    if (const Type* type = rt.get_type(type_id); type && type->type_kind == TK_newtype) {
        TypeID base_type = unwrap_newtype(type_id, rt);
        if (base_type == invalid_type_id) {
            return Value{};
        }
        Value base_value = read_field_as_value(ptr, base_type, rt);
        if (base_value.type_id == invalid_type_id) {
            return Value{};
        }
        base_value.type_id = type_id;
        return base_value;
    }

    if (type_id == rt.int_type()) {
        int32_t value = 0;
        std::memcpy(&value, ptr, sizeof(value));
        return Value::make_int(value);
    } else if (type_id == rt.float_type()) {
        float value = 0.0f;
        std::memcpy(&value, ptr, sizeof(value));
        return Value::make_float(value);
    } else if (type_id == rt.bool_type()) {
        bool value = false;
        std::memcpy(&value, ptr, sizeof(value));
        return Value::make_bool(value);
    } else if (type_id == rt.string_type()) {
        HeapPtr value{};
        std::memcpy(&value, ptr, sizeof(value));
        return Value::make_string(value);
    } else if (rt.is_object_like_type(type_id)) {
        ObjectHandle value{};
        std::memcpy(&value, ptr, sizeof(value));
        Value result = Value::make_object(value);
        result.type_id = type_id;
        return result;
    } else if (rt.is_native_value_type(type_id)) {
        const Type* type = rt.get_type(type_id);
        if (!type) { return Value{}; }
        Runtime& mut_rt = const_cast<Runtime&>(rt);
        HeapPtr value_ptr = mut_rt.heap_.allocate(type->size, type->alignment, type_id);
        if (value_ptr.value == 0) { return Value{}; }
        std::memcpy(mut_rt.heap_.get_ptr(value_ptr), ptr, type->size);
        return Value::make_heap(value_ptr, type_id);
    } else {
        const Type* type = rt.get_type(type_id);
        // TK_handle belongs here too: a handle field stores the HeapPtr of its
        // TypedHandle cell, so it is reconstructed the same way. Omitting it
        // silently yields an empty Value on every read.
        if (type && (type->type_kind == TK_struct || type->type_kind == TK_tuple || type->type_kind == TK_array || type->type_kind == TK_map || type->type_kind == TK_sum || type->type_kind == TK_function || type->type_kind == TK_handle)) {
            HeapPtr stored{};
            std::memcpy(&stored, ptr, sizeof(stored));
            if (type->type_kind == TK_array
                && ObjectValueComponent::is_component_ptr(stored)) {
                return Value::make_object_component_array(stored, type_id);
            }
            return Value::make_heap(stored, type_id);
        }
        return Value{};
    }
}

void write_value_to_field(void* ptr, TypeID type_id, const Value& value, const Runtime& rt)
{
    if (const Type* type = rt.get_type(type_id); type && type->type_kind == TK_newtype) {
        TypeID base_type = unwrap_newtype(type_id, rt);
        if (base_type != invalid_type_id) {
            write_value_to_field(ptr, base_type, value, rt);
            return;
        }
    }

    if (type_id == rt.int_type()) {
        std::memcpy(ptr, &value.data.ival, sizeof(value.data.ival));
    } else if (type_id == rt.float_type()) {
        std::memcpy(ptr, &value.data.fval, sizeof(value.data.fval));
    } else if (type_id == rt.bool_type()) {
        std::memcpy(ptr, &value.data.bval, sizeof(value.data.bval));
    } else if (type_id == rt.string_type()) {
        std::memcpy(ptr, &value.data.hptr, sizeof(value.data.hptr));
    } else if (rt.is_object_like_type(type_id)) {
        std::memcpy(ptr, &value.data.oval, sizeof(value.data.oval));
    } else if (rt.is_native_value_type(type_id) || (rt.get_type(type_id) && rt.get_type(type_id)->type_kind == TK_fixed_array)) {
        Runtime& mut_rt = const_cast<Runtime&>(rt);
        const Type* type = rt.get_type(type_id);
        void* src = mut_rt.get_value_data_ptr(value);
        if (type && src) {
            std::memcpy(ptr, src, type->size);
        } else if (type) {
            std::memset(ptr, 0, type->size);
        }
    } else {
        const Type* type = rt.get_type(type_id);
        if (type && type->type_kind == TK_function && type_id != value.type_id) {
            LOG_F(ERROR, "Function field type mismatch: expected {}, got {}",
                rt.type_name(type_id), rt.type_name(value.type_id));
        }
        if (type && type->type_kind == TK_array
            && value.storage == ValueStorage::immediate
            && value.data.handle <= std::numeric_limits<uint32_t>::max()) {
            const HeapPtr stored{static_cast<uint32_t>(value.data.handle)};
            std::memcpy(ptr, &stored, sizeof(stored));
        } else {
            std::memcpy(ptr, &value.data.hptr, sizeof(value.data.hptr));
        }
    }
}

} // namespace

void Runtime::initialize_zero_defaults(TypeID type_id, uint8_t* base)
{
    if (!base) {
        return;
    }

    const Type* type = get_type(type_id);
    while (type && (type->type_kind == TK_newtype || type->type_kind == TK_alias)) {
        if (!type->type_params[0].is<TypeID>()) {
            return;
        }
        type_id = type->type_params[0].as<TypeID>();
        type = get_type(type_id);
    }

    if (!type) {
        return;
    }

    if (type_id == string_type()) {
        HeapPtr* ptr = reinterpret_cast<HeapPtr*>(base);
        if (ptr->value == 0) {
            *ptr = alloc_string(StringView{});
        }
        return;
    }

    // Heap-stored categories are represented inline as a HeapPtr handle.
    // Only string/array/map are materialized to non-null empty defaults.
    if (type_table_.is_heap_type(type_id)) {
        HeapPtr* ptr = reinterpret_cast<HeapPtr*>(base);
        if (ptr->value != 0) {
            return;
        }

        switch (type->type_kind) {
        case TK_array: {
            TypeID elem_type_id = type->type_params[0].as<TypeID>();
            if (!type->type_params[1].empty()) {
                uint32_t count = static_cast<uint32_t>(std::max(0, type->type_params[1].as<int32_t>()));
                *ptr = alloc_array(elem_type_id, count);
            } else {
                *ptr = create_array_typed(elem_type_id, 0);
            }
            break;
        }
        case TK_map: {
            TypeID key_type = type->type_params[0].as<TypeID>();
            TypeID value_type = type->type_params[1].as<TypeID>();
            *ptr = alloc_map(key_type, value_type);
            break;
        }
        case TK_function:
            // Closures are nullable; keep HeapPtr{0}.
            break;
        default:
            // Other heap categories do not materialize from zero by default here.
            break;
        }
        return;
    }

    switch (type->type_kind) {
    case TK_struct: {
        auto struct_id = type->type_params[0].as<StructID>();
        const StructDef* def = type_table_.get(struct_id);
        if (!def) {
            return;
        }

        for (uint32_t i = 0; i < def->field_count; ++i) {
            const FieldDef& field = def->fields[i];
            initialize_zero_defaults(field.type_id, base + field.offset);
        }
        return;
    }
    case TK_tuple: {
        auto tuple_id = type->type_params[0].as<TupleID>();
        const TupleDef* def = type_table_.get(tuple_id);
        if (!def) {
            return;
        }

        for (uint32_t i = 0; i < def->element_count; ++i) {
            initialize_zero_defaults(def->element_types[i], base + def->offsets[i]);
        }
        return;
    }
    case TK_fixed_array: {
        TypeID elem_type_id = type->type_params[0].as<TypeID>();
        int32_t count = type->type_params[1].as<int32_t>();
        if (count <= 0) {
            return;
        }

        const Type* elem_type = get_type(elem_type_id);
        if (!elem_type) {
            return;
        }

        for (int32_t i = 0; i < count; ++i) {
            initialize_zero_defaults(elem_type_id,
                base + static_cast<uint32_t>(i) * elem_type->size);
        }
        return;
    }
    case TK_sum: {
        auto sum_id = type->type_params[0].as<SumID>();
        const SumDef* def = type_table_.get(sum_id);
        if (!def) {
            return;
        }

        uint32_t tag = *reinterpret_cast<uint32_t*>(base + def->tag_offset);
        if (tag >= def->variant_count) {
            return;
        }

        const VariantDef& variant = def->variants[tag];
        if (variant.payload_type == invalid_type_id) {
            return;
        }

        initialize_zero_defaults(variant.payload_type,
            base + def->union_offset + variant.payload_offset);
        return;
    }
    default:
        return;
    }
}

Value Runtime::materialize_inline_value(const void* source, TypeID type_id)
{
    if (!source) { return {}; }

    const Type* declared = get_type(type_id);
    const Type* storage = declared;
    TypeID storage_type_id = type_id;
    while (storage && (storage->type_kind == TK_newtype || storage->type_kind == TK_alias)) {
        if (!storage->type_params[0].is<TypeID>()) { return {}; }
        storage_type_id = storage->type_params[0].as<TypeID>();
        storage = get_type(storage_type_id);
    }
    if (!storage) { return {}; }

    if (storage->type_kind == TK_primitive || is_object_like_type(type_id)
        || storage->type_kind == TK_array) {
        Value result = read_field_as_value(
            const_cast<void*>(source), storage_type_id, *this);
        result.type_id = type_id;
        return result;
    }

    HeapPtr ptr = heap_.allocate(declared->size, declared->alignment, type_id);
    if (ptr.value == 0) { return {}; }
    auto* destination = static_cast<uint8_t*>(heap_.get_ptr(ptr));
    if (!destination) { return {}; }
    std::memset(destination, 0, declared->size);

    Value result = Value::make_heap(ptr, type_id);
    ScopedRoots result_root{*this, 1};
    result_root.add(result);

    auto materialize = [&](auto&& self, TypeID current,
                           const uint8_t* input, uint8_t* output,
                           bool is_slot, HeapPtr parent) -> bool {
        const Type* current_type = get_type(current);
        while (current_type
            && (current_type->type_kind == TK_newtype || current_type->type_kind == TK_alias)) {
            if (!current_type->type_params[0].is<TypeID>()) { return false; }
            current = current_type->type_params[0].as<TypeID>();
            current_type = get_type(current);
        }
        if (!current_type) { return false; }

        if (is_slot && current_type->type_kind == TK_tuple) {
            HeapPtr tuple_ptr = heap_.allocate(
                current_type->size, current_type->alignment, current);
            if (tuple_ptr.value == 0) { return false; }
            auto* tuple_data = static_cast<uint8_t*>(heap_.get_ptr(tuple_ptr));
            if (!tuple_data) { return false; }
            std::memset(tuple_data, 0, current_type->size);

            ScopedRoots tuple_root{*this, 1};
            tuple_root.add(Value::make_heap(tuple_ptr, current));
            if (!self(self, current, input, tuple_data, false, tuple_ptr)) {
                return false;
            }

            std::memcpy(output, &tuple_ptr, sizeof(tuple_ptr));
            if (gc_) { gc_->write_barrier(parent, tuple_ptr); }
            return true;
        }

        switch (current_type->type_kind) {
        case TK_array:
            std::memcpy(output, input, sizeof(HeapPtr));
            return true;
        case TK_struct: {
            if (!current_type->type_params[0].is<StructID>()) { return false; }
            const StructDef* def = type_table_.get(
                current_type->type_params[0].as<StructID>());
            if (!def || !def->is_value_type) { return false; }
            for (uint32_t i = 0; i < def->field_count; ++i) {
                const FieldDef& field = def->fields[i];
                if (!self(self, field.type_id,
                        input + field.offset, output + field.offset, true, parent)) {
                    return false;
                }
            }
            return true;
        }
        case TK_tuple: {
            if (!current_type->type_params[0].is<TupleID>()) { return false; }
            const TupleDef* def = type_table_.get(
                current_type->type_params[0].as<TupleID>());
            if (!def) { return false; }
            for (uint32_t i = 0; i < def->element_count; ++i) {
                if (!self(self, def->element_types[i],
                        input + def->offsets[i], output + def->offsets[i], true, parent)) {
                    return false;
                }
            }
            return true;
        }
        case TK_fixed_array: {
            if (!current_type->type_params[0].is<TypeID>()
                || !current_type->type_params[1].is<int32_t>()) {
                return false;
            }
            const TypeID element_type = current_type->type_params[0].as<TypeID>();
            const Type* element_info = get_type(element_type);
            const int32_t count = current_type->type_params[1].as<int32_t>();
            if (!element_info || count < 0) { return false; }
            for (int32_t i = 0; i < count; ++i) {
                const size_t offset = static_cast<size_t>(i) * element_info->size;
                if (!self(self, element_type, input + offset,
                        output + offset, true, parent)) {
                    return false;
                }
            }
            return true;
        }
        case TK_primitive:
        case TK_opaque:
            std::memcpy(output, input, current_type->size);
            return true;
        default:
            return false;
        }
    };

    if (!materialize(materialize, type_id,
            static_cast<const uint8_t*>(source), destination, false, ptr)) {
        return {};
    }
    return result;
}

bool Runtime::initialize_object_component_value(ObjectValueComponent& component,
    ObjectValueOwner owner, TypeID type_id, uint8_t* destination)
{
    if (!destination) { return false; }

    const Type* type = get_type(type_id);
    while (type && (type->type_kind == TK_newtype || type->type_kind == TK_alias)) {
        if (!type->type_params[0].is<TypeID>()) { return false; }
        type_id = type->type_params[0].as<TypeID>();
        type = get_type(type_id);
    }
    if (!type) { return false; }

    switch (type->type_kind) {
    case TK_array: {
        if (!type->type_params[0].is<TypeID>()) { return false; }
        HeapPtr ptr = component.create_array(
            *this, owner, type->type_params[0].as<TypeID>(), 0);
        if (ptr.value == 0) { return false; }
        std::memcpy(destination, &ptr, sizeof(ptr));
        return true;
    }
    case TK_struct: {
        if (!type->type_params[0].is<StructID>()) { return false; }
        const StructDef* def = type_table_.get(type->type_params[0].as<StructID>());
        if (!def || !def->is_value_type) { return false; }
        for (uint32_t i = 0; i < def->field_count; ++i) {
            const FieldDef& field = def->fields[i];
            if (!initialize_object_component_value(
                    component, owner, field.type_id, destination + field.offset)) {
                return false;
            }
        }
        return true;
    }
    case TK_tuple: {
        if (!type->type_params[0].is<TupleID>()) { return false; }
        const TupleDef* def = type_table_.get(type->type_params[0].as<TupleID>());
        if (!def) { return false; }
        for (uint32_t i = 0; i < def->element_count; ++i) {
            if (!initialize_object_component_value(component, owner,
                    def->element_types[i], destination + def->offsets[i])) {
                return false;
            }
        }
        return true;
    }
    case TK_fixed_array: {
        if (!type->type_params[0].is<TypeID>()
            || !type->type_params[1].is<int32_t>()) {
            return false;
        }
        const TypeID element_type = type->type_params[0].as<TypeID>();
        const Type* element_info = get_type(element_type);
        const int32_t count = type->type_params[1].as<int32_t>();
        if (!element_info || count < 0) { return false; }
        for (int32_t i = 0; i < count; ++i) {
            if (!initialize_object_component_value(component, owner, element_type,
                    destination + static_cast<size_t>(i) * element_info->size)) {
                return false;
            }
        }
        return true;
    }
    case TK_primitive:
    case TK_opaque:
        return true;
    default:
        return false;
    }
}

bool Runtime::copy_value_to_object_component(ObjectValueComponent& component,
    ObjectValueOwner owner, TypeID type_id, const Value& value, uint8_t* destination)
{
    if (!destination || value.type_id != type_id
        || !type_table_.is_object_component_value(type_id)) {
        return false;
    }

    const Type* declared = get_type(type_id);
    if (!declared) { return false; }

    const Type* type = declared;
    TypeID storage_type_id = type_id;
    while (type && (type->type_kind == TK_newtype || type->type_kind == TK_alias)) {
        if (!type->type_params[0].is<TypeID>()) { return false; }
        storage_type_id = type->type_params[0].as<TypeID>();
        type = get_type(storage_type_id);
    }
    if (!type) { return false; }

    auto copy_array = [&](TypeID array_type, const Value& source,
                          uint8_t* output) -> bool {
        const Type* array_info = get_type(array_type);
        if (!array_info || array_info->type_kind != TK_array
            || !array_info->type_params[0].is<TypeID>()) {
            return false;
        }

        if (source.storage == ValueStorage::immediate
            && source.data.handle <= std::numeric_limits<uint32_t>::max()) {
            HeapPtr source_ptr{static_cast<uint32_t>(source.data.handle)};
            const ObjectValueOwner* source_owner = component.owner(source_ptr);
            if (source_owner && *source_owner == owner) {
                std::memcpy(output, &source_ptr, sizeof(source_ptr));
                return true;
            }
        }

        IArray* source_array = resolve_array(source);
        if (!source_array) { return false; }

        HeapPtr destination_ptr = component.create_array(*this, owner,
            array_info->type_params[0].as<TypeID>(), source_array->size());
        IArray* destination_array = component.get_array(destination_ptr);
        if (!destination_array) { return false; }

        ScopedRoots source_root{*this, 1};
        source_root.add(source);
        for (size_t i = 0; i < source_array->size(); ++i) {
            Value element;
            if (!source_array->get_value(i, element, *this)) { return false; }
            ScopedRoots element_root{*this, 1};
            element_root.add(element);
            const size_t previous_size = destination_array->size();
            destination_array->append_value(element, *this);
            if (destination_array->size() != previous_size + 1) { return false; }
        }

        std::memcpy(output, &destination_ptr, sizeof(destination_ptr));
        return true;
    };

    if (type->type_kind == TK_array) {
        return copy_array(storage_type_id, value, destination);
    }

    if (type->type_kind == TK_primitive || is_object_like_type(type_id)) {
        write_value_to_field(destination, type_id, value, *this);
        return true;
    }

    const auto* source = static_cast<const uint8_t*>(get_value_data_ptr(value));
    if (!source) { return false; }
    std::memset(destination, 0, declared->size);

    auto copy_payload = [&](auto&& self, TypeID current,
                            const uint8_t* input, uint8_t* output,
                            bool is_slot) -> bool {
        const Type* current_type = get_type(current);
        while (current_type
            && (current_type->type_kind == TK_newtype || current_type->type_kind == TK_alias)) {
            if (!current_type->type_params[0].is<TypeID>()) { return false; }
            current = current_type->type_params[0].as<TypeID>();
            current_type = get_type(current);
        }
        if (!current_type) { return false; }

        if (is_slot && current_type->type_kind == TK_tuple) {
            HeapPtr tuple_ptr{};
            std::memcpy(&tuple_ptr, input, sizeof(tuple_ptr));
            if (tuple_ptr.value == 0) {
                return initialize_object_component_value(
                    component, owner, current, output);
            }
            const auto* header = heap_.try_get_header(tuple_ptr);
            const auto* tuple_data = static_cast<const uint8_t*>(heap_.get_ptr(tuple_ptr));
            TypeID allocated_type = header ? header->type_id : invalid_type_id;
            const Type* allocated_info = get_type(allocated_type);
            while (allocated_info
                && (allocated_info->type_kind == TK_newtype
                    || allocated_info->type_kind == TK_alias)) {
                if (!allocated_info->type_params[0].is<TypeID>()) { return false; }
                allocated_type = allocated_info->type_params[0].as<TypeID>();
                allocated_info = get_type(allocated_type);
            }
            if (!header || !tuple_data || allocated_type != current) {
                return false;
            }
            return self(self, current, tuple_data, output, false);
        }

        switch (current_type->type_kind) {
        case TK_array: {
            HeapPtr encoded{};
            std::memcpy(&encoded, input, sizeof(encoded));
            Value array_value = ObjectValueComponent::is_component_ptr(encoded)
                ? Value::make_object_component_array(encoded, current)
                : Value::make_heap(encoded, current);
            if (encoded.value == 0) {
                HeapPtr empty = component.create_array(*this, owner,
                    current_type->type_params[0].as<TypeID>(), 0);
                if (empty.value == 0) { return false; }
                std::memcpy(output, &empty, sizeof(empty));
                return true;
            }
            return copy_array(current, array_value, output);
        }
        case TK_struct: {
            const StructDef* def = current_type->type_params[0].is<StructID>()
                ? type_table_.get(current_type->type_params[0].as<StructID>())
                : nullptr;
            if (!def || !def->is_value_type) { return false; }
            for (uint32_t i = 0; i < def->field_count; ++i) {
                const FieldDef& field = def->fields[i];
                if (!self(self, field.type_id,
                        input + field.offset, output + field.offset, true)) {
                    return false;
                }
            }
            return true;
        }
        case TK_tuple: {
            const TupleDef* def = current_type->type_params[0].is<TupleID>()
                ? type_table_.get(current_type->type_params[0].as<TupleID>())
                : nullptr;
            if (!def) { return false; }
            for (uint32_t i = 0; i < def->element_count; ++i) {
                if (!self(self, def->element_types[i],
                        input + def->offsets[i], output + def->offsets[i], true)) {
                    return false;
                }
            }
            return true;
        }
        case TK_fixed_array: {
            if (!current_type->type_params[0].is<TypeID>()
                || !current_type->type_params[1].is<int32_t>()) {
                return false;
            }
            const TypeID element_type = current_type->type_params[0].as<TypeID>();
            const Type* element_info = get_type(element_type);
            const int32_t count = current_type->type_params[1].as<int32_t>();
            if (!element_info || count < 0) { return false; }
            for (int32_t i = 0; i < count; ++i) {
                const size_t offset = static_cast<size_t>(i) * element_info->size;
                if (!self(self, element_type,
                        input + offset, output + offset, true)) {
                    return false;
                }
            }
            return true;
        }
        case TK_primitive:
        case TK_opaque:
            std::memcpy(output, input, current_type->size);
            return true;
        default:
            return false;
        }
    };

    return copy_payload(copy_payload, type_id, source, destination, false);
}

Value Runtime::read_struct_field_by_index(HeapPtr struct_ptr, const StructDef* struct_def, uint32_t field_index) const
{
    ENSURE_OR_RETURN_DEFAULT(struct_ptr.value != 0, "struct pointer is null");
    ENSURE_OR_RETURN_DEFAULT(struct_def, "struct defintion is invalid");
    ENSURE_OR_RETURN_DEFAULT(field_index < struct_def->field_count, "struct field index is invalid: {} >= {}",
        field_index, struct_def->field_count);

    void* struct_data = heap_.get_ptr(struct_ptr);
    if (!struct_data) {
        return Value{};
    }

    const FieldDef& field = struct_def->fields[field_index];
    void* field_ptr = static_cast<char*>(struct_data) + field.offset;

    return read_field_as_value(field_ptr, field.type_id, *this);
}

Value Runtime::read_struct_value_field(const Value& struct_val, const StructDef* def, uint32_t field_index)
{
    ENSURE_OR_RETURN_DEFAULT(def, "struct definition is null");
    ENSURE_OR_RETURN_DEFAULT(field_index < def->field_count, "struct field index out of range");
    const FieldDef& field = def->fields[field_index];
    return read_value_field_at_offset(struct_val, field.offset, field.type_id);
}

uint32_t Runtime::read_sum_value_tag(const Value& sum_val, const SumDef* def)
{
    if (!def) return UINT32_MAX;
    Value mut_val = sum_val;
    void* data = get_value_data_ptr(mut_val);
    if (!data) return UINT32_MAX;
    return read_sum_tag(data, def);
}

Value Runtime::read_sum_value_payload(const Value& sum_val, const SumDef* def, uint32_t variant_idx)
{
    if (!def || variant_idx >= def->variant_count) return Value{};
    Value mut_val = sum_val;
    void* data = get_value_data_ptr(mut_val);
    if (!data) return Value{};
    return read_sum_payload(data, def, variant_idx);
}

bool Runtime::write_struct_field_by_index(HeapPtr struct_ptr, const StructDef* struct_def, uint32_t field_index, const Value& value)
{
    ENSURE_OR_RETURN_FALSE(struct_ptr.value != 0, "struct pointer is null");
    ENSURE_OR_RETURN_FALSE(struct_def, "struct defintion is invalid");
    ENSURE_OR_RETURN_FALSE(field_index < struct_def->field_count, "struct field index is invalid: {} >= {}",
        field_index, struct_def->field_count);

    void* struct_data = heap_.get_ptr(struct_ptr);
    ENSURE_OR_RETURN_FALSE(struct_data, "invalid struct heap pointer: {}", struct_ptr.to_u64());
    const FieldDef& field = struct_def->fields[field_index];

    Value coerced_value = value;
    if (field.type_id != value.type_id) {
        if (field.type_id == bool_type() && value.type_id == int_type()) {
            coerced_value = Value::make_bool(value.data.ival != 0);
        } else if (field.type_id == int_type() && value.type_id == bool_type()) {
            coerced_value = Value::make_int(value.data.ival ? 1 : 0);
        } else {
            LOG_F(ERROR, "Field type mismatch: field[{}] '{}' expects type {} ({}), got {} ({})",
                field_index, field.name.view(),
                field.type_id.value, type_name(field.type_id),
                value.type_id.value, type_name(value.type_id));
            return false;
        }
    }

    void* field_ptr = static_cast<char*>(struct_data) + field.offset;
    write_value_to_field(field_ptr, field.type_id, coerced_value, *this);

    if (gc_ && type_table_.is_heap_type(field.type_id) && coerced_value.storage == ValueStorage::heap) {
        gc_->write_barrier(struct_ptr, coerced_value.data.hptr);
    } else if (gc_ && (coerced_value.storage == ValueStorage::stack || coerced_value.storage == ValueStorage::heap)) {
        const auto* type = get_type(field.type_id);
        if (type && type->type_kind == TK_fixed_array && type->contains_heap_refs) {
            scan_value_heap_refs(field.type_id, static_cast<uint8_t*>(field_ptr),
                [&](HeapPtr* pointer) { gc_->write_barrier(struct_ptr, *pointer); });
        }
    }

    return true;
}

Value Runtime::read_field_at_offset(HeapPtr struct_ptr, uint32_t offset, TypeID type_id) const
{
    void* struct_data = heap_.get_ptr(struct_ptr);
    if (!struct_data) {
        return Value{};
    }
    void* field_ptr = static_cast<char*>(struct_data) + offset;
    return read_field_as_value(field_ptr, type_id, *this);
}

bool Runtime::write_field_at_offset(HeapPtr struct_ptr, uint32_t offset, TypeID type_id, const Value& value)
{
    void* struct_data = heap_.get_ptr(struct_ptr);
    if (!struct_data) {
        return false;
    }
    Value coerced_value = value;
    if (type_id != value.type_id) {
        if (type_id == bool_type() && value.type_id == int_type()) {
            coerced_value = Value::make_bool(value.data.ival != 0);
        } else if (type_id == int_type() && value.type_id == bool_type()) {
            coerced_value = Value::make_int(value.data.ival ? 1 : 0);
        } else {
            return false;
        }
    }
    void* field_ptr = static_cast<char*>(struct_data) + offset;
    write_value_to_field(field_ptr, type_id, coerced_value, *this);

    if (gc_ && type_table_.is_heap_type(type_id) && coerced_value.storage == ValueStorage::heap) {
        gc_->write_barrier(struct_ptr, coerced_value.data.hptr);
    } else if (gc_ && (coerced_value.storage == ValueStorage::stack || coerced_value.storage == ValueStorage::heap)) {
        const auto* type = get_type(type_id);
        if (type && type->type_kind == TK_fixed_array && type->contains_heap_refs) {
            scan_value_heap_refs(type_id, static_cast<uint8_t*>(field_ptr),
                [&](HeapPtr* pointer) { gc_->write_barrier(struct_ptr, *pointer); });
        }
    }

    return true;
}

Value Runtime::read_struct_field(HeapPtr struct_ptr, TypeID struct_type_id, StringView field_name) const
{
    const Type* struct_type = get_type(struct_type_id);
    if (!struct_type || struct_type->type_kind != TK_struct) {
        return Value{};
    }

    if (!struct_type->type_params[0].is<StructID>()) {
        return Value{};
    }

    auto struct_id = struct_type->type_params[0].as<StructID>();
    const StructDef* struct_def = type_table_.get(struct_id);
    if (!struct_def) {
        return Value{};
    }

    uint32_t field_index = struct_def->field_index(field_name);
    if (field_index == UINT32_MAX) { return Value{}; }

    return read_struct_field_by_index(struct_ptr, struct_def, field_index);
}

bool Runtime::write_struct_field(HeapPtr struct_ptr, TypeID struct_type_id, StringView field_name, const Value& value)
{
    const Type* struct_type = get_type(struct_type_id);
    ENSURE_OR_RETURN_FALSE(struct_type && struct_type->type_kind == TK_struct, "invalid struct type: {}", struct_type_id.value);
    ENSURE_OR_RETURN_FALSE(struct_type->type_params[0].is<StructID>(), "struct type {} has does not have a struct id", struct_type_id.value);

    auto struct_id = struct_type->type_params[0].as<StructID>();
    const StructDef* struct_def = type_table_.get(struct_id);
    ENSURE_OR_RETURN_FALSE(struct_def, "failed to find struct definition for struct type {}, struct id: {}", struct_type_id.value, struct_id.value);

    uint32_t field_index = struct_def->field_index(field_name);
    ENSURE_OR_RETURN_FALSE(field_index != UINT32_MAX, "invalid field name '{}' for struct type {}, struct id: {}",
        field_name, struct_type_id.value, struct_id.value);

    return write_struct_field_by_index(struct_ptr, struct_def, field_index, value);
}

bool Runtime::is_propset_type(TypeID type_id) const
{
    return propsets_ && propsets_->is_propset_type(*this, type_id);
}

uint64_t Runtime::propset_generation() const noexcept
{
    return propsets_ ? propsets_->generation() : 0;
}

Value Runtime::find_propset_ref(TypeID propset_type, ObjectHandle obj)
{
    if (!propsets_) {
        return Value{};
    }
    return propsets_->find(*this, propset_type, obj);
}

Value Runtime::get_or_create_propset_ref(TypeID propset_type, ObjectHandle obj)
{
    if (!propsets_) {
        return Value{};
    }
    return propsets_->get_or_create(*this, propset_type, obj);
}

void Runtime::mark_propset_heap_mutation(HeapPtr ptr)
{
    if (!propsets_) {
        return;
    }
    propsets_->mark_heap_mutation(ptr);
}

void Runtime::init_object_propsets(ObjectHandle obj)
{
    if (!propsets_) { return; }
    propsets_->init_object_propsets(*this, obj);
}

void Runtime::free_object_propsets(ObjectHandle obj)
{
    if (!propsets_) { return; }
    propsets_->free_object_propsets(*this, obj);
}

void Runtime::prime_propset_pools()
{
    if (!propsets_) { return; }
    propsets_->prime_pools(*this);
}

void Runtime::object_propset_types(ObjectType type, std::vector<TypeID>& out) const
{
    if (!propsets_) { return; }
    propsets_->object_propset_types(type, out);
}

Value Runtime::read_value_field_at_offset(const Value& struct_val, uint32_t offset, TypeID type_id)
{
    if (struct_val.storage == ValueStorage::propset) {
        return propsets_->read_field(*this, struct_val, offset, type_id, true);
    }
    Value mut = struct_val;
    void* data = get_value_data_ptr(mut);
    if (!data) {
        return Value{};
    }
    return read_field_as_value(static_cast<uint8_t*>(data) + offset, type_id, *this);
}

bool Runtime::write_value_field_at_offset(const Value& struct_val, uint32_t offset, TypeID type_id, const Value& value)
{
    if (struct_val.storage == ValueStorage::propset) {
        return propsets_->write_field(*this, struct_val, offset, type_id, value);
    }

    Value mut = struct_val;
    void* data = get_value_data_ptr(mut);
    if (!data) {
        return false;
    }
    write_value_to_field(static_cast<uint8_t*>(data) + offset, type_id, value, *this);
    if (gc_ && type_table_.is_heap_type(type_id) && value.storage == ValueStorage::heap) {
        if (struct_val.storage == ValueStorage::heap) {
            gc_->write_barrier(struct_val.data.hptr, value.data.hptr);
        }
    } else if (gc_ && struct_val.storage == ValueStorage::heap
        && (value.storage == ValueStorage::stack || value.storage == ValueStorage::heap)) {
        const auto* type = get_type(type_id);
        if (type && type->type_kind == TK_fixed_array && type->contains_heap_refs) {
            scan_value_heap_refs(type_id, static_cast<uint8_t*>(data) + offset,
                [&](HeapPtr* pointer) { gc_->write_barrier(struct_val.data.hptr, *pointer); });
        }
    }
    return true;
}

bool Runtime::write_struct_value_field(const Value& struct_val, const StructDef* def, uint32_t field_index, const Value& value)
{
    if (!def || field_index >= def->field_count) {
        return false;
    }
    const FieldDef& field = def->fields[field_index];
    return write_value_field_at_offset(struct_val, field.offset, field.type_id, value);
}

bool Runtime::read_propset_int_element(const Value& propset, uint32_t field_index,
    int32_t element_index, int32_t& output)
{
    const StructDef* definition = get_struct_def(propset.type_id);
    if (propset.storage != ValueStorage::propset || !definition
        || !definition->is_propset || field_index >= definition->field_count
        || element_index < 0) {
        return false;
    }

    const FieldDef& field = definition->fields[field_index];
    if (field.is_object_component_array) {
        const Value array_value = read_value_field_at_offset(
            propset, field.offset, field.type_id);
        if (array_value.storage != ValueStorage::immediate) {
            return false;
        }
        IArray* array = resolve_array(array_value);
        Value current;
        if (!array || array->element_type() != int_type()
            || !array->get_value(static_cast<size_t>(element_index), current, *this)
            || current.type_id != int_type()) {
            return false;
        }
        output = current.data.ival;
        return true;
    }

    const Type* array_type = get_type(field.type_id);
    const Type* integer_type = get_type(int_type());
    if (!array_type || !integer_type || array_type->type_kind != TK_fixed_array
        || !array_type->type_params[0].is<TypeID>()
        || !array_type->type_params[1].is<int32_t>()
        || array_type->type_params[0].as<TypeID>() != int_type()
        || element_index >= array_type->type_params[1].as<int32_t>()) {
        return false;
    }

    const uint32_t index = static_cast<uint32_t>(element_index);
    if (integer_type->size == 0
        || index > (std::numeric_limits<uint32_t>::max() - field.offset) / integer_type->size) {
        return false;
    }
    const Value current = read_value_field_at_offset(
        propset, field.offset + index * integer_type->size, int_type());
    if (current.type_id != int_type()) {
        return false;
    }
    output = current.data.ival;
    return true;
}

bool Runtime::write_propset_int_element(const Value& propset, uint32_t field_index,
    int32_t element_index, int32_t value)
{
    int32_t current = 0;
    if (!read_propset_int_element(propset, field_index, element_index, current)) {
        return false;
    }

    const StructDef* definition = get_struct_def(propset.type_id);
    const FieldDef& field = definition->fields[field_index];
    bool written = false;
    if (field.is_object_component_array) {
        const Value array_value = read_value_field_at_offset(
            propset, field.offset, field.type_id);
        IArray* array = resolve_array(array_value);
        written = array && array->set_value(static_cast<size_t>(element_index), Value::make_int(value), *this);
    } else {
        const Type* integer_type = get_type(int_type());
        const uint32_t index = static_cast<uint32_t>(element_index);
        written = integer_type && write_value_field_at_offset(propset, field.offset + index * integer_type->size, int_type(), Value::make_int(value));
    }

    return written && propsets_ && propsets_->mark_field_mutation(propset, field_index);
}

bool Runtime::replace_propset_component_array(
    const Value& propset, uint32_t field_index, std::span<const Value> values)
{
    const StructDef* definition = get_struct_def(propset.type_id);
    if (propset.storage != ValueStorage::propset || !definition
        || field_index >= definition->field_count) {
        return false;
    }

    const FieldDef& field = definition->fields[field_index];
    if (!field.is_object_component_array) {
        return false;
    }

    const Value array_value = read_value_field_at_offset(
        propset, field.offset, field.type_id);
    IArray* array = resolve_array(array_value);
    if (!array) {
        return false;
    }

    const TypeID element_type = array->element_type();
    for (const Value& value : values) {
        if (value.type_id != element_type
            || (value.storage == ValueStorage::heap && !get_value_data_ptr(value))) {
            return false;
        }
    }

    ScopedRoots roots{*this, values.size()};
    for (const Value& value : values) {
        roots.add(value);
    }

    array->reserve(values.size());
    if (array->capacity() < values.size()) {
        return false;
    }
    array->clear();
    for (const Value& value : values) {
        array->append_value(value, *this);
    }

    return propsets_ && propsets_->mark_field_mutation(propset, field_index);
}

// -- Tuple Element Access ----------------------------------------------------

Value Runtime::read_tuple_element_by_index(HeapPtr tuple_ptr, const TupleDef* tuple_def, uint32_t element_index) const
{
    ENSURE_OR_RETURN_DEFAULT(tuple_ptr.value != 0, "tuple pointer is null");
    ENSURE_OR_RETURN_DEFAULT(tuple_def, "tuple defintion is invalid");
    ENSURE_OR_RETURN_DEFAULT(element_index < tuple_def->element_count, "tuple element index is invalid: {} >= {}",
        element_index, tuple_def->element_count);

    void* tuple_data = heap_.get_ptr(tuple_ptr);
    if (!tuple_data) {
        return Value{};
    }

    TypeID element_type = tuple_def->element_types[element_index];
    uint32_t offset = tuple_def->offsets[element_index];
    void* element_ptr = static_cast<char*>(tuple_data) + offset;

    return read_field_as_value(element_ptr, element_type, *this);
}

bool Runtime::write_tuple_element_by_index(HeapPtr tuple_ptr, const TupleDef* tuple_def, uint32_t element_index, const Value& value)
{
    ENSURE_OR_RETURN_DEFAULT(tuple_ptr.value != 0, "tuple pointer is null");
    ENSURE_OR_RETURN_DEFAULT(tuple_def, "tuple defintion is invalid");
    ENSURE_OR_RETURN_DEFAULT(element_index < tuple_def->element_count, "tuple element index is invalid: {} >= {}",
        element_index, tuple_def->element_count);

    void* tuple_data = heap_.get_ptr(tuple_ptr);
    if (!tuple_data) {
        return false;
    }

    TypeID element_type = tuple_def->element_types[element_index];
    if (element_type != value.type_id) {
        return false;
    }

    uint32_t offset = tuple_def->offsets[element_index];
    void* element_ptr = static_cast<char*>(tuple_data) + offset;

    write_value_to_field(element_ptr, element_type, value, *this);

    if (gc_ && type_table_.is_heap_type(element_type) && value.storage == ValueStorage::heap) {
        gc_->write_barrier(tuple_ptr, value.data.hptr);
    }

    return true;
}

Value Runtime::read_tuple_element(HeapPtr tuple_ptr, TypeID tuple_type_id, uint32_t element_index) const
{
    const Type* type = get_type(tuple_type_id);
    if (!type || type->type_kind != TK_tuple) {
        LOG_F(ERROR, "[runtime] Invalid tuple type");
        return Value{};
    }

    auto tuple_id = type->type_params[0].get<TupleID>();
    if (!tuple_id) {
        LOG_F(ERROR, "[runtime] Tuple type has no TupleID");
        return Value{};
    }

    const TupleDef* tuple_def = type_table_.get(*tuple_id);
    if (!tuple_def) {
        LOG_F(ERROR, "[runtime] TupleDef not found");
        return Value{};
    }

    return read_tuple_element_by_index(tuple_ptr, tuple_def, element_index);
}

// -- Sum Type Access ---------------------------------------------------------

void Runtime::write_sum_tag(HeapPtr sum_ptr, const SumDef* sum_def, uint32_t tag_value)
{
    void* data = heap_.get_ptr(sum_ptr);
    CHECK_F(data != nullptr, "sum pointer is null");
    write_sum_tag(data, sum_def, tag_value);
}

void Runtime::write_sum_tag(void* data, const SumDef* sum_def, uint32_t tag_value)
{
    CHECK_F(data != nullptr, "sum pointer is null");
    CHECK_F(sum_def != nullptr, "sum definition is null");
    CHECK_F(tag_value < sum_def->variant_count, "tag value out of range: {} >= {}", tag_value, sum_def->variant_count);

    uint32_t* tag_ptr = static_cast<uint32_t*>(data);
    *tag_ptr = tag_value;
}

void Runtime::write_barrier_for_value(HeapPtr container, TypeID value_type_id, const Value& value, uint8_t* written_data)
{
    if (!gc_ || container.value == 0 || value_type_id == invalid_type_id) {
        return;
    }
    if (type_table_.is_heap_type(value_type_id) && value.storage == ValueStorage::heap) {
        if (value.data.hptr.value != 0) {
            gc_->write_barrier(container, value.data.hptr);
        }
        return;
    }
    const Type* type = get_type(value_type_id);
    if (!type || !type->contains_heap_refs) {
        return;
    }
    uint8_t* base = written_data;
    if (!base) {
        if (value.storage == ValueStorage::heap && value.data.hptr.value != 0) {
            base = static_cast<uint8_t*>(heap_.get_ptr(value.data.hptr));
        } else if (value.storage == ValueStorage::stack) {
            uint8_t* stack = vm_ ? vm_->current_frame_stack_data() : nullptr;
            if (stack) {
                base = stack + value.data.stack_offset;
            }
        }
    }
    if (!base) {
        return;
    }
    scan_value_heap_refs(value_type_id, base, [&](HeapPtr* pointer) {
        if (pointer && pointer->value != 0) {
            gc_->write_barrier(container, *pointer);
        }
    });
}

void Runtime::write_sum_payload(HeapPtr sum_ptr, const SumDef* sum_def, uint32_t variant_idx, const Value& payload)
{
    void* data = heap_.get_ptr(sum_ptr);
    CHECK_F(data != nullptr, "sum pointer is null");
    write_sum_payload(data, sum_def, variant_idx, payload);

    if (gc_ && variant_idx < sum_def->variant_count) {
        const VariantDef& variant = sum_def->variants[variant_idx];
        if (variant.payload_type != invalid_type_id) {
            auto* payload_ptr = static_cast<uint8_t*>(data) + sum_def->union_offset + variant.payload_offset;
            write_barrier_for_value(sum_ptr, variant.payload_type, payload, payload_ptr);
        }
    }
}

void Runtime::write_sum_payload(void* data, const SumDef* sum_def, uint32_t variant_idx, const Value& payload)
{
    CHECK_F(data != nullptr, "sum pointer is null");
    CHECK_F(sum_def != nullptr, "sum definition is null");
    CHECK_F(variant_idx < sum_def->variant_count, "variant index out of range");

    const VariantDef& variant = sum_def->variants[variant_idx];
    if (variant.payload_type == invalid_type_id) {
        return;
    }

    void* payload_ptr = static_cast<char*>(data) + sum_def->union_offset + variant.payload_offset;
    write_value_to_field(payload_ptr, variant.payload_type, payload, *this);
}

uint32_t Runtime::read_sum_tag(HeapPtr sum_ptr, const SumDef* sum_def) const
{
    void* data = heap_.get_ptr(sum_ptr);
    CHECK_F(data != nullptr, "sum pointer is null");
    return read_sum_tag(data, sum_def);
}

uint32_t Runtime::read_sum_tag(void* data, const SumDef* sum_def) const
{
    CHECK_F(data != nullptr, "sum pointer is null");
    CHECK_F(sum_def != nullptr, "sum definition is null");

    const uint32_t* tag_ptr = static_cast<const uint32_t*>(data);
    return *tag_ptr;
}

Value Runtime::read_sum_payload(HeapPtr sum_ptr, const SumDef* sum_def, uint32_t variant_idx) const
{
    void* data = heap_.get_ptr(sum_ptr);
    CHECK_F(data != nullptr, "sum pointer is null");
    return read_sum_payload(data, sum_def, variant_idx);
}

Value Runtime::read_sum_payload(void* data, const SumDef* sum_def, uint32_t variant_idx) const
{
    CHECK_F(data != nullptr, "sum pointer is null");
    CHECK_F(sum_def != nullptr, "sum definition is null");
    CHECK_F(variant_idx < sum_def->variant_count, "variant index out of range");

    const VariantDef& variant = sum_def->variants[variant_idx];
    if (variant.payload_type == invalid_type_id) {
        return Value{};
    }

    void* payload_ptr = static_cast<char*>(data) + sum_def->union_offset + variant.payload_offset;
    return read_field_as_value(payload_ptr, variant.payload_type, *this);
}

HeapPtr Runtime::alloc_array(TypeID element_type_id, uint32_t count)
{
    const Type* elem_type_ptr = get_type(element_type_id);
    CHECK_F(!!elem_type_ptr, "Unknown element type: {}", element_type_id.to_u64());

    // Copy info to avoid use-after-free if type_table_ reallocates
    uint32_t elem_size = elem_type_ptr->size;
    uint32_t elem_alignment = std::max(1u, elem_type_ptr->alignment);
    String elem_name(elem_type_ptr->name.view());
    if (elem_size != 0 && count > std::numeric_limits<uint32_t>::max() / elem_size) {
        LOG_F(ERROR, "[runtime] array allocation overflows type layout: {} * {} bytes",
            count, elem_size);
        return {};
    }

    // Create array type for header
    Type array_type{
        .name = nw::kernel::strings().intern(fmt::format("array!({}, {})", elem_name, count)),
        .type_params = {element_type_id, static_cast<int32_t>(count)},
        .type_kind = TK_array,
        .size = sizeof(HeapPtr),
        .alignment = alignof(HeapPtr),
    };
    TypeID array_type_id = type_table_.add(array_type);

    size_t header_size = sizeof(uint32_t);
    size_t elements_start = (header_size + elem_alignment - 1) & ~(elem_alignment - 1);
    size_t elements_size = count * elem_size;
    if (elements_size > std::numeric_limits<size_t>::max() - elements_start) {
        LOG_F(ERROR, "[runtime] array allocation overflows addressable size: {} + {} bytes",
            elements_start, elements_size);
        return {};
    }
    size_t total_size = elements_start + elements_size;
    size_t alignment = std::max(alignof(uint32_t), static_cast<size_t>(elem_alignment));

    HeapPtr ptr = heap_.allocate(total_size, alignment, array_type_id);
    ScopedRoots roots{*this, 1};
    roots.add(Value::make_heap(ptr, array_type_id));
    void* data = heap_.get_ptr(ptr);

    uint32_t* count_ptr = static_cast<uint32_t*>(data);
    *count_ptr = count;

    void* elements_data = static_cast<uint8_t*>(data) + elements_start;
    memset(elements_data, 0, elements_size);

    if (elements_size > 0) {
        for (uint32_t i = 0; i < count; ++i) {
            this->initialize_zero_defaults(element_type_id,
                static_cast<uint8_t*>(elements_data) + (i * elem_size));
        }
    }

    return ptr;
}

bool Runtime::array_get(HeapPtr array_ptr, uint32_t index, Value& out_value) const
{
    CHECK_F(array_ptr.value != 0, "Null array pointer");
    auto* header = heap_.get_header(array_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_array, "HeapPtr is not an array");

    if (type->type_params[1].empty()) {
        auto* arr = static_cast<IArray*>(heap_.get_ptr(array_ptr));
        if (!arr) {
            return false;
        }
        return arr->get_value(index, out_value, *this);
    }

    void* data = heap_.get_ptr(array_ptr);
    uint32_t count = *static_cast<uint32_t*>(data);

    if (index >= count) return false;

    TypeID elem_type_id = type->type_params[0].as<TypeID>();
    const Type* elem_type = get_type(elem_type_id);

    size_t header_size = sizeof(uint32_t);
    size_t alignment = std::max(1u, elem_type->alignment);
    size_t elements_start = (header_size + alignment - 1) & ~(alignment - 1);
    size_t offset = elements_start + (index * elem_type->size);

    void* elem_ptr = static_cast<char*>(data) + offset;
    out_value = read_field_as_value(elem_ptr, elem_type_id, *this);
    return true;
}

bool Runtime::array_set(HeapPtr array_ptr, uint32_t index, const Value& value)
{
    CHECK_F(array_ptr.value != 0, "Null array pointer");
    auto* header = heap_.get_header(array_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_array, "HeapPtr is not an array");

    TypeID elem_type_id = type->type_params[0].as<TypeID>();

    if (type->type_params[1].empty()) {
        auto* arr = static_cast<IArray*>(heap_.get_ptr(array_ptr));
        if (!arr) {
            return false;
        }
        bool result = arr->set_value(index, value, *this);
        if (result) {
            write_barrier_for_value(array_ptr, elem_type_id, value);
            mark_propset_heap_mutation(array_ptr);
        }
        return result;
    }

    void* data = heap_.get_ptr(array_ptr);
    uint32_t count = *static_cast<uint32_t*>(data);

    if (index >= count) return false;

    const Type* elem_type = get_type(elem_type_id);

    if (value.type_id != elem_type_id) return false;

    size_t header_size = sizeof(uint32_t);
    size_t alignment = std::max(1u, elem_type->alignment);
    size_t elements_start = (header_size + alignment - 1) & ~(alignment - 1);
    size_t offset = elements_start + (index * elem_type->size);

    void* elem_ptr = static_cast<char*>(data) + offset;
    write_value_to_field(elem_ptr, elem_type_id, value, *this);
    write_barrier_for_value(array_ptr, elem_type_id, value, static_cast<uint8_t*>(elem_ptr));
    mark_propset_heap_mutation(array_ptr);

    return true;
}

size_t Runtime::array_size(HeapPtr array_ptr) const
{
    CHECK_F(array_ptr.value != 0, "Null array pointer");
    auto* header = heap_.get_header(array_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_array, "HeapPtr is not an array");

    if (type->type_params[1].empty()) {
        auto* arr = static_cast<IArray*>(heap_.get_ptr(array_ptr));
        return arr ? arr->size() : 0;
    }

    void* data = heap_.get_ptr(array_ptr);
    return *static_cast<uint32_t*>(data);
}

HeapPtr Runtime::create_array_typed(TypeID element_type_id, size_t initial_capacity)
{
    const Type* elem_type = get_type(element_type_id);
    if (!elem_type) {
        LOG_F(ERROR, "[runtime] Unknown element type: {}", element_type_id.to_u64());
        return {};
    }

    auto is_value_type = [&](TypeID type_id) -> bool {
        const Type* type = get_type(type_id);
        if (!type) return false;

        if (is_native_value_type(type_id)) {
            return true;
        }

        if (type->type_kind == TK_fixed_array) {
            return true;
        }

        if (type->type_kind == TK_struct) {
            auto struct_id = type->type_params[0].as<StructID>();
            const StructDef* def = type_table_.get(struct_id);
            if (def && def->decl) {
                for (const auto& ann : def->decl->annotations_) {
                    if (ann.name.loc.view() == "value_type") {
                        return true;
                    }
                }
            }
        }

        if (type->type_kind == TK_sum) {
            auto sum_id = type->type_params[0].as<SumID>();
            const SumDef* def = type_table_.get(sum_id);
            if (def && def->decl) {
                for (const auto& ann : def->decl->annotations_) {
                    if (ann.name.loc.view() == "value_type") {
                        return true;
                    }
                }
            }
        }

        return false;
    };

    // Create array type for the heap allocation
    String elem_name(elem_type->name.view());
    Type array_type{
        .name = nw::kernel::strings().intern(fmt::format("array!({})", elem_name)),
        .type_params = {element_type_id, TypeParam{}},
        .type_kind = TK_array,
        .size = sizeof(HeapPtr),
        .alignment = alignof(HeapPtr),
    };
    TypeID array_type_id = type_table_.add(array_type);

    // Dispatch based on element type - allocate on ScriptHeap and use placement new
    HeapPtr ptr{0};

    if (element_type_id == int_type()) {
        ptr = heap_.allocate(sizeof(TypedArray<int32_t>), alignof(TypedArray<int32_t>), array_type_id);
        new (heap_.get_ptr(ptr)) TypedArray<int32_t>(element_type_id, initial_capacity);
    } else if (element_type_id == float_type()) {
        ptr = heap_.allocate(sizeof(TypedArray<float>), alignof(TypedArray<float>), array_type_id);
        new (heap_.get_ptr(ptr)) TypedArray<float>(element_type_id, initial_capacity);
    } else if (element_type_id == bool_type()) {
        ptr = heap_.allocate(sizeof(TypedArray<bool>), alignof(TypedArray<bool>), array_type_id);
        new (heap_.get_ptr(ptr)) TypedArray<bool>(element_type_id, initial_capacity);
    } else if (is_object_like_type(element_type_id)) {
        ptr = heap_.allocate(sizeof(TypedArray<ObjectHandle>), alignof(TypedArray<ObjectHandle>), array_type_id);
        new (heap_.get_ptr(ptr)) TypedArray<ObjectHandle>(element_type_id, initial_capacity);
    } else if (element_type_id == string_type()) {
        ptr = heap_.allocate(sizeof(TypedArray<HeapPtr>), alignof(TypedArray<HeapPtr>), array_type_id);
        new (heap_.get_ptr(ptr)) TypedArray<HeapPtr>(element_type_id, initial_capacity);
    } else if (is_value_type(element_type_id)) {
        // For value-type structs - use StructArray with raw bytes
        ptr = heap_.allocate(sizeof(StructArray), alignof(StructArray), array_type_id);
        new (heap_.get_ptr(ptr)) StructArray(element_type_id, elem_type->size, elem_type->alignment, initial_capacity);
    } else {
        // For any other heap-allocated type (arrays, maps, sum types, etc.)
        ptr = heap_.allocate(sizeof(TypedArray<HeapPtr>), alignof(TypedArray<HeapPtr>), array_type_id);
        new (heap_.get_ptr(ptr)) TypedArray<HeapPtr>(element_type_id, initial_capacity);
    }

    return ptr;
}

IArray* Runtime::get_array_typed(HeapPtr array_ptr) const
{
    if (array_ptr.value == 0) return nullptr;

    auto* header = heap_.try_get_header(array_ptr);
    if (!header) {
        return nullptr;
    }
    const Type* type = get_type(header->type_id);

    if (!type || type->type_kind != TK_array || !type->type_params[1].empty()) {
        return nullptr;
    }

    return static_cast<IArray*>(heap_.get_ptr(array_ptr));
}

IArray* Runtime::resolve_array(const Value& value) const
{
    const Type* type = get_type(value.type_id);
    while (type && (type->type_kind == TK_newtype || type->type_kind == TK_alias)) {
        if (!type->type_params[0].is<TypeID>()) { return nullptr; }
        type = get_type(type->type_params[0].as<TypeID>());
    }
    if (!type || type->type_kind != TK_array) { return nullptr; }

    if (value.storage == ValueStorage::heap) {
        return get_array_typed(value.data.hptr);
    }
    if (value.storage != ValueStorage::immediate) { return nullptr; }

    if (value.data.handle <= std::numeric_limits<uint32_t>::max()) {
        HeapPtr ptr{static_cast<uint32_t>(value.data.handle)};
        if (ObjectValueComponent::is_component_ptr(ptr)) {
            return propsets_ ? propsets_->component_array(ptr) : nullptr;
        }
    }

    return const_cast<RuntimeObjectPool&>(object_pool_).get_unmanaged_array(TypedHandle::from_ull(value.data.handle));
}

void Runtime::mark_array_mutation(const Value& array_value)
{
    if (array_value.storage == ValueStorage::heap) {
        mark_propset_heap_mutation(array_value.data.hptr);
        return;
    }
    if (array_value.storage != ValueStorage::immediate
        || array_value.data.handle > std::numeric_limits<uint32_t>::max()) {
        return;
    }

    HeapPtr ptr{static_cast<uint32_t>(array_value.data.handle)};
    if (ObjectValueComponent::is_component_ptr(ptr) && propsets_) {
        propsets_->mark_component_mutation(ptr);
    }
}

HeapPtr Runtime::alloc_map(TypeID key_type_id, TypeID value_type_id)
{
    const Type* key_type_ptr = get_type(key_type_id);
    const Type* val_type_ptr = get_type(value_type_id);
    ENSURE_OR_RETURN_VALUE(HeapPtr{}, !!key_type_ptr, "Unknown key type: {}", key_type_id.to_u64());
    ENSURE_OR_RETURN_VALUE(HeapPtr{}, !!val_type_ptr, "Unknown value type: {}", value_type_id.to_u64());

    // Copy names to avoid use-after-free if type_table_ reallocates
    String key_name(key_type_ptr->name.view());
    String val_name(val_type_ptr->name.view());
    ENSURE_OR_RETURN_VALUE(HeapPtr{}, supports_map_key_type(key_type_id),
        "Map key type must be int/string, newtype over int/string, or a hashable native value type, got: {}", key_name);

    // Create map type for header
    Type map_type{
        .name = nw::kernel::strings().intern(fmt::format("map!({}, {})",
            key_name, val_name)),
        .type_params = {key_type_id, value_type_id},
        .type_kind = TK_map,
        .size = sizeof(HeapPtr),
        .alignment = alignof(HeapPtr),
    };
    TypeID map_type_id = type_table_.add(map_type);

    HeapPtr ptr = heap_.allocate(sizeof(MapInstance), alignof(MapInstance), map_type_id);
    void* data = heap_.get_ptr(ptr);

    new (data) MapInstance(key_type_id, value_type_id);

    return ptr;
}

bool Runtime::map_get(HeapPtr map_ptr, const Value& key, Value& out_value) const
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");

    auto* header = heap_.get_header(map_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_map,
        "HeapPtr is not a map (type: {})", type ? type_name(header->type_id) : "<unknown>");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    auto it = map->data.find(key);
    if (it != map->data.end()) {
        out_value = it->second;
        return true;
    }
    return false;
}

bool Runtime::map_set(HeapPtr map_ptr, const Value& key, const Value& value)
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");

    auto* header = heap_.get_header(map_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_map,
        "HeapPtr is not a map (type: {})", type ? type_name(header->type_id) : "<unknown>");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    CHECK_F(map->iteration_count == 0, "Cannot modify map while iterating");
    auto result = map->data.insert({key, value});
    if (!result.second) {
        result.first->second = value;
    }

    if (gc_) {
        if (type_table_.is_heap_type(map->key_type) && key.storage == ValueStorage::heap) {
            gc_->write_barrier(map_ptr, key.data.hptr);
        }
        if (type_table_.is_heap_type(map->value_type) && value.storage == ValueStorage::heap) {
            gc_->write_barrier(map_ptr, value.data.hptr);
        }
    }

    return result.second;
}

bool Runtime::map_contains(HeapPtr map_ptr, const Value& key) const
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");

    auto* header = heap_.get_header(map_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_map,
        "HeapPtr is not a map (type: {})", type ? type_name(header->type_id) : "<unknown>");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    return map->data.contains(key);
}

size_t Runtime::map_size(HeapPtr map_ptr) const
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");

    auto* header = heap_.get_header(map_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_map,
        "HeapPtr is not a map (type: {})", type ? type_name(header->type_id) : "<unknown>");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    return map->data.size();
}

bool Runtime::map_remove(HeapPtr map_ptr, const Value& key)
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");

    auto* header = heap_.get_header(map_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_map,
        "HeapPtr is not a map (type: {})", type ? type_name(header->type_id) : "<unknown>");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    CHECK_F(map->iteration_count == 0, "Cannot modify map while iterating");
    return map->data.erase(key) > 0;
}

void Runtime::map_clear(HeapPtr map_ptr)
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");

    auto* header = heap_.get_header(map_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_map,
        "HeapPtr is not a map (type: {})", type ? type_name(header->type_id) : "<unknown>");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    CHECK_F(map->iteration_count == 0, "Cannot modify map while iterating");
    map->data.clear();
}

HeapPtr Runtime::map_iter_begin(HeapPtr map_ptr)
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");

    auto* header = heap_.get_header(map_ptr);
    const Type* type = get_type(header->type_id);
    CHECK_F(type && type->type_kind == TK_map,
        "HeapPtr is not a map (type: {})", type ? type_name(header->type_id) : "<unknown>");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    map->iteration_count++;

    HeapPtr iter_ptr = heap_.allocate(sizeof(MapIterator), alignof(MapIterator), invalid_type_id);
    void* iter_data = heap_.get_ptr(iter_ptr);
    new (iter_data) MapIterator{map_ptr, map->data.begin(), map->data.end()};
    return iter_ptr;
}

bool Runtime::map_iter_next(HeapPtr iter_ptr, Value& key, Value& value)
{
    CHECK_F(iter_ptr.value != 0, "Null iterator pointer");
    MapIterator* iter = static_cast<MapIterator*>(heap_.get_ptr(iter_ptr));

    if (iter->current == iter->end) {
        return false;
    }

    key = iter->current->first;
    value = iter->current->second;
    ++iter->current;
    return true;
}

void Runtime::map_iter_end(HeapPtr map_ptr, HeapPtr iter_ptr)
{
    CHECK_F(map_ptr.value != 0, "Null map pointer");
    CHECK_F(iter_ptr.value != 0, "Null iterator pointer");

    MapInstance* map = static_cast<MapInstance*>(heap_.get_ptr(map_ptr));
    CHECK_F(map->iteration_count > 0, "Map iteration count underflow");
    map->iteration_count--;

    // Note: Iterator memory will be reclaimed by GC
}

// == Handle System ===========================================================

TypeID Runtime::add_handle_type(StringView name, uint8_t runtime_type)
{
    // Register the type in the type system
    TypeID tid = type_id(name, true);

    // A handle value is a HeapPtr to a TypedHandle cell, so give the type that
    // storage. Without a size the struct-field layout validator rejects it, and
    // without TK_handle `is_heap_type` would report it inline and the collector
    // would never trace a handle stored in a struct, tuple or array.
    if (tid != invalid_type_id && tid.value >= 1
        && static_cast<size_t>(tid.value) <= type_table_.types_.size()) {
        Type& type = type_table_.types_[static_cast<size_t>(tid.value - 1)];
        type.type_kind = TK_handle;
        type.size = sizeof(HeapPtr);
        type.alignment = alignof(HeapPtr);
    }

    handle_type_to_typeid_[runtime_type] = tid;
    return tid;
}

HeapPtr Runtime::alloc_handle(TypeID type_id)
{
    // Allocate space for ObjectHeader + TypedHandle
    size_t total_size = sizeof(ScriptHeap::ObjectHeader) + sizeof(TypedHandle);
    HeapPtr ptr = heap_.allocate(total_size, alignof(TypedHandle), type_id);
    if (ptr.value == 0) { return HeapPtr{0}; }

    // Get the header and handle pointers
    auto* header = static_cast<ScriptHeap::ObjectHeader*>(heap_.get_ptr(ptr));
    auto* handle = reinterpret_cast<TypedHandle*>(header + 1);

    // Placement new to initialize the handle
    new (handle) TypedHandle{};

    return ptr;
}

TypedHandle* Runtime::get_handle(HeapPtr ptr)
{
    if (ptr.value == 0) {
        return nullptr;
    }

    auto* header = static_cast<ScriptHeap::ObjectHeader*>(heap_.get_ptr(ptr));
    return reinterpret_cast<TypedHandle*>(header + 1);
}

const TypedHandle* Runtime::get_handle(HeapPtr ptr) const
{
    if (ptr.value == 0) {
        return nullptr;
    }

    auto* header = static_cast<const ScriptHeap::ObjectHeader*>(heap_.get_ptr(ptr));
    return reinterpret_cast<const TypedHandle*>(header + 1);
}

HeapPtr Runtime::intern_handle(TypedHandle value, OwnershipMode mode, bool force_mode)
{
    HeapPtr existing = lookup_handle(value);
    if (existing.value != 0) {
        if (force_mode) {
            set_handle_ownership(value, mode);
        }
        return existing;
    }

    TypeID type_id = handle_type_to_typeid_[value.type];
    if (type_id == invalid_type_id) {
        return HeapPtr{0};
    }

    HeapPtr ptr = alloc_handle(type_id);
    if (ptr.value == 0) {
        return ptr;
    }

    auto* handle = get_handle(ptr);
    if (handle) {
        *handle = value;
    }

    register_handle(value, ptr, mode);
    return ptr;
}

HeapPtr Runtime::lookup_handle(TypedHandle h) const
{
    auto it = global_handle_registry_.find(h);
    if (it == global_handle_registry_.end()) {
        return HeapPtr{0};
    }
    return it->second.vm_value;
}

void Runtime::register_handle(TypedHandle h, HeapPtr vm_value, OwnershipMode mode)
{
    // Check if handle already registered
    if (global_handle_registry_.contains(h)) {
        TypeID type_id = handle_type_to_typeid_[h.type];
        LOG_F(WARNING, "[runtime] Handle already registered (type={}, gen={}, id={}, pool_type={})",
            type_name(type_id), h.generation, h.id, h.type);
        return;
    }

    // Add to registry
    HandleEntry entry;
    entry.vm_value = vm_value;
    entry.mode = mode;
    global_handle_registry_[h] = entry;
}

bool Runtime::set_handle_ownership(TypedHandle h, OwnershipMode mode)
{
    auto it = global_handle_registry_.find(h);
    if (it == global_handle_registry_.end()) {
        return false;
    }

    it->second.mode = mode;
    return true;
}

void Runtime::unregister_handle(TypedHandle h)
{
    auto it = global_handle_registry_.find(h);
    if (it == global_handle_registry_.end()) {
        return;
    }

    // Invalidate the GC cell so any script HeapPtrs still pointing to it get
    // an invalid handle on next dereference, without needing a pool generation
    // check against the now-destroyed engine object.
    HeapPtr cell = it->second.vm_value;
    if (cell.value != 0) {
        TypedHandle* slot = get_handle(cell);
        if (slot) {
            *slot = TypedHandle{};
        }
    }

    global_handle_registry_.erase(it);
}

std::optional<OwnershipMode> Runtime::handle_ownership(TypedHandle h) const
{
    auto it = global_handle_registry_.find(h);
    if (it == global_handle_registry_.end()) {
        return std::nullopt;
    }
    return it->second.mode;
}

bool Runtime::is_handle_type(TypeID tid) const
{
    for (const auto& entry : handle_type_to_typeid_) {
        if (entry == tid) { return true; }
    }
    return false;
}

size_t Runtime::prune_stale_handle_registry()
{
    size_t removed = 0;
    for (auto it = global_handle_registry_.begin(); it != global_handle_registry_.end();) {
        const TypedHandle h = it->first;
        const HandleEntry& entry = it->second;

        bool stale = false;
        if (entry.vm_value.value == 0) {
            stale = true;
        } else {
            auto* header = heap_.try_get_header(entry.vm_value);
            if (!header || !is_handle_type(header->type_id)) {
                stale = true;
            } else {
                const TypedHandle* cell_handle = get_handle(entry.vm_value);
                if (!cell_handle || *cell_handle != h) {
                    stale = true;
                }
            }
        }

        if (stale) {
            TypedHandle doomed = h;
            ++it;
            global_handle_registry_.erase(doomed);
            ++removed;
            continue;
        }

        ++it;
    }
    return removed;
}

size_t Runtime::clear_non_vm_owned_handle_registry()
{
    size_t removed = 0;
    for (auto it = global_handle_registry_.begin(); it != global_handle_registry_.end();) {
        if (it->second.mode == OwnershipMode::VM_OWNED) {
            ++it;
            continue;
        }

        TypedHandle doomed = it->first;
        ++it;
        global_handle_registry_.erase(doomed);
        ++removed;
    }
    return removed;
}

void Runtime::enumerate_handle_roots(GCRootVisitor& visitor, bool young_only)
{
    // ENGINE_OWNED and BORROWED handles are pinned — the engine controls their
    // lifetime and they must never be GC'd. Root them unconditionally.
    // VM_OWNED handle cells live only as long as the object graph reaches them.
    for (auto& [h, entry] : global_handle_registry_) {
        if (entry.mode != OwnershipMode::VM_OWNED && entry.vm_value.value != 0) {
            visitor.visit_root(&entry.vm_value);
        }
    }

    // Prune stale VM_OWNED registry entries only on major/full collections to
    // avoid repeated O(N) work.
    if (!young_only) {
        prune_stale_handle_registry();
    }
}

bool Runtime::is_non_vm_owned_handle_cell(HeapPtr ptr) const
{
    (void)ptr;
    return false;
}

void Runtime::register_handle_destructor(TypeID handle_type, std::function<void(TypedHandle, HeapPtr)> destructor)
{
    if (handle_type == invalid_type_id) {
        return;
    }

    if (!destructor) {
        handle_destructors_.erase(handle_type);
        return;
    }

    handle_destructors_[handle_type] = std::move(destructor);
}

HeapPtr Runtime::alloc_closure(TypeID func_type, const CompiledFunction* func, BytecodeModule* module, size_t upvalue_count)
{
    HeapPtr ptr = heap_.allocate(sizeof(Closure), alignof(Closure), func_type);
    auto* closure = new (heap_.get_ptr(ptr)) Closure(func, module);
    closure->upvalues.reserve(upvalue_count);
    return ptr;
}

Closure* Runtime::get_closure(HeapPtr ptr) const
{
    if (ptr.value == 0) {
        return nullptr;
    }
    return static_cast<Closure*>(heap_.get_ptr(ptr));
}

Upvalue* Runtime::alloc_upvalue()
{
    HeapPtr ptr = heap_.allocate(sizeof(Upvalue), alignof(Upvalue), invalid_type_id);
    heap_.get_header(ptr)->is_upvalue = 1;
    auto* uv = new (heap_.get_ptr(ptr)) Upvalue();
    uv->heap_ptr = ptr;
    return uv;
}

void Runtime::destruct_object(HeapPtr ptr)
{
    if (ptr.value == 0) { return; }

    auto* header = heap_.get_header(ptr);
    const Type* type = get_type(header->type_id);
    if (!type) { return; }

    if (is_handle_type(header->type_id)) {
        TypedHandle* hptr = get_handle(ptr);
        if (!hptr) {
            return;
        }

        const TypedHandle h = *hptr;
        auto it = global_handle_registry_.find(h);
        if (it != global_handle_registry_.end()) {
            if (it->second.vm_value.value != ptr.value) {
                LOG_F(WARNING,
                    "[runtime] Finalizing stale duplicate handle cell (type={}, gen={}, id={}, pool_type={}, registry_ptr={}, cell_ptr={})",
                    type_name(header->type_id), h.generation, h.id, h.type,
                    it->second.vm_value.value, ptr.value);
                return;
            }

            OwnershipMode mode = it->second.mode;
            // Non-VM-owned handle cells are weak and may be collected when no
            // script roots reference them. This is expected and not a warning.

            auto dt = handle_destructors_.find(header->type_id);
            std::function<void(TypedHandle, HeapPtr)> dtor;
            if (mode == OwnershipMode::VM_OWNED && dt != handle_destructors_.end()) {
                dtor = dt->second;
            }

            global_handle_registry_.erase(it);

            if (dtor) {
                dtor(h, ptr);
            }
        }

        return;
    }

    void* data = heap_.get_ptr(ptr);

    switch (type->type_kind) {
    case TK_array:
        if (type->type_params[1].empty()) {
            static_cast<IArray*>(data)->~IArray();
        }
        break;
    case TK_map:
        static_cast<MapInstance*>(data)->~MapInstance();
        break;
    case TK_function:
        static_cast<Closure*>(data)->~Closure();
        break;
    default:
        break;
    }
}

void* Runtime::get_value_data_ptr(const Value& v) noexcept
{
    if (v.storage == ValueStorage::heap) {
        return heap_.get_ptr(v.data.hptr);
    } else if (v.storage == ValueStorage::stack) {
        uint8_t* stack_data = vm_->current_frame_stack_data();
        if (!stack_data) { return nullptr; }
        return stack_data + v.data.stack_offset;
    }
    return nullptr;
}

} // namespace nw::smalls
