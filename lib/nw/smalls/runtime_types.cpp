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

// -- Type System -------------------------------------------------------------

TypeID Runtime::register_type(StringView name, Type type)
{
    type.name = nw::kernel::strings().intern(name);
    return type_table_.add(type);
}

const Type* Runtime::get_type(TypeID id) const
{
    return type_table_.get(id);
}

const Type* Runtime::get_type(StringView name) const
{
    return type_table_.get(name);
}

const StructDef* Runtime::get_struct_def(TypeID id) const
{
    const Type* type = get_type(id);
    for (size_t guard = 0; type && guard < type_table_.types_.size(); ++guard) {
        if ((type->type_kind != TK_newtype && type->type_kind != TK_alias)
            || type->type_params.empty()
            || !type->type_params[0].is<TypeID>()) {
            break;
        }
        type = get_type(type->type_params[0].as<TypeID>());
    }

    if (!type || type->type_kind != TK_struct || type->type_params.empty()
        || !type->type_params[0].is<StructID>()) {
        return nullptr;
    }

    return type_table_.get(type->type_params[0].as<StructID>());
}

TypeID Runtime::type_id(StringView name, bool define)
{
    auto it = type_table_.name_to_index_.find(name);
    if (it != type_table_.name_to_index_.end()) {
        return TypeID{it->second};
    }

    if (!define) { return invalid_type_id; }

    // Create new opaque type with this name
    Type new_type{
        .name = nw::kernel::strings().intern(name),
        .type_kind = TK_opaque,
    };

    return type_table_.add(new_type);
}

StringView Runtime::type_name(TypeID id) const
{
    auto* type = type_table_.get(id);
    return type ? type->name.view() : "<unknown>";
}

// -- Type Metadata -----------------------------------------------------------

BraceInitType Runtime::get_init_mode(TypeID id) const
{
    auto it = type_metadata_.find(id);
    if (it != type_metadata_.end()) {
        return it->second.init_mode;
    }

    auto* type = type_table_.get(id);
    if (!type) { return BraceInitType::none; }

    switch (type->type_kind) {
    case TK_array:
    case TK_fixed_array:
        return BraceInitType::list;
    case TK_map:
        return BraceInitType::kv;
    case TK_struct:
        return BraceInitType::field;
    default:
        return BraceInitType::none;
    }
}

void Runtime::set_type_metadata(TypeID id, TypeMetadata metadata)
{
    type_metadata_[id] = metadata;
}

const TypeMetadata* Runtime::get_type_metadata(TypeID id) const
{
    auto it = type_metadata_.find(id);
    if (it != type_metadata_.end()) {
        return &it->second;
    }
    return nullptr;
}

void Runtime::register_operator_alias_info(TypeID type_id, StringView op_name, bool is_explicit)
{
    if (type_id == invalid_type_id) {
        return;
    }

    auto& info = operator_alias_info_[type_id];
    if (op_name == "eq") {
        info.has_eq = true;
        if (is_explicit) { info.has_explicit_eq = true; }
    } else if (op_name == "hash") {
        info.has_hash = true;
        if (is_explicit) { info.has_explicit_hash = true; }
    } else if (op_name == "lt") {
        info.has_lt = true;
        if (is_explicit) { info.has_explicit_lt = true; }
    }
}

Runtime::OperatorAliasInfo Runtime::get_operator_alias_info(TypeID type_id) const
{
    auto it = operator_alias_info_.find(type_id);
    if (it != operator_alias_info_.end()) {
        return it->second;
    }
    return {};
}

// -- Default Structural Operators --------------------------------------------

namespace {

TypeID unwrap_type(const Runtime& rt, TypeID type_id)
{
    while (true) {
        const Type* t = rt.get_type(type_id);
        if (!t) return type_id;
        if (t->type_kind == TK_alias || t->type_kind == TK_newtype) {
            type_id = t->type_params[0].as<TypeID>();
        } else {
            return type_id;
        }
    }
}

template <typename Check>
bool struct_fields_support(const Runtime& rt, TypeID struct_type_id, Check&& check)
{
    const Type* type = rt.get_type(struct_type_id);
    if (!type || type->type_kind != TK_struct) { return false; }
    auto struct_id = type->type_params[0].as<StructID>();
    const StructDef* def = rt.type_table_.get(struct_id);
    if (!def) { return false; }
    for (uint32_t i = 0; i < def->field_count; ++i) {
        if (!check(def->fields[i].type_id)) { return false; }
    }
    return true;
}

template <typename Check>
bool sum_payloads_support(const Runtime& rt, const Type* type, Check&& check)
{
    if (!type || type->type_kind != TK_sum) { return false; }
    auto sum_id = type->type_params[0].as<SumID>();
    const SumDef* def = rt.type_table_.get(sum_id);
    if (!def) { return false; }
    for (uint32_t i = 0; i < def->variant_count; ++i) {
        TypeID pt = def->variants[i].payload_type;
        if (pt != invalid_type_id && !check(pt)) {
            return false;
        }
    }
    return true;
}

enum class DefaultOpKind {
    eq,
    lt,
    hash,
};

bool default_op_precheck(const Runtime& rt, TypeID type_id, DefaultOpKind kind)
{
    auto info = rt.get_operator_alias_info(type_id);
    switch (kind) {
    case DefaultOpKind::eq:
        return info.has_eq;
    case DefaultOpKind::lt:
        return info.has_lt;
    case DefaultOpKind::hash:
        // A type with an explicit eq won't receive default hash — hash must
        // match equality semantics, so the user must define both explicitly.
        if (info.has_explicit_eq) {
            return false;
        }
        return rt.has_hash_op(type_id);
    }
    return false;
}

bool type_supports_default_op(const Runtime& rt, TypeID type_id,
    absl::flat_hash_set<TypeID>& visiting, DefaultOpKind kind)
{
    type_id = unwrap_type(rt, type_id);
    const Type* type = rt.get_type(type_id);
    if (!type) { return false; }

    // Primitive defaults are operator-specific.
    if (type->type_kind == TK_primitive) {
        if (kind == DefaultOpKind::hash && type_id == rt.float_type()) {
            return false;
        }
        return true;
    }

    // Respect explicit/previous registrations.
    if (default_op_precheck(rt, type_id, kind)) { return true; }

    if (!visiting.insert(type_id).second) { return false; } // cycle guard

    bool ok = false;
    if (type->type_kind == TK_struct) {
        ok = struct_fields_support(rt, type_id,
            [&](TypeID field_type) {
                return type_supports_default_op(rt, field_type, visiting, kind);
            });
    } else if (type->type_kind == TK_sum) {
        ok = sum_payloads_support(rt, type,
            [&](TypeID payload_type) {
                return type_supports_default_op(rt, payload_type, visiting, kind);
            });
    } else if (type->type_kind == TK_array) {
        TypeID elem = type->type_params[0].as<TypeID>();
        ok = (elem != invalid_type_id)
            && type_supports_default_op(rt, elem, visiting, kind);
    }

    visiting.erase(type_id);
    return ok;
}

bool type_supports_default_eq(const Runtime& rt, TypeID type_id, absl::flat_hash_set<TypeID>& visiting)
{
    return type_supports_default_op(rt, type_id, visiting, DefaultOpKind::eq);
}

bool type_supports_default_lt(const Runtime& rt, TypeID type_id, absl::flat_hash_set<TypeID>& visiting)
{
    return type_supports_default_op(rt, type_id, visiting, DefaultOpKind::lt);
}

bool type_supports_default_hash(const Runtime& rt, TypeID type_id, absl::flat_hash_set<TypeID>& visiting)
{
    return type_supports_default_op(rt, type_id, visiting, DefaultOpKind::hash);
}

Value default_struct_eq(Runtime& rt, const StructDef* def, const Value& lhs, const Value& rhs)
{
    for (uint32_t i = 0; i < def->field_count; ++i) {
        Value lv = rt.read_struct_value_field(lhs, def, i);
        Value rv = rt.read_struct_value_field(rhs, def, i);
        Value eq_result = rt.execute_binary_op(TokenType::EQEQ, lv, rv);
        if (eq_result.type_id != rt.bool_type() || !eq_result.data.bval) {
            return Value::make_bool(false);
        }
    }
    return Value::make_bool(true);
}

Value default_struct_lt(Runtime& rt, const StructDef* def, const Value& lhs, const Value& rhs)
{
    for (uint32_t i = 0; i < def->field_count; ++i) {
        Value lv = rt.read_struct_value_field(lhs, def, i);
        Value rv = rt.read_struct_value_field(rhs, def, i);
        // Check if lv < rv
        Value lt_result = rt.execute_binary_op(TokenType::LT, lv, rv);
        if (lt_result.type_id == rt.bool_type() && lt_result.data.bval) {
            return Value::make_bool(true);
        }
        // Check if lv > rv (i.e. rv < lv) to break ties
        Value gt_result = rt.execute_binary_op(TokenType::LT, rv, lv);
        if (gt_result.type_id == rt.bool_type() && gt_result.data.bval) {
            return Value::make_bool(false);
        }
        // Fields are equal — continue to next
    }
    return Value::make_bool(false); // All fields equal => not less than
}

Value default_struct_hash(Runtime& rt, const StructDef* def, const Value& val)
{
    XXH3_state_t state;
    XXH3_64bits_reset(&state);
    for (uint32_t i = 0; i < def->field_count; ++i) {
        Value fv = rt.read_struct_value_field(val, def, i);
        Value hash_result = rt.execute_hash_op(fv);
        if (hash_result.type_id == rt.int_type()) {
            int32_t h = hash_result.data.ival;
            XXH3_64bits_update(&state, &h, sizeof(h));
        }
    }
    uint64_t result = XXH3_64bits_digest(&state);
    return Value::make_int(static_cast<int32_t>(static_cast<uint32_t>(result)));
}

// -- Default Sum Operators ---------------------------------------------------

Value default_sum_eq(Runtime& rt, const SumDef* def, const Value& lhs, const Value& rhs)
{
    uint32_t ltag = rt.read_sum_value_tag(lhs, def);
    uint32_t rtag = rt.read_sum_value_tag(rhs, def);
    if (ltag != rtag) { return Value::make_bool(false); }
    if (ltag >= def->variant_count) { return Value::make_bool(false); }
    TypeID pt = def->variants[ltag].payload_type;
    if (pt == invalid_type_id) { return Value::make_bool(true); } // unit variant
    Value lv = rt.read_sum_value_payload(lhs, def, ltag);
    Value rv = rt.read_sum_value_payload(rhs, def, ltag);
    return rt.execute_binary_op(TokenType::EQEQ, lv, rv);
}

Value default_sum_lt(Runtime& rt, const SumDef* def, const Value& lhs, const Value& rhs)
{
    uint32_t ltag = rt.read_sum_value_tag(lhs, def);
    uint32_t rtag = rt.read_sum_value_tag(rhs, def);
    if (ltag != rtag) { return Value::make_bool(ltag < rtag); }
    if (ltag >= def->variant_count) { return Value::make_bool(false); }
    TypeID pt = def->variants[ltag].payload_type;
    if (pt == invalid_type_id) { return Value::make_bool(false); } // same unit variant
    Value lv = rt.read_sum_value_payload(lhs, def, ltag);
    Value rv = rt.read_sum_value_payload(rhs, def, ltag);
    return rt.execute_binary_op(TokenType::LT, lv, rv);
}

Value default_sum_hash(Runtime& rt, const SumDef* def, const Value& val)
{
    XXH3_state_t state;
    XXH3_64bits_reset(&state);
    uint32_t tag = rt.read_sum_value_tag(val, def);
    XXH3_64bits_update(&state, &tag, sizeof(tag));
    if (tag < def->variant_count) {
        TypeID pt = def->variants[tag].payload_type;
        if (pt != invalid_type_id) {
            Value pv = rt.read_sum_value_payload(val, def, tag);
            Value h = rt.execute_hash_op(pv);
            if (h.type_id == rt.int_type()) {
                int32_t hv = h.data.ival;
                XXH3_64bits_update(&state, &hv, sizeof(hv));
            }
        }
    }
    uint64_t result = XXH3_64bits_digest(&state);
    return Value::make_int(static_cast<int32_t>(static_cast<uint32_t>(result)));
}

// -- Default Array Operators -------------------------------------------------

Value default_array_eq(Runtime& rt, const Value& lhs, const Value& rhs)
{
    size_t llen = rt.array_size(lhs.data.hptr);
    size_t rlen = rt.array_size(rhs.data.hptr);
    if (llen != rlen) { return Value::make_bool(false); }
    for (uint32_t i = 0; i < static_cast<uint32_t>(llen); ++i) {
        Value lv, rv;
        if (!rt.array_get(lhs.data.hptr, i, lv) || !rt.array_get(rhs.data.hptr, i, rv)) {
            return Value::make_bool(false);
        }
        Value eq = rt.execute_binary_op(TokenType::EQEQ, lv, rv);
        if (eq.type_id != rt.bool_type() || !eq.data.bval) {
            return Value::make_bool(false);
        }
    }
    return Value::make_bool(true);
}

Value default_array_lt(Runtime& rt, const Value& lhs, const Value& rhs)
{
    size_t llen = rt.array_size(lhs.data.hptr);
    size_t rlen = rt.array_size(rhs.data.hptr);
    uint32_t minlen = static_cast<uint32_t>(llen < rlen ? llen : rlen);
    for (uint32_t i = 0; i < minlen; ++i) {
        Value lv, rv;
        if (!rt.array_get(lhs.data.hptr, i, lv) || !rt.array_get(rhs.data.hptr, i, rv)) {
            break;
        }
        Value lt = rt.execute_binary_op(TokenType::LT, lv, rv);
        if (lt.type_id == rt.bool_type() && lt.data.bval) { return Value::make_bool(true); }
        Value gt = rt.execute_binary_op(TokenType::LT, rv, lv);
        if (gt.type_id == rt.bool_type() && gt.data.bval) { return Value::make_bool(false); }
    }
    return Value::make_bool(llen < rlen); // shorter array is less if prefix matches
}

Value default_array_hash(Runtime& rt, const Value& val)
{
    XXH3_state_t state;
    XXH3_64bits_reset(&state);
    size_t len = rt.array_size(val.data.hptr);
    uint32_t len32 = static_cast<uint32_t>(len);
    XXH3_64bits_update(&state, &len32, sizeof(len32));
    for (uint32_t i = 0; i < len32; ++i) {
        Value elem;
        if (!rt.array_get(val.data.hptr, i, elem)) { break; }
        Value h = rt.execute_hash_op(elem);
        if (h.type_id == rt.int_type()) {
            int32_t hv = h.data.ival;
            XXH3_64bits_update(&state, &hv, sizeof(hv));
        }
    }
    uint64_t result = XXH3_64bits_digest(&state);
    return Value::make_int(static_cast<int32_t>(static_cast<uint32_t>(result)));
}

} // anonymous namespace

