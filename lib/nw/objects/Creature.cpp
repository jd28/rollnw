#include "Creature.hpp"

#include "../kernel/ProfileNativeSupport.hpp"
#include "../kernel/TwoDACache.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/GffBuilder.hpp"
#include "../serialization/component_propset_json.hpp"
#include "../util/platform.hpp"
#include "../util/profile.hpp"
#include "ObjectManager.hpp"

#include <nlohmann/json.hpp>

#include <chrono>

namespace fs = std::filesystem;

namespace nw {

Creature::Creature()
    : Creature(nw::kernel::global_allocator())
{
}

Creature::Creature(nw::MemoryResource* allocator)
    : ObjectBase(allocator)
    , equipment{this}
{
    set_handle(ObjectHandle{object_invalid, ObjectType::creature});
}

Creature::~Creature()
{
    equipment.destroy();
    if (auto* objects = nw::kernel::services().get_mut<ObjectManager>()) {
        objects->components().remove_inventory(*this);
    }
}

Inventory& Creature::inventory()
{
    return *nw::kernel::objects().components().get_or_create_inventory(*this, 6, 6, 10);
}

const Inventory& Creature::inventory() const
{
    return const_cast<Creature*>(this)->inventory();
}

void Creature::clear()
{
    equipment.destroy();
    ObjectBase::clear();

    instantiated_ = false;
}

bool Creature::instantiate()
{
    NW_PROFILE_SCOPE_N("Creature::instantiate");
    if (instantiated_) return true;

    auto t0 = std::chrono::high_resolution_clock::now();
    bool inventory_instantiated = true;
    if (auto* inventory = nw::kernel::objects().components().find_inventory(*this)) {
        inventory_instantiated = inventory->instantiate();
    }
    instantiated_ = (inventory_instantiated && equipment.instantiate());
    auto t1 = std::chrono::high_resolution_clock::now();

    instantiated_ = instantiated_ && nw::kernel::objects().run_instantiate_callback(this);
    auto t2 = std::chrono::high_resolution_clock::now();

    auto inv_equip_us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    auto callback_us = std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count();
    NW_PROFILE_PLOT("nw.creature.instantiate.inv_equip_us", inv_equip_us);
    NW_PROFILE_PLOT("nw.creature.instantiate.callback_us", callback_us);

    return instantiated_;
}

String Creature::get_name_from_file(const std::filesystem::path& path)
{
    return preview_object_name_from_file(path, serial_id, object_type);
}

bool Creature::save(const std::filesystem::path& path, std::string_view format)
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

// == Creature - Serialization - Gff ==========================================
// ============================================================================

bool deserialize(Creature* obj, const GffStruct& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->deserialize_object_gff) {
        LOG_F(ERROR, "[creature] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->deserialize_object_gff(obj, ObjectType::creature, archive, profile);
}

bool serialize(const Creature* obj, GffBuilderStruct& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->serialize_object_gff) {
        LOG_F(ERROR, "[creature] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->serialize_object_gff(obj, ObjectType::creature, archive, profile);
}

GffBuilder serialize(const Creature* obj, SerializationProfile profile)
{
    GffBuilder out{Creature::serial_id};
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }
    serialize(obj, out.top, profile);
    out.build();
    return out;
}

// == Creature - Serialization - JSON =========================================
// ============================================================================

bool deserialize(Creature* obj, const nlohmann::json& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    auto result = object_from_component_propset_json(obj, archive, &kernel::runtime(), profile);
    if (!result) {
        LOG_F(ERROR, "[creature] component/propset JSON load failed: {}", result.error);
        return false;
    }

    return true;
}

bool serialize(const Creature* obj, nlohmann::json& archive, SerializationProfile profile)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    auto result = object_to_component_propset_json(obj, archive, &kernel::runtime(), profile);
    if (!result) {
        LOG_F(ERROR, "[creature] component/propset JSON save failed: {}", result.error);
        return false;
    }

    return true;
}

} // namespace nw
