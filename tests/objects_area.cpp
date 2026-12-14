#include <gtest/gtest.h>

#include "nwn1_script_test_helpers.hpp"
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Location.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/gff_conversion.hpp>

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

int32_t creature_ability_score_from_script(const nw::Creature* creature, nw::Ability ability, bool base = false)
{
    if (!creature || ability == nw::Ability::invalid()) { return 0; }

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nwn1::bridge::make_object_arg(creature->handle()));
    args.push_back(nw::smalls::Value::make_int(*ability));
    args.push_back(nw::smalls::Value::make_bool(base));
    return nwn1::bridge::call_nwn1_module_int("nwn1.creature", "get_ability_score", args).value_or(0);
}

} // namespace

TEST(Area, GffDeserialize)
{
    auto name = nw::Area::get_name_from_file(fs::path("test_data/user/development/test_area.are"));
    EXPECT_EQ(name, "test_area");

    auto ent = nw::kernel::objects().make<nw::Area>();
    nw::Gff are{"test_data/user/development/test_area.are"};
    EXPECT_TRUE(are.valid());
    nw::Gff git{"test_data/user/development/test_area.git"};
    EXPECT_TRUE(git.valid());
    nw::Gff gic{"test_data/user/development/test_area.gic"};
    EXPECT_TRUE(gic.valid());

    const auto encounter_list = git.toplevel()["Encounter List"];
    ASSERT_EQ(encounter_list.size(), 1);
    glm::vec3 encounter_anchor{};
    ASSERT_TRUE(encounter_list[0].get_to("XPosition", encounter_anchor.x, false));
    ASSERT_TRUE(encounter_list[0].get_to("YPosition", encounter_anchor.y, false));
    ASSERT_TRUE(encounter_list[0].get_to("ZPosition", encounter_anchor.z, false));

    deserialize(ent, are.toplevel(), git.toplevel(), gic.toplevel());

    EXPECT_EQ(ent->tileset_resref, "ttf02");
    EXPECT_TRUE(!(ent->flags & nw::AreaFlags::interior));
    EXPECT_TRUE(!(ent->flags & nw::AreaFlags::natural));
    EXPECT_GT(ent->tiles.size(), 0);
    EXPECT_EQ(ent->tiles[0].id, 68);
    EXPECT_EQ(ent->height, 16);
    EXPECT_EQ(ent->width, 16);

    EXPECT_TRUE(ent->creatures.size() > 0);
    EXPECT_EQ(ent->creatures[0]->resref, "test_creature");
    EXPECT_EQ(creature_ability_score_from_script(ent->creatures[0], nw::Ability::make(0), true), 20);

    size_t comment_count = 0;
    const auto count_comments = [&comment_count](const auto& objects) {
        for (const auto* object : objects) {
            comment_count += object && !object->comment.empty();
        }
    };
    count_comments(ent->creatures);
    count_comments(ent->doors);
    count_comments(ent->encounters);
    count_comments(ent->items);
    count_comments(ent->placeables);
    count_comments(ent->sounds);
    count_comments(ent->stores);
    count_comments(ent->triggers);
    count_comments(ent->waypoints);
    EXPECT_GT(comment_count, 0);

    ASSERT_EQ(ent->encounters.size(), encounter_list.size());
    const auto* encounter_spatial = nw::kernel::objects().components().find_spatial(ent->encounters[0]->handle());
    ASSERT_NE(encounter_spatial, nullptr);
    EXPECT_EQ(encounter_spatial->position, encounter_anchor);

    ASSERT_TRUE(ent->instantiate());
    const auto expect_area_members = [ent](const auto& objects) {
        for (const auto* object : objects) {
            ASSERT_NE(object, nullptr);
            const auto* spatial
                = nw::kernel::objects().components().find_spatial(
                    object->handle());
            ASSERT_NE(spatial, nullptr);
            EXPECT_EQ(spatial->area, ent->handle().id);
        }
    };
    expect_area_members(ent->creatures);
    expect_area_members(ent->doors);
    expect_area_members(ent->encounters);
    expect_area_members(ent->items);
    expect_area_members(ent->placeables);
    expect_area_members(ent->sounds);
    expect_area_members(ent->stores);
    expect_area_members(ent->triggers);
    expect_area_members(ent->waypoints);
}