void Runtime::register_default_struct_operators()
{
    // Fixpoint: keep iterating until no new defaults are registered.
    // This ensures that if struct A has a field of struct B, B's defaults
    // are registered before A's eligibility is checked.
    bool changed = true;
    while (changed) {
        changed = false;
        const size_t type_count = type_table_.types_.size();
        for (size_t i = 0; i < type_count; ++i) {
            TypeID type_id{static_cast<int32_t>(i + 1)};
            const Type* type = type_table_.get(type_id);
            if (!type) continue;

            auto kind = type->type_kind;
            if (kind != TK_struct && kind != TK_sum && kind != TK_array) continue;

            auto info = get_operator_alias_info(type_id);

            // Default eq
            if (!info.has_eq) {
                absl::flat_hash_set<TypeID> visiting;
                if (type_supports_default_eq(*this, type_id, visiting)) {
                    if (kind == TK_struct) {
                        const StructDef* def = type_table_.get(type->type_params[0].as<StructID>());
                        register_binary_op(TokenType::EQEQ, type_id, type_id, bool_id_,
                            [def](const Value& a, const Value& b) -> Value {
                                return default_struct_eq(nw::kernel::runtime(), def, a, b);
                            });
                    } else if (kind == TK_sum) {
                        const SumDef* def = type_table_.get(type->type_params[0].as<SumID>());
                        register_binary_op(TokenType::EQEQ, type_id, type_id, bool_id_,
                            [def](const Value& a, const Value& b) -> Value {
                                return default_sum_eq(nw::kernel::runtime(), def, a, b);
                            });
                    } else { // TK_array
                        register_binary_op(TokenType::EQEQ, type_id, type_id, bool_id_,
                            [](const Value& a, const Value& b) -> Value {
                                return default_array_eq(nw::kernel::runtime(), a, b);
                            });
                    }
                    register_operator_alias_info(type_id, "eq", false);
                    changed = true;
                }
            }

            info = get_operator_alias_info(type_id);

            // Default lt
            if (!info.has_lt) {
                absl::flat_hash_set<TypeID> visiting;
                if (type_supports_default_lt(*this, type_id, visiting)) {
                    if (kind == TK_struct) {
                        const StructDef* def = type_table_.get(type->type_params[0].as<StructID>());
                        register_binary_op(TokenType::LT, type_id, type_id, bool_id_,
                            [def](const Value& a, const Value& b) -> Value {
                                return default_struct_lt(nw::kernel::runtime(), def, a, b);
                            });
                    } else if (kind == TK_sum) {
                        const SumDef* def = type_table_.get(type->type_params[0].as<SumID>());
                        register_binary_op(TokenType::LT, type_id, type_id, bool_id_,
                            [def](const Value& a, const Value& b) -> Value {
                                return default_sum_lt(nw::kernel::runtime(), def, a, b);
                            });
                    } else { // TK_array
                        register_binary_op(TokenType::LT, type_id, type_id, bool_id_,
                            [](const Value& a, const Value& b) -> Value {
                                return default_array_lt(nw::kernel::runtime(), a, b);
                            });
                    }
                    register_operator_alias_info(type_id, "lt", false);
                    changed = true;
                }
            }

            info = get_operator_alias_info(type_id);

            // Default hash — only when there is no explicit eq.
            if (!info.has_hash && !info.has_explicit_eq) {
                absl::flat_hash_set<TypeID> visiting;
                if (type_supports_default_hash(*this, type_id, visiting)) {
                    if (kind == TK_struct) {
                        const StructDef* def = type_table_.get(type->type_params[0].as<StructID>());
                        register_native_hash_op(type_id,
                            [def](const Value& val) -> Value {
                                return default_struct_hash(nw::kernel::runtime(), def, val);
                            });
                    } else if (kind == TK_sum) {
                        const SumDef* def = type_table_.get(type->type_params[0].as<SumID>());
                        register_native_hash_op(type_id,
                            [def](const Value& val) -> Value {
                                return default_sum_hash(nw::kernel::runtime(), def, val);
                            });
                    } else { // TK_array
                        register_native_hash_op(type_id,
                            [](const Value& val) -> Value {
                                return default_array_hash(nw::kernel::runtime(), val);
                            });
                    }
                    register_operator_alias_info(type_id, "hash", false);
                    changed = true;
                }
            }
        }
    }
}

// -- Type Checking -----------------------------------------------------------

TypeID Runtime::type_check_binary_op(Token op, TypeID lhs, TypeID rhs) const
{
    TypeID is_good{}; // Invalid by default
    bool is_eq = false;

    switch (op.type) {
    default:
        return invalid_type_id;

    case TokenType::EQ:
        if (is_type_convertible(lhs, rhs)) {
            return lhs;
        }
        [[fallthrough]];
    case TokenType::MODEQ:
    case TokenType::MOD:
        if (lhs == int_id_ && rhs == int_id_) {
            return int_id_;
        }
        [[fallthrough]];
    case TokenType::PLUS:
    case TokenType::PLUSEQ:
        is_eq = op.type == TokenType::PLUSEQ;
        if ((lhs == int_id_ || lhs == float_id_) && (rhs == int_id_ || rhs == float_id_)) {
            if (lhs == float_id_ || rhs == float_id_) {
                is_good = float_id_;
            } else {
                is_good = int_id_;
            }
        } else if (lhs == vec3_id_ && rhs == vec3_id_) {
            is_good = vec3_id_;
        } else if (lhs == string_id_ && rhs == string_id_) {
            is_good = string_id_;
        }
        break;
    case TokenType::MINUS:
    case TokenType::MINUSEQ:
        is_eq = op.type == TokenType::MINUSEQ;
        if ((lhs == int_id_ || lhs == float_id_) && (rhs == int_id_ || rhs == float_id_)) {
            if (lhs == float_id_ || rhs == float_id_) {
                is_good = float_id_;
            } else {
                is_good = int_id_;
            }
        } else if (lhs == vec3_id_ && rhs == vec3_id_) {
            is_good = vec3_id_;
        }
        break;
    case TokenType::TIMES:
    case TokenType::TIMESEQ:
        is_eq = op.type == TokenType::TIMESEQ;
        if ((lhs == int_id_ || lhs == float_id_) && (rhs == int_id_ || rhs == float_id_)) {
            if (lhs == float_id_ || rhs == float_id_) {
                is_good = float_id_;
            } else {
                is_good = int_id_;
            }
        } else if ((lhs == vec3_id_ || lhs == float_id_) && (rhs == vec3_id_ || rhs == float_id_)) {
            if (lhs == vec3_id_ || rhs == vec3_id_) {
                is_good = vec3_id_;
            } else {
                is_good = float_id_;
            }
        }
        break;
    case TokenType::DIV:
    case TokenType::DIVEQ:
        is_eq = op.type == TokenType::DIVEQ;
        if ((lhs == int_id_ || lhs == float_id_) && (rhs == int_id_ || rhs == float_id_)) {
            if (lhs == float_id_ || rhs == float_id_) {
                is_good = float_id_;
            } else {
                is_good = int_id_;
            }
        } else if (lhs == vec3_id_ && rhs == float_id_) {
            is_good = vec3_id_;
        }
        break;
    case TokenType::ANDAND:
    case TokenType::OROR:
        if (lhs == bool_id_ && rhs == bool_id_) {
            return bool_id_;
        }
        if (lhs == int_id_ && rhs == int_id_) {
            return int_id_;
        }
        if ((lhs == bool_id_ && rhs == int_id_) || (lhs == int_id_ && rhs == bool_id_)) {
            return bool_id_;
        }
        break;

    case TokenType::EQEQ:
    case TokenType::NOTEQ:
    case TokenType::LT:
    case TokenType::LTEQ:
    case TokenType::GT:
    case TokenType::GTEQ:
        if ((op.type == TokenType::EQEQ || op.type == TokenType::NOTEQ)
            && is_object_like_type(lhs) && is_object_like_type(rhs)) {
            return bool_id_;
        }
        if ((op.type == TokenType::EQEQ || op.type == TokenType::NOTEQ)
            && lhs == rhs && is_handle_type(lhs)) {
            return bool_id_;
        }
        if ((lhs == int_id_ || lhs == float_id_ || lhs == bool_id_)
            && (rhs == int_id_ || rhs == float_id_ || rhs == bool_id_)) {
            return bool_id_;
        }
        if (lhs == string_id_ && rhs == string_id_) {
            return bool_id_;
        }
        break;
    }

    if (is_eq) {
        if (is_type_convertible(lhs, rhs) && is_good != invalid_type_id) {
            return lhs;
        } else {
            return invalid_type_id;
        }
    }

    if (is_good != invalid_type_id) {
        return is_good;
    }

    // Consult script operator registry for user-defined types
    switch (op.type) {
    case TokenType::PLUS:
    case TokenType::MINUS:
    case TokenType::TIMES:
    case TokenType::DIV:
    case TokenType::MOD: {
        auto it = binary_ops_.find(std::make_tuple(op.type, lhs, rhs));
        if (it != binary_ops_.end()) {
            return it->second.result_type;
        }
        break;
    }
    case TokenType::EQEQ:
    case TokenType::NOTEQ: {
        // NOTEQ is synthesized from EQEQ
        auto it = binary_ops_.find(std::make_tuple(TokenType::EQEQ, lhs, rhs));
        if (it != binary_ops_.end()) {
            return bool_id_;
        }
        break;
    }
    case TokenType::LT: {
        auto it = binary_ops_.find(std::make_tuple(TokenType::LT, lhs, rhs));
        if (it != binary_ops_.end()) {
            return bool_id_;
        }
        break;
    }
    case TokenType::GT: {
        // GT is synthesized from LT with swapped args
        auto it = binary_ops_.find(std::make_tuple(TokenType::LT, rhs, lhs));
        if (it != binary_ops_.end()) {
            return bool_id_;
        }
        break;
    }
    case TokenType::LTEQ: {
        // LTEQ is synthesized as (a < b) || (a == b)
        auto lt_it = binary_ops_.find(std::make_tuple(TokenType::LT, lhs, rhs));
        auto eq_it = binary_ops_.find(std::make_tuple(TokenType::EQEQ, lhs, rhs));
        if (lt_it != binary_ops_.end() && eq_it != binary_ops_.end()) {
            return bool_id_;
        }
        break;
    }
    case TokenType::GTEQ: {
        // GTEQ is synthesized as (b < a) || (a == b)
        auto lt_it = binary_ops_.find(std::make_tuple(TokenType::LT, rhs, lhs));
        auto eq_it = binary_ops_.find(std::make_tuple(TokenType::EQEQ, lhs, rhs));
        if (lt_it != binary_ops_.end() && eq_it != binary_ops_.end()) {
            return bool_id_;
        }
        break;
    }
    default:
        break;
    }

    return invalid_type_id;
}

