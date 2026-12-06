#include "Trigger.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/ProfileNativeSupport.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/GffBuilder.hpp"
#include "../serialization/component_propset_json.hpp"
#include "../util/platform.hpp"
#include "ObjectManager.hpp"

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace nw {

Trigger::Trigger()
    : Trigger{nw::kernel::global_allocator()}
{
}

Trigger::Trigger(nw::MemoryResource* allocator)
    : ObjectBase(allocator)
{
    set_handle(ObjectHandle{object_invalid, ObjectType::trigger});
}

bool Trigger::save(const std::filesystem::path& path, std::string_view format)
{
    bool result = false;
    if (format == "json") {
        nlohmann::json out;
        result = serialize(this, out, SerializationProfile::blueprint);
        if (result) {
            fs::path temp = fs::temp_directory_path() / path.filename();
            std::ofstream of{temp};
            of << std::setw(4) << out;
            of.close();
            result = move_file_safely(temp, path);
        }
    } else if (format == "gff") {
        GffBuilder out{serial_id};
        result = serialize(this, out.top, SerializationProfile::blueprint);
        if (result) {
            out.build();
            result = out.write_to(path);
        }
    } else {
        LOG_F(ERROR, "[objects] invalid format type: {}", format);
    }
    return result;
}

String Trigger::get_name_from_file(const std::filesystem::path& path)
{
    return preview_object_name_from_file(path, serial_id, object_type);
}

// == Trigger - Serialization - Gff ===========================================
// ============================================================================

bool deserialize(Trigger* obj, const GffStruct& archive, SerializationProfile profile)
{
    if (!obj) return false;

    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->deserialize_object_gff) {
        LOG_F(ERROR, "[trigger] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->deserialize_object_gff(obj, ObjectType::trigger, archive, profile);
}

bool serialize(const Trigger* obj, GffBuilderStruct& archive, SerializationProfile profile)
{
    if (!obj) return false;

    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->serialize_object_gff) {
        LOG_F(ERROR, "[trigger] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->serialize_object_gff(obj, ObjectType::trigger, archive, profile);
}

GffBuilder serialize(const Trigger* obj, SerializationProfile profile)
{
    GffBuilder out{"UTT"};
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    serialize(obj, out.top, profile);
    out.build();
    return out;
}

// == Trigger - Serialization - JSON ==========================================
// ============================================================================

bool deserialize(Trigger* obj, const nlohmann::json& archive, SerializationProfile profile)
{
    if (!obj) return false;

    auto result = object_from_component_propset_json(obj, archive, &kernel::runtime(), profile);
    if (!result) {
        LOG_F(ERROR, "trigger: component/propset JSON load failed: {}", result.error);
        return false;
    }

    return true;
}

bool serialize(const Trigger* obj, nlohmann::json& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    auto result = object_to_component_propset_json(obj, archive, &kernel::runtime(), profile);
    if (!result) {
        LOG_F(ERROR, "trigger: component/propset JSON save failed: {}", result.error);
        return false;
    }
    return true;
}

} // namespace nw