TEST(Area, JsonSerializesSubobjectsAsPropsetsComponents)
{
    auto ent = new nw::Area;
    nw::Gff are{"test_data/user/development/test_area.are"};
    EXPECT_TRUE(are.valid());
    nw::Gff git{"test_data/user/development/test_area.git"};
    EXPECT_TRUE(git.valid());
    nw::Gff gic{"test_data/user/development/test_area.gic"};
    EXPECT_TRUE(gic.valid());

    deserialize(ent, are.toplevel(), git.toplevel(), gic.toplevel());

    nlohmann::json j;
    nw::serialize(ent, j);

    EXPECT_EQ(j.at("$type"), "CAF");
    EXPECT_FALSE(j.contains("common"));
    EXPECT_TRUE(j.contains("object"));
    EXPECT_TRUE(j.contains("components"));
    EXPECT_TRUE(j.at("components").contains("locals"));
    ASSERT_TRUE(j.contains("creatures"));
    ASSERT_FALSE(j.at("creatures").empty());

    const auto& creature = j.at("creatures").at(0);
    EXPECT_FALSE(creature.contains("$type"));
    EXPECT_FALSE(creature.contains("$version"));
    EXPECT_TRUE(creature.contains("components"));
    EXPECT_TRUE(creature.contains("nwn1.propsets.CreatureDescriptor"));
    EXPECT_TRUE(creature.contains("nwn1.propsets.CreatureStats"));

    for (const char* list : {
             "creatures",
             "doors",
             "encounters",
             "items",
             "placeables",
             "sounds",
             "stores",
             "triggers",
             "waypoints",
         }) {
        ASSERT_TRUE(j.contains(list)) << list;
        ASSERT_TRUE(j.at(list).is_array()) << list;
        for (const auto& embedded : j.at(list)) {
            EXPECT_FALSE(embedded.contains("$type")) << list;
            EXPECT_FALSE(embedded.contains("$version")) << list;
            EXPECT_TRUE(embedded.contains("components")) << list;
        }
    }

    const auto count_json_comments = [](const nlohmann::json& archive) {
        size_t count = 0;
        for (const char* list : {
                 "creatures",
                 "doors",
                 "encounters",
                 "items",
                 "placeables",
                 "sounds",
                 "stores",
                 "triggers",
                 "waypoints",
             }) {
            for (const auto& embedded : archive.at(list)) {
                count += embedded.at("object").value("comment", "").empty() ? 0 : 1;
            }
        }
        return count;
    };
    EXPECT_GT(count_json_comments(j), 0);

    EXPECT_FALSE(j.contains("weather_track"));
    ent->weather_track = {{4, {.cloud_cover = 0.7f}},
        {15, {.rain = 0.8f, .wind_y = -1, .haze = 0.55f, .wetness = 1}}};
    nw::serialize(ent, j);
    auto roundtrip = new nw::Area;
    ASSERT_TRUE(nw::deserialize(roundtrip, j));
    EXPECT_EQ(roundtrip->weather_track, ent->weather_track);
    ASSERT_FALSE(roundtrip->creatures.empty());
    EXPECT_EQ(roundtrip->creatures[0]->resref, "test_creature");

    nlohmann::json roundtrip_json;
    nw::serialize(roundtrip, roundtrip_json);

    const auto& roundtrip_creature = roundtrip_json.at("creatures").at(0);
    EXPECT_FALSE(roundtrip_creature.contains("$type"));
    EXPECT_FALSE(roundtrip_creature.contains("$version"));
    EXPECT_TRUE(roundtrip_creature.contains("object"));
    EXPECT_TRUE(roundtrip_creature.at("object").contains("resref"));
    EXPECT_TRUE(roundtrip_creature.contains("components"));
    EXPECT_FALSE(roundtrip_creature.at("components").contains("resref"));
    EXPECT_TRUE(roundtrip_creature.contains("nwn1.propsets.CreatureDescriptor"));
    EXPECT_TRUE(roundtrip_creature.contains("nwn1.propsets.CreatureStats"));
    EXPECT_EQ(count_json_comments(roundtrip_json), count_json_comments(j));
}

