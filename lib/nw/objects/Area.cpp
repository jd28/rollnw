#include "Area.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/ProfileNativeSupport.hpp"
#include "../kernel/TilesetRegistry.hpp"
#include "../serialization/Gff.hpp"
#include "../serialization/GffBuilder.hpp"
#include "../serialization/component_propset_json.hpp"
#include "Creature.hpp"
#include "Door.hpp"
#include "Encounter.hpp"
#include "Item.hpp"
#include "ObjectManager.hpp"
#include "Placeable.hpp"
#include "Sound.hpp"
#include "Store.hpp"
#include "Trigger.hpp"
#include "Waypoint.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace nw {

// -- AreaScripts -------------------------------------------------------------

bool AreaScripts::from_json(const nlohmann::json& archive)
{
    try {
        archive.at("on_enter").get_to(on_enter);
        archive.at("on_exit").get_to(on_exit);
        archive.at("on_heartbeat").get_to(on_heartbeat);
        archive.at("on_user_defined").get_to(on_user_defined);
    } catch (const nlohmann::json::exception& e) {
        LOG_F(ERROR, "from_json exception {}", e.what());
        return false;
    }
    return true;
}

nlohmann::json AreaScripts::to_json() const
{
    nlohmann::json j;
    j["on_enter"] = on_enter;
    j["on_exit"] = on_exit;
    j["on_heartbeat"] = on_heartbeat;
    j["on_user_defined"] = on_user_defined;
    return j;
}

// -- AreaWeather -------------------------------------------------------------

bool AreaWeather::from_json(const nlohmann::json& archive)
{
    try {
        archive.at("chance_lightning").get_to(chance_lightning);
        archive.at("chance_rain").get_to(chance_rain);
        archive.at("chance_snow").get_to(chance_snow);
        archive.at("color_moon_ambient").get_to(color_moon_ambient);
        archive.at("color_moon_diffuse").get_to(color_moon_diffuse);
        archive.at("color_moon_fog").get_to(color_moon_fog);
        archive.at("color_sun_ambient").get_to(color_sun_ambient);
        archive.at("color_sun_diffuse").get_to(color_sun_diffuse);
        archive.at("color_sun_fog").get_to(color_sun_fog);
        archive.at("day_night_cycle").get_to(day_night_cycle);
        archive.at("fog_clip_distance").get_to(fog_clip_distance);
        archive.at("fog_moon_amount").get_to(fog_moon_amount);
        archive.at("fog_sun_amount").get_to(fog_sun_amount);
        archive.at("is_night").get_to(is_night);
        archive.at("lighting_scheme").get_to(lighting_scheme);
        archive.at("moon_shadows").get_to(moon_shadows);
        archive.at("sun_shadows").get_to(sun_shadows);
        archive.at("wind_power").get_to(wind_power);
    } catch (const nlohmann::json::exception& e) {
        LOG_F(ERROR, "from_json exception: {}", e.what());
        return false;
    }
    return true;
}

nlohmann::json AreaWeather::to_json() const
{
    nlohmann::json j;

    j["chance_lightning"] = chance_lightning;
    j["chance_rain"] = chance_rain;
    j["chance_snow"] = chance_snow;
    j["color_moon_ambient"] = color_moon_ambient;
    j["color_moon_diffuse"] = color_moon_diffuse;
    j["color_moon_fog"] = color_moon_fog;
    j["color_sun_ambient"] = color_sun_ambient;
    j["color_sun_diffuse"] = color_sun_diffuse;
    j["color_sun_fog"] = color_sun_fog;
    j["day_night_cycle"] = day_night_cycle;
    j["fog_clip_distance"] = fog_clip_distance;
    j["fog_moon_amount"] = fog_moon_amount;
    j["fog_sun_amount"] = fog_sun_amount;
    j["is_night"] = is_night;
    j["lighting_scheme"] = lighting_scheme;
    j["moon_shadows"] = moon_shadows;
    j["sun_shadows"] = sun_shadows;
    j["wind_power"] = wind_power;

    return j;
}

// -- Tile --------------------------------------------------------------------

