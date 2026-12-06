#include "ProfileNativeSupport.hpp"

#include "Config.hpp"
#include "Kernel.hpp"

#include <array>

namespace nw {

namespace {

constexpr size_t k_max_profile_native_adapters = 4;

struct ProfileNativeRegistry {
    std::array<ProfileNativeSupport, k_max_profile_native_adapters> entries{};
    size_t count = 0;
};

ProfileNativeRegistry& registry() noexcept
{
    static ProfileNativeRegistry instance;
    return instance;
}

bool has_any_gff_hook(const LegacyGffCompatHooks& gff) noexcept
{
    return gff.deserialize_object_gff != nullptr
        || gff.serialize_object_gff != nullptr
        || gff.deserialize_area_header_gff != nullptr
        || gff.export_module_legacy_gff != nullptr
        || gff.preview_name_from_gff != nullptr
        || gff.preview_creature_name_from_json != nullptr
        || gff.read_blueprint_gff_references != nullptr
        || gff.gff_to_propset_component_json != nullptr;
}

} // namespace

bool register_profile_native_support(const ProfileNativeSupport& support) noexcept
{
    if (support.profile_root.empty()) {
        return false;
    }
    auto& reg = registry();
    for (size_t i = 0; i < reg.count; ++i) {
        if (reg.entries[i].profile_root == support.profile_root) {
            reg.entries[i] = support;
            return true;
        }
    }
    if (reg.count >= k_max_profile_native_adapters) {
        return false;
    }
    reg.entries[reg.count++] = support;
    return true;
}

const ProfileNativeSupport* find_profile_native_support(std::string_view profile_root) noexcept
{
    if (profile_root.empty()) {
        return nullptr;
    }
    const auto& reg = registry();
    for (size_t i = 0; i < reg.count; ++i) {
        if (reg.entries[i].profile_root == profile_root) {
            return &reg.entries[i];
        }
    }
    return nullptr;
}

const ProfileNativeSupport* active_profile_native_support() noexcept
{
    const auto& selected = kernel::config().profile();
    if (!selected || selected->empty()) {
        return nullptr;
    }
    return find_profile_native_support(*selected);
}

const LegacyGffCompatHooks* active_legacy_gff_hooks() noexcept
{
    const auto* support = active_profile_native_support();
    if (!support || !has_any_gff_hook(support->gff)) {
        return nullptr;
    }
    return &support->gff;
}

} // namespace nw
