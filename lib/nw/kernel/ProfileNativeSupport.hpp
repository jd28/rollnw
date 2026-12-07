#pragma once

#include "../objects/ObjectHandle.hpp"
#include "../resources/assets.hpp"
#include "../rules/attributes.hpp"
#include "../serialization/Serialization.hpp"
#include "../util/string.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw {

struct CreatureBodyPartCatalog;
struct Gff;
struct GffBuilderStruct;
struct GffStruct;
struct ObjectBase;
struct ResourceManager;

namespace smalls {
struct Runtime;
} // namespace smalls

struct LegacyBlueprintGffLimits {
    uint32_t references = 0;
    uint32_t entries = 0;
    uint32_t payload_bytes = 0;
};

struct LegacyBlueprintGffSource {
    const Gff* gff = nullptr;
    std::string_view path;
};

using ProfileArchiveMigrationFn = bool (*)(
    std::span<const nlohmann::json> input,
    std::span<nlohmann::json> output,
    std::string& error);

// Flat C-style function-pointer protocol for optional legacy format / asset
// compatibility adapters (e.g. NWN1 GFF import/export and legacy asset naming).
// Core libraries never link any profile compatibility code directly; when no
// adapter is registered for the active profile, legacy paths reject explicitly.
struct LegacyGffCompatHooks {
    bool (*deserialize_object_gff)(ObjectBase* obj, ObjectType type,
        const GffStruct& archive, SerializationProfile profile)
        = nullptr;
    bool (*serialize_object_gff)(const ObjectBase* obj, ObjectType type,
        GffBuilderStruct& archive, SerializationProfile profile)
        = nullptr;

    bool (*deserialize_area_header_gff)(ObjectBase& obj, const GffStruct& are) = nullptr;
    void (*export_module_legacy_gff)(GffBuilderStruct& archive) = nullptr;

    String (*preview_name_from_gff)(const std::filesystem::path& path,
        StringView gff_serial_id, ObjectType object_type)
        = nullptr;
    bool (*preview_creature_name_from_json)(const nlohmann::json& archive,
        String& out_name)
        = nullptr;

    bool (*read_blueprint_gff_references)(std::span<const LegacyBlueprintGffSource> input,
        LegacyBlueprintGffLimits& limits, std::span<std::vector<Resref>> output,
        std::string& error)
        = nullptr;
    bool (*gff_to_propset_component_json)(const Gff& gff, nlohmann::json& out,
        smalls::Runtime* rt, SerializationProfile profile, std::string& error)
        = nullptr;
};

struct ProfileNativeSupport {
    std::string_view profile_root;
    ProfileArchiveMigrationFn archive_migration = nullptr;
    bool (*build_body_part_catalog)(const AppearanceArray& appearances,
        std::span<const int32_t> phenotype_fallbacks,
        const ResourceManager& resources,
        CreatureBodyPartCatalog& output,
        String& diagnostic)
        = nullptr;
    int32_t (*body_part_assembly_id)(int32_t appearance, int32_t gender,
        int32_t phenotype, int32_t fallback_phenotype) noexcept
        = nullptr;
    LegacyGffCompatHooks gff;
};

// Explicit, idempotent bootstrap registration (fixed-capacity flat table, max 4
// profiles, zero heap allocation). Rejects empty profile_root or overflow.
bool register_profile_native_support(const ProfileNativeSupport& support) noexcept;

const ProfileNativeSupport* find_profile_native_support(std::string_view profile_root) noexcept;
const ProfileNativeSupport* active_profile_native_support() noexcept;
const LegacyGffCompatHooks* active_legacy_gff_hooks() noexcept;

} // namespace nw