bool AreaTile::from_json(const nlohmann::json& archive)
{
    try {
        archive.at("id").get_to(id);
        archive.at("height").get_to(height);
        archive.at("orientation").get_to(orientation);
        archive.at("animloop1").get_to(animloop1);
        archive.at("animloop2").get_to(animloop2);
        archive.at("animloop3").get_to(animloop3);
        archive.at("mainlight1").get_to(mainlight1);
        archive.at("mainlight2").get_to(mainlight2);
        archive.at("srclight1").get_to(srclight1);
        archive.at("srclight2").get_to(srclight2);
        liquid = 0;
        if (auto it = archive.find("liquid"); it != archive.end()) {
            if (!it->is_number_integer() || *it < 0 || *it > liquid_word_limit) { return false; }
            it->get_to(liquid);
            if (!valid_liquid(liquid) || (liquid && area_tile_is_void(*this))) { return false; }
        }
    } catch (const nlohmann::json::exception& e) {
        LOG_F(ERROR, "from_json exception: {}", e.what());
        return false;
    }
    return true;
}

nlohmann::json AreaTile::to_json() const
{
    nlohmann::json j;
    j["id"] = id;
    j["height"] = height;
    j["orientation"] = orientation;
    j["animloop1"] = animloop1;
    j["animloop2"] = animloop2;
    j["animloop3"] = animloop3;
    j["mainlight1"] = mainlight1;
    j["mainlight2"] = mainlight2;
    j["srclight1"] = srclight1;
    j["srclight2"] = srclight2;
    if (liquid) { j["liquid"] = liquid; }
    return j;
}

// -- Area --------------------------------------------------------------------

Area::Area()
    : Area(nw::kernel::global_allocator())
{
}

Area::Area(MemoryResource* allocator)
    : ObjectBase(allocator)
    , flags{AreaFlags::none}
{
    set_handle(ObjectHandle{object_invalid, ObjectType::area});
}

void Area::clear()
{
    const std::array counts{creatures.size(), doors.size(), encounters.size(), items.size(),
        placeables.size(), sounds.size(), stores.size(), triggers.size(), waypoints.size()};
    for (size_t i = 0; i < counts.size(); ++i) {
        // Destruction must not throw or wrap a guard back to an earlier value.
        if (counts[i] && membership_revisions[i] < UINT64_MAX) { ++membership_revisions[i]; }
    }
#define DESTROY_OBJECTS(thing)                           \
    for (auto* it : thing) {                             \
        if (it) {                                        \
            nw::kernel::objects().destroy(it->handle()); \
        }                                                \
    }
    DESTROY_OBJECTS(creatures);
    DESTROY_OBJECTS(doors);
    DESTROY_OBJECTS(encounters);
    DESTROY_OBJECTS(items);
    DESTROY_OBJECTS(placeables);
    DESTROY_OBJECTS(sounds);
    DESTROY_OBJECTS(stores);
    DESTROY_OBJECTS(triggers);
    DESTROY_OBJECTS(waypoints);
#undef DESTROY_OBJECTS
    creatures.clear();
    doors.clear();
    encounters.clear();
    items.clear();
    placeables.clear();
    sounds.clear();
    stores.clear();
    triggers.clear();
    waypoints.clear();
}

bool Area::instantiate()
{
    tileset = nw::kernel::tilesets().get(tileset_resref.view());
    if (!tileset) {
        throw std::runtime_error(fmt::format("invalid tileset: {}", tileset_resref.view()));
    }

    auto& components = nw::kernel::objects().components();
    const auto valid_members = [&components](const auto& members) {
        return std::ranges::all_of(members, [&components](const auto* object) {
            return object
                && components.find_spatial(object->handle()) != nullptr;
        });
    };
    if (handle().id == object_invalid
        || !valid_members(creatures)
        || !valid_members(doors)
        || !valid_members(encounters)
        || !valid_members(items)
        || !valid_members(placeables)
        || !valid_members(sounds)
        || !valid_members(stores)
        || !valid_members(triggers)
        || !valid_members(waypoints)) {
        LOG_F(ERROR, "area: cannot attach invalid or spatially incomplete members");
        return false;
    }
    const auto attach_members = [&components, area = handle().id](const auto& members) {
        for (const auto* object : members) {
            auto* spatial = components.find_spatial(object->handle());
            const ObjectID old_area = spatial->area;
            spatial->area = area;
            components.spatial_index().on_area_changed(old_area, area, object->handle(), spatial->position);
        }
    };
    attach_members(creatures);
    attach_members(doors);
    attach_members(encounters);
    attach_members(items);
    attach_members(placeables);
    attach_members(sounds);
    attach_members(stores);
    attach_members(triggers);
    attach_members(waypoints);
    const ObjectID area_id = handle().id;
    reindex_area_spatials(components, std::span{&area_id, 1});
    return true;
}

String Area::get_name_from_file(const std::filesystem::path& path)
{
    return preview_object_name_from_file(path, "ARE", object_type);
}

// == Area - Serialization - Gff ==============================================
// ============================================================================