bool Runtime::is_type_convertible(TypeID lhs, TypeID rhs) const
{
    if (lhs == object_id_ && is_object_subtype(rhs)) {
        return true;
    }

    return lhs == rhs
        || (lhs == float_id_ && rhs == int_id_)
        || lhs == any_id_;
}

TypeID Runtime::register_object_subtype(StringView name, nw::ObjectType tag)
{
    TypeID type = type_table_.add({
        .name = nw::kernel::strings().intern(name),
        .type_kind = TK_opaque,
        .size = sizeof(ObjectHandle),
        .alignment = alignof(ObjectHandle),
    });

    object_subtype_tags_[type] = tag;
    object_tag_types_[tag] = type;
    return type;
}

bool Runtime::is_object_subtype(TypeID type) const
{
    return object_subtype_tags_.contains(type);
}

bool Runtime::is_object_like_type(TypeID type) const
{
    return type == object_id_ || is_object_subtype(type);
}

std::optional<nw::ObjectType> Runtime::object_subtype_tag(TypeID type) const
{
    auto it = object_subtype_tags_.find(type);
    if (it == object_subtype_tags_.end()) {
        return std::nullopt;
    }
    return it->second;
}

TypeID Runtime::object_subtype_for_tag(nw::ObjectType tag) const
{
    auto it = object_tag_types_.find(tag);
    if (it == object_tag_types_.end()) {
        return invalid_type_id;
    }
    return it->second;
}

bool Runtime::is_native_value_type(TypeID type) const
{
    const Type* info = get_type(type);
    return info && native_value_type_layouts_.contains(info->name.view());
}

// -- Operator Registry -------------------------------------------------------

void Runtime::register_binary_op(TokenType op, TypeID lhs, TypeID rhs, TypeID result, BinaryOpExecutor executor)
{
    binary_ops_[std::make_tuple(op, lhs, rhs)] = BinaryOpOverload{lhs, rhs, result, std::move(executor)};
}

void Runtime::register_unary_op(TokenType op, TypeID operand, TypeID result, UnaryOpExecutor executor)
{
    unary_ops_[std::make_pair(op, operand)] = UnaryOpOverload{operand, result, std::move(executor)};
}

void Runtime::register_script_binary_op(TokenType op, TypeID lhs, TypeID rhs, TypeID result,
    StringView module_path, StringView function_name)
{
    auto key = std::make_tuple(op, lhs, rhs);

    // Check if operator already registered
    if (binary_ops_.contains(key)) {
        LOG_F(ERROR, "Binary operator already registered for types ({}, {})",
            type_name(lhs), type_name(rhs));
        return;
    }

    // Register with script function reference (no executor yet - requires VM)
    binary_ops_[key] = BinaryOpOverload{
        lhs, rhs, result,
        {}, // No native executor
        ScriptFunctionRef{String(module_path), String(function_name)}};
}

void Runtime::register_script_unary_op(TokenType op, TypeID operand, TypeID result,
    StringView module_path, StringView function_name)
{
    auto key = std::make_pair(op, operand);

    // Check if operator already registered
    if (unary_ops_.contains(key)) {
        LOG_F(ERROR, "Unary operator already registered for type {}", type_name(operand));
        return;
    }

    // Register with script function reference (no executor yet - requires VM)
    unary_ops_[key] = UnaryOpOverload{
        operand, result,
        {}, // No native executor
        ScriptFunctionRef{String(module_path), String(function_name)}};
}

void Runtime::register_str_op(TypeID operand, StringView module_path, StringView function_name)
{
    if (str_ops_.contains(operand)) {
        LOG_F(ERROR, "str operator already registered for type {}", type_name(operand));
        return;
    }
    str_ops_[operand] = ScriptFunctionRef{String(module_path), String(function_name)};
}

void Runtime::register_hash_op(TypeID operand, StringView module_path, StringView function_name)
{
    if (hash_ops_.contains(operand)) {
        LOG_F(ERROR, "hash operator already registered for type {}", type_name(operand));
        return;
    }
    hash_ops_[operand] = ScriptFunctionRef{String(module_path), String(function_name)};
}

void Runtime::register_native_hash_op(TypeID operand, std::function<Value(const Value&)> executor)
{
    if (native_hash_ops_.contains(operand) || hash_ops_.contains(operand)) {
        LOG_F(ERROR, "native hash operator already registered for type {}", type_name(operand));
        return;
    }
    native_hash_ops_[operand] = executor;

    // Register as ExternalFunction so the compiler can emit CALLEXT for hash(x).
    // The synthetic qualified name is "__builtin.hash_typeid_N".
    String func_name = fmt::format("hash_typeid_{}", operand.value);
    String qualified_name = "__builtin." + func_name;

    auto captured = executor;
    ExternalFunction ext;
    ext.qualified_name = nw::kernel::strings().intern(qualified_name);
    ext.metadata.return_type = int_type();
    ext.metadata.params.push_back(ParamMetadata{String("value"), operand});
    ext.script_module = nullptr;
    ext.native_wrapper = [captured](Runtime*, const Value* args, uint8_t) -> Value {
        return captured(args[0]);
    };
    register_external_function(std::move(ext));

    // Expose via find_hash_op() so the compiler's existing hash(x) path works.
    hash_ops_[operand] = ScriptFunctionRef{"__builtin", std::move(func_name)};
}

const ScriptFunctionRef* Runtime::find_script_binary_op(TokenType op, TypeID lhs, TypeID rhs) const
{
    auto it = binary_ops_.find(std::make_tuple(op, lhs, rhs));
    if (it != binary_ops_.end() && it->second.script_func) {
        return &*it->second.script_func;
    }
    return nullptr;
}

const ScriptFunctionRef* Runtime::find_script_unary_op(TokenType op, TypeID operand) const
{
    auto it = unary_ops_.find(std::make_pair(op, operand));
    if (it != unary_ops_.end() && it->second.script_func) {
        return &*it->second.script_func;
    }
    return nullptr;
}

const ScriptFunctionRef* Runtime::find_str_op(TypeID type) const
{
    auto it = str_ops_.find(type);
    return it != str_ops_.end() ? &it->second : nullptr;
}

const ScriptFunctionRef* Runtime::find_hash_op(TypeID type) const
{
    auto it = hash_ops_.find(type);
    return it != hash_ops_.end() ? &it->second : nullptr;
}

bool Runtime::has_hash_op(TypeID type) const
{
    return hash_ops_.contains(type) || native_hash_ops_.contains(type);
}

bool Runtime::supports_equality_type(TypeID type) const
{
    if (type == invalid_type_id || type == any_type()) { return true; }
    if (is_object_like_type(type) || is_handle_type(type)) { return true; }

    const Type* t = get_type(type);
    if (!t) { return false; }
    if (t->type_kind == TK_primitive) { return true; }

    return binary_ops_.contains(std::make_tuple(TokenType::EQEQ, type, type));
}

bool Runtime::supports_hash_type(TypeID type) const
{
    if (type == invalid_type_id || type == any_type()) { return true; }
    if (is_object_like_type(type) || is_handle_type(type)) { return true; }

    const Type* t = get_type(type);
    if (!t) { return false; }
    if (t->type_kind == TK_primitive) { return true; }

    return has_hash_op(type);
}

bool Runtime::supports_map_key_type(TypeID type) const
{
    if (type == invalid_type_id || type == any_type() || type == any_array_type() || type == any_map_type()) {
        return true;
    }

    const Type* t = get_type(type);
    if (!t) {
        return true;
    }

    if (t->type_kind == TK_type_param) { return true; }

    while (t && (t->type_kind == TK_newtype || t->type_kind == TK_alias)) {
        if (!t->type_params[0].is<TypeID>()) {
            return false;
        }
        type = t->type_params[0].as<TypeID>();
        t = get_type(type);
    }

    if (!t) {
        return false;
    }

    // Policy: map keys are intentionally narrow.
    return type == int_type() || type == string_type()
        || (is_native_value_type(type) && supports_hash_type(type) && supports_equality_type(type));
}

