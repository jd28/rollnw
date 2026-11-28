#pragma once

#include <nw/kernel/Kernel.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/smalls/runtime.hpp>

namespace propset_admission_test {
inline bool configure(nw::server::ViewAuthority& authority, std::string& error, uint64_t generation = 1)
{
    auto& rt = nw::kernel::runtime();
    auto* script = rt.load_module_from_source("test.subscription_state", R"(
[[propset]]
type State { charge: int; history: array!(int); secret: int; };
)");
    if (!script || !rt.get_or_compile_module(script)) { return false; }
    const std::array<nw::server::PropsetExportField, 3> exports{{
        {"test.subscription_state.State", "charge"},
        {"test.subscription_state.State", "history"},
        {"test.subscription_state.State", "secret"},
    }};
    return nw::server::register_view_propsets(authority, generation, exports, error);
}

inline bool populate(nw::ObjectHandle owner, size_t count = 3)
{
    auto& rt = nw::kernel::runtime();
    const auto type = rt.type_id("test.subscription_state.State", false);
    const auto* def = rt.get_struct_def(type);
    if (!def) { return false; }
    const auto ref = rt.get_or_create_propset_ref(type, owner);
    const auto& charge = def->fields[def->field_index("charge")];
    if (!rt.write_value_field_at_offset(ref, charge.offset, charge.type_id, nw::smalls::Value::make_int(17))) { return false; }
    std::vector<nw::smalls::Value> history;
    for (size_t i = 0; i < count; ++i) {
        history.push_back(nw::smalls::Value::make_int(static_cast<int32_t>(i)));
    }
    return rt.replace_propset_component_array(ref, def->field_index("history"), history);
}

inline std::vector<nw::smalls::PropsetViewDefinition> information()
{
    using nw::smalls::PropsetClient;
    return {{"status", {{"test.subscription_state.State", "charge", PropsetClient::shared}, {"test.subscription_state.State", "history", PropsetClient::toolset}}}};
}

inline nw::server::ViewReadGrant grant(const nw::server::ViewAuthority& authority, nw::ObjectHandle owner)
{
    nw::server::ViewReadGrant result;
    result.capabilities = nw::server::read_propset_views;
    if (owner.type == nw::ObjectType::module) {
        result.module = owner;
    } else if (owner.type == nw::ObjectType::area) {
        result.areas = {owner};
    } else {
        result.objects = {owner};
    }
    result.propset_generation = authority.propset_bindings.manifest().generation;
    result.propset_fields = {{owner, 1, 1}, {owner, 1, 2}};
    return result;
}
inline nw::server::ViewInterestMessage manifest(uint64_t world, uint64_t request = 1)
{
    return {nw::server::ViewInterestOp::open, {nw::server::ViewKind::propset_manifest, {world, 0, 0}}, request};
}
inline nw::server::ViewInterestMessage baseline(const nw::server::ViewInterestMessage& parent, nw::ObjectHandle owner, uint64_t request = 2)
{
    nw::server::ViewInterestMessage result{nw::server::ViewInterestOp::open,
        {nw::server::ViewKind::propset_baseline, {parent.key.context.world, 0, 0}}, request};
    if (owner.type == nw::ObjectType::module) {
        result.module = owner;
    } else if (owner.type == nw::ObjectType::area) {
        result.area = owner;
    } else {
        result.object = owner;
    }
    result.manifest_subscription = parent.key.context.subscription;
    result.propset_generation = parent.propset_generation;
    result.source_sequence = parent.key.context.sequence;
    result.propset_fields = {{{owner, 1, 1}, 0, 1}, {{owner, 1, 2}, 0, 128}};
    return result;
}
} // namespace propset_admission_test