bool deserialize(AreaScripts& self, const GffStruct& archive)
{
    return archive.get_to("OnEnter", self.on_enter)
        && archive.get_to("OnExit", self.on_exit)
        && archive.get_to("OnHeartbeat", self.on_heartbeat)
        && archive.get_to("OnUserDefined", self.on_user_defined);
}

bool deserialize(AreaWeather& self, const GffStruct& archive)
{
    archive.get_to("ChanceLightning", self.chance_lightning);
    archive.get_to("ChanceRain", self.chance_rain);
    archive.get_to("ChanceSnow", self.chance_snow);
    archive.get_to("MoonAmbientColor", self.color_moon_ambient);
    archive.get_to("MoonDiffuseColor", self.color_moon_diffuse);
    archive.get_to("MoonFogColor", self.color_moon_fog);
    archive.get_to("SunAmbientColor", self.color_sun_ambient);
    archive.get_to("SunDiffuseColor", self.color_sun_diffuse);
    archive.get_to("SunFogColor", self.color_sun_fog);
    archive.get_to("FogClipDist", self.fog_clip_distance);
    archive.get_to("WindPower", self.wind_power);

    archive.get_to("DayNightCycle", self.day_night_cycle);
    archive.get_to("IsNight", self.is_night);
    archive.get_to("LightingScheme", self.lighting_scheme);
    archive.get_to("MoonFogAmount", self.fog_moon_amount);
    archive.get_to("MoonShadows", self.moon_shadows);
    archive.get_to("SunFogAmount", self.fog_sun_amount);
    archive.get_to("SunShadows", self.sun_shadows);

    return true;
}

bool deserialize(AreaTile& self, const GffStruct& archive)
{
    self.liquid = 0;
    return archive.get_to("Tile_ID", self.id)
        && archive.get_to("Tile_Height", self.height)
        && archive.get_to("Tile_Orientation", self.orientation)
        && archive.get_to("Tile_AnimLoop1", self.animloop1)
        && archive.get_to("Tile_AnimLoop2", self.animloop2)
        && archive.get_to("Tile_AnimLoop3", self.animloop3)
        && archive.get_to("Tile_MainLight1", self.mainlight1)
        && archive.get_to("Tile_MainLight2", self.mainlight2)
        && archive.get_to("Tile_SrcLight1", self.srclight1)
        && archive.get_to("Tile_SrcLight2", self.srclight2);
}

bool deserialize(Area* obj, const GffStruct& are, const GffStruct& git, const GffStruct& gic)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    if (const auto* hooks = active_legacy_gff_hooks(); hooks && hooks->deserialize_area_header_gff) {
        hooks->deserialize_area_header_gff(*obj, are);
    } else {
        LOG_F(ERROR, "[area] legacy GFF compatibility profile is not registered");
        return false;
    }
    nw::kernel::objects().components().deserialize_spatial(obj->handle(), are, SerializationProfile::any);
    nw::kernel::objects().components().deserialize_locals(obj->handle(), are);
    deserialize(obj->scripts, are);
    deserialize(obj->weather, are);
    obj->weather_track.clear();
    gic.get_to("Comment", obj->comments, false);

#define GIT_LIST(name, holder, type)                                                 \
    do {                                                                             \
        auto st = git[name];                                                         \
        const auto comments = gic.valid() ? std::optional{gic[name]} : std::nullopt; \
        auto sz = st.size();                                                         \
        holder.reserve(sz);                                                          \
        for (size_t i = 0; i < sz; ++i) {                                            \
            auto o = nw::kernel::objects().load_instance<type>(st[i]);               \
            if (o) {                                                                 \
                if (comments && i < comments->size()) {                              \
                    (*comments)[i].get_to("Comment", o->comment, false);             \
                }                                                                    \
                holder.push_back(o);                                                 \
            } else {                                                                 \
                LOG_F(WARNING, "Something dreadfully wrong.");                       \
            }                                                                        \
        }                                                                            \
    } while (0)

    GIT_LIST("Creature List", obj->creatures, Creature);
    GIT_LIST("Door List", obj->doors, Door);
    GIT_LIST("Encounter List", obj->encounters, Encounter);
    GIT_LIST("List", obj->items, Item);
    GIT_LIST("Placeable List", obj->placeables, Placeable);
    GIT_LIST("SoundList", obj->sounds, Sound);
    GIT_LIST("StoreList", obj->stores, Store);
    GIT_LIST("TriggerList", obj->triggers, Trigger);
    GIT_LIST("WaypointList", obj->waypoints, Waypoint);