Value Runtime::execute_binary_op(TokenType op, const Value& lhs, const Value& rhs)
{
    // Synthesize non-foundational comparison operators from LT and EQEQ
    switch (op) {
    case TokenType::GT:
        // a > b → b < a
        return execute_binary_op(TokenType::LT, rhs, lhs);

    case TokenType::GTEQ:
        // a >= b → (b < a) || (a == b)
        {
            auto lt_result = execute_binary_op(TokenType::LT, rhs, lhs);
            auto eq_result = execute_binary_op(TokenType::EQEQ, lhs, rhs);
            if (lt_result.type_id == bool_id_ && eq_result.type_id == bool_id_) {
                return Value::make_bool(lt_result.data.bval || eq_result.data.bval);
            }
            return Value{invalid_type_id};
        }

    case TokenType::NOTEQ:
        // a != b → !(a == b)
        {
            auto result = execute_binary_op(TokenType::EQEQ, lhs, rhs);
            if (result.type_id == bool_id_) {
                return Value::make_bool(!result.data.bval);
            }
            return Value{invalid_type_id};
        }

    case TokenType::LTEQ:
        // a <= b → (a < b) || (a == b)
        {
            auto lt_result = execute_binary_op(TokenType::LT, lhs, rhs);
            auto eq_result = execute_binary_op(TokenType::EQEQ, lhs, rhs);
            if (lt_result.type_id == bool_id_ && eq_result.type_id == bool_id_) {
                return Value::make_bool(lt_result.data.bval || eq_result.data.bval);
            }
            return Value{invalid_type_id};
        }

    default:
        break;
    }

    // Coerce int<->bool for comparisons
    Value coerced_lhs = lhs;
    Value coerced_rhs = rhs;
    if (lhs.type_id == int_id_ && rhs.type_id == bool_id_) {
        coerced_lhs = Value::make_bool(lhs.data.ival != 0);
    } else if (lhs.type_id == bool_id_ && rhs.type_id == int_id_) {
        coerced_rhs = Value::make_bool(rhs.data.ival != 0);
    }

    // Unwrap newtypes and aliases to their underlying base type for operator resolution.
    // Explicit newtype operators are compiled to CALLEXT/CALLNATIVE (not EQ/LT opcodes),
    // so any newtype values reaching here have no custom op and should use the base type's.
    {
        const Type* lt = get_type(coerced_lhs.type_id);
        if (lt && (lt->type_kind == TK_newtype || lt->type_kind == TK_alias)) {
            coerced_lhs.type_id = unwrap_type(*this, coerced_lhs.type_id);
        }
        const Type* rt = get_type(coerced_rhs.type_id);
        if (rt && (rt->type_kind == TK_newtype || rt->type_kind == TK_alias)) {
            coerced_rhs.type_id = unwrap_type(*this, coerced_rhs.type_id);
        }
    }

    auto it = binary_ops_.find(std::make_tuple(op, coerced_lhs.type_id, coerced_rhs.type_id));
    if (it != binary_ops_.end()) {
        const auto& overload = it->second;

        // Try native executor first
        if (overload.execute) {
            return overload.execute(coerced_lhs, coerced_rhs);
        }

        if (overload.script_func) {
            Script* mod = load_module(overload.script_func->module_path);
            if (mod) {
                BytecodeModule* bmod = get_or_compile_module(mod);
                if (bmod) {
                    return vm_->execute(bmod, overload.script_func->function_name,
                        {coerced_lhs, coerced_rhs}, default_gas_limit);
                }
            }
            return Value{invalid_type_id};
        }
    }

    if (op == TokenType::EQEQ) {
        if (is_object_like_type(coerced_lhs.type_id) && is_object_like_type(coerced_rhs.type_id)) {
            return Value::make_bool(coerced_lhs.data.oval == coerced_rhs.data.oval);
        }

        if (coerced_lhs.type_id != coerced_rhs.type_id) {
            return Value{invalid_type_id};
        }

        if (is_handle_type(coerced_lhs.type_id)) {
            if (coerced_lhs.storage != ValueStorage::heap || coerced_rhs.storage != ValueStorage::heap) {
                return Value::make_bool(false);
            }
            if (coerced_lhs.data.hptr.value == 0 || coerced_rhs.data.hptr.value == 0) {
                return Value::make_bool(coerced_lhs.data.hptr.value == coerced_rhs.data.hptr.value);
            }
            auto* lhs_handle = get_handle(coerced_lhs.data.hptr);
            auto* rhs_handle = get_handle(coerced_rhs.data.hptr);
            return Value::make_bool(lhs_handle && rhs_handle && *lhs_handle == *rhs_handle);
        }
    }

    return Value{invalid_type_id};
}

Value Runtime::execute_unary_op(TokenType op, const Value& val)
{
    if (op == TokenType::NOT) {
        const Type* type = get_type(val.type_id);
        if (type && type->type_kind == TK_function) {
            bool has_closure = val.storage == ValueStorage::heap && val.data.hptr.value != 0;
            return Value::make_bool(!has_closure);
        }
    }

    auto it = unary_ops_.find(std::make_pair(op, val.type_id));
    if (it != unary_ops_.end()) {
        const auto& overload = it->second;
        if (overload.execute) { return overload.execute(val); }

        if (overload.script_func) {
            Script* mod = load_module(overload.script_func->module_path);
            if (mod) {
                BytecodeModule* bmod = get_or_compile_module(mod);
                if (bmod) {
                    return vm_->execute(bmod, overload.script_func->function_name, {val}, default_gas_limit);
                }
            }
            return {};
        }
    }
    return {};
}

Value Runtime::execute_str_op(const Value& val)
{
    auto it = str_ops_.find(val.type_id);
    if (it != str_ops_.end()) {
        Script* mod = load_module(it->second.module_path);
        if (mod) {
            BytecodeModule* bmod = get_or_compile_module(mod);
            if (bmod) {
                return vm_->execute(bmod, it->second.function_name, {val}, default_gas_limit);
            }
        }
    }
    return {};
}

Value Runtime::execute_hash_op(const Value& val)
{
    if (is_object_like_type(val.type_id)) {
        return Value::make_int(static_cast<int32_t>(
            static_cast<uint32_t>(absl::HashOf(val.data.oval.to_ull()))));
    }
    if (is_handle_type(val.type_id) && val.storage == ValueStorage::heap && val.data.hptr.value != 0) {
        if (auto* handle = get_handle(val.data.hptr)) {
            return Value::make_int(static_cast<int32_t>(
                static_cast<uint32_t>(absl::HashOf(handle->to_ull()))));
        }
    }

    // Handle primitive types inline (they don't need registered hash ops)
    const Type* type = get_type(val.type_id);
    if (type && type->type_kind == TK_primitive) {
        switch (type->primitive_kind) {
        case PK_int:
        case PK_bool:
            return Value::make_int(static_cast<int32_t>(
                static_cast<uint32_t>(absl::HashOf(val.data.ival))));
        case PK_float:
            return Value::make_int(static_cast<int32_t>(
                static_cast<uint32_t>(absl::HashOf(val.data.fval))));
        case PK_string:
            if (val.data.hptr.value != 0) {
                return Value::make_int(static_cast<int32_t>(
                    static_cast<uint32_t>(absl::HashOf(get_string_view(val.data.hptr)))));
            }
            return Value::make_int(0);
        default:
            break;
        }
    }
    // Try native executor (default structural hash is registered here)
    auto native_it = native_hash_ops_.find(val.type_id);
    if (native_it != native_hash_ops_.end()) {
        return native_it->second(val);
    }
    // Fall back to script-defined hash
    auto it = hash_ops_.find(val.type_id);
    if (it != hash_ops_.end()) {
        Script* mod = load_module(it->second.module_path);
        if (mod) {
            BytecodeModule* bmod = get_or_compile_module(mod);
            if (bmod) {
                return vm_->execute(bmod, it->second.function_name, {val}, default_gas_limit);
            }
        }
    }
    return {};
}

