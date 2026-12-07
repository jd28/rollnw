#include "Player.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/ProfileNativeSupport.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/GffBuilder.hpp"
#include "../util/platform.hpp"

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace nw {

Player::Player()
    : Player{nw::kernel::global_allocator()}
{
}

Player::Player(nw::MemoryResource* allocator)
    : Creature(allocator)
{
}

bool Player::save(const std::filesystem::path& path, std::string_view format)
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
// == Player - Serialization - Gff ============================================
// ============================================================================

GffBuilder serialize(const Player* obj)
{
    GffBuilder result{"BIC"};
    serialize(obj, result.top);
    return result;
}

bool serialize(const Player* obj, GffBuilderStruct& archive)
{
    if (!obj) { return false; }
    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->serialize_object_gff) {
        LOG_F(ERROR, "[player] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->serialize_object_gff(obj, ObjectType::player, archive, SerializationProfile::instance);
}

bool deserialize(Player* obj, const GffStruct& archive)
{
    if (!obj) { return false; }
    const auto* hooks = active_legacy_gff_hooks();
    if (!hooks || !hooks->deserialize_object_gff) {
        LOG_F(ERROR, "[player] legacy GFF compatibility profile is not registered");
        return false;
    }
    return hooks->deserialize_object_gff(obj, ObjectType::player, archive, SerializationProfile::instance);
}

// == Player - Serialization - JSON ===========================================
// ============================================================================

bool deserialize(Player* obj, const nlohmann::json& archive)
{
    return deserialize(obj->as_creature(), archive, SerializationProfile::instance);
}

bool serialize(const Player* obj, nlohmann::json& archive)
{
    return serialize(obj->as_creature(), archive, SerializationProfile::instance);
}

} // namespace nw