#undef GIT_LIST

    are.get_to("Name", obj->name);

    auto st = are["Tile_List"];
    size_t sz = st.size();
    obj->tiles.resize(sz);
    for (size_t i = 0; i < sz; ++i) {
        deserialize(obj->tiles[i], st[i]);
    }
    are.get_to("Tileset", obj->tileset_resref);

    are.get_to("Flags", obj->flags);
    are.get_to("Height", obj->height);
    are.get_to("ID", obj->id);
    are.get_to("ModListenCheck", obj->listen_check_mod);
    are.get_to("ModSpotCheck", obj->spot_check_mod);
    are.get_to("Version", obj->version);
    are.get_to("Width", obj->width);

    are.get_to("LoadScreenID", obj->loadscreen);

    are.get_to("NoRest", obj->no_rest);
    are.get_to("PlayerVsPlayer", obj->pvp);
    are.get_to("ShadowOpacity", obj->shadow_opacity);
    are.get_to("SkyBox", obj->skybox);

    return true;
}

// == Area - Serialization - JSON =============================================
// ============================================================================

bool deserialize(Area* obj, const nlohmann::json& caf)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }
    return deserialize(obj, caf, caf, caf);
}

bool deserialize(Area* obj, const nlohmann::json& are,
    const nlohmann::json& git, const nlohmann::json& gic)
{
    if (!obj) {
        throw std::runtime_error("unable to serialize null object");
    }

    // [TODO] Load this..
    ROLLNW_UNUSED(gic);

#define OBJECT_LIST_FROM_JSON(holder, type)                              \
    do {                                                                 \
        auto& arr = git.at(#holder);                                     \
        size_t sz = arr.size();                                          \
        obj->holder.reserve(sz);                                         \
        for (size_t i = 0; i < sz; ++i) {                                \
            auto ob = nw::kernel::objects().load_instance<type>(arr[i]); \
            if (ob) {                                                    \
                obj->holder.push_back(ob);                               \
            } else {                                                     \
                LOG_F(WARNING, "Something dreadfully wrong.");           \
            }                                                            \
        }                                                                \
    } while (0)

    try {
        const auto object = are.find("object");
        if (object == are.end() || !object->is_object()) {
            LOG_F(ERROR, "area JSON missing object section");
            return false;
        }
        if (!object_header_from_json(*obj, *object, SerializationProfile::any, ObjectType::area)) {
            return false;
        }

        const auto components_json = are.find("components");
        if (components_json == are.end() || !components_json->is_object()) {
            LOG_F(ERROR, "area JSON missing components section");
            return false;
        }
        auto& components = nw::kernel::objects().components();
        if (!components.from_json_spatial(obj->handle(), *components_json, SerializationProfile::any)
            || !components.from_json_locals(obj->handle(), *components_json)) {
            return false;
        }

        obj->scripts.from_json(are.at("scripts"));
        if (!obj->weather.from_json(are.at("weather"))) { return false; }
        obj->weather_track.clear();
        if (const auto it = are.find("weather_track"); it != are.end()) {
            if (!it->is_array() || it->size() > max_weather_keys) {
                LOG_F(ERROR, "Invalid area weather track length");
                return false;
            }
            obj->weather_track.reserve(it->size());
            for (const auto& row : *it) {
                obj->weather_track.push_back({row.at("seconds").get<float>(),
                    {row.value("rain", 0.0f), row.value("snow", 0.0f),
                        row.value("wind_x", 0.0f), row.value("wind_y", 0.0f),
                        row.value("cloud_cover", 0.0f), row.value("haze", 0.0f),
                        row.value("lightning", 0.0f), row.value("wetness", 0.0f)}});
            }
            if (!valid_weather_keys(obj->weather_track)) {
                LOG_F(ERROR, "Invalid area weather channel or duration");
                return false;
            }
        }

        OBJECT_LIST_FROM_JSON(creatures, Creature);
        OBJECT_LIST_FROM_JSON(doors, Door);
        OBJECT_LIST_FROM_JSON(encounters, Encounter);
        OBJECT_LIST_FROM_JSON(items, Item);
        OBJECT_LIST_FROM_JSON(placeables, Placeable);
        OBJECT_LIST_FROM_JSON(sounds, Sound);
        OBJECT_LIST_FROM_JSON(stores, Store);
        OBJECT_LIST_FROM_JSON(triggers, Trigger);
        OBJECT_LIST_FROM_JSON(waypoints, Waypoint);

        are.at("comments").get_to(obj->comments);
        are.at("name").get_to(obj->name);

        auto& ts = are.at("tiles");
        obj->tiles.resize(ts.size());
        for (size_t i = 0; i < ts.size(); ++i) {
            if (!obj->tiles[i].from_json(ts[i])) { return false; }
        }
        are.at("tileset").get_to(obj->tileset_resref);

        are.at("creator_id").get_to(obj->creator_id);
        are.at("flags").get_to(obj->flags);
        are.at("height").get_to(obj->height);
        are.at("id").get_to(obj->id);
        are.at("listen_check_mod").get_to(obj->listen_check_mod);
        are.at("spot_check_mod").get_to(obj->spot_check_mod);
        are.at("version").get_to(obj->version);
        are.at("width").get_to(obj->width);

        are.at("loadscreen").get_to(obj->loadscreen);

        are.at("no_rest").get_to(obj->no_rest);
        are.at("pvp").get_to(obj->pvp);
        are.at("shadow_opacity").get_to(obj->shadow_opacity);
        are.at("skybox").get_to(obj->skybox);

    } catch (const nlohmann::json::exception& e) {
        LOG_F(ERROR, "from_json exception: {}", e.what());
        return false;
    }
    return true;

#undef OBJECT_LIST_FROM_JSON
}

namespace {

void serialize_area_object_propset_component_json(const ObjectBase* obj, nlohmann::json& out)
{
    auto result = object_to_component_propset_json(
        obj,
        out,
        &nw::kernel::runtime(),
        SerializationProfile::instance);
    if (result) { return; }

    LOG_F(ERROR, "area JSON: failed to serialize object type {} through propset/component JSON: {}",
        int(result.object_type), result.error);
    throw std::runtime_error(result.error);
}

} // namespace

#define OBJECT_LIST_TO_JSON(name)                                 \
    do {                                                          \
        auto& ref = archive[#name] = nlohmann::json::array();     \
        for (const auto ob : obj->name) {                         \
            nlohmann::json j2;                                    \
            serialize_area_object_propset_component_json(ob, j2); \
            ref.push_back(j2);                                    \
        }                                                         \
    } while (0)

void serialize(const Area* obj, nlohmann::json& archive)
{
    if (!obj) return;

    archive["$type"] = "CAF";
    archive["$version"] = Area::json_archive_version;

    archive["object"] = object_header_to_json(*obj, SerializationProfile::any, ObjectType::area);
    auto& components = archive["components"] = nlohmann::json::object();
    nw::kernel::objects().components().to_json_spatial(obj->handle(), components, SerializationProfile::any);
    nw::kernel::objects().components().to_json_locals(obj->handle(), components, SerializationProfile::any);
    archive["weather"] = obj->weather.to_json();
    archive.erase("weather_track");
    if (!valid_weather_keys(obj->weather_track)) {
        throw std::runtime_error("Invalid area weather track");
    }
    for (const auto& [seconds, state] : obj->weather_track) {
        archive["weather_track"].push_back({{"seconds", seconds},
            {"rain", state.rain}, {"snow", state.snow}, {"wind_x", state.wind_x}, {"wind_y", state.wind_y},
            {"cloud_cover", state.cloud_cover}, {"haze", state.haze},
            {"lightning", state.lightning}, {"wetness", state.wetness}});
    }
    archive["scripts"] = obj->scripts.to_json();

    OBJECT_LIST_TO_JSON(creatures);
    OBJECT_LIST_TO_JSON(doors);
    OBJECT_LIST_TO_JSON(encounters);
    OBJECT_LIST_TO_JSON(items);
    OBJECT_LIST_TO_JSON(placeables);
    OBJECT_LIST_TO_JSON(sounds);
    OBJECT_LIST_TO_JSON(stores);
    OBJECT_LIST_TO_JSON(triggers);
    OBJECT_LIST_TO_JSON(waypoints);

    archive["comments"] = obj->comments;
    archive["name"] = obj->name;

    auto& ts = archive["tiles"] = nlohmann::json::array();
    for (const auto& tile : obj->tiles) {
        ts.push_back(tile.to_json());
    }

    archive["tileset"] = obj->tileset_resref;

    archive["creator_id"] = obj->creator_id;
    archive["flags"] = obj->flags;
    archive["height"] = obj->height;
    archive["id"] = obj->id;
    archive["listen_check_mod"] = obj->listen_check_mod;
    archive["spot_check_mod"] = obj->spot_check_mod;
    archive["version"] = obj->version;
    archive["width"] = obj->width;

    archive["loadscreen"] = obj->loadscreen;

    archive["no_rest"] = obj->no_rest;
    archive["pvp"] = obj->pvp;
    archive["shadow_opacity"] = obj->shadow_opacity;
    archive["skybox"] = obj->skybox;
}

#undef OBJECT_LIST_TO_JSON

} // namespace nw