void Runtime::register_primitive_operators()
{
// Helper macros for common patterns
#define REG_BIN_OP_II(op, expr)                                  \
    register_binary_op(TokenType::op, int_id_, int_id_, int_id_, \
        [](const Value& l, const Value& r) { return Value::make_int(expr); })

#define REG_BIN_OP_FF(op, expr)                                        \
    register_binary_op(TokenType::op, float_id_, float_id_, float_id_, \
        [](const Value& l, const Value& r) { return Value::make_float(expr); })

#define REG_BIN_OP_IF(op, expr)                                      \
    register_binary_op(TokenType::op, int_id_, float_id_, float_id_, \
        [](const Value& l, const Value& r) { return Value::make_float(expr); })

#define REG_BIN_OP_FI(op, expr)                                      \
    register_binary_op(TokenType::op, float_id_, int_id_, float_id_, \
        [](const Value& l, const Value& r) { return Value::make_float(expr); })

#define REG_BIN_OP_BB(op, expr)                                     \
    register_binary_op(TokenType::op, bool_id_, bool_id_, bool_id_, \
        [](const Value& l, const Value& r) { return Value::make_bool(expr); })

#define REG_CMP_OP_II(op, expr)                                   \
    register_binary_op(TokenType::op, int_id_, int_id_, bool_id_, \
        [](const Value& l, const Value& r) { return Value::make_bool(expr); })

#define REG_CMP_OP_FF(op, expr)                                       \
    register_binary_op(TokenType::op, float_id_, float_id_, bool_id_, \
        [](const Value& l, const Value& r) { return Value::make_bool(expr); })

#define REG_CMP_OP_IF(op, expr)                                     \
    register_binary_op(TokenType::op, int_id_, float_id_, bool_id_, \
        [](const Value& l, const Value& r) { return Value::make_bool(expr); })

#define REG_CMP_OP_FI(op, expr)                                     \
    register_binary_op(TokenType::op, float_id_, int_id_, bool_id_, \
        [](const Value& l, const Value& r) { return Value::make_bool(expr); })

    // Arithmetic: +, -, *, /, %
    REG_BIN_OP_II(PLUS, l.data.ival + r.data.ival);
    REG_BIN_OP_FF(PLUS, l.data.fval + r.data.fval);
    REG_BIN_OP_IF(PLUS, static_cast<float>(l.data.ival) + r.data.fval);
    REG_BIN_OP_FI(PLUS, l.data.fval + static_cast<float>(r.data.ival));

    REG_BIN_OP_II(MINUS, l.data.ival - r.data.ival);
    REG_BIN_OP_FF(MINUS, l.data.fval - r.data.fval);
    REG_BIN_OP_IF(MINUS, static_cast<float>(l.data.ival) - r.data.fval);
    REG_BIN_OP_FI(MINUS, l.data.fval - static_cast<float>(r.data.ival));

    REG_BIN_OP_II(TIMES, l.data.ival * r.data.ival);
    REG_BIN_OP_FF(TIMES, l.data.fval * r.data.fval);
    REG_BIN_OP_IF(TIMES, static_cast<float>(l.data.ival) * r.data.fval);
    REG_BIN_OP_FI(TIMES, l.data.fval * static_cast<float>(r.data.ival));

    // Division with zero checks
    register_binary_op(TokenType::DIV, int_id_, int_id_, int_id_,
        [](const Value& l, const Value& r) {
            if (r.data.ival == 0) return Value{}; // Return invalid value on division by zero
            return Value::make_int(l.data.ival / r.data.ival);
        });
    register_binary_op(TokenType::DIV, float_id_, float_id_, float_id_,
        [](const Value& l, const Value& r) {
            if (r.data.fval == 0.0f) return Value{}; // Return invalid value on division by zero
            return Value::make_float(l.data.fval / r.data.fval);
        });
    register_binary_op(TokenType::DIV, int_id_, float_id_, float_id_,
        [](const Value& l, const Value& r) {
            if (r.data.fval == 0.0f) return Value{}; // Return invalid value on division by zero
            return Value::make_float(static_cast<float>(l.data.ival) / r.data.fval);
        });
    register_binary_op(TokenType::DIV, float_id_, int_id_, float_id_,
        [](const Value& l, const Value& r) {
            if (r.data.ival == 0) return Value{}; // Return invalid value on division by zero
            return Value::make_float(l.data.fval / static_cast<float>(r.data.ival));
        });

    // Modulo with zero check (integers only)
    register_binary_op(TokenType::MOD, int_id_, int_id_, int_id_,
        [](const Value& l, const Value& r) {
            if (r.data.ival == 0) return Value{}; // Return invalid value on modulo by zero
            return Value::make_int(l.data.ival % r.data.ival);
        });

    // Comparison: < and == (foundational - other comparisons derived from these)
    REG_CMP_OP_II(LT, l.data.ival < r.data.ival);
    REG_CMP_OP_FF(LT, l.data.fval < r.data.fval);
    REG_CMP_OP_IF(LT, static_cast<float>(l.data.ival) < r.data.fval);
    REG_CMP_OP_FI(LT, l.data.fval < static_cast<float>(r.data.ival));

    REG_CMP_OP_II(EQEQ, l.data.ival == r.data.ival);
    REG_CMP_OP_FF(EQEQ, l.data.fval == r.data.fval);
    REG_CMP_OP_IF(EQEQ, static_cast<float>(l.data.ival) == r.data.fval);
    REG_CMP_OP_FI(EQEQ, l.data.fval == static_cast<float>(r.data.ival));

    register_binary_op(TokenType::EQEQ, bool_id_, bool_id_, bool_id_,
        [](const Value& l, const Value& r) { return Value::make_bool(l.data.bval == r.data.bval); });
    register_binary_op(TokenType::LT, bool_id_, bool_id_, bool_id_,
        [](const Value& l, const Value& r) { return Value::make_bool(l.data.bval < r.data.bval); });

    register_binary_op(TokenType::EQEQ, string_id_, string_id_, bool_id_,
        [](const Value& l, const Value& r) {
            auto& rt = nw::kernel::runtime();
            if (l.data.hptr.value == 0 || r.data.hptr.value == 0) {
                return Value{invalid_type_id};
            }
            return Value::make_bool(rt.get_string_view(l.data.hptr) == rt.get_string_view(r.data.hptr));
        });
    register_binary_op(TokenType::LT, string_id_, string_id_, bool_id_,
        [](const Value& l, const Value& r) {
            auto& rt = nw::kernel::runtime();
            if (l.data.hptr.value == 0 || r.data.hptr.value == 0) {
                return Value{invalid_type_id};
            }
            return Value::make_bool(rt.get_string_view(l.data.hptr) < rt.get_string_view(r.data.hptr));
        });

    // Logical: &&, ||
    REG_BIN_OP_II(ANDAND, l.data.ival && r.data.ival);
    REG_BIN_OP_II(OROR, l.data.ival || r.data.ival);
    REG_BIN_OP_BB(ANDAND, l.data.bval && r.data.bval);
    REG_BIN_OP_BB(OROR, l.data.bval || r.data.bval);

    // Mixed int/bool for logical operators (promote to bool)
    register_binary_op(TokenType::ANDAND, int_id_, bool_id_, bool_id_,
        [](const Value& l, const Value& r) { return Value::make_bool((l.data.ival != 0) && r.data.bval); });
    register_binary_op(TokenType::ANDAND, bool_id_, int_id_, bool_id_,
        [](const Value& l, const Value& r) { return Value::make_bool(l.data.bval && (r.data.ival != 0)); });
    register_binary_op(TokenType::OROR, int_id_, bool_id_, bool_id_,
        [](const Value& l, const Value& r) { return Value::make_bool((l.data.ival != 0) || r.data.bval); });
    register_binary_op(TokenType::OROR, bool_id_, int_id_, bool_id_,
        [](const Value& l, const Value& r) { return Value::make_bool(l.data.bval || (r.data.ival != 0)); });

    // String concatenation
    register_binary_op(TokenType::PLUS, string_id_, string_id_, string_id_,
        [](const Value& l, const Value& r) {
            auto& rt = nw::kernel::runtime();
            if (l.data.hptr.value == 0 || r.data.hptr.value == 0) {
                return Value{invalid_type_id};
            }
            StringView lhs_view = rt.get_string_view(l.data.hptr);
            StringView rhs_view = rt.get_string_view(r.data.hptr);
            String result = String(lhs_view) + String(rhs_view);
            HeapPtr result_ptr = rt.alloc_string(result);
            return Value::make_string(result_ptr);
        });

    // Unary operators
    register_unary_op(TokenType::MINUS, int_id_, int_id_,
        [](const Value& v) { return Value::make_int(-v.data.ival); });
    register_unary_op(TokenType::MINUS, float_id_, float_id_,
        [](const Value& v) { return Value::make_float(-v.data.fval); });

    register_unary_op(TokenType::NOT, int_id_, int_id_,
        [](const Value& v) { return Value::make_int(!v.data.ival); });
    register_unary_op(TokenType::NOT, bool_id_, bool_id_,
        [](const Value& v) { return Value::make_bool(!v.data.bval); });

    register_unary_op(TokenType::PLUS, int_id_, int_id_,
        [](const Value& v) { return v; });
    register_unary_op(TokenType::PLUS, float_id_, float_id_,
        [](const Value& v) { return v; });

#undef REG_BIN_OP_II
#undef REG_BIN_OP_FF
#undef REG_BIN_OP_IF
#undef REG_BIN_OP_FI
#undef REG_BIN_OP_BB
#undef REG_CMP_OP_II
#undef REG_CMP_OP_FF
#undef REG_CMP_OP_IF
#undef REG_CMP_OP_FI

    LOG_F(INFO, "[runtime] Registered {} binary ops, {} unary ops", binary_ops_.size(), unary_ops_.size());
}

// == NativeStructBuilder =====================================================
// ============================================================================

bool Runtime::validate_native_struct(StringView struct_name, const StructDef* struct_def) const
{
    auto it = native_struct_layouts_.find(struct_name);
    if (it == native_struct_layouts_.end()) {
        if (kernel::services().mode() == kernel::ServiceMode::language) {
            return true;
        }
        LOG_F(ERROR, "[native] [[native]] struct '{}' not registered in C++. "
                     "Call validate_native_struct<T>(\\\"{}\\\") at startup.",
            struct_name, struct_name);
        return false;
    }

    const auto& native_layout = it->second;

    if (native_layout.size != struct_def->size) {
        LOG_F(ERROR, "[native] Native struct '{}' size mismatch: C++ size={}, smalls size={}",
            struct_name, native_layout.size, struct_def->size);
        return false;
    }

    if (native_layout.alignment != struct_def->alignment) {
        LOG_F(ERROR, "[native] Native struct '{}' alignment mismatch: C++ alignment={}, smalls alignment={}",
            struct_name, native_layout.alignment, struct_def->alignment);
        return false;
    }

    if (native_layout.fields.size() != struct_def->field_count) {
        LOG_F(ERROR, "[native] Native struct '{}' field count mismatch: C++ has {} fields, smalls has {} fields",
            struct_name, native_layout.fields.size(), struct_def->field_count);
        return false;
    }

    for (size_t i = 0; i < native_layout.fields.size(); ++i) {
        const auto& cpp_field = native_layout.fields[i];
        const auto& smalls_field = struct_def->fields[i];

        if (cpp_field.name != smalls_field.name.view()) {
            LOG_F(ERROR, "[native] Native struct '{}' field name mismatch at index {}: C++ field '{}', smalls field '{}'",
                struct_name, i, cpp_field.name, smalls_field.name.view());
            return false;
        }

        if (cpp_field.offset != smalls_field.offset) {
            LOG_F(ERROR, "[native] Native struct '{}.{}' offset mismatch: C++ offset={}, smalls offset={}",
                struct_name, cpp_field.name, cpp_field.offset, smalls_field.offset);
            return false;
        }

        if (cpp_field.type_id != smalls_field.type_id) {
            const Type* smalls_type = get_type(smalls_field.type_id);
            if (cpp_field.type_id == any_type() && smalls_type && smalls_type->type_kind == TK_function) {
                // ScriptClosure (any_type) matches any function type — both are HeapPtr-sized
            } else {
                LOG_F(ERROR, "[native] Native struct '{}.{}' type mismatch: C++ type '{}', smalls type '{}'",
                    struct_name, cpp_field.name,
                    type_name(cpp_field.type_id), type_name(smalls_field.type_id));
                return false;
            }
        }
    }

    LOG_F(INFO, "[native] Validated native struct '{}' matches C++ layout", struct_name);
    return true;
}

// == Runtime Module Building =================================================

ModuleBuilder Runtime::build_module(StringView path)
{
    return ModuleBuilder(this, path);
}

// == ModuleBuilder ===========================================================
// ============================================================================

ModuleBuilder::ModuleBuilder(Runtime* runtime, StringView path)
    : runtime_{runtime}
    , path_{path}
    , script_{nullptr}
{
    // Allocate empty script for this module using runtime's allocator
    // TODO: Script constructor needs updating - for now use placeholder
    // void* mem = runtime_->allocator()->allocate(sizeof(Script), alignof(Script));
    // script_ = new (mem) Script(ResourceData{}, nullptr);

    interface_.module_path = String(path);
}

ModuleBuilder::~ModuleBuilder()
{
    if (!finalized_) {
        LOG_F(WARNING, "[runtime] ModuleBuilder for '{}' destroyed without finalize()", path_);
    }
}

/// ModuleBuilder::handle_type() implementation
ModuleBuilder& ModuleBuilder::handle_type(StringView name, uint8_t runtime_type)
{
    String qualified_name = path_ + "." + String(name);
    runtime_->add_handle_type(qualified_name, runtime_type);
    interface_.opaque_types.push_back(String(name));
    return *this;
}

void ModuleBuilder::finalize()
{
    if (finalized_) {
        LOG_F(ERROR, "[runtime] ModuleBuilder for '{}' already finalized", path_);
        return;
    }

    // Register the module interface for .smalli generation
    runtime_->register_native_interface(std::move(interface_));
    finalized_ = true;

    LOG_F(INFO, "[runtime] Finalized C++ module: {}", path_);
}

bool Runtime::native_types_compatible(TypeID cpp_type, TypeID script_type) const
{
    // Exact match
    if (cpp_type == script_type) {
        return true;
    }

    const Type* cpp_info = get_type(cpp_type);
    const Type* script_info = get_type(script_type);

    auto unwrap_newtype = [&](const Type* type, TypeID type_id) {
        while (type && type->type_kind == TK_newtype && !type->type_params.empty() && type->type_params[0].is<TypeID>()) {
            type_id = type->type_params[0].as<TypeID>();
            type = get_type(type_id);
        }
        return type_id;
    };

    bool cpp_is_newtype = cpp_info && cpp_info->type_kind == TK_newtype;
    bool script_is_newtype = script_info && script_info->type_kind == TK_newtype;

    // Allow C++ base type <-> script newtype compatibility for native interfaces.
    // This keeps script-side strong typing while avoiding custom C++ wrapper types
    // for each rule newtype.
    if (cpp_is_newtype != script_is_newtype) {
        TypeID cpp_base = unwrap_newtype(cpp_info, cpp_type);
        TypeID script_base = unwrap_newtype(script_info, script_type);
        if (cpp_base == script_base) {
            return true;
        }
    }

    // Wildcard for handle types (invalid_type_id from C++ accepts any handle type)
    if (cpp_type == invalid_type_id && is_handle_type(script_type)) {
        return true;
    }

    // Wildcard for native structs (invalid_type_id from C++ accepts a registered native struct)
    if (cpp_type == invalid_type_id) {
        const Type* wildcard_info = get_type(script_type);
        if (wildcard_info && native_struct_layouts_.contains(wildcard_info->name.view())) {
            return true;
        }
    }

    // Wildcard for arrays (any_array matches any array<T>)
    if (cpp_type == any_array_id_) {
        const Type* t = get_type(script_type);
        return t && t->type_kind == TK_array;
    }

    // Wildcard for maps (any_map matches any map<K,V>)
    if (cpp_type == any_map_id_) {
        const Type* t = get_type(script_type);
        return t && t->type_kind == TK_map;
    }

    // Wildcard for dynamic types (any_type from C++ accepts any script type)
    // Used for generic returns like $T where script determines actual type
    if (cpp_type == any_id_) {
        return true;
    }

    // Allow native ObjectHandle signatures to bind object subtypes.
    if (cpp_type == object_id_ && is_object_subtype(script_type)) {
        return true;
    }

    return false;
}

