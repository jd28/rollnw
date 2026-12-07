#include "Placeable.hpp"

#include "../kernel/ProfileNativeSupport.hpp"
#include "../serialization/component_propset_json.hpp"
#include "ObjectManager.hpp"

#include "../kernel/Kernel.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/GffBuilder.hpp"
#include "../util/platform.hpp"

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace nw {

Placeable::Placeable()
    : Placeable(nw::kernel::global_allocator())
{
}

Placeable::Placeable(MemoryResource* allocator)
    : ObjectBase(allocator)
{
    set_handle(ObjectHandle{object_invalid, ObjectType::placeable});
}

Placeable::~Placeable()
{
    if (auto* objects = nw::kernel::services().get_mut<ObjectManager>()) {
        objects->components().remove_inventory(*this);
    }
}

Inventory& Placeable::inventory()
{
    return *nw::kernel::objects().components().get_or_create_inventory(*this, 6, 6, 10);
}

const Inventory& Placeable::inventory() const
{
    return const_cast<Placeable*>(this)->inventory();
}

void Placeable::clear()
{
    ObjectBase::clear();

    instantiated_ = false;
}

bool Placeable::instantiate()
{
    if (instantiated_) return true;
    if (auto* inventory = nw::kernel::objects().components().find_inventory(*this)) {
        instantiated_ = inventory->instantiate();
    } else {
        instantiated_ = true;
    }
    instantiated_ = instantiated_ && nw::kernel::objects().run_instantiate_callback(this);
    return instantiated_;
}

bool Placeable::save(const std::filesystem::path& path, std::string_view format)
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

String Placeable::get_name_from_file(const std::filesystem::path& path)
{
    return preview_object_name_from_file(path, serial_id, object_type);
}

// == Placeable - Serialization - Gff =========================================
// ============================================================================

bool deserialize(Placeable* obj, const GffStruct& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->deserialize_object_gff) {
        LOG_F(ERROR, "[placeable] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->deserialize_object_gff(obj, ObjectType::placeable, archive, profile);
}

bool serialize(const Placeable* obj, GffBuilderStruct& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->serialize_object_gff) {
        LOG_F(ERROR, "[placeable] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->serialize_object_gff(obj, ObjectType::placeable, archive, profile);
}

GffBuilder serialize(const Placeable* obj, SerializationProfile profile)
{
    GffBuilder out{"UTP"};
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    serialize(obj, out.top, profile);
    out.build();
    return out;
}

// == Placeable - Serialization - JSON ========================================
// ============================================================================

bool deserialize(Placeable* obj, const nlohmann::json& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    auto result = object_from_component_propset_json(obj, archive, &kernel::runtime(), profile);
    if (!result) {
        LOG_F(ERROR, "[placeable] component/propset JSON load failed: {}", result.error);
        return false;
    }

    return true;
}

bool serialize(const Placeable* obj, nlohmann::json& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    auto result = object_to_component_propset_json(obj, archive, &kernel::runtime(), profile);
    if (!result) {
        LOG_F(ERROR, "[placeable] component/propset JSON save failed: {}", result.error);
        return false;
    }

    return true;
}

} // namespace nw
