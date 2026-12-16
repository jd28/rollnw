#pragma once

#include "../kernel/Memory.hpp"
#include "../objects/ObjectBase.hpp"
#include "../serialization/Serialization.hpp"
#include "../util/enum_flags.hpp"
#include "AreaMembership.hpp"
#include "Liquid.hpp"
#include "Weather.hpp"

#include <vector>

namespace nw {

struct Tileset;

enum struct AreaFlags : uint32_t {
    none = 0,             ///< Unspecified
    interior = 0x0001,    ///< Exterior if unset
    underground = 0x0002, ///< Above ground if unset
    natural = 0x0004,     ///< Urban if unset
};

DEFINE_ENUM_FLAGS(AreaFlags)

struct AreaScripts {
    AreaScripts() = default;

    bool from_json(const nlohmann::json& archive);
    nlohmann::json to_json() const;

    Resref on_enter;
    Resref on_exit;
    Resref on_heartbeat;
    Resref on_user_defined;
};

struct AreaWeather {
    bool operator==(const AreaWeather&) const = default;
    AreaWeather() = default;

    bool from_json(const nlohmann::json& archive);
    nlohmann::json to_json() const;

    int32_t chance_lightning = 0;
    int32_t chance_rain = 0;
    int32_t chance_snow = 0;
    uint32_t color_moon_ambient = 0;
    uint32_t color_moon_diffuse = 0;
    uint32_t color_moon_fog = 0;
    uint32_t color_sun_ambient = 0;
    uint32_t color_sun_diffuse = 0;
    uint32_t color_sun_fog = 0;
    float fog_clip_distance = 0.0f;
    int32_t wind_power = 0;

    uint8_t day_night_cycle = 0;
    uint8_t is_night = 0;
    uint8_t lighting_scheme = 0;
    uint8_t fog_moon_amount = 0;
    uint8_t moon_shadows = 0;
    uint8_t fog_sun_amount = 0;
    uint8_t sun_shadows = 0;
};

struct AreaTile {
    bool operator==(const AreaTile&) const = default;
    bool from_json(const nlohmann::json& archive);
    nlohmann::json to_json() const;

    int32_t id = 0;
    int32_t height = 0;
    int32_t orientation = 0;

    uint8_t animloop1 = 0;
    uint8_t animloop2 = 0;
    uint8_t animloop3 = 0;
    uint8_t mainlight1 = 0;
    uint8_t mainlight2 = 0;
    uint8_t srclight1 = 0;
    uint8_t srclight2 = 0;
    uint32_t liquid = 0;
};

// Area tiles are a dense, row-major width * height coordinate protocol. A
// void row keeps its coordinate and editing-plane height but contributes no
// render model, door hooks, or navigation geometry. Other negative IDs are
// invalid input.
inline constexpr int32_t kAreaTileVoidId = -1;

[[nodiscard]] constexpr bool area_tile_is_void(
    const AreaTile& tile) noexcept
{
    return tile.id == kAreaTileVoidId;
}

struct Area : public ObjectBase {
    Area();
    Area(MemoryResource* allocator);

    static constexpr int json_archive_version = 1;
    static constexpr ObjectType object_type = ObjectType::area;
    static constexpr ResourceType::type restype = ResourceType::caf;
    static constexpr StringView serial_id{"CAF"};

    // LCOV_EXCL_START
    virtual Area* as_area() override { return this; }
    virtual const Area* as_area() const override { return this; }
    // LCOV_EXCL_STOP

    virtual void clear() override;
    virtual bool instantiate() override;

    static String get_name_from_file(const std::filesystem::path& path);
    AreaScripts scripts;
    AreaWeather weather;
    std::vector<WeatherKey> weather_track;

    // [TODO] will maybe need to merge later on.
    Vector<Creature*> creatures;
    Vector<Door*> doors;
    Vector<Encounter*> encounters;
    Vector<Item*> items;
    Vector<Placeable*> placeables;
    Vector<Sound*> sounds;
    Vector<Store*> stores;
    Vector<Trigger*> triggers;
    Vector<Waypoint*> waypoints;
    // Runtime-only structural guards, indexed by area_membership_types. Direct
    // collection writes are initialization only; live edits use prepared batches.
    std::array<uint64_t, area_membership_types.size()> membership_revisions{1, 1, 1, 1, 1, 1, 1, 1, 1};
    String comments;
    Tileset* tileset = nullptr;
    Resref tileset_resref;
    Vector<AreaTile> tiles;

    int32_t creator_id = 0;
    AreaFlags flags;
    int32_t height = 0;
    int32_t id = 0;
    int32_t listen_check_mod = 0;
    int32_t spot_check_mod = 0;
    uint32_t version = 0;
    int32_t width = 0;

    uint16_t loadscreen = 0;

    uint8_t no_rest = 0;
    uint8_t pvp = 0;
    uint8_t shadow_opacity = 0;
    uint8_t skybox = 0;
};

// == Area - Serialization - Gff ==============================================
// ============================================================================

bool deserialize(AreaScripts& self, const GffStruct& archive);
bool deserialize(Area* obj, const GffStruct& are, const GffStruct& git, const GffStruct& gic);
bool deserialize(AreaTile& self, const GffStruct& archive);

// == Area - Serialization - JSON =============================================
// ============================================================================

bool deserialize(Area* obj, const nlohmann::json& caf);
bool deserialize(Area* obj, const nlohmann::json& are, const nlohmann::json& git, const nlohmann::json& gic);
void serialize(const Area* obj, nlohmann::json& archive);

} // namespace nw