// == Tuple Type Helpers ======================================================

TypeID Runtime::register_tuple_type(const Vector<TypeID>& element_types)
{
    if (element_types.empty()) {
        return invalid_type_id;
    }

    for (size_t i = 0; i < element_types.size(); ++i) {
        if (!type_table_.get(element_types[i])) {
            return invalid_type_id;
        }
    }

    void* mem = allocator()->allocate(sizeof(TupleDef), alignof(TupleDef));
    auto* tuple_def = new (mem) TupleDef{};
    tuple_def->element_count = static_cast<uint32_t>(element_types.size());

    void* types_mem = allocator()->allocate(sizeof(TypeID) * element_types.size(), alignof(TypeID));
    tuple_def->element_types = static_cast<TypeID*>(types_mem);

    void* offsets_mem = allocator()->allocate(sizeof(uint32_t) * element_types.size(), alignof(uint32_t));
    tuple_def->offsets = static_cast<uint32_t*>(offsets_mem);

    uint32_t offset = 0;
    uint32_t tuple_alignment = 1;
    bool contains_heap_refs = false;

    for (size_t i = 0; i < element_types.size(); ++i) {
        const Type* elem_type = type_table_.get(element_types[i]);
        if (!elem_type) {
            return invalid_type_id;
        }

        uint32_t elem_size = elem_type->size;
        uint32_t elem_alignment = elem_type->alignment > 0 ? elem_type->alignment : 1;
        contains_heap_refs |= type_table_.is_heap_type(element_types[i])
            || elem_type->contains_heap_refs;

        tuple_alignment = std::max(tuple_alignment, elem_alignment);
        offset = (offset + elem_alignment - 1) & ~(elem_alignment - 1);

        tuple_def->element_types[i] = element_types[i];
        tuple_def->offsets[i] = offset;

        offset += elem_size;
    }

    tuple_def->size = (offset + tuple_alignment - 1) & ~(tuple_alignment - 1);
    tuple_def->alignment = tuple_alignment;

    TupleID tuple_id = type_table_.add_tuple(tuple_def);

    String type_name = "(";
    for (size_t i = 0; i < element_types.size(); ++i) {
        if (i > 0) type_name += ", ";
        type_name += type_table_.get(element_types[i])->name.view();
    }
    type_name += ")";

    Type tuple_type{
        .name = nw::kernel::strings().intern(type_name),
        .type_params = {tuple_id, TypeParam{}},
        .type_kind = TK_tuple,
        .primitive_kind = PK_unspecified,
        .size = tuple_def->size,
        .alignment = tuple_def->alignment,
        .contains_heap_refs = contains_heap_refs,
    };

    return type_table_.add(tuple_type);
}

size_t Runtime::get_tuple_element_count(TypeID tuple_type) const
{
    const Type* type = type_table_.get(tuple_type);
    ENSURE_OR_RETURN_ZERO(type && type->type_kind == TK_tuple, "inavlid tuple type {}", tuple_type.value);
    ENSURE_OR_RETURN_ZERO(type->type_params[0].is<TupleID>(), "tuple type {} does not have tuple id", tuple_type.value);

    auto tuple_id = type->type_params[0].as<TupleID>();
    const TupleDef* tuple_def = type_table_.get(tuple_id);
    ENSURE_OR_RETURN_ZERO(tuple_def, "unable to locate tuple definition for tuple id {}", tuple_id.value);

    return tuple_def->element_count;
}

TypeID Runtime::get_tuple_element_type(TypeID tuple_type, size_t index) const
{
    const Type* type = type_table_.get(tuple_type);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, type && type->type_kind == TK_tuple, "inavlid tuple type {}", tuple_type.value);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, type->type_params[0].is<TupleID>(), "tuple type {} does not have tuple id", tuple_type.value);

    auto tuple_id = type->type_params[0].as<TupleID>();
    const TupleDef* tuple_def = type_table_.get(tuple_id);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, tuple_def, "invalid tuple definition for tuple id {}", tuple_id.value);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, index < tuple_def->element_count, "invalid tuple index for tuple id {}: {} >= {}", tuple_id.value,
        index, tuple_def->element_count);

    return tuple_def->element_types[index];
}

TypeID Runtime::register_function_type(const Vector<TypeID>& param_types, TypeID return_type)
{
    TypeID normalized_return = return_type == invalid_type_id ? void_type() : return_type;
    void* mem = allocator()->allocate(sizeof(FunctionDef), alignof(FunctionDef));
    auto* func_def = new (mem) FunctionDef{};
    func_def->param_count = static_cast<uint32_t>(param_types.size());
    func_def->return_type = normalized_return;

    if (!param_types.empty()) {
        void* types_mem = allocator()->allocate(sizeof(TypeID) * param_types.size(), alignof(TypeID));
        func_def->param_types = static_cast<TypeID*>(types_mem);
        for (size_t i = 0; i < param_types.size(); ++i) {
            func_def->param_types[i] = param_types[i];
        }
    } else {
        func_def->param_types = nullptr;
    }

    FunctionID func_id = type_table_.add_function(func_def);

    String type_name = "fn(";
    for (size_t i = 0; i < param_types.size(); ++i) {
        if (i > 0) {
            absl::StrAppend(&type_name, ", ");
        }
        const Type* param_type = type_table_.get(param_types[i]);
        if (param_type) {
            absl::StrAppend(&type_name, param_type->name.view());
        }
    }
    absl::StrAppend(&type_name, ")");

    if (normalized_return != invalid_type_id && normalized_return != void_type()) {
        const Type* ret_type = type_table_.get(normalized_return);
        if (ret_type) {
            absl::StrAppend(&type_name, ": ", ret_type->name.view());
        }
    }

    Type func_type{
        .name = nw::kernel::strings().intern(type_name),
        .type_params = {func_id, TypeParam{}},
        .type_kind = TK_function,
        .primitive_kind = PK_unspecified,
        .size = sizeof(HeapPtr),
        .alignment = alignof(HeapPtr),
        .contains_heap_refs = true,
    };

    return type_table_.add(func_type);
}

size_t Runtime::get_function_param_count(TypeID func_type) const
{
    const Type* type = type_table_.get(func_type);
    ENSURE_OR_RETURN_ZERO(type && type->type_kind == TK_function, "invalid function type {}", func_type.value);
    ENSURE_OR_RETURN_ZERO(type->type_params[0].is<FunctionID>(), "function type {} does not have function id", func_type.value);

    auto func_id = type->type_params[0].as<FunctionID>();
    const FunctionDef* func_def = type_table_.get(func_id);
    ENSURE_OR_RETURN_ZERO(func_def, "unable to locate function definition for function id {}", func_id.value);

    return func_def->param_count;
}

TypeID Runtime::get_function_param_type(TypeID func_type, size_t index) const
{
    const Type* type = type_table_.get(func_type);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, type && type->type_kind == TK_function, "invalid function type {}", func_type.value);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, type->type_params[0].is<FunctionID>(), "function type {} does not have function id", func_type.value);

    auto func_id = type->type_params[0].as<FunctionID>();
    const FunctionDef* func_def = type_table_.get(func_id);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, func_def, "invalid function definition for function id {}", func_id.value);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, index < func_def->param_count, "invalid function param index: {} >= {}", index, func_def->param_count);

    return func_def->param_types[index];
}

TypeID Runtime::get_function_return_type(TypeID func_type) const
{
    const Type* type = type_table_.get(func_type);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, type && type->type_kind == TK_function, "invalid function type {}", func_type.value);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, type->type_params[0].is<FunctionID>(), "function type {} does not have function id", func_type.value);

    auto func_id = type->type_params[0].as<FunctionID>();
    const FunctionDef* func_def = type_table_.get(func_id);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, func_def, "invalid function definition for function id {}", func_id.value);

    return func_def->return_type;
}

namespace {

struct GenericAstSnapshot : NullVisitor {
    /// Declaring a subset of the overloads hides the rest of the base's set.
    using NullVisitor::visit;

    struct NodeState {
        TypeID type_id{};
        bool is_const = false;
        immer::map<String, Export> env;
    };

    struct CallState {
        Vector<TypeID> inferred_type_args;
        std::optional<IntrinsicId> intrinsic_id;
        const FunctionDefinition* resolved_func = nullptr;
        Script* resolved_provider = nullptr;
    };

    struct IdentState {
        const Declaration* decl = nullptr;
    };

    struct TypeExprState {
        String qualified_name;
    };

    struct LambdaState {
        Vector<CapturedVar> captures;
        uint32_t compiled_func_index = 0;
    };

    absl::flat_hash_map<AstNode*, NodeState> nodes;
    absl::flat_hash_map<CallExpression*, CallState> calls;
    absl::flat_hash_map<IdentifierExpression*, IdentState> idents;
    absl::flat_hash_map<TypeExpression*, TypeExprState> type_exprs;
    absl::flat_hash_map<LambdaExpression*, LambdaState> lambdas;

    void snap_node(AstNode* n)
    {
        if (!n || nodes.contains(n)) {
            return;
        }
        nodes[n] = NodeState{n->type_id_, n->is_const_, n->env_};
    }

    void visit(FunctionDefinition* decl) override
    {
        snap_node(decl);
        if (decl->return_type) {
            decl->return_type->accept(this);
        }
        for (auto* p : decl->params) {
            if (p) {
                p->accept(this);
            }
        }
        if (decl->block) {
            decl->block->accept(this);
        }
    }

    void visit(VarDecl* decl) override
    {
        snap_node(decl);
        if (decl->type) {
            decl->type->accept(this);
        }
        if (decl->init) {
            decl->init->accept(this);
        }
    }

    void visit(TypeExpression* expr) override
    {
        snap_node(expr);
        if (!type_exprs.contains(expr)) {
            type_exprs[expr] = TypeExprState{expr->qualified_name};
        }
        if (expr->name) {
            expr->name->accept(this);
        }
        for (auto* p : expr->params) {
            if (p) {
                p->accept(this);
            }
        }
        if (expr->fn_return_type) {
            expr->fn_return_type->accept(this);
        }
    }

    void visit(BlockStatement* stmt) override
    {
        snap_node(stmt);
        for (auto* n : stmt->nodes) {
            if (n) {
                n->accept(this);
            }
        }
    }

    void visit(DeclList* stmt) override
    {
        snap_node(stmt);
        for (auto* d : stmt->decls) {
            if (d) {
                d->accept(this);
            }
        }
    }

    void visit(ExprStatement* stmt) override
    {
        snap_node(stmt);
        if (stmt->expr) {
            stmt->expr->accept(this);
        }
    }

