#pragma once

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectHandle.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/equipment_changes.hpp>
#include <nw/rules/combat.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <optional>
#include <span>

// Test- and benchmark-only Smalls invocation helpers for NWN1 rule scripts.
// Production engine and tool libraries use validated Runtime profile hooks
// directly instead of a C++ script bridge.

namespace nwn1::bridge {

namespace detail {

inline bool is_int_compatible_type(nw::smalls::Runtime& rt, nw::smalls::TypeID type_id) noexcept
{
    while (type_id != rt.int_type()) {
        const auto* type = rt.get_type(type_id);
        if (!type) {
            return false;
        }
        if (type->type_kind != nw::smalls::TK_alias && type->type_kind != nw::smalls::TK_newtype) {
            return type->primitive_kind == nw::smalls::PK_int;
        }
        if (type->type_params.empty()) {
            return false;
        }
        const auto alias_target = type->type_params[0];
        if (!alias_target.is<nw::smalls::TypeID>()) {
            return false;
        }
        type_id = alias_target.as<nw::smalls::TypeID>();
    }
    return true;
}

} // namespace detail

inline bool ensure_nwn1_smalls_initialized()
{
    auto& rt = nw::kernel::runtime();
    auto result = rt.execute_script("nwn1.init", "init");
    if (!result.ok()) {
        LOG_F(WARNING, "[nwn1.test-bridge] nwn1.init.init failed: {}", result.error_message);
        return false;
    }
    return true;
}

inline nw::smalls::Value make_object_arg(nw::ObjectHandle handle)
{
    auto& rt = nw::kernel::runtime();
    auto value = nw::smalls::Value::make_object(handle);
    value.type_id = rt.object_subtype_for_tag(handle.type);
    return value;
}

inline std::optional<nw::smalls::Value> call_nwn1_module_value(
    nw::StringView module,
    nw::StringView fn,
    const nw::Vector<nw::smalls::Value>& args)
{
    if (!ensure_nwn1_smalls_initialized()) {
        return std::nullopt;
    }
    auto& rt = nw::kernel::runtime();
    auto result = rt.execute_script(module, fn, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[nwn1.test-bridge] {}.{} failed: {}", module, fn, result.error_message);
        return std::nullopt;
    }
    return result.value;
}

inline std::optional<int32_t> call_nwn1_module_int(
    nw::StringView module,
    nw::StringView fn,
    const nw::Vector<nw::smalls::Value>& args)
{
    auto result = call_nwn1_module_value(module, fn, args);
    if (!result) {
        return std::nullopt;
    }
    auto& rt = nw::kernel::runtime();
    if (!detail::is_int_compatible_type(rt, result->type_id)) {
        LOG_F(WARNING, "[nwn1.test-bridge] {}.{} returned non-int-compatible type", module, fn);
        return std::nullopt;
    }
    return result->data.ival;
}

inline std::optional<float> call_nwn1_module_float(
    nw::StringView module,
    nw::StringView fn,
    const nw::Vector<nw::smalls::Value>& args)
{
    auto result = call_nwn1_module_value(module, fn, args);
    if (!result) {
        return std::nullopt;
    }
    auto& rt = nw::kernel::runtime();
    if (result->type_id == rt.float_type()) {
        return result->data.fval;
    }
    if (detail::is_int_compatible_type(rt, result->type_id)) {
        return static_cast<float>(result->data.ival);
    }
    LOG_F(WARNING, "[nwn1.test-bridge] {}.{} returned non-float-compatible type", module, fn);
    return std::nullopt;
}

inline std::optional<bool> call_nwn1_module_bool(
    nw::StringView module,
    nw::StringView fn,
    const nw::Vector<nw::smalls::Value>& args)
{
    auto result = call_nwn1_module_value(module, fn, args);
    if (!result) {
        return std::nullopt;
    }
    auto& rt = nw::kernel::runtime();
    if (result->type_id == rt.bool_type()) {
        return result->data.bval;
    }
    if (detail::is_int_compatible_type(rt, result->type_id)) {
        return result->data.ival != 0;
    }
    LOG_F(WARNING, "[nwn1.test-bridge] {}.{} returned non-bool-compatible type", module, fn);
    return std::nullopt;
}

inline bool call_nwn1_module_void(
    nw::StringView module,
    nw::StringView fn,
    const nw::Vector<nw::smalls::Value>& args)
{
    return call_nwn1_module_value(module, fn, args).has_value();
}

inline bool publish_equipment_changes(nw::ObjectHandle creature,
    std::span<const nw::EquipmentChange> changes, bool reverse = false)
{
    return nw::kernel::runtime().profile_publish_equipment_changes(creature, changes, reverse);
}

} // namespace nwn1::bridge

namespace nwn1 {

inline bool equip_item(nw::Creature* obj, nw::Item* item, nw::EquipIndex slot)
{
    if (!obj || !item) { return false; }
    bool applied = false;
    return nw::kernel::runtime().profile_equip_item(
               obj->handle(), item->handle(), static_cast<int32_t>(slot), applied)
        && applied;
}

inline nw::Item* unequip_item(nw::Creature* obj, nw::EquipIndex slot)
{
    if (!obj) { return nullptr; }
    nw::ObjectHandle removed{};
    if (!nw::kernel::runtime().profile_unequip_item(
            obj->handle(), static_cast<int32_t>(slot), removed)) {
        return nullptr;
    }
    if (removed.type == nw::ObjectType::item && nw::kernel::objects().valid(removed)) {
        return nw::kernel::objects().get<nw::Item>(removed);
    }
    return nullptr;
}

} // namespace nwn1