TEST(Location, DeserializeGitBareCoordinates)
{
    fs::create_directories("tmp");

    constexpr float bearing = 1.25f;
    nw::GffBuilder out{"GFF"};
    out.top.add_field("Area", uint32_t{42})
        .add_field("X", 12.5f)
        .add_field("Y", 34.25f)
        .add_field("Z", -0.5f)
        .add_field("Bearing", bearing);
    out.build();
    ASSERT_TRUE(out.write_to("tmp/location_bare_coordinates.gff"));

    nw::Gff in{"tmp/location_bare_coordinates.gff"};
    ASSERT_TRUE(in.valid());

    nw::Location loc;
    EXPECT_TRUE(deserialize(loc, in.toplevel(), nw::SerializationProfile::instance));
    EXPECT_EQ(loc.area, nw::ObjectID{42});
    EXPECT_FLOAT_EQ(loc.position.x, 12.5f);
    EXPECT_FLOAT_EQ(loc.position.y, 34.25f);
    EXPECT_FLOAT_EQ(loc.position.z, -0.5f);
    EXPECT_FLOAT_EQ(loc.orientation.x, std::cos(bearing));
    EXPECT_FLOAT_EQ(loc.orientation.y, std::sin(bearing));
    EXPECT_FLOAT_EQ(loc.orientation.z, 0.0f);
}

TEST(Location, DeserializeGitBareCoordinatesWithoutArea)
{
    fs::create_directories("tmp");

    constexpr float bearing = 0.75f;
    nw::GffBuilder out{"GFF"};
    out.top.add_field("TemplateResRef", nw::Resref{"plc_test"})
        .add_field("Tag", nw::String{"plc_test"})
        .add_field("X", 97.0f)
        .add_field("Y", 139.0f)
        .add_field("Z", 0.25f)
        .add_field("Bearing", bearing);
    out.build();
    ASSERT_TRUE(out.write_to("tmp/common_bare_coordinates_no_area.gff"));

    nw::Gff in{"tmp/common_bare_coordinates_no_area.gff"};
    ASSERT_TRUE(in.valid());

    nw::Location loc;
    EXPECT_TRUE(deserialize(loc, in.toplevel(), nw::SerializationProfile::instance));
    EXPECT_EQ(loc.area, nw::object_invalid);
    EXPECT_FLOAT_EQ(loc.position.x, 97.0f);
    EXPECT_FLOAT_EQ(loc.position.y, 139.0f);
    EXPECT_FLOAT_EQ(loc.position.z, 0.25f);
    EXPECT_FLOAT_EQ(loc.orientation.x, std::cos(bearing));
    EXPECT_FLOAT_EQ(loc.orientation.y, std::sin(bearing));
    EXPECT_FLOAT_EQ(loc.orientation.z, 0.0f);
}

TEST(Location, DeserializeGitCoordinatesWithoutOrientation)
{
    fs::create_directories("tmp");

    nw::GffBuilder out{"GFF"};
    out.top.add_field("XPosition", 12.5f)
        .add_field("YPosition", 34.25f)
        .add_field("ZPosition", -0.5f);
    out.build();
    ASSERT_TRUE(out.write_to("tmp/location_without_orientation.gff"));

    nw::Gff gff{"tmp/location_without_orientation.gff"};
    ASSERT_TRUE(gff.valid());

    nw::Location location;
    ASSERT_TRUE(nw::deserialize(location, gff.toplevel(), nw::SerializationProfile::instance));
    EXPECT_EQ(location.position, glm::vec3(12.5f, 34.25f, -0.5f));
    EXPECT_EQ(location.orientation, glm::vec3(0.0f));
}