    void visit(IfStatement* stmt) override
    {
        snap_node(stmt);
        if (stmt->expr) {
            stmt->expr->accept(this);
        }
        if (stmt->if_branch) {
            stmt->if_branch->accept(this);
        }
        if (stmt->else_branch) {
            stmt->else_branch->accept(this);
        }
    }

    void visit(ForStatement* stmt) override
    {
        snap_node(stmt);
        if (stmt->init) {
            stmt->init->accept(this);
        }
        if (stmt->check) {
            stmt->check->accept(this);
        }
        if (stmt->inc) {
            stmt->inc->accept(this);
        }
        if (stmt->block) {
            stmt->block->accept(this);
        }
    }

    void visit(ForEachStatement* stmt) override
    {
        snap_node(stmt);
        if (stmt->var) {
            stmt->var->accept(this);
        }
        if (stmt->key_var) {
            stmt->key_var->accept(this);
        }
        if (stmt->value_var) {
            stmt->value_var->accept(this);
        }
        if (stmt->collection) {
            stmt->collection->accept(this);
        }
        if (stmt->block) {
            stmt->block->accept(this);
        }
    }

    void visit(SwitchStatement* stmt) override
    {
        snap_node(stmt);
        if (stmt->target) {
            stmt->target->accept(this);
        }
        if (stmt->block) {
            stmt->block->accept(this);
        }
    }

    void visit(LabelStatement* stmt) override
    {
        snap_node(stmt);
        if (stmt->expr) {
            stmt->expr->accept(this);
        }
        for (auto* b : stmt->bindings) {
            if (b) {
                b->accept(this);
            }
        }
        if (stmt->guard) {
            stmt->guard->accept(this);
        }
    }

    void visit(JumpStatement* stmt) override
    {
        snap_node(stmt);
        for (auto* e : stmt->exprs) {
            if (e) {
                e->accept(this);
            }
        }
    }

    void visit(AssignExpression* expr) override
    {
        snap_node(expr);
        if (expr->lhs) {
            expr->lhs->accept(this);
        }
        if (expr->rhs) {
            expr->rhs->accept(this);
        }
    }

    void visit(BinaryExpression* expr) override
    {
        snap_node(expr);
        if (expr->lhs) {
            expr->lhs->accept(this);
        }
        if (expr->rhs) {
            expr->rhs->accept(this);
        }
    }

    void visit(ComparisonExpression* expr) override
    {
        snap_node(expr);
        if (expr->lhs) {
            expr->lhs->accept(this);
        }
        if (expr->rhs) {
            expr->rhs->accept(this);
        }
    }

    void visit(LogicalExpression* expr) override
    {
        snap_node(expr);
        if (expr->lhs) {
            expr->lhs->accept(this);
        }
        if (expr->rhs) {
            expr->rhs->accept(this);
        }
    }

    void visit(UnaryExpression* expr) override
    {
        snap_node(expr);
        if (expr->rhs) {
            expr->rhs->accept(this);
        }
    }

    void visit(ConditionalExpression* expr) override
    {
        snap_node(expr);
        if (expr->test) {
            expr->test->accept(this);
        }
        if (expr->true_branch) {
            expr->true_branch->accept(this);
        }
        if (expr->false_branch) {
            expr->false_branch->accept(this);
        }
    }

    void visit(GroupingExpression* expr) override
    {
        snap_node(expr);
        if (expr->expr) {
            expr->expr->accept(this);
        }
    }

    void visit(IndexExpression* expr) override
    {
        snap_node(expr);
        if (expr->target) {
            expr->target->accept(this);
        }
        if (expr->index) {
            expr->index->accept(this);
        }
    }

    void visit(TupleLiteral* expr) override
    {
        snap_node(expr);
        for (auto* it : expr->elements) {
            if (it) {
                it->accept(this);
            }
        }
    }

    void visit(BraceInitLiteral* expr) override
    {
        snap_node(expr);
        if (expr->type.type != TokenType::INVALID) {
            // token only
        }
        for (auto& item : expr->items) {
            if (item.key) {
                item.key->accept(this);
            }
            if (item.value) {
                item.value->accept(this);
            }
        }
    }

    void visit(PathExpression* expr) override
    {
        snap_node(expr);
        for (auto* p : expr->parts) {
            if (p) {
                p->accept(this);
            }
        }
    }

    void visit(IdentifierExpression* expr) override
    {
        snap_node(expr);
        if (!idents.contains(expr)) {
            idents[expr] = IdentState{expr->decl};
        }
        for (auto* tp : expr->type_params) {
            if (tp) {
                tp->accept(this);
            }
        }
    }

    void visit(CallExpression* expr) override
    {
        snap_node(expr);
        if (!calls.contains(expr)) {
            calls[expr] = CallState{expr->inferred_type_args, expr->intrinsic_id, expr->resolved_func, expr->resolved_provider};
        }
        if (expr->expr) {
            expr->expr->accept(this);
        }
        for (auto* a : expr->args) {
            if (a) {
                a->accept(this);
            }
        }
    }

    void visit(CastExpression* expr) override
    {
        snap_node(expr);
        if (expr->expr) {
            expr->expr->accept(this);
        }
        if (expr->target_type) {
            expr->target_type->accept(this);
        }
    }

    void visit(LiteralExpression* expr) override { snap_node(expr); }
    void visit(FStringExpression* expr) override
    {
        snap_node(expr);
        for (auto* e : expr->expressions) {
            if (e) {
                e->accept(this);
            }
        }
    }
    void visit(EmptyExpression* expr) override { snap_node(expr); }
    void visit(EmptyStatement* stmt) override { snap_node(stmt); }

    void visit(LambdaExpression* expr) override
    {
        snap_node(expr);
        if (!lambdas.contains(expr)) {
            lambdas[expr] = LambdaState{expr->captures, expr->compiled_func_index};
        }
        for (auto* p : expr->params) {
            if (p) {
                p->accept(this);
            }
        }
        if (expr->return_type) {
            expr->return_type->accept(this);
        }
        if (expr->body) {
            expr->body->accept(this);
        }
    }

    void restore()
    {
        for (auto& [node, st] : nodes) {
            node->type_id_ = st.type_id;
            node->is_const_ = st.is_const;
            node->env_ = st.env;
        }
        for (auto& [expr, st] : calls) {
            expr->inferred_type_args = st.inferred_type_args;
            expr->intrinsic_id = st.intrinsic_id;
            expr->resolved_func = st.resolved_func;
            expr->resolved_provider = st.resolved_provider;
        }
        for (auto& [expr, st] : idents) {
            expr->decl = st.decl;
        }
        for (auto& [expr, st] : type_exprs) {
            expr->qualified_name = st.qualified_name;
        }
        for (auto& [expr, st] : lambdas) {
            expr->captures = st.captures;
            expr->compiled_func_index = st.compiled_func_index;
        }
    }
};

struct GenericAstRestoreScope {
    GenericAstSnapshot snapshot;
    explicit GenericAstRestoreScope(FunctionDefinition* func)
    {
        if (func) {
            func->accept(&snapshot);
        }
    }
    ~GenericAstRestoreScope()
    {
        snapshot.restore();
    }
};

} // namespace

std::optional<Runtime::GenericInstantiation> Runtime::ensure_generic_instantiation(
    Script* defining_script,
    BytecodeModule* defining_module,
    FunctionDefinition* generic_func,
    const Vector<TypeID>& type_args,
    String* error_out)
{
    if (!defining_script) {
        if (error_out) {
            *error_out = "invalid generic instantiation: null defining script";
        }
        return std::nullopt;
    }

    std::unique_ptr<Script> template_holder;
    Script* resolution_script = defining_script;
    FunctionDefinition* resolved_generic_func = generic_func;
    String generic_name = generic_func ? generic_func->identifier() : String{};
    if (!resolved_generic_func) {
        if (auto* materialized = materialize_generic_function_template(defining_script, generic_name, template_holder, nullptr)) {
            resolved_generic_func = materialized;
            resolution_script = template_holder.get();
        }
    }

    if (!resolved_generic_func) {
        if (error_out) {
            *error_out = "invalid generic instantiation: null generic function";
        }
        return std::nullopt;
    }

    if (type_args.size() != resolved_generic_func->type_params.size()) {
        if (error_out) {
            *error_out = fmt::format("Type argument count mismatch for generic function '{}'", resolved_generic_func->identifier());
        }
        return std::nullopt;
    }

    String mangled_name;
    mangled_name.reserve(128);
    absl::StrAppend(&mangled_name, resolved_generic_func->identifier(), "!(");
    for (size_t i = 0; i < type_args.size(); ++i) {
        if (i > 0) {
            absl::StrAppend(&mangled_name, ",");
        }
        absl::StrAppend(&mangled_name, type_name(type_args[i]));
    }
    absl::StrAppend(&mangled_name, ")");

    String qualified_name = String(defining_script->name()) + "." + mangled_name;

    BytecodeModule* module = defining_module;
    if (!module) {
        module = get_or_compile_module(defining_script);
        if (!module) {
            if (error_out) {
                *error_out = fmt::format("Failed to compile defining module '{}'", defining_script->name());
            }
            return std::nullopt;
        }
    }

    bool runtime_managed = false;
    if (auto mit = bytecode_cache_.find(defining_script); mit != bytecode_cache_.end()) {
        runtime_managed = (mit->second.get() == module);
    }

    if (runtime_managed) {
        InstantiationKey key{String(defining_script->name()), resolved_generic_func->identifier(), type_args};
        auto it = instantiation_cache_.find(key);
        if (it != instantiation_cache_.end()) {
            return it->second;
        }
    }

    // Native generic declarations: require a specialization registered under the mangled name.
    for (const auto& ann : resolved_generic_func->annotations_) {
        if (ann.name.loc.view() == "native") {
            if (find_external_function(qualified_name) == UINT32_MAX) {
                if (error_out) {
                    *error_out = fmt::format(
                        "Missing native implementation for '{}' (no specialization and no base implementation)",
                        qualified_name);
                }
                return std::nullopt;
            }

            GenericInstantiation rec;
            rec.mangled_name = mangled_name;
            rec.func_idx = UINT32_MAX;
            rec.is_native = true;
            if (runtime_managed) {
                InstantiationKey key{String(defining_script->name()), resolved_generic_func->identifier(), type_args};
                instantiation_cache_[key] = rec;
            }
            return rec;
        }
    }

    // If already present in module (e.g., previous run but cache cleared), just register externally and cache.
    uint32_t existing_idx = module->get_function_index(mangled_name);
    if (existing_idx != UINT32_MAX) {
        if (runtime_managed && find_external_function(qualified_name) == UINT32_MAX) {
            ExternalFunction ext;
            ext.qualified_name = nw::kernel::strings().intern(qualified_name);
            ext.script_module = module;
            ext.func_idx = existing_idx;
            register_external_function(std::move(ext));
        }

        GenericInstantiation rec;
        rec.mangled_name = mangled_name;
        rec.func_idx = existing_idx;
        rec.is_native = false;
        if (runtime_managed) {
            InstantiationKey key{String(defining_script->name()), resolved_generic_func->identifier(), type_args};
            instantiation_cache_[key] = rec;
        }
        return rec;
    }

    GenericAstRestoreScope restore_scope(resolved_generic_func);

    absl::flat_hash_map<String, TypeID> substitutions;
    substitutions.reserve(resolved_generic_func->type_params.size());
    for (size_t i = 0; i < resolved_generic_func->type_params.size(); ++i) {
        substitutions[resolved_generic_func->type_params[i]] = type_args[i];
    }

    // Resolve the generic function under concrete substitutions.
    AstResolver resolver(resolution_script, resolution_script->ctx());
    resolver.env_stack_.clear();
    resolver.env_stack_.push_back(resolution_script->exports());
    resolver.global_decls_.clear();
    for (const auto& [name, exp] : resolution_script->exports()) {
        if (exp.decl) {
            resolver.global_decls_[name] = exp.decl;
        }
    }

    // Record providers for local decls and selective imports so generic calls can
    // be instantiated across module boundaries.
    for (auto* node : resolution_script->ast().decls) {
        if (!node) {
            continue;
        }
        if (auto* decl = dynamic_cast<Declaration*>(node)) {
            resolver.record_decl_provider(decl, resolution_script);
        }

        if (auto* import_decl = dynamic_cast<SelectiveImportDecl*>(node)) {
            if (!import_decl->loaded_module) {
                continue;
            }
            auto exports = import_decl->loaded_module->exports();
            for (const auto& sym : import_decl->imported_symbols) {
                String key(sym.loc.view());
                auto exp_ptr = exports.find(key);
                if (exp_ptr && exp_ptr->decl) {
                    resolver.record_decl_provider(exp_ptr->decl, import_decl->loaded_module);
                }
            }
        }
    }

    resolver.set_type_substitutions(substitutions);

    TypeResolver type_resolver{resolver};
    resolver.set_active_visitor(&type_resolver);
    type_resolver.visit(resolved_generic_func);
    resolver.set_active_visitor(nullptr);

    if (resolved_generic_func->block) {
        Validator validator{resolver};
        validator.visit(resolved_generic_func);
    }

    if (resolution_script->errors() > 0) {
        if (error_out) {
            *error_out = fmt::format("Generic instantiation '{}' produced errors", qualified_name);
        }
        return std::nullopt;
    }

    auto* compiled = new CompiledFunction(mangled_name);
    compiled->param_count = static_cast<uint8_t>(resolved_generic_func->params.size());
    compiled->register_count = compiled->param_count;
    compiled->return_type = resolved_generic_func->type_id_;
    compiled->source_ast = (resolution_script == defining_script) ? resolved_generic_func : nullptr;

    uint32_t func_idx = static_cast<uint32_t>(module->functions.size());
    module->add_function(compiled);

    AstCompiler compiler(resolution_script, module, this, diagnostic_context_);
    if (!compiler.compile_instantiated(compiled, resolved_generic_func)) {
        if (error_out) {
            *error_out = fmt::format("Failed to compile instantiated function '{}': {}", qualified_name, compiler.error_message_);
        }
        return std::nullopt;
    }

    // Register instantiated function as external for cross-module calls.
    if (runtime_managed) {
        ExternalFunction ext;
        ext.qualified_name = nw::kernel::strings().intern(qualified_name);
        ext.script_module = module;
        ext.func_idx = func_idx;
        register_external_function(std::move(ext));

        // Resolve any new external refs introduced by this instantiation.
        if (!module->resolve_external_refs(this)) {
            if (error_out) {
                *error_out = fmt::format("Failed to resolve external refs after instantiating '{}'", qualified_name);
            }
            return std::nullopt;
        }
    }

    GenericInstantiation rec;
    rec.mangled_name = mangled_name;
    rec.func_idx = func_idx;
    rec.is_native = false;
    if (runtime_managed) {
        InstantiationKey key{String(defining_script->name()), resolved_generic_func->identifier(), type_args};
        instantiation_cache_[key] = rec;
    }
    return rec;
}

std::optional<Runtime::GenericInstantiation> Runtime::ensure_generic_instantiation_by_name(
    Script* defining_script,
    BytecodeModule* defining_module,
    StringView generic_name,
    const Vector<TypeID>& type_args,
    String* error_out)
{
    if (!defining_script) {
        if (error_out) {
            *error_out = "invalid generic instantiation: null defining script";
        }
        return std::nullopt;
    }

    std::unique_ptr<Script> template_holder;
    String materialize_error;
    auto* generic_func = materialize_generic_function_template(
        defining_script,
        generic_name,
        template_holder,
        error_out ? error_out : &materialize_error);

    if (!generic_func) {
        return std::nullopt;
    }

    return ensure_generic_instantiation(
        defining_script,
        defining_module,
        generic_func,
        type_args,
        error_out);
}

bool Runtime::materialize_generic_function_definition(
    Script* defining_script,
    StringView function_name,
    std::unique_ptr<Script>& template_holder,
    const FunctionDefinition*& out_function,
    String* error_out)
{
    out_function = nullptr;
    auto* fn = materialize_generic_function_template(
        defining_script,
        function_name,
        template_holder,
        error_out);
    if (!fn) {
        return false;
    }
    out_function = fn;
    return true;
}

TypeID Runtime::get_or_instantiate_type(TypeID generic_type_id, const Vector<TypeID>& type_args)
{
    const Type* generic_type = get_type(generic_type_id);
    ENSURE_OR_RETURN_VALUE(invalid_type_id, generic_type, "invalid type id {}", generic_type_id.value);
    auto name = generic_type->name.view();

    TypeInstantiationKey key{generic_type_id, type_args};

    auto it = type_instantiation_cache_.find(key);
    if (it != type_instantiation_cache_.end()) { return it->second; }

    String mangled_name;
    mangled_name.reserve(200);
    absl::StrAppend(&mangled_name, name, "!(");
    for (size_t i = 0; i < type_args.size(); ++i) {
        if (i > 0) { absl::StrAppend(&mangled_name, ", "); }
        absl::StrAppend(&mangled_name, type_name(type_args[i]));
    }
    absl::StrAppend(&mangled_name, ")");

    if (generic_type->type_kind == TK_sum) {
        auto id = generic_type->type_params[0].as<SumID>();
        const SumDef* generic_def = type_table_.get(id);
        ENSURE_OR_RETURN_VALUE(invalid_type_id, generic_def, "invalid sum id {}", id.value);
        ENSURE_OR_RETURN_VALUE(invalid_type_id, type_args.size() == generic_def->generic_param_count, "Type argument count mismatch for generic type '{}'", name);

        uint32_t variant_count = generic_def->variant_count;
        void* mem = allocator()->allocate(sizeof(SumDef), alignof(SumDef));
        auto* new_def = new (mem) SumDef{};
        new_def->variant_count = variant_count;
        new_def->decl = nullptr;

        void* variants_mem = allocator()->allocate(sizeof(VariantDef) * variant_count, alignof(VariantDef));
        new_def->variants = static_cast<VariantDef*>(variants_mem);

        uint32_t tag_size = sizeof(uint32_t);
        uint32_t tag_alignment = alignof(uint32_t);
        uint32_t max_payload_size = 0;
        uint32_t max_payload_alignment = tag_alignment;

        for (uint32_t i = 0; i < variant_count; ++i) {
            const auto& src_variant = generic_def->variants[i];
            auto& dst_variant = new_def->variants[i];

            dst_variant.name = src_variant.name;
            dst_variant.tag_value = src_variant.tag_value;

            if (src_variant.payload_type == invalid_type_id) {
                dst_variant.payload_type = invalid_type_id;
                dst_variant.payload_offset = 0;
                dst_variant.generic_param_index = -1;
            } else {
                TypeID payload_type = src_variant.payload_type;

                if (src_variant.generic_param_index >= 0
                    && static_cast<size_t>(src_variant.generic_param_index) < type_args.size()) {
                    payload_type = type_args[src_variant.generic_param_index];
                }

                dst_variant.payload_type = payload_type;
                dst_variant.generic_param_index = src_variant.generic_param_index;
                const Type* payload_type_obj = get_type(payload_type);
                if (payload_type_obj) {
                    uint32_t payload_size = payload_type_obj->size;
                    uint32_t payload_alignment = payload_type_obj->alignment;
                    if (payload_alignment == 0) { payload_alignment = 1; }
                    max_payload_size = std::max(max_payload_size, payload_size);
                    max_payload_alignment = std::max(max_payload_alignment, payload_alignment);
                }
            }
        }

        new_def->tag_offset = 0;
        uint32_t union_offset = (tag_size + max_payload_alignment - 1) & ~(max_payload_alignment - 1);
        new_def->union_offset = union_offset;
        new_def->union_size = max_payload_size;
        new_def->alignment = max_payload_alignment;
        new_def->size = union_offset + max_payload_size;

        for (uint32_t i = 0; i < variant_count; ++i) {
            // Payload offsets are relative to the start of the union.
            new_def->variants[i].payload_offset = 0;
        }

        Type instantiated_type{
            .name = nw::kernel::strings().intern(mangled_name),
            .type_params = {type_table_.add_sum(new_def), TypeParam{}},
            .type_kind = TK_sum,
            .size = new_def->size,
            .alignment = new_def->alignment,
        };

        TypeID result = register_type(instantiated_type.name.view(), instantiated_type);
        type_instantiation_cache_[key] = result;
        return result;
    } else if (generic_type->type_kind == TK_struct) {
        auto id = generic_type->type_params[0].as<StructID>();
        const StructDef* generic_def = type_table_.get(id);
        ENSURE_OR_RETURN_VALUE(invalid_type_id, generic_def, "invalid struct id {}", id.value);
        ENSURE_OR_RETURN_VALUE(invalid_type_id, type_args.size() == generic_def->generic_param_count, "type argument count mismatch for generic type '{}'", name);

        uint32_t field_count = generic_def->field_count;
        void* mem = allocator()->allocate(sizeof(StructDef), alignof(StructDef));
        auto* new_def = new (mem) StructDef{};
        new_def->field_count = field_count;
        new_def->decl = nullptr;

        uint32_t struct_alignment = 1;
        uint32_t offset = 0;

        if (field_count > 0) {
            void* fields_mem = allocator()->allocate(sizeof(FieldDef) * field_count, alignof(FieldDef));
            new_def->fields = static_cast<FieldDef*>(fields_mem);

            for (uint32_t i = 0; i < field_count; ++i) {
                const auto& src_field = generic_def->fields[i];
                auto& dst_field = new_def->fields[i];

                dst_field = src_field;

                TypeID field_type = src_field.type_id;
                if (src_field.generic_param_index >= 0
                    && static_cast<size_t>(src_field.generic_param_index) < type_args.size()) {
                    field_type = type_args[src_field.generic_param_index];
                }

                dst_field.type_id = field_type;

                const Type* field_type_obj = get_type(field_type);
                uint32_t field_size = 0;
                uint32_t field_alignment = 1;
                if (field_type_obj) {
                    field_size = field_type_obj->size;
                    field_alignment = field_type_obj->alignment;
                    if (field_alignment == 0) { field_alignment = 1; }
                }

                struct_alignment = std::max(struct_alignment, field_alignment);
                offset = (offset + field_alignment - 1) & ~(field_alignment - 1);
                dst_field.offset = offset;
                offset += field_size;
            }
        }

        new_def->size = (offset + struct_alignment - 1) & ~(struct_alignment - 1);
        new_def->alignment = struct_alignment;

        Type instantiated_type{
            .name = nw::kernel::strings().intern(mangled_name),
            .type_params = {type_table_.add_struct(new_def), TypeParam{}},
            .type_kind = TK_struct,
            .size = new_def->size,
            .alignment = new_def->alignment,
        };

        TypeID result = register_type(instantiated_type.name.view(), instantiated_type);
        type_instantiation_cache_[key] = result;
        return result;
    }

    return invalid_type_id;
}

} // namespace nw::smalls
