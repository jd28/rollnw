#include "server_information_record_fixtures.hpp"
#include "server_view_fixtures.hpp"
#include <nw/server/browser_protocol.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/server/workspace_compression.hpp>
#include <nw/server/workspace_protocol.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <type_traits>

namespace {
using namespace nw;
using namespace nw::server;

ObjectHandle handle(ObjectType type, uint32_t id)
{
    return ObjectHandle::from_ull((static_cast<uint64_t>(type) << 56) | (uint64_t{1} << 32) | id);
}

TEST(ViewProtocol, ObjectVisualsRoundTripSharedRowsAndRejectMalformedBatchesAtomically)
{
    const auto source = view_test::object_visuals();
    std::string error, wire;
    ASSERT_TRUE(encode_object_visuals({&source, 1}, {&wire, 1}, error)) << error;
    ObjectVisualSnapshot decoded;
    std::string_view bytes = wire;
    ASSERT_TRUE(decode_object_visuals({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    EXPECT_EQ(static_cast<uint8_t>(wire[6]), 19);
    for (size_t size = 0; size < wire.size(); ++size) {
        bytes = std::string_view{wire}.substr(0, size);
        EXPECT_FALSE(decode_object_visuals({&bytes, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, source);
    }
    auto malformed = wire + "x";
    bytes = malformed;
    EXPECT_FALSE(decode_object_visuals({&bytes, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded, source);
    malformed = wire;
    malformed[7] = 2; // Reserved flags.
    bytes = malformed;
    EXPECT_FALSE(decode_object_visuals({&bytes, 1}, {&decoded, 1}, error));
    auto invalid = source;
    invalid.scope = handle(ObjectType::module, 9);
    EXPECT_FALSE(encode_object_visuals({&invalid, 1}, {&wire, 1}, error));
    invalid = source;
    invalid.view.objects.push_back(invalid.view.objects[0]);
    EXPECT_FALSE(encode_object_visuals({&invalid, 1}, {&wire, 1}, error));
    invalid = source;
    invalid.view.objects[0].models.count = 2;
    EXPECT_FALSE(encode_object_visuals({&invalid, 1}, {&wire, 1}, error));
    invalid = source;
    invalid.view.objects[0].position.x = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(encode_object_visuals({&invalid, 1}, {&wire, 1}, error));
    invalid = source;
    invalid.view.objects.resize(129);
    EXPECT_FALSE(encode_object_visuals({&invalid, 1}, {&wire, 1}, error));
    const std::array batch{source, invalid};
    std::array<std::string, 2> outputs{"one", "two"};
    EXPECT_FALSE(encode_object_visuals(batch, outputs, error));
    EXPECT_EQ(outputs[0], "one");
    EXPECT_EQ(outputs[1], "two");
    auto plain = source;
    plain.scope = plain.view.objects[0].object;
    plain.view.toolset = {};
    ASSERT_TRUE(encode_object_visuals({&plain, 1}, {&wire, 1}, error)) << error;
    bytes = wire;
    ASSERT_TRUE(decode_object_visuals({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, plain);
}

TEST(ViewProtocol, MembershipDeltasRoundTripSelectedVisualsAndRejectTruncationAtomically)
{
    AreaMembershipDelta source{{7, 9, 12}, 11, handle(ObjectType::area, 1)};
    source.removed = {handle(ObjectType::item, 2)};
    ViewObject object;
    object.object = handle(ObjectType::placeable, 3);
    object.models = {0, 1};
    object.lights = {0, 1};
    source.inserted.objects.push_back(object);
    object = {};
    object.object = handle(ObjectType::sound, 4);
    object.models.first = object.lights.first = 1;
    source.inserted.objects.push_back(object);
    source.inserted.models.emplace_back().model = "test_model";
    source.inserted.lights.push_back({});
    source.inserted.lights.back().light_color = 0;
    ViewToolsetObject overlay;
    overlay.object = 1;
    overlay.sound = 0;
    source.inserted.toolset.objects.push_back(overlay);
    source.inserted.toolset.sounds.push_back({});
    std::string bytes, error;
    ASSERT_TRUE(encode_area_membership_deltas({&source, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1u);
    EXPECT_EQ(uint8_t(bytes[6]), 18u);
    EXPECT_EQ(uint8_t(bytes[7]), 1u);
    AreaMembershipDelta decoded;
    const std::string_view wire = bytes;
    ASSERT_TRUE(decode_area_membership_deltas({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::array<std::string_view, 2> input{bytes, std::string_view{bytes}.substr(0, length)};
        std::array outputs{source, source};
        EXPECT_FALSE(decode_area_membership_deltas(input, outputs, error));
        EXPECT_EQ(outputs, (std::array{source, source}));
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = bytes;
        if (mode == 0) { invalid[4] = 2; }
        if (mode == 1) { invalid[6] = 17; }
        if (mode == 2) { invalid[7] = 2; }
        if (mode == 3) { invalid[48] = char(129); } // Removal count.
        if (mode == 4) { invalid[32] = 12; }        // Baseline no longer advances.
        if (mode == 5) { invalid.push_back('x'); }
        const std::string_view input = invalid;
        EXPECT_FALSE(decode_area_membership_deltas({&input, 1}, {&decoded, 1}, error)) << mode;
        EXPECT_EQ(decoded, source);
    }

    // Object overlays and styled tiles can arrive in the same update.
    source.tiles = {{0, {.id = 1, .liquid = pack_liquid(LiquidStyle::flowing_lava, 0)}}};
    ASSERT_TRUE(encode_area_membership_deltas({&source, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[7]), 3u);
    const std::string_view styled = bytes;
    ASSERT_TRUE(decode_area_membership_deltas({&styled, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    bytes.back() = char(0x10); // Reserved bit in the last tile's liquid word.
    EXPECT_FALSE(decode_area_membership_deltas({&styled, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded, source);
}

TEST(ViewProtocol, CombinedMembershipTilesRoundTripAndApplyAsOneBoundedCut)
{
    auto prior = view_test::area();
    prior.view.objects.emplace_back().object = handle(ObjectType::item, 2);
    AreaMembershipDelta source{prior.context, prior.context.sequence, prior.view.area};
    ++source.context.sequence;
    source.removed = {prior.view.objects[0].object};
    source.inserted.objects.emplace_back().object = handle(ObjectType::item, 3);
    source.tiles = {{0, prior.view.tiles[0]}};
    ++source.tiles[0].tile.height;
    std::string bytes, error;
    ASSERT_TRUE(encode_area_membership_deltas({&source, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1u);
    EXPECT_EQ(uint8_t(bytes[6]), 18u);
    AreaMembershipDelta decoded;
    const std::string_view wire{bytes};
    ASSERT_TRUE(decode_area_membership_deltas({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::string_view truncated{bytes.data(), length};
        EXPECT_FALSE(decode_area_membership_deltas({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, source);
    }
    for (int mode = 0; mode < 3; ++mode) {
        auto malformed = bytes;
        if (mode == 0) { malformed[4] = 0; }
        if (mode == 1) { malformed[4] = 2; }
        if (mode == 2) { malformed.resize(malformed.size() - 23); }
        const std::string_view bad{malformed};
        EXPECT_FALSE(decode_area_membership_deltas({&bad, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, source);
    }
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = source;
        if (mode == 0) { invalid.tiles[0].index = 1; } // Within wire bounds, outside installed grid.
        if (mode == 1) { invalid.tiles.push_back(invalid.tiles[0]); }
        if (mode == 2) { invalid.tiles[0].tile.orientation = 4; }
        if (mode == 3) { invalid.tiles.resize(area_tile_delta_rows_limit + 1); }
        if (mode == 4) { invalid.removed[0] = handle(ObjectType::item, 99); }
        const std::array input{source, invalid};
        std::array output{prior, prior};
        EXPECT_FALSE(apply_area_membership_deltas(input, output, error)) << mode;
        for (const auto& row : output) {
            EXPECT_EQ(row.context, prior.context);
            EXPECT_EQ(row.view, prior.view);
        }
    }
    ViewObjectRows prepared;
    ASSERT_TRUE(prepare_area_membership_deltas({&source, 1}, {&prior, 1}, {&prepared, 1}, error)) << error;
    EXPECT_NE(prior.view.tiles[0], source.tiles[0].tile);
    const auto* storage = prior.view.tiles.data();
    ASSERT_TRUE(apply_area_membership_deltas({&source, 1}, {&prior, 1}, error)) << error;
    EXPECT_EQ(prior.view.tiles.data(), storage);
    EXPECT_EQ(prior.view.tiles[0], source.tiles[0].tile);
    EXPECT_EQ(prior.view.objects, prepared.objects);
    EXPECT_EQ(prior.context, source.context);
}

TEST(ViewProtocol, MembershipDeltasEnforceDisjointBoundedOwnersAndVisualRanges)
{
    AreaMembershipDelta source{{7, 9, 12}, 11, handle(ObjectType::area, 1)};
    source.removed = {handle(ObjectType::item, 2)};
    std::string error, bytes;
    ASSERT_TRUE(encode_area_membership_deltas({&source, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.size(), 76u); // Header, baseline, area, removal, three empty row counts + tile count.
    for (int mode = 0; mode < 8; ++mode) {
        auto invalid = source;
        if (mode == 0) { invalid.removed.clear(); }
        if (mode == 1) { invalid.removed.push_back(invalid.removed[0]); }
        if (mode == 2) { invalid.removed[0] = source.area; }
        if (mode == 3) { invalid.removed.resize(129, source.removed[0]); }
        if (mode == 4) { invalid.inserted.objects.emplace_back().object = source.removed[0]; }
        if (mode == 5) { invalid.inserted.models.emplace_back().model = "unreferenced"; }
        if (mode == 6) { invalid.inserted.toolset.objects.push_back({}); }
        if (mode == 7) { invalid.context.world = 0; }
        const std::array inputs{source, invalid};
        std::array<std::string, 2> outputs{"keep", "both"};
        EXPECT_FALSE(encode_area_membership_deltas(inputs, outputs, error)) << mode;
        EXPECT_EQ(outputs, (std::array<std::string, 2>{"keep", "both"}));
    }
    source.removed.clear();
    for (uint32_t i = 0; i < area_membership_delta_rows_limit; ++i) {
        source.removed.push_back(handle(ObjectType::item, i + 2));
    }
    ASSERT_TRUE(encode_area_membership_deltas({&source, 1}, {&bytes, 1}, error)) << error;
    const std::string_view wire = bytes;
    AreaMembershipDelta decoded;
    ASSERT_TRUE(decode_area_membership_deltas({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
}

TEST(ViewProtocol, MembershipApplicationCompactsVisualRangesAndKeepsTileStorage)
{
    auto prior = view_test::area();
    ViewObject sound;
    sound.object = handle(ObjectType::sound, 2);
    prior.view.objects.push_back(sound);
    sound.object = handle(ObjectType::sound, 3);
    prior.view.objects.push_back(sound);
    ViewObject item;
    item.object = handle(ObjectType::item, 4);
    item.models = item.lights = {0, 1};
    prior.view.objects.push_back(item);
    prior.view.item_names = {"Old item"};
    prior.view.models.emplace_back().model = "old";
    prior.view.lights.emplace_back().light_color = 1;
    for (uint32_t i = 0; i < 2; ++i) {
        ViewToolsetObject overlay;
        overlay.object = overlay.sound = i;
        prior.view.toolset.objects.push_back(overlay);
        auto& state = prior.view.toolset.sounds.emplace_back();
        state.distance_min = state.distance_max = float(i + 1);
    }
    AreaMembershipDelta delta{prior.context, prior.context.sequence, prior.view.area};
    ++delta.context.sequence;
    delta.removed = {prior.view.objects[0].object, item.object};
    std::ranges::sort(delta.removed, {}, &ObjectHandle::to_ull);
    ViewObject trigger;
    trigger.object = handle(ObjectType::trigger, 5);
    delta.inserted.objects.push_back(trigger);
    item.object = handle(ObjectType::item, 6);
    delta.inserted.objects.push_back(item);
    delta.inserted.models.emplace_back().model = "new";
    delta.inserted.lights.emplace_back().light_color = 2;
    ViewToolsetObject overlay;
    overlay.object = 0;
    overlay.points = {0, 2};
    delta.inserted.toolset.objects.push_back(overlay);
    delta.inserted.toolset.points = {{1, 2, 3}, {4, 5, 6}};
    std::string error;
    ViewObjectRows prepared;
    ASSERT_TRUE(prepare_area_membership_deltas({&delta, 1}, {&prior, 1}, {&prepared, 1}, error)) << error;
    EXPECT_EQ(prior.view.objects.size(), 3u);
    ASSERT_EQ(prepared.objects.size(), 3u);
    EXPECT_EQ(prepared.objects[0].object, sound.object);
    EXPECT_EQ(prepared.objects[1].object, trigger.object);
    EXPECT_EQ(prepared.objects[2].object, item.object);
    EXPECT_EQ(prepared.models.size(), 1u);
    EXPECT_EQ(prepared.models[0].model, "new");
    ASSERT_EQ(prepared.toolset.objects.size(), 2u);
    EXPECT_EQ(prepared.toolset.objects[0].object, 0u);
    EXPECT_EQ(prepared.toolset.objects[0].sound, 0u);
    EXPECT_EQ(prepared.toolset.objects[1].object, 1u);
    EXPECT_EQ(prepared.toolset.objects[1].points, (ViewRange{0, 2}));
    EXPECT_EQ(prepared.toolset.sounds.size(), 1u);
    EXPECT_EQ(prepared.toolset.sounds[0].distance_min, 2.f);
    const auto* tiles = prior.view.tiles.data();
    ASSERT_TRUE(apply_area_membership_deltas({&delta, 1}, {&prior, 1}, error)) << error;
    EXPECT_EQ(prior.view.tiles.data(), tiles);
    EXPECT_EQ(prior.view.tiles.size(), 1u);
    EXPECT_EQ(prior.context, delta.context);
    EXPECT_EQ(prior.view.objects, prepared.objects);
    EXPECT_EQ(prior.view.item_names, (std::vector<std::string>{"Item"}));
    EXPECT_EQ(prior.view.toolset, prepared.toolset);
    std::string encoded;
    EXPECT_TRUE(encode_area_views({&prior, 1}, {&encoded, 1}, error)) << error;
}

TEST(ViewProtocol, MembershipApplicationRejectsStaleOrUnknownOwnersAtomically)
{
    auto prior = view_test::area();
    prior.view.objects.emplace_back().object = handle(ObjectType::item, 2);
    AreaMembershipDelta valid{prior.context, prior.context.sequence, prior.view.area};
    ++valid.context.sequence;
    valid.removed = {prior.view.objects[0].object};
    std::string error;
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = valid;
        if (mode == 0) { --bad.baseline; }
        if (mode == 1) { ++bad.context.subscription; }
        if (mode == 2) { bad.area = handle(ObjectType::area, 99); }
        if (mode == 3) { bad.removed[0] = handle(ObjectType::item, 99); }
        if (mode == 4) {
            bad.removed.clear();
            bad.inserted.objects = prior.view.objects;
        }
        if (mode == 5) {
            bad.inserted.objects.emplace_back().object = handle(ObjectType::item, 99);
            bad.inserted.objects[0].models.count = 1;
        }
        const std::array changes{valid, bad};
        std::array outputs{prior, prior};
        EXPECT_FALSE(apply_area_membership_deltas(changes, outputs, error)) << mode;
        for (const auto& output : outputs) {
            EXPECT_EQ(output.context, prior.context);
            EXPECT_EQ(output.view, prior.view);
        }
    }
    ASSERT_TRUE(apply_area_membership_deltas({&valid, 1}, {&prior, 1}, error)) << error;
    EXPECT_TRUE(prior.view.objects.empty());
    EXPECT_FALSE(apply_area_membership_deltas({&valid, 1}, {&prior, 1}, error));
}

TEST(ViewProtocol, ObjectIdentityIsBoundedVersionedAndRejectsCorruptionAtomically)
{
    const ObjectViewSnapshot source{{7, 9, 12}, handle(ObjectType::item, 20), 1, 4};
    std::string bytes, error;
    ASSERT_TRUE(encode_object_views({&source, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.size(), object_view_bytes_limit);
    EXPECT_EQ(uint8_t(bytes[4]), 1);
    EXPECT_EQ(uint8_t(bytes[6]), 15);
    const std::string_view wire = bytes;
    ObjectViewSnapshot output;
    ASSERT_TRUE(decode_object_views({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, source);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::array<std::string_view, 2> input{bytes, std::string_view{bytes}.substr(0, length)};
        std::array values{source, source};
        EXPECT_FALSE(decode_object_views(input, values, error));
        EXPECT_EQ(values, (std::array{source, source}));
    }
    for (int mode = 0; mode < 7; ++mode) {
        auto invalid = source;
        if (mode == 0) { invalid.object.type = ObjectType::area; }
        if (mode == 1) { invalid.object.version = ObjectHandle::max_version; }
        if (mode == 2) { invalid.document = 0; }
        if (mode == 3) { invalid.document = browser_catalog_limit + 1; }
        if (mode == 4) { invalid.revision = 0; }
        if (mode == 5) { invalid.revision = UINT64_MAX; }
        if (mode == 6) { invalid.context.subscription = 0; }
        const std::array input{source, invalid};
        std::array<std::string, 2> encoded{"keep", "both"};
        EXPECT_FALSE(encode_object_views(input, encoded, error)) << mode;
        EXPECT_EQ(encoded, (std::array<std::string, 2>{"keep", "both"}));
    }
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = bytes;
        if (mode == 0) { invalid[4] = 2; }
        if (mode == 1) { invalid[6] = 16; }
        if (mode == 2) { invalid[40] = 0; }
        if (mode == 3) { invalid[44] = 0; }
        if (mode == 4) { invalid.push_back('x'); }
        const std::string_view input = invalid;
        EXPECT_FALSE(decode_object_views({&input, 1}, {&output, 1}, error)) << mode;
        EXPECT_EQ(output, source);
    }
}

TEST(ViewProtocol, RetiredNamePayloadCannotReplaceSupportedSnapshots)
{
    const auto source = view_test::object_root();
    std::string bytes, error;
    ASSERT_TRUE(encode_object_views({&source, 1}, {&bytes, 1}, error)) << error;
    auto retired = bytes;
    retired[6] = 2;
    const std::array<std::string_view, 2> input{bytes, retired};
    const std::array saved{source, source};
    auto output = saved;
    EXPECT_FALSE(decode_object_views(input, output, error));
    EXPECT_EQ(output, saved);
    // The common transfer route also rejects this tag before selecting a decoder.
    ViewTransferMessage announcement{ViewTransferOp::begin, {static_cast<ViewKind>(2), source.context}, uint32_t(retired.size())};
    EXPECT_FALSE(valid_view_transfer_message(announcement, error));
}

TEST(ViewProtocol, StandaloneSnapshotsUseExplicitVersionsWithoutChangingPayloadLayouts)
{
    const auto root = handle(ObjectType::item, 20);
    const auto check = [&]<typename T>(T legacy, auto encode, auto decode) {
        std::string error, old_wire, bytes;
        ASSERT_TRUE(encode(std::span{&legacy, 1}, std::span{&old_wire, 1}, error)) << error;
        auto selected = legacy;
        selected.scope = root;
        ASSERT_TRUE(encode(std::span{&selected, 1}, std::span{&bytes, 1}, error)) << error;
        EXPECT_EQ(static_cast<uint8_t>(bytes[4]), view_protocol_version);
        auto expected = old_wire;
        expected.replace(32, 8, bytes.substr(32, 8));
        EXPECT_EQ(bytes, expected); // Same bounded fields; only scope changes.
        auto output = legacy;
        const std::string_view wire = bytes;
        ASSERT_TRUE(decode(std::span{&wire, 1}, std::span{&output, 1}, error)) << error;
        EXPECT_EQ(output.scope, root);
        std::string again;
        ASSERT_TRUE(encode(std::span{&output, 1}, std::span{&again, 1}, error)) << error;
        EXPECT_EQ(again, bytes);
        for (int mode = 0; mode < 5; ++mode) {
            auto bad = bytes;
            if (mode == 0) { bad[4] = 0; }
            if (mode == 1) { bad[4] = 2; }
            if (mode == 2) { bad[4] = 4; }
            if (mode == 3) { bad.resize(39); }
            if (mode == 4) { bad.push_back('\0'); }
            const std::array<std::string_view, 2> input{bytes, bad};
            std::array<T, 2> outputs{legacy, legacy};
            EXPECT_FALSE(decode(input, outputs, error)) << mode;
            std::array<std::string, 2> unchanged;
            ASSERT_TRUE(encode(outputs, unchanged, error)) << error;
            EXPECT_EQ(unchanged[0], old_wire);
            EXPECT_EQ(unchanged[1], old_wire);
        }
    };
    InspectionViewSnapshot information{{456, 3, 12}, handle(ObjectType::area, 1), {}, 9, 2,
        {{{root, "details", 2, LanguageID::english}, {{"Identity", "Name", "Example"}}}}};
    check(information, encode_inspection_views, decode_inspection_views);
    check(view_test::property_lists(), encode_list_views, decode_list_views);
    check(view_test::variables(), encode_variable_views, decode_variable_views);
    check(view_test::inventory_pages(), encode_inventory_views, decode_inventory_views);
    check(view_test::item_icons(), encode_item_icon_views, decode_item_icon_views);
    check(record_test::values(), encode_information_records, decode_information_records);
}

TEST(ViewProtocol, StandaloneScopeShapeAcceptsOnlyExistingDocumentTypes)
{
    for (auto type : {ObjectType::creature, ObjectType::door, ObjectType::encounter, ObjectType::item,
             ObjectType::placeable, ObjectType::sound, ObjectType::store, ObjectType::trigger, ObjectType::waypoint}) {
        auto value = handle(type, 1);
        EXPECT_TRUE(standalone_view_scope(value));
        value.version = ObjectHandle::max_version;
        EXPECT_FALSE(standalone_view_scope(value));
        value = handle(type, 1);
        value.id = object_invalid;
        EXPECT_FALSE(standalone_view_scope(value));
    }
    for (auto type : {ObjectType::invalid, ObjectType::gui, ObjectType::tile, ObjectType::module, ObjectType::area,
             ObjectType::projectile, ObjectType::areaofeffect, ObjectType::portal, ObjectType::player, ObjectType(255)}) {
        EXPECT_FALSE(standalone_view_scope(handle(type, 1)));
    }
}

AreaViewSnapshot area(bool overlays = false)
{
    AreaViewSnapshot result;
    result.context = {7, 9, 123};
    auto& v = result.view;
    v.area = handle(ObjectType::area, 1);
    v.width = v.height = 1;
    v.flags = AreaFlags::interior;
    v.tileset = "t";
    v.tiles.push_back({.id = 2, .height = -1, .orientation = 3, .animloop1 = 1, .animloop2 = 2, .animloop3 = 3, .mainlight1 = 4, .mainlight2 = 5, .srclight1 = 6, .srclight2 = 7});
    v.weather.chance_lightning = 1;
    v.weather.chance_rain = 2;
    v.weather.chance_snow = 3;
    v.weather.color_moon_ambient = 4;
    v.weather.color_moon_diffuse = 5;
    v.weather.color_moon_fog = 6;
    v.weather.color_sun_ambient = 7;
    v.weather.color_sun_diffuse = 8;
    v.weather.color_sun_fog = 9;
    v.weather.fog_clip_distance = 10.5f;
    v.weather.wind_power = 11;
    v.weather.day_night_cycle = 12;
    v.weather.is_night = 13;
    v.weather.lighting_scheme = 14;
    v.weather.fog_moon_amount = 15;
    v.weather.moon_shadows = 16;
    v.weather.fog_sun_amount = 17;
    v.weather.sun_shadows = 18;
    auto& object = v.objects.emplace_back();
    object.object = handle(ObjectType::creature, 2);
    object.position = {1.25f, -2.5f, -0.0f};
    object.orientation = {0.2f, 0.3f, 0.4f};
    object.scale = {1.0f, 2.0f, 3.0f};
    object.models = {0, 1};
    object.lights = {0, 1};
    object.appearance = 3;
    object.body_variant = 4;
    object.base_plt_color_mask = 7;
    object.base_plt_colors.data.fill(5);
    object.hold_animation = "walk";
    auto& model = v.models.emplace_back();
    model.model = "body";
    model.plt_texture = "texture";
    model.attach_to = "hand";
    model.attach_from = "base";
    model.kind = ObjectVisualModelKind::creature_model_part;
    model.slot = 3;
    model.part = 4;
    model.source_part = 5;
    model.model_part = 6;
    model.flags = ObjectVisualModelFlags::requires_wearer;
    model.plt_color_mask = 7;
    model.plt_colors.data.fill(8);
    v.lights.push_back({{1, 2, 3}, 4});
    if (overlays) {
        for (const auto type : {ObjectType::encounter, ObjectType::waypoint, ObjectType::sound}) {
            ViewObject row;
            row.object = handle(type, static_cast<uint32_t>(v.objects.size() + 2));
            row.models = row.lights = {1, 0};
            v.objects.push_back(row);
        }
        auto& t = v.toolset;
        t.objects.push_back({.object = 1, .points = {0, 2}, .spawns = {0, 1}, .highlight_height = 2.0f});
        t.objects.push_back({.object = 2, .points = {2, 0}, .spawns = {1, 0}, .visual_error = "Missing model"});
        t.objects.push_back({.object = 3, .points = {2, 0}, .spawns = {1, 0}, .sound = 0});
        t.points = {{1, 2, 3}, {4, 5, 6}};
        t.spawns = {{{7, 8, 9}, 0.5f}};
        t.sounds = {{1.0f, 4.0f, 2.0f, true, false}};
    }
    return result;
}
std::string encoded(const AreaViewSnapshot& value)
{
    std::string output, error;
    EXPECT_TRUE(validate_area_views(std::span{&value, 1}, error)) << error;
    EXPECT_TRUE(encode_area_views(std::span{&value, 1}, std::span{&output, 1}, error)) << error;
    return output;
}
std::string encoded(const ObjectViewSnapshot& value)
{
    std::string output, error;
    EXPECT_TRUE(encode_object_views(std::span{&value, 1}, std::span{&output, 1}, error)) << error;
    return output;
}
void put(std::string& bytes, size_t offset, uint64_t value, unsigned width = 4)
{
    ASSERT_LE(offset + width, bytes.size());
    for (unsigned i = 0; i < width; ++i) {
        bytes[offset + i] = static_cast<char>((value >> (8 * i)) & 255);
    }
}

TEST(ViewProtocol, NativeWeatherTrackIsBoundedOptionalAndAtomic)
{
    auto source = area();
    const auto legacy = encoded(source);
    source.view.weather_track = {{5, {.wind_x = -0.5f, .cloud_cover = 0.6f}},
        {20, {0.5f, 0.25f, 0.3f, 0.4f, 0.95f, 0.2f, 0.35f, 1}}};
    const auto bytes = encoded(source);
    EXPECT_EQ(bytes[7], 8);
    EXPECT_EQ(bytes.size(), legacy.size() + 4 + 2 * 36);
    std::string error;
    AreaViewSnapshot output;
    const std::string_view wire = bytes;
    ASSERT_TRUE(decode_area_views({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.view, source.view);
    for (auto [offset, value] : std::array<std::pair<size_t, uint32_t>, 5>{
             {{103, 0}, {103, max_weather_keys + 1}, {107, 0}, {111, 0x7fc00000}, {115, 0x40000000}}}) {
        auto malformed = bytes;
        put(malformed, offset, value);
        const std::string_view bad = malformed;
        EXPECT_FALSE(decode_area_views({&bad, 1}, {&output, 1}, error)) << offset;
        EXPECT_EQ(output.view, source.view);
    }
    output.view.weather_track.resize(max_weather_keys + 1);
    std::string destination = legacy;
    EXPECT_FALSE(encode_area_views({&output, 1}, {&destination, 1}, error));
    EXPECT_EQ(destination, legacy);
    output.view.weather_track.clear();
    EXPECT_EQ(encoded(output), legacy);
}

TEST(ViewProtocol, LiquidRowsAreOptionalAndRejectInvalidMaterials)
{
    auto source = area();
    const auto original = encoded(source);
    const auto word = pack_liquid(LiquidStyle::flowing_lava, 0xffffff);
    source.view.tiles[0].liquid = word;
    auto bytes = encoded(source);
    EXPECT_EQ(bytes.size(), original.size() + 4);
    EXPECT_EQ(bytes[7], 16);
    std::string error;
    const std::string_view input = bytes;
    AreaViewSnapshot decoded;
    ASSERT_TRUE(decode_area_views({&input, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.view.tiles[0].liquid, word);
    decoded.view.tiles[0].liquid = 0;
    EXPECT_EQ(encoded(decoded), original);
    for (auto bad : {8u, 0x10000007u, UINT32_MAX}) {
        source.view.tiles[0].liquid = bad;
        std::string output = "keep";
        EXPECT_FALSE(encode_area_views({&source, 1}, {&output, 1}, error));
        EXPECT_EQ(output, "keep");
    }
}

TEST(ViewProtocol, AreaTileMetadataIsBoundedOptionalAndAtomic)
{
    auto source = area();
    const auto original = encoded(source);
    EXPECT_EQ(original[4], 1);
    source.tile_generation = 7;
    for (int i = 0; i < 11; ++i) {
        source.tile_fields.push_back({std::string(256, 's'), std::string(255, 'f') + char('0' + i), {INT32_MIN, INT32_MAX}});
    }
    const auto bytes = encoded(source);
    EXPECT_EQ(bytes[4], 1);
    EXPECT_EQ(bytes[7], 2);
    EXPECT_EQ(bytes.size() - original.size(), 5820u);
    std::string error;
    const std::string_view input = bytes;
    AreaViewSnapshot decoded;
    ASSERT_TRUE(decode_area_views({&input, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.tile_generation, 7u);
    EXPECT_EQ(decoded.tile_fields, source.tile_fields);
    EXPECT_EQ(encoded(decoded), bytes);
    decoded.tile_generation = 0;
    decoded.tile_fields.clear();
    EXPECT_EQ(encoded(decoded), original);

    for (size_t end = 0; end < bytes.size(); ++end) {
        const std::string_view partial{bytes.data(), end};
        auto preserved = source;
        ASSERT_FALSE(decode_area_views({&partial, 1}, {&preserved, 1}, error)) << end;
        ASSERT_EQ(preserved.tile_fields, source.tile_fields);
        ASSERT_EQ(preserved.tile_generation, source.tile_generation);
    }
    for (int mode = 0; mode < 8; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = source;
        switch (mode) {
        case 0:
            bad.tile_generation = 0;
            break;
        case 1:
            bad.tile_fields.push_back(bad.tile_fields.back());
            break;
        case 2:
            bad.tile_fields[1] = bad.tile_fields[0];
            break;
        case 3:
            std::swap(bad.tile_fields[0], bad.tile_fields[1]);
            break;
        case 4:
            bad.tile_fields[0].schema.clear();
            break;
        case 5:
            bad.tile_fields[0].field += 'x';
            break;
        case 6:
            bad.tile_fields[0].domain = {1, 0};
            break;
        case 7:
            bad.tile_fields[0].schema[0] = '\0';
            break;
        }
        const std::array batch{source, bad};
        std::array<std::string, 2> output{"keep", "both"};
        EXPECT_FALSE(encode_area_views(batch, output, error));
        EXPECT_EQ(output, (std::array<std::string, 2>{"keep", "both"}));
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = bytes;
        switch (mode) {
        case 0:
            put(bad, 4, 2, 2);
            break;
        case 1:
            put(bad, 7, 0, 1);
            break;
        case 2:
            put(bad, original.size(), 0, 8);
            break;
        case 3:
            put(bad, original.size() + 8, 0);
            break;
        case 4:
            put(bad, original.size() + 8, 12);
            break;
        case 5:
            bad += 'x';
            break;
        }
        const std::string_view invalid = bad;
        auto preserved = source;
        EXPECT_FALSE(decode_area_views({&invalid, 1}, {&preserved, 1}, error)) << mode;
        EXPECT_EQ(preserved.tile_fields, source.tile_fields);
    }
    source.view = area(true).view;
    EXPECT_EQ(encoded(source)[7], 3);
}

TEST(ViewProtocol, Utf8ResourceValidationPreservesAtomicOutputsAndDiagnosticNuls)
{
    auto source = area(true);
    source.view.tileset = "café";
    source.view.toolset.objects[1].visual_error = std::string{"bad\0model", 9};
    const auto bytes = encoded(source);
    const std::string_view wire{bytes};
    AreaViewSnapshot decoded;
    std::string error;
    ASSERT_TRUE(decode_area_views({&wire, 1}, {&decoded, 1}, error)) << error;
    ASSERT_EQ(encoded(decoded), bytes);

    const std::array<std::string_view, 7> invalid{"\xc0\x80", "\xe0\x9f\xbf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf1\x80\x80", "\xff", {"\0x", 2}};
    for (const auto text : invalid) {
        SCOPED_TRACE(std::string{text});
        auto bad = source;
        bad.view.tileset = text;
        const std::array input{source, bad};
        std::array<std::string, 2> output{"keep", "both"};
        EXPECT_FALSE(encode_area_views(input, output, error));
        EXPECT_EQ(output, (std::array<std::string, 2>{"keep", "both"}));
        EXPECT_NE(error.find("[server/view-wire]"), error.npos);
        bad.view.tileset = "utf8_" + std::string(text.size(), '~');
        auto malformed = encoded(bad);
        const auto offset = malformed.find(bad.view.tileset);
        ASSERT_NE(offset, malformed.npos);
        malformed.replace(offset + 5, text.size(), text);
        const std::array<std::string_view, 2> inputs{bytes, malformed};
        std::array results{source, source};
        EXPECT_FALSE(decode_area_views(inputs, results, error));
        EXPECT_NE(error.find("[server/view-wire]"), error.npos);
        for (const auto& result : results) {
            EXPECT_EQ(encoded(result), bytes);
        }
    }
}

TEST(ViewProtocol, GameAndToolsetShareTheSameDisplayRowsWithoutKernelOrWorkspaceIdentity)
{
    const std::array source{area(), area(true)};
    std::array<std::string, 2> bytes;
    std::string error;
    ASSERT_TRUE(encode_area_views(source, bytes, error)) << error;
    EXPECT_EQ(bytes[0][7], 0);
    EXPECT_EQ(bytes[1][7], 1);
    const std::array<std::string_view, 2> input{bytes[0], bytes[1]};
    std::array<AreaViewSnapshot, 2> output;
    ASSERT_TRUE(decode_area_views(input, output, error)) << error;
    EXPECT_EQ(output[0].context, source[0].context);
    EXPECT_TRUE(output[0].view.toolset.objects.empty());
    for (size_t i = 0; i < source.size(); ++i) {
        const auto& a = source[i].view;
        const auto& b = output[i].view;
        EXPECT_EQ(a.area, b.area);
        EXPECT_EQ(a.flags, b.flags);
        EXPECT_EQ(a.weather.to_json(), b.weather.to_json());
        EXPECT_EQ(a.tiles[0].to_json(), b.tiles[0].to_json());
        ASSERT_EQ(a.objects.size(), b.objects.size());
        const auto& x = a.objects[0];
        const auto& y = b.objects[0];
        EXPECT_EQ(x.object, y.object);
        EXPECT_EQ(x.position, y.position);
        EXPECT_TRUE(std::signbit(y.position.z));
        EXPECT_EQ(x.orientation, y.orientation);
        EXPECT_EQ(x.scale, y.scale);
        EXPECT_EQ(x.models, y.models);
        EXPECT_EQ(x.lights, y.lights);
        EXPECT_EQ(x.appearance, y.appearance);
        EXPECT_EQ(x.body_variant, y.body_variant);
        EXPECT_EQ(x.ground_rotation, y.ground_rotation);
        EXPECT_EQ(x.base_plt_color_mask, y.base_plt_color_mask);
        EXPECT_EQ(x.base_plt_colors.data, y.base_plt_colors.data);
        EXPECT_EQ(x.hold_animation, y.hold_animation);
        const auto& m = a.models[0];
        const auto& n = b.models[0];
        EXPECT_EQ(m.model, n.model);
        EXPECT_EQ(m.plt_texture, n.plt_texture);
        EXPECT_EQ(m.attach_to, n.attach_to);
        EXPECT_EQ(m.attach_from, n.attach_from);
        EXPECT_EQ(m.kind, n.kind);
        EXPECT_EQ(m.slot, n.slot);
        EXPECT_EQ(m.part, n.part);
        EXPECT_EQ(m.source_part, n.source_part);
        EXPECT_EQ(m.model_part, n.model_part);
        EXPECT_EQ(m.flags, n.flags);
        EXPECT_EQ(m.plt_color_mask, n.plt_color_mask);
        EXPECT_EQ(m.plt_colors.data, n.plt_colors.data);
        EXPECT_EQ(a.lights[0].light_color, b.lights[0].light_color);
        EXPECT_EQ(a.lights[0].light_offset, b.lights[0].light_offset);
        EXPECT_EQ(encoded(output[i]), bytes[i]);
    }
    const auto& t = output[1].view.toolset;
    EXPECT_EQ(t.points, source[1].view.toolset.points);
    EXPECT_EQ(t.spawns, source[1].view.toolset.spawns);
    EXPECT_EQ(t.objects[0].highlight_height, 2.0f);
    EXPECT_EQ(t.objects[1].visual_error, "Missing model");
    EXPECT_EQ(t.objects[2].sound, 0u);
    EXPECT_EQ(t.sounds[0].distance_max, 4.0f);
    EXPECT_TRUE(t.sounds[0].positional);
    EXPECT_FALSE(t.sounds[0].random_position);
}

TEST(ViewProtocol, GoldenMinimalAreaFixesByteOrderWidthsAndEmptyCollections)
{
    // Independent hand-authored v1 packet: one tile, no objects or overlays.
    std::string bytes(143, '\0');
    bytes.replace(0, 4, "RNWV");
    bytes[4] = 1;
    bytes[6] = 1;
    bytes[8] = 7;
    bytes[16] = 9;
    bytes[32] = 1;
    bytes[36] = 1;
    bytes[39] = 4; // Area ID 1, generation 1.
    bytes[40] = 1;
    bytes[44] = 1; // width/height
    bytes[103] = 1;
    bytes[107] = 't';
    bytes[108] = 1;
    const std::string_view input = bytes;
    AreaViewSnapshot output;
    std::string error;
    ASSERT_TRUE(decode_area_views(std::span{&input, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output.context, (ViewContext{7, 9, 0}));
    EXPECT_EQ(output.view.area, handle(ObjectType::area, 1));
    EXPECT_EQ(output.view.tiles.size(), 1u);
    EXPECT_TRUE(output.view.objects.empty());
    EXPECT_EQ(encoded(output), bytes);
}

TEST(ViewProtocol, FullUnsignedHostIncarnationsRoundTripForAreaAndObjectRoots)
{
    auto scene = area();
    auto object = view_test::object_root();
    scene.context.world = object.context.world = UINT64_MAX;
    const auto area_bytes = encoded(scene), object_bytes = encoded(object);
    const std::string_view a = area_bytes, o = object_bytes;
    AreaViewSnapshot scene_output;
    ObjectViewSnapshot object_output;
    std::string error;
    ASSERT_TRUE(decode_area_views(std::span{&a, 1}, std::span{&scene_output, 1}, error)) << error;
    ASSERT_TRUE(decode_object_views(std::span{&o, 1}, std::span{&object_output, 1}, error)) << error;
    EXPECT_EQ(scene_output.context.world, UINT64_MAX);
    EXPECT_EQ(object_output.context.world, UINT64_MAX);
}

TEST(ViewProtocol, TruncationsHeadersTrailingBytesAndOversizedCountsPreserveInstalledView)
{
    const auto bytes = encoded(area(true));
    AreaViewSnapshot output = area();
    output.context.sequence = 999;
    std::string error;
    const auto fail = [&](std::string_view input) {
        EXPECT_FALSE(decode_area_views(std::span{&input, 1}, std::span{&output, 1}, error));
        EXPECT_EQ(output.context.sequence, 999u);
        EXPECT_EQ(output.view.objects.size(), 1u);
        EXPECT_FALSE(error.empty());
    };
    for (size_t size = 0; size < bytes.size(); ++size) {
        fail(std::string_view{bytes}.substr(0, size));
    }
    fail(bytes + "x");
    for (const auto& [offset, width, value] : std::array<std::tuple<size_t, unsigned, uint64_t>, 13>{
             {{0, 1, 0}, {4, 2, 2}, {6, 1, 2}, {7, 1, 2}, {8, 8, 0}, {16, 8, 0},
                 {24, 8, UINT64_MAX}, {39, 1, 5}, {40, 4, UINT32_MAX}, {48, 4, 8},
                 {88, 4, 0x7fc00000}, {103, 4, UINT32_MAX}, {108, 4, UINT32_MAX}}}) {
        auto bad = bytes;
        put(bad, offset, value, width);
        fail(bad);
    }
}

TEST(ViewProtocol, InvalidRelationshipsAndNonFiniteValuesRejectTheWholeEncodeBatch)
{
    for (int variation = 0; variation < 16; ++variation) {
        auto bad = area(true);
        auto& v = bad.view;
        if (variation == 0) { v.objects[1].object = v.objects[0].object; }
        if (variation == 1) { v.objects[0].models = {1, 1}; }
        if (variation == 2) { v.objects[0].models.count = 0; }
        if (variation == 3) { v.objects[0].position.x = INFINITY; }
        if (variation == 4) { v.objects[0].scale.z = 0; }
        if (variation == 5) { v.models[0].plt_color_mask = UINT32_MAX; }
        if (variation == 6) { v.models[0].flags = 8; }
        if (variation == 7) { v.models[0].model = std::string(1, static_cast<char>(0xff)); }
        if (variation == 8) { v.models[0].model = std::string("a\0b", 3); }
        if (variation == 9) { v.toolset.objects[1].object = 1; }
        if (variation == 10) { v.toolset.objects[2].sound = UINT32_MAX; }
        if (variation == 11) { v.toolset.points[0].y = NAN; }
        if (variation == 12) { v.toolset.spawns[0].orientation = INFINITY; }
        if (variation == 13) { v.toolset.sounds[0].distance_min = 5; }
        if (variation == 14) { v.toolset.objects.clear(); }
        if (variation == 15) { v.objects[0].ground_rotation = 1; }
        const std::array source{area(), bad};
        std::array<std::string, 2> output{"kept1", "kept2"};
        std::string error;
        EXPECT_FALSE(validate_area_views(source, error)) << variation;
        EXPECT_FALSE(encode_area_views(source, output, error)) << variation;
        EXPECT_EQ(output[0], "kept1");
        EXPECT_EQ(output[1], "kept2");
        EXPECT_FALSE(error.empty());
    }
    auto bytes = encoded(area(true));
    put(bytes, 179, UINT32_MAX); // First object's model range begins after its transform.
    const std::string_view input = bytes;
    auto output = area();
    std::string error;
    EXPECT_FALSE(decode_area_views(std::span{&input, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output.view.objects.size(), 1u);
}

TEST(ViewProtocol, BatchCapacityAndLaterDecodeFailureLeaveAllOutputsIntact)
{
    const auto good = encoded(area());
    const std::array<std::string_view, 2> input{good, "invalid"};
    std::array output{area(), area()};
    output[0].context.sequence = 888;
    output[1].context.sequence = 999;
    std::string error;
    EXPECT_FALSE(decode_area_views(input, output, error));
    EXPECT_EQ(output[0].context.sequence, 888u);
    EXPECT_EQ(output[1].context.sequence, 999u);
    EXPECT_FALSE(decode_area_views(input, std::span{output}.first(1), error));
    std::array<std::string_view, view_batch_limit + 1> large{};
    std::array<AreaViewSnapshot, view_batch_limit + 1> too_many;
    EXPECT_FALSE(validate_area_views(too_many, error));
    EXPECT_FALSE(decode_area_views(large, too_many, error));
    EXPECT_TRUE(decode_area_views({}, {}, error));
    EXPECT_TRUE(encode_area_views({}, {}, error));
    EXPECT_TRUE(validate_area_views({}, error));
    EXPECT_TRUE(decode_object_views({}, {}, error));
    EXPECT_TRUE(encode_object_views({}, {}, error));
}

TEST(ViewProtocol, LargeSnapshotsUseExistingBoundedCompressionAndRejectAggregateWireOverflow)
{
    auto source = area();
    source.view.width = 256;
    source.view.height = 256;
    const auto tile = source.view.tiles[0];
    source.view.tiles.assign(view_cells_limit, tile);
    auto model = source.view.models[0];
    model.model.assign(1024, 'a');
    source.view.models.assign(4096, model);
    source.view.objects[0].models.count = 4096;
    const auto bytes = encoded(source);
    ASSERT_GT(bytes.size(), 4 * 1024 * 1024u);
    std::string recovered;
    for (size_t offset = 0; offset < bytes.size(); offset += workspace_frame_decoded_limit) {
        const auto part = std::string_view{bytes}.substr(offset, workspace_frame_decoded_limit);
        std::string compressed, decoded, error;
        WorkspaceFrameStatus status{};
        ASSERT_TRUE(encode_workspace_frames(std::span{&part, 1}, std::span{&compressed, 1}, std::span{&status, 1}));
        const std::string_view frame = compressed;
        ASSERT_TRUE(decode_workspace_frames(std::span{&frame, 1}, std::span{&decoded, 1}, std::span{&status, 1}));
        recovered += decoded;
    }
    EXPECT_EQ(recovered, bytes);
    const std::string_view input = recovered;
    AreaViewSnapshot output;
    std::string error;
    ASSERT_TRUE(decode_area_views(std::span{&input, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output.view.tiles.size(), view_cells_limit);
    std::array<std::string_view, view_batch_limit> inputs;
    inputs.fill(bytes);
    std::array<AreaViewSnapshot, view_batch_limit> outputs;
    EXPECT_FALSE(decode_area_views(inputs, outputs, error));
    EXPECT_TRUE(error.starts_with("View storage limit exceeded\n")) << error;
    EXPECT_NE(error.find("[server/view-wire] storage used="), error.npos);
    EXPECT_NE(error.find("limit=" + std::to_string(view_bytes_limit)), error.npos);
    std::vector<AreaViewSnapshot> batch(4, source);
    EXPECT_FALSE(validate_area_views(batch, error));
    std::array<std::string, 4> encoded_outputs;
    encoded_outputs.fill("retained");
    EXPECT_FALSE(encode_area_views(batch, encoded_outputs, error));
    EXPECT_EQ(encoded_outputs[0], "retained");
    EXPECT_EQ(encoded_outputs.back(), "retained");
}
} // namespace

TEST(InspectionProtocol, OrderedSelectionsAndPresentationRoundTripWithoutNativeServices)
{
    const std::array input{view_test::inspections(), view_test::inspections(true)};
    std::array<std::string, 2> bytes;
    std::string error;
    ASSERT_TRUE(encode_inspection_views(input, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNWV\1\0\3\0", 8));
    const std::array<std::string_view, 2> wire{bytes[0], bytes[1]};
    std::array<InspectionViewSnapshot, 2> output;
    ASSERT_TRUE(decode_inspection_views(wire, output, error)) << error;
    EXPECT_EQ(output, input);
    EXPECT_TRUE(encode_inspection_views({}, {}, error));
    EXPECT_TRUE(decode_inspection_views({}, {}, error));
}

TEST(InspectionProtocol, MalformedWireAndOversizedRowsNeverPublishPartOfABatch)
{
    const auto good = view_test::inspections();
    std::string bytes, error;
    ASSERT_TRUE(encode_inspection_views(std::span{&good, 1}, std::span{&bytes, 1}, error)) << error;
    std::array<InspectionViewSnapshot, 2> output{good, good};
    const auto reject = [&](std::string_view malformed) {
        const std::array<std::string_view, 2> input{bytes, malformed};
        EXPECT_FALSE(decode_inspection_views(input, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output[0], good);
        EXPECT_EQ(output[1], good);
    };
    for (size_t length = 0; length < bytes.size(); ++length) {
        reject(std::string_view{bytes}.substr(0, length));
    }
    reject(bytes + "x");
    for (size_t offset : {0u, 4u, 6u, 7u, 39u, 52u, 53u}) {
        auto invalid = bytes;
        invalid[offset] = char(255);
        reject(invalid);
    }
    for (size_t offset : {40u, 57u, 61u}) {
        auto invalid = bytes;
        put(invalid, offset, UINT32_MAX);
        reject(invalid);
    }
    auto nul = bytes;
    nul[65] = 0;
    reject(nul); // First group string.
    nul[65] = char(255);
    reject(nul);
    auto zero_world = bytes;
    put(zero_world, 8, 0, 8);
    reject(zero_world);
    reject(std::string(object_inspection_bytes_limit + 1, 'x'));
    std::array<std::string, 2> retained{"first", "second"};
    for (int mode = 0; mode < 8; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.views.clear(); }
        if (mode == 1) { bad.views[1].selection = bad.views[0].selection; }
        if (mode == 2) { bad.views[0].rows[0].value.resize(object_inspection_text_limit + 1, 'x'); }
        if (mode == 3) { bad.views[0].rows.resize(object_inspection_rows_limit, bad.views[0].rows[0]); }
        if (mode == 4) { bad.views[0].rows[0].group.clear(); }
        if (mode == 5) { bad.views.resize(object_inspection_batch_limit + 1); }
        if (mode == 6) { bad.views[0].rows[0].value.reserve(object_inspection_bytes_limit); }
        if (mode == 7) { bad.views[0].selection.language = LanguageID::invalid; }
        const std::array input{good, std::move(bad)}; // Preserve the deliberately oversized capacity.
        EXPECT_FALSE(encode_inspection_views(input, retained, error)) << mode;
        EXPECT_EQ(retained[0], "first");
        EXPECT_EQ(retained[1], "second");
    }
}

TEST(ListProtocol, PagesRoundTripWithExplicitLayoutAndEmptyAtEnd)
{
    auto empty = view_test::lists();
    empty.pages[0].selection.first = empty.pages[0].total;
    empty.pages[0].rows.clear();
    const std::array source{view_test::lists(), view_test::lists(true), empty};
    std::array<std::string, 3> bytes;
    std::string error;
    ASSERT_TRUE(encode_list_views(source, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNWV\1\0\4\0", 8));
    EXPECT_EQ(bytes[0].size(), 44u + 29 + 2 * (24 + 5 + 6 + 5 + 1));
    EXPECT_EQ(bytes[0][57], 3); // First row, explicit little-endian u32.
    EXPECT_EQ(bytes[0][61], 2); // Requested rows.
    EXPECT_EQ(bytes[0][65], 5); // Total rows.
    EXPECT_EQ(bytes[0][69], 2); // Returned rows.
    const std::array<std::string_view, 3> input{bytes[0], bytes[1], bytes[2]};
    std::array<ListViewSnapshot, 3> output;
    ASSERT_TRUE(decode_list_views(input, output, error)) << error;
    EXPECT_EQ(output, source);
    EXPECT_TRUE(encode_list_views({}, {}, error));
    EXPECT_TRUE(decode_list_views({}, {}, error));
}

TEST(ListProtocol, MalformedPagesAndBudgetsRejectTheEntireBatch)
{
    const auto good = view_test::lists();
    std::string bytes, error;
    ASSERT_TRUE(encode_list_views(std::span{&good, 1}, std::span{&bytes, 1}, error));
    std::array<ListViewSnapshot, 2> output{good, good};
    const auto reject = [&](std::string_view malformed) {
        const std::array<std::string_view, 2> input{bytes, malformed};
        EXPECT_FALSE(decode_list_views(input, output, error));
        EXPECT_EQ(output[0], good);
        EXPECT_EQ(output[1], good);
    };
    for (size_t length = 0; length < bytes.size(); ++length) {
        reject(std::string_view{bytes}.substr(0, length));
    }
    reject(bytes + "x");
    reject(std::string(object_list_bytes_limit + 1, 'x'));
    for (size_t offset : {0u, 4u, 6u, 7u, 39u, 51u, 52u, 53u, 80u, 85u}) {
        auto bad = bytes;
        bad[offset] = char(255);
        reject(bad);
    }
    for (size_t offset : {40u, 57u, 61u, 65u, 69u, 81u}) {
        auto bad = bytes;
        put(bad, offset, UINT32_MAX);
        reject(bad);
    }
    auto nul = bytes;
    nul[85] = 0; // First cell's first character.
    reject(nul);
    for (int mode = 0; mode < 12; ++mode) {
        auto bad = good;
        auto& page = bad.pages[0];
        if (mode == 0) { page.rows.pop_back(); }
        if (mode == 1) { ++page.selection.first; }
        if (mode == 2) { page.rows[1].member = page.rows[0].member; }
        if (mode == 3) { page.rows[0].cells[0].resize(object_list_text_limit + 1, 'a'); }
        if (mode == 4) { page.rows[0].cells[0].reserve(object_list_bytes_limit); }
        if (mode == 5) { bad.pages.push_back(page); }
        if (mode == 6) { bad.pages.resize(object_list_batch_limit + 1); }
        if (mode == 7) { page.selection.language = LanguageID::invalid; }
        if (mode == 8) { page.total = UINT32_MAX; }
        if (mode == 9) { page.rows[0].member.type = ObjectType::creature; }
        if (mode == 10) { bad.pages.clear(); }
        if (mode == 11) {
            page.selection = view_test::lists(true).pages[0].selection;
            page.total = 131;
            page.rows = view_test::lists(true).pages[0].rows;
            for (auto& row : page.rows) {
                row.cells[0].assign(object_list_text_limit, 'a');
            }
        }
        const std::array input{good, std::move(bad)};
        std::array<std::string, 2> retained{"first", "second"};
        EXPECT_FALSE(encode_list_views(input, retained, error)) << mode;
        EXPECT_EQ(retained[0], "first");
        EXPECT_EQ(retained[1], "second");
    }
}

TEST(ListProtocol, ValuePagesPreservePositionsAndRejectForgedMembersOrUnusedCells)
{
    const auto good = view_test::value_lists();
    std::string bytes, error;
    ASSERT_TRUE(encode_list_views({&good, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes.substr(0, 8), std::string("RNWV\1\0\4\0", 8));
    const std::string_view wire = bytes;
    ListViewSnapshot output;
    ASSERT_TRUE(decode_list_views({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, good);
    EXPECT_EQ(output.pages[0].rows[0], output.pages[0].rows[1]);
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.pages[0].rows[0].member = view_test::lists().pages[0].rows[0].member; }
        if (mode == 1) { bad.pages[0].rows[0].member.version = 0; }
        if (mode == 2) { bad.pages[0].rows[0].cells[3] = "hidden"; }
        if (mode == 3) { bad.pages[1].rows[0].cells[1] = "hidden"; }
        if (mode == 4) { bad.pages[0].selection.owner.type = ObjectType::sound; }
        if (mode == 5) { bad.pages[0].selection.surface = ObjectListSurface::store_inventory; }
        std::string retained = "retained";
        EXPECT_FALSE(encode_list_views({&bad, 1}, {&retained, 1}, error)) << mode;
        EXPECT_EQ(retained, "retained");
    }
    for (size_t offset : {51u, 52u, 80u}) { // Owner type, surface, member type.
        auto bad = bytes;
        bad[offset] = static_cast<char>(255);
        const std::array<std::string_view, 2> input{bytes, bad};
        std::array retained{good, good};
        EXPECT_FALSE(decode_list_views(input, retained, error)) << offset;
        EXPECT_EQ(retained[0], good);
        EXPECT_EQ(retained[1], good);
    }
}

TEST(ListProtocol, ItemPropertiesCarryProfileAvailabilityWithoutChangingLegacyRows)
{
    const std::array source{view_test::property_lists(), view_test::property_lists(true), view_test::lists()};
    std::array<std::string, 3> bytes;
    std::string error;
    ASSERT_TRUE(encode_list_views(source, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNWV\1\0\4\0", 8));
    EXPECT_EQ(bytes[0][52], 4); // Surface tag selects the new row variant.
    EXPECT_EQ(bytes[0][81], 1); // Mask follows the canonical invalid member.
    EXPECT_EQ(bytes[0][82], 8); // First cell length.
    EXPECT_EQ(bytes[2][81], 5); // Legacy Store cell length, no mask byte.
    const std::array<std::string_view, 3> input{bytes[0], bytes[1], bytes[2]};
    std::array<ListViewSnapshot, 3> output;
    ASSERT_TRUE(decode_list_views(input, output, error)) << error;
    EXPECT_EQ(output, source);
    bytes = {};
    EXPECT_EQ(output[0].pages[0].rows.back().enabled_mask, 15);
    EXPECT_EQ(output[0].pages[0].rows[0].cells[0], "Property");
}

TEST(ListProtocol, ItemPropertyMasksMembersAndTruncationRejectAtomically)
{
    const auto good = view_test::property_lists();
    std::string bytes, error;
    ASSERT_TRUE(encode_list_views({&good, 1}, {&bytes, 1}, error));
    std::array retained{good, good};
    const auto reject = [&](std::string_view bad) {
        const std::array input{std::string_view{bytes}, bad};
        EXPECT_FALSE(decode_list_views(input, retained, error));
        EXPECT_EQ(retained[0], good);
        EXPECT_EQ(retained[1], good);
    };
    for (size_t length = 0; length < bytes.size(); ++length) {
        reject(std::string_view{bytes}.substr(0, length));
    }
    for (int mask : {0, 2, 14, 17, 255}) {
        auto bad = bytes;
        bad[81] = static_cast<char>(mask);
        reject(bad);
    }
    auto bad_member = bytes;
    bad_member[80] = static_cast<char>(ObjectType::item);
    reject(bad_member);
    reject(bytes + 'x');
    for (int mode = 0; mode < 5; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.pages[0].selection.owner.type = ObjectType::store; }
        if (mode == 1) { bad.pages[0].rows[0].enabled_mask = 0; }
        if (mode == 2) { bad.pages[0].rows[0].enabled_mask = 17; }
        if (mode == 3) { bad.pages[0].rows[0].member = bad.pages[0].selection.owner; }
        if (mode == 4) {
            bad = view_test::lists();
            bad.pages[0].rows[0].enabled_mask = 15;
        }
        const std::array input{good, bad};
        std::array<std::string, 2> output{"one", "two"};
        EXPECT_FALSE(encode_list_views(input, output, error)) << mode;
        EXPECT_EQ(output[0], "one");
        EXPECT_EQ(output[1], "two");
    }
}

TEST(ModuleProtocol, TitleAndProfileDetailsUseExplicitBoundedLayoutWithoutAreaGraphs)
{
    const std::array source{view_test::module(), view_test::module(true)};
    std::array<std::string, 2> bytes;
    std::string error;
    ASSERT_TRUE(validate_module_views(source, error)) << error;
    ASSERT_TRUE(encode_module_views(source, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNWV\1\0\5\0", 8));
    EXPECT_EQ(bytes[0][32], 6); // Title length.
    EXPECT_EQ(bytes[0].substr(36, 6), "Module");
    const std::array<std::string_view, 2> input{bytes[0], bytes[1]};
    std::array<ModuleViewSnapshot, 2> output;
    ASSERT_TRUE(decode_module_views(input, output, error)) << error;
    EXPECT_EQ(output, source);
    EXPECT_TRUE(encode_module_views({}, {}, error));
    EXPECT_TRUE(decode_module_views({}, {}, error));
    EXPECT_TRUE(validate_module_views({}, error));
}

TEST(ModuleProtocol, InvalidTitleScopeRowsAndWireLeaveTheWholeBatchUntouched)
{
    const auto good = view_test::module();
    std::string bytes, error;
    ASSERT_TRUE(encode_module_views(std::span{&good, 1}, std::span{&bytes, 1}, error));
    std::array<ModuleViewSnapshot, 2> output{good, good};
    const auto reject = [&](std::string_view bad) {
        const std::array<std::string_view, 2> input{bytes, bad};
        EXPECT_FALSE(decode_module_views(input, output, error));
        EXPECT_EQ(output[0], good);
        EXPECT_EQ(output[1], good);
    };
    for (size_t length = 0; length < bytes.size(); ++length) {
        reject(std::string_view{bytes}.substr(0, length));
    }
    reject(bytes + "x");
    reject(std::string(object_inspection_bytes_limit + 1, 'x'));
    for (size_t offset : {0u, 4u, 6u, 7u, 36u, 49u, 50u, 51u}) {
        auto bad = bytes;
        bad[offset] = char(255);
        reject(bad);
    }
    for (size_t offset : {32u, 55u, 59u}) {
        auto bad = bytes;
        put(bad, offset, UINT32_MAX);
        reject(bad);
    }
    auto nul = bytes;
    nul[36] = 0;
    reject(nul);
    for (int mode = 0; mode < 7; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.name.assign(object_inspection_text_limit + 1, 'x'); }
        if (mode == 1) { bad.view.selection.object.type = ObjectType::area; }
        if (mode == 2) { bad.view.selection.surface = ObjectInspectionSurface::creature_sheet; }
        if (mode == 3) { bad.view.selection.language = LanguageID::invalid; }
        if (mode == 4) { bad.name = std::string("a\0b", 3); }
        if (mode == 5) { bad.name = std::string(1, char(255)); }
        if (mode == 6) { bad.view.rows.assign(object_inspection_rows_limit, {"Text", "Label", std::string(object_inspection_text_limit, 'x')}); }
        const std::array input{good, bad};
        std::array<std::string, 2> retained{"one", "two"};
        EXPECT_FALSE(validate_module_views(input, error)) << mode;
        EXPECT_FALSE(encode_module_views(input, retained, error)) << mode;
        EXPECT_EQ(retained[0], "one");
        EXPECT_EQ(retained[1], "two");
    }
}

TEST(ViewProtocol, VariablesRoundTripBothScopesAndExactScalarBits)
{
    auto empty = view_test::variables(false, true);
    empty.pages[0].selection.first = empty.pages[0].total;
    empty.pages[0].rows.clear();
    const std::array source{view_test::variables(), view_test::variables(true, true), empty};
    std::array<std::string, 3> bytes;
    std::string error;
    ASSERT_TRUE(validate_variable_views(source, error)) << error;
    ASSERT_TRUE(encode_variable_views(source, bytes, error)) << error;
    EXPECT_EQ(bytes[0].substr(0, 8), std::string("RNWV\1\0\6\0", 8));
    // Empty first name, integer tag/mask, then INT32_MIN in little endian.
    EXPECT_EQ(bytes[0].substr(68, 10), std::string("\0\0\0\0\1\1\0\0\0\x80", 10));
    const std::array<std::string_view, 3> input{bytes[0], bytes[1], bytes[2]};
    std::array<VariableViewSnapshot, 3> output;
    ASSERT_TRUE(decode_variable_views(input, output, error)) << error;
    EXPECT_EQ(output, source);
    EXPECT_EQ(std::bit_cast<uint32_t>(output[0].pages[0].rows[2].value.floating), 0x80000000u);
    EXPECT_TRUE(output[2].pages[0].rows.empty());
    bytes = {};
    EXPECT_EQ(output[0].pages[0].rows.back().value.string, "café <&>");
}

TEST(ViewProtocol, VariablesRejectMalformedWireAndBatchesWithoutPublication)
{
    const auto good = view_test::variables();
    std::string bytes, error;
    ASSERT_TRUE(encode_variable_views({&good, 1}, {&bytes, 1}, error)) << error;
    std::array<VariableViewSnapshot, 2> output{good, good};
    const auto reject = [&](std::string_view bad) {
        const std::array input{std::string_view{bytes}, bad};
        EXPECT_FALSE(decode_variable_views(input, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output[0], good);
        EXPECT_EQ(output[1], good);
    };
    for (size_t length = 0; length < bytes.size(); ++length) {
        reject(std::string_view{bytes}.substr(0, length));
    }
    for (size_t offset : {4u, 6u, 7u, 40u, 64u, 68u, 72u, 73u}) {
        auto bad = bytes;
        bad[offset] = static_cast<char>(255);
        reject(bad);
    }
    auto bad = bytes;
    put(bad, 100, 0x7fc00000); // Float row becomes a NaN.
    reject(bad);
    bad = bytes;
    bad.back() = static_cast<char>(255);
    reject(bad);
    bad = bytes;
    bad.back() = 0;
    reject(bad);
    reject(bytes + 'x');
    reject(std::string(scalar_variable_bytes_limit + 1, 'x'));
}

TEST(ViewProtocol, VariablesRejectInvalidNativeScopeSelectionsAndStorage)
{
    const auto good = view_test::variables();
    std::string error;
    std::array<std::string, 2> output{"keep one", "keep two"};
    const auto before = output;
    for (int mode = 0; mode < 10; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.scope.type = ObjectType::player; }
        if (mode == 1) { bad.scope = view_test::module().view.selection.object; }
        if (mode == 2) { bad.pages[0].selection.owner = view_test::module().view.selection.object; }
        if (mode == 3) { bad.pages.clear(); }
        if (mode == 4) { bad.pages.push_back(bad.pages[0]); }
        if (mode == 5) { bad.pages[0].selection.count = 0; }
        if (mode == 6) { bad.pages[0].rows[0].value.string = "inactive"; }
        if (mode == 7) { bad.pages[0].rows[0].value.type = static_cast<ScalarVariableType>(0); }
        if (mode == 8) { bad.pages[0].rows.back().value.string.assign(scalar_variable_text_limit + 1, 'x'); }
        if (mode == 9) { bad.pages[0].rows.reserve(scalar_variable_bytes_limit / sizeof(ScalarVariableRow) + 1); }
        const std::array input{good, std::move(bad)};
        EXPECT_FALSE(validate_variable_views(input, error)) << mode;
        EXPECT_FALSE(encode_variable_views(input, output, error)) << mode;
        EXPECT_EQ(output, before);
    }
    std::array<VariableViewSnapshot, view_batch_limit + 1> many;
    std::array<std::string, view_batch_limit + 1> strings;
    EXPECT_FALSE(encode_variable_views(many, strings, error));
    EXPECT_FALSE(encode_variable_views({&good, 1}, {}, error));
    EXPECT_TRUE(encode_variable_views({}, {}, error));
    EXPECT_TRUE(decode_variable_views({}, {}, error));
}

TEST(ViewProtocol, TruncatedBatchReportsByteOffsetAndKeepsPriorOutputs)
{
    const auto source = view_test::lists();
    std::string wire, error;
    ASSERT_TRUE(encode_list_views({&source, 1}, {&wire, 1}, error));
    const std::array<std::string_view, 2> input{wire, std::string_view{wire}.substr(0, 11)};
    std::array output{source, source};
    EXPECT_FALSE(decode_list_views(input, output, error));
    EXPECT_NE(error.find("Truncated view payload"), error.npos) << error;
    EXPECT_NE(error.find("decode batch row=1 payload_bytes=11"), error.npos);
    EXPECT_NE(error.find("integer offset=8 width=8 remaining=3"), error.npos);
    EXPECT_NE(error.find("view_protocol_internal.hpp:"), error.npos);
    EXPECT_EQ(output[0], source);
    EXPECT_EQ(output[1], source);
}

namespace {
TEST(InventoryViewProtocol, SelectedPagesRoundTripAndRejectMalformedRowsAtomically)
{
    auto source = view_test::inventory_pages();
    std::string error, encoded;
    ASSERT_TRUE(validate_inventory_views({&source, 1}, error)) << error;
    ASSERT_TRUE(encode_inventory_views({&source, 1}, {&encoded, 1}, error)) << error;
    const std::string_view bytes = encoded;
    InventoryPageSnapshot decoded;
    ASSERT_TRUE(decode_inventory_views({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    const auto saved = decoded;
    const auto old_bytes = encoded;
    source.pages[0].items[0].height = 0;
    EXPECT_FALSE(encode_inventory_views({&source, 1}, {&encoded, 1}, error));
    EXPECT_EQ(encoded, old_bytes);
    source = view_test::inventory_pages();
    source.pages[1].selection = source.pages[0].selection;
    EXPECT_FALSE(validate_inventory_views({&source, 1}, error));
    source = view_test::inventory_pages();
    source.pages[0].items[1].source_index = source.pages[0].items[0].source_index;
    EXPECT_FALSE(validate_inventory_views({&source, 1}, error));
    source = view_test::inventory_pages();
    source.pages[0].selection.owner.type = ObjectType::item;
    EXPECT_FALSE(validate_inventory_views({&source, 1}, error));
    const std::string_view truncated{old_bytes.data(), old_bytes.size() - 1};
    EXPECT_FALSE(decode_inventory_views({&truncated, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded, saved);
    std::array<InventoryPageSnapshot, 2> previous{saved, saved};
    const std::array<std::string_view, 2> mixed{std::string_view{old_bytes}, truncated};
    EXPECT_FALSE(decode_inventory_views(mixed, previous, error));
    EXPECT_EQ(previous[0], saved);
    EXPECT_EQ(previous[1], saved);
    std::string trailing = old_bytes + 'x';
    const std::string_view trailing_bytes = trailing;
    EXPECT_FALSE(decode_inventory_views({&trailing_bytes, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded, saved);
}

TEST(InventoryViewProtocol, VersionOneRepresentsBothGridsAndAbsenceAndRejectsUnknownVersions)
{
    auto source = view_test::inventory_pages();
    std::string error, encoded;
    ASSERT_TRUE(encode_inventory_views({&source, 1}, {&encoded, 1}, error)) << error;
    EXPECT_EQ(encoded.substr(0, 8), std::string("RNWV\1\0\12\0", 8));
    std::string_view bytes = encoded;
    InventoryPageSnapshot decoded;
    ASSERT_TRUE(decode_inventory_views({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    source.pages.resize(1);
    auto& page = source.pages[0];
    page.selection.page = 0;
    page.page_count = page.row_count = page.column_count = 0;
    page.items.clear(); // Equipment remains independently populated.
    ASSERT_TRUE(encode_inventory_views({&source, 1}, {&encoded, 1}, error)) << error;
    bytes = encoded;
    ASSERT_TRUE(decode_inventory_views({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    const auto saved = decoded;
    const auto saved_bytes = encoded;
    for (const char version : {char{0}, char{2}, char{3}}) {
        encoded[4] = version;
        bytes = encoded;
        EXPECT_FALSE(decode_inventory_views({&bytes, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, saved);
    }
    encoded = saved_bytes;
    for (uint32_t mask = 1; mask < 7; ++mask) {
        page.page_count = mask & 1 ? 1 : 0;
        page.row_count = mask & 2 ? 1 : 0;
        page.column_count = mask & 4 ? 1 : 0;
        EXPECT_FALSE(encode_inventory_views({&source, 1}, {&encoded, 1}, error));
        EXPECT_EQ(encoded, saved_bytes);
    }
    source = saved;
    source.pages[0].selection.page = 1;
    EXPECT_FALSE(validate_inventory_views({&source, 1}, error));
    source = saved;
    source.pages[0].items = view_test::inventory_pages().pages[0].items;
    EXPECT_FALSE(validate_inventory_views({&source, 1}, error));
    auto invalid_bytes = saved_bytes;
    invalid_bytes[4] = 2;
    const std::array<std::string_view, 2> batch{saved_bytes, invalid_bytes};
    std::array<InventoryPageSnapshot, 2> previous{saved, saved};
    EXPECT_FALSE(decode_inventory_views(batch, previous, error));
    EXPECT_EQ(previous[0], saved);
    EXPECT_EQ(previous[1], saved);
}

TEST(InventoryViewProtocol, SixteenFullPagesStayWithinExplicitWireAndOwnedBounds)
{
    const auto source = view_test::inventory_pages(true);
    std::string error, encoded;
    ASSERT_TRUE(validate_inventory_views({&source, 1}, error)) << error;
    ASSERT_TRUE(encode_inventory_views({&source, 1}, {&encoded, 1}, error)) << error;
    EXPECT_LT(encoded.size(), 64 * 1024u);
    EXPECT_LE(encoded.size(), inventory_view_bytes_limit);
    const std::string_view bytes = encoded;
    InventoryPageSnapshot decoded;
    ASSERT_TRUE(decode_inventory_views({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    size_t owned_bytes = sizeof(decoded) + decoded.pages.capacity() * sizeof(WorkspaceInventoryPage);
    for (const auto& page : decoded.pages) {
        owned_bytes += page.items.capacity() * sizeof(WorkspaceInventoryCell);
    }
    RecordProperty("maximal_inventory_wire_bytes", static_cast<int>(encoded.size()));
    RecordProperty("maximal_inventory_owned_bytes", static_cast<int>(owned_bytes));
    EXPECT_LE(owned_bytes, inventory_view_bytes_limit);
}

TEST(ItemIconViewProtocol, SelectedLayersRoundTripAndRejectMalformedRowsAtomically)
{
    auto source = view_test::item_icons();
    std::string error, encoded;
    ASSERT_TRUE(validate_item_icon_views({&source, 1}, error)) << error;
    ASSERT_TRUE(encode_item_icon_views({&source, 1}, {&encoded, 1}, error)) << error;
    const auto saved_bytes = encoded;
    const std::string_view bytes = encoded;
    ItemIconViewSnapshot decoded;
    ASSERT_TRUE(decode_item_icon_views({&bytes, 1}, {&decoded, 1}, error)) << error;
    ASSERT_EQ(decoded.context, source.context);
    ASSERT_EQ(decoded.scope, source.scope);
    ASSERT_EQ(decoded.icons.items.size(), 2u);
    EXPECT_EQ(decoded.icons.world, source.icons.world);
    EXPECT_EQ(decoded.icons.items[0].item, source.icons.items[0].item);
    EXPECT_EQ(decoded.icons.items[0].layers.count, 1u);
    EXPECT_EQ(decoded.icons.items[1].layers.first, 1u);
    EXPECT_EQ(decoded.icons.items[1].layers.count, 0u);
    ASSERT_EQ(decoded.icons.layers.size(), 1u);
    EXPECT_EQ(decoded.icons.layers[0].resource, "biorgba");
    EXPECT_EQ(decoded.icons.layers[0].fallback, "fallback_icon");
    EXPECT_EQ(decoded.icons.layers[0].plt_colors.data[plt_layer_cloth1], 17);
    EXPECT_EQ(decoded.icons.layers[0].part, 3);
    EXPECT_EQ(decoded.icons.layers[0].flags, ObjectItemIconFlags::allow_default);

    source.icons.items[0].layers.count = 7;
    EXPECT_FALSE(encode_item_icon_views({&source, 1}, {&encoded, 1}, error));
    EXPECT_EQ(encoded, saved_bytes);
    source = view_test::item_icons();
    source.icons.layers[0].part = ObjectItemVisualState::model_part_count;
    EXPECT_FALSE(validate_item_icon_views({&source, 1}, error));
    source = view_test::item_icons();
    source.icons.layers[0].flags = 128;
    EXPECT_FALSE(validate_item_icon_views({&source, 1}, error));
    source = view_test::item_icons();
    source.icons.layers[0].resource.clear();
    source.icons.layers[0].fallback.clear();
    EXPECT_FALSE(validate_item_icon_views({&source, 1}, error));
    source = view_test::item_icons();
    source.icons.variant = 2;
    EXPECT_FALSE(validate_item_icon_views({&source, 1}, error));
    const std::string_view truncated{saved_bytes.data(), saved_bytes.size() - 1};
    EXPECT_FALSE(decode_item_icon_views({&truncated, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded.icons.layers[0].resource, "biorgba");
    std::string bad = saved_bytes;
    bad[40] = 2; // Variant follows the 32-byte header and Area handle.
    std::string_view bad_wire = bad;
    EXPECT_FALSE(decode_item_icon_views({&bad_wire, 1}, {&decoded, 1}, error));
    bad = saved_bytes;
    bad[53] = 1; // First Item's layer range must start at zero.
    bad_wire = bad;
    EXPECT_FALSE(decode_item_icon_views({&bad_wire, 1}, {&decoded, 1}, error));
    bad = saved_bytes;
    bad.back() = static_cast<char>(128); // Unknown layer flag.
    bad_wire = bad;
    EXPECT_FALSE(decode_item_icon_views({&bad_wire, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded.icons.layers[0].resource, "biorgba");
    std::array<ItemIconViewSnapshot, 2> previous{decoded, decoded};
    const std::array<std::string_view, 2> mixed{std::string_view{saved_bytes}, truncated};
    EXPECT_FALSE(decode_item_icon_views(mixed, previous, error));
    EXPECT_EQ(previous[0].icons.layers[0].resource, "biorgba");
    EXPECT_EQ(previous[1].icons.layers[0].resource, "biorgba");
    std::string trailing = saved_bytes + 'x';
    const std::string_view trailing_bytes = trailing;
    EXPECT_FALSE(decode_item_icon_views({&trailing_bytes, 1}, {&decoded, 1}, error));
}

TEST(ItemIconViewProtocol, MaximalSelectedBatchFitsWireAndOwnedLimits)
{
    const auto source = view_test::item_icons(true);
    std::string error, encoded;
    ASSERT_TRUE(validate_item_icon_views({&source, 1}, error)) << error;
    ASSERT_TRUE(encode_item_icon_views({&source, 1}, {&encoded, 1}, error)) << error;
    EXPECT_LE(encoded.size(), item_icon_view_bytes_limit);
    const std::string_view bytes = encoded;
    ItemIconViewSnapshot decoded;
    ASSERT_TRUE(decode_item_icon_views({&bytes, 1}, {&decoded, 1}, error)) << error;
    ASSERT_EQ(decoded.icons.items.size(), object_list_page_limit);
    ASSERT_EQ(decoded.icons.layers.size(), object_list_page_limit * ObjectItemIconState::max_layers_per_variant);
    EXPECT_EQ(decoded.icons.items.back().layers.first, source.icons.items.back().layers.first);
    EXPECT_EQ(decoded.icons.layers.back().resource, source.icons.layers.back().resource);
    EXPECT_EQ(decoded.icons.layers.back().fallback, source.icons.layers.back().fallback);
    size_t owned = sizeof(decoded) + decoded.icons.items.capacity() * sizeof(WorkspaceItemIcon)
        + decoded.icons.layers.capacity() * sizeof(WorkspaceItemIconLayer);
    for (const auto& layer : decoded.icons.layers) {
        owned += layer.resource.capacity() + layer.fallback.capacity() + 2;
    }
    RecordProperty("maximal_icon_wire_bytes", static_cast<int>(encoded.size()));
    RecordProperty("maximal_icon_owned_bytes", static_cast<int>(owned));
    EXPECT_LE(owned, item_icon_view_bytes_limit);
}
}

namespace {

TEST(ViewProtocol, NamedInspectionRowsHaveExplicitVersionAndAtomicBounds)
{
    InspectionViewSnapshot input{{456, 3, 12}, handle(ObjectType::area, 1), {}, 9, 2,
        {{{handle(ObjectType::creature, 2), "energy", 2}, {{"Energy", "Charge", "ninety"}}}}};
    std::string bytes, error;
    ASSERT_TRUE(encode_inspection_views({&input, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1);
    EXPECT_EQ(uint8_t(bytes[6]), 3);
    EXPECT_EQ(uint8_t(bytes[7]), 1);
    std::string_view wire = bytes;
    InspectionViewSnapshot output;
    ASSERT_TRUE(decode_inspection_views({&wire, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    for (size_t length = 0; length < bytes.size(); ++length) {
        wire = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_inspection_views({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = input;
        switch (mode) {
        case 0:
            bad.views = {{ObjectInspectionSelection{input.scope}, {}}};
            break;
        case 1:
            bad.generation = 0;
            break;
        case 2:
            bad.manifest_subscription = 0;
            break;
        case 3:
            bad.information[0].rows[0].label.clear();
            break;
        case 4:
            bad.information[0].rows[0].value.resize(object_inspection_text_limit + 1);
            break;
        case 5:
            bad.information.push_back(bad.information[0]);
            break;
        }
        std::array inputs{input, bad};
        std::array<std::string, 2> retained{"first", "second"};
        EXPECT_FALSE(encode_inspection_views(inputs, retained, error)) << mode;
        EXPECT_EQ(retained[0], "first");
        EXPECT_EQ(retained[1], "second");
    }
    input.scope = handle(ObjectType::module, 1);
    input.information[0].selection.object = input.scope;
    ASSERT_TRUE(encode_inspection_views({&input, 1}, {&bytes, 1}, error));
    wire = bytes;
    ASSERT_TRUE(decode_inspection_views({&wire, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
    bytes[7] = 0;
    EXPECT_FALSE(decode_inspection_views({&wire, 1}, {&output, 1}, error));
}

}

namespace {
using namespace nw::server;

TEST(InformationRecordProtocol, ObjectReferencesUseVersionFourAndKeepFullBitsAcrossAllScopes)
{
    using namespace nw;
    using smalls::DataValueType;
    auto metadata = record_test::manifest();
    metadata.views[0].records.columns.push_back({"targets", "object[2]", "object", DataValueType::object, true, 2});
    std::string error, bytes;
    const ObjectHandle reference{ObjectID{0xfedcba98}, ObjectType::store, 0xfedcba};
    for (const auto type : {ObjectType::area, ObjectType::module, ObjectType::encounter}) {
        for (uint32_t rows : {0u, 1u, 128u, 129u}) {
            auto request = record_test::request();
            const ObjectHandle scope{ObjectID{17}, type, 9};
            request.area = ObjectHandle{};
            if (type == ObjectType::area) {
                request.area = scope;
            } else if (type == ObjectType::module) {
                request.module = scope;
            } else {
                request.object = scope;
            }
            request.records[0].owner = scope;
            auto input = record_test::values(rows);
            input.scope = scope;
            input.results[0].selection = request.records[0];
            uint32_t first = 0;
            for (auto& page : input.results[0].pages) {
                const auto count = std::min(128u, rows - first);
                for (uint32_t i = 0; i < count; ++i) {
                    page.objects.insert(page.objects.end(), {reference, ObjectHandle{}});
                }
                first += count;
            }
            ASSERT_TRUE(validate_information_records(metadata, request, input, error)) << error;
            ASSERT_TRUE(encode_information_records({&input, 1}, {&bytes, 1}, error)) << error;
            EXPECT_EQ(uint8_t(bytes[4]), 1u);
            const std::string_view wire = bytes;
            InformationRecordsView output;
            ASSERT_TRUE(decode_information_records({&wire, 1}, {&output, 1}, error)) << error;
            EXPECT_EQ(output, input);
            EXPECT_TRUE(validate_information_records(metadata, request, output, error)) << error;
            if (rows == 1) {
                std::string packed;
                for (auto handle : input.results[0].pages[0].objects) {
                    for (unsigned shift = 0; shift < 64; shift += 8) {
                        packed.push_back(char(handle.to_ull() >> shift));
                    }
                }
                EXPECT_EQ(bytes.substr(bytes.size() - packed.size()), packed);
            }
        }
    }
}

TEST(InformationRecordProtocol, ObjectReferenceCorruptionCountsAndBudgetsRejectAtomically)
{
    using namespace nw;
    auto metadata = record_test::manifest();
    metadata.views[0].records.columns.push_back({"target", "object", "object", smalls::DataValueType::object});
    const auto request = record_test::request();
    auto input = record_test::values(1);
    const ObjectHandle reference{ObjectID{0x80000001}, ObjectType::player, 0xfffffe};
    input.results[0].pages[0].objects = {reference};
    std::string bytes, error;
    ASSERT_TRUE(encode_information_records({&input, 1}, {&bytes, 1}, error)) << error;
    auto output = input;
    for (size_t end = 0; end < bytes.size(); ++end) {
        const std::string_view wire{bytes.data(), end};
        EXPECT_FALSE(decode_information_records({&wire, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (int mode = 0; mode < 7; ++mode) {
        auto bad = bytes;
        if (mode == 0) { bad[4] = 0; }
        if (mode == 1) { bad[4] = 2; }
        if (mode == 2) { bad[bad.size() - 12] = char(255); }
        if (mode == 3) { bad[bad.size() - 1] = char(255); } // Unknown type.
        if (mode == 4) {
            for (size_t i = 0; i < 3; ++i) {
                bad[bad.size() - 4 + i] = char(255);
            }
        }
        if (mode == 5) {
            for (size_t i = 0; i < 4; ++i) {
                bad[bad.size() - 8 + i] = char(uint32_t(object_invalid) >> (8 * i));
            }
        }
        if (mode == 6) { bad.push_back('x'); }
        const std::string_view wire = bad;
        EXPECT_FALSE(decode_information_records({&wire, 1}, {&output, 1}, error)) << mode;
        EXPECT_EQ(output, input);
    }
    auto bad = input;
    bad.results[0].pages[0].objects.clear();
    EXPECT_FALSE(validate_information_records(metadata, request, bad, error));
    bad.results[0].pages[0].objects = {reference, reference};
    EXPECT_FALSE(validate_information_records(metadata, request, bad, error));
    bad.results[0].pages[0].objects.resize(information_records_bytes_limit / sizeof(ObjectHandle), reference);
    std::array<std::string, 2> retained{"first", "second"};
    const std::array batch{input, bad};
    EXPECT_FALSE(encode_information_records(batch, retained, error));
    EXPECT_EQ(retained, (std::array<std::string, 2>{"first", "second"}));
    bad = input;
    bad.results[0].pages[0].objects[0].type = ObjectType::invalid;
    EXPECT_FALSE(validate_information_records(metadata, request, bad, error));
}

TEST(InformationRecordProtocol, CompleteTypedResultsRoundTripAgainstAnUnrelatedSchema)
{
    const auto metadata = record_test::manifest();
    const auto request = record_test::request();
    std::string bytes, error;
    for (uint32_t count : {0u, 1u, 128u, 129u, 257u}) {
        const auto input = record_test::values(count);
        ASSERT_TRUE(validate_information_records(metadata, request, input, error)) << error;
        ASSERT_TRUE(encode_information_records({&input, 1}, {&bytes, 1}, error)) << error;
        EXPECT_EQ(bytes.substr(0, 8), std::string("RNWV\1\0\16\0", 8));
        const std::string_view wire = bytes;
        InformationRecordsView output;
        ASSERT_TRUE(decode_information_records({&wire, 1}, {&output, 1}, error)) << error;
        EXPECT_EQ(input, output);
        EXPECT_TRUE(validate_information_records(metadata, request, output, error)) << error;
    }
    auto extended_metadata = metadata;
    extended_metadata.views[0].records.parameters.push_back("variant");
    ASSERT_TRUE(encode_propset_manifests({&extended_metadata, 1}, {&bytes, 1}, error)) << error;
    EXPECT_EQ(uint8_t(bytes[4]), 1u);
    std::string_view wire = bytes;
    PropsetManifest decoded_metadata;
    ASSERT_TRUE(decode_propset_manifests({&wire, 1}, {&decoded_metadata, 1}, error)) << error;
    EXPECT_EQ(decoded_metadata, extended_metadata);
    bytes[4] = 8;
    EXPECT_FALSE(decode_propset_manifests({&wire, 1}, {&decoded_metadata, 1}, error));
    EXPECT_EQ(decoded_metadata, extended_metadata);
    for (auto type : {nw::ObjectType::area, nw::ObjectType::module, nw::ObjectType::creature}) {
        auto extended = record_test::values();
        extended.scope.type = type;
        extended.results[0].selection.owner = extended.scope;
        extended.results[0].selection.arguments.push_back(-19);
        ASSERT_TRUE(encode_information_records({&extended, 1}, {&bytes, 1}, error)) << error;
        EXPECT_EQ(uint8_t(bytes[4]), view_protocol_version);
        wire = bytes;
        InformationRecordsView decoded;
        ASSERT_TRUE(decode_information_records({&wire, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded, extended);
        bytes[4] = 2;
        EXPECT_FALSE(decode_information_records({&wire, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, extended);
    }
}

TEST(InformationRecordProtocol, InvalidIdentityShapeAndIncompleteResultsCannotPublish)
{
    const auto metadata = record_test::manifest();
    const auto request = record_test::request();
    const auto input = record_test::values();
    std::string error;
    for (int mode = 0; mode < 20; ++mode) {
        auto bad = input;
        if (mode == 0) { ++bad.context.world; }
        if (mode == 1) { ++bad.context.sequence; }
        if (mode == 2) { ++bad.generation; }
        if (mode == 3) { ++bad.catalogue_generation; }
        if (mode == 4) { ++bad.scope.version; }
        if (mode == 5) { bad.manifest_subscription = bad.context.subscription; }
        if (mode == 6) { bad.results.clear(); }
        if (mode == 7) { bad.results.push_back(bad.results[0]); }
        if (mode == 8) { ++bad.results[0].selection.owner.version; }
        if (mode == 9) { ++bad.results[0].selection.view; }
        if (mode == 10) { bad.results[0].selection.client = 1; }
        if (mode == 11) { ++bad.results[0].selection.arguments[0]; }
        if (mode == 12) { bad.results[0].total = 65537; }
        if (mode == 13) { bad.results[0].pages.pop_back(); }
        if (mode == 14) { bad.results[0].pages[1].integers.clear(); }
        if (mode == 15) { bad.results[0].pages[1].reals.push_back(1); }
        if (mode == 16) { bad.results[0].pages[1].booleans[0] = 2; }
        if (mode == 17) { bad.results[0].pages[1].strings.back().assign(nw::Resref::maximum_size + 1, 'a'); }
        if (mode == 18) { bad.results[0].pages[1].strings[0] = std::string("bad\0text", 8); }
        if (mode == 19) { bad.results[0].pages[1].reals[0] = std::numeric_limits<float>::infinity(); }
        EXPECT_FALSE(validate_information_records(metadata, request, bad, error)) << mode;
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
    auto bad_request = request;
    bad_request.records[0].arguments.clear();
    EXPECT_FALSE(validate_information_records(metadata, bad_request, input, error));
    auto denied = metadata;
    denied.views[0].records.clients = 1;
    EXPECT_FALSE(validate_information_records(denied, request, input, error));
}

TEST(InformationRecordProtocol, CorruptWireAndOversizedBatchesPreservePreviousOutputs)
{
    const auto input = record_test::values(1);
    std::string bytes, error;
    ASSERT_TRUE(encode_information_records({&input, 1}, {&bytes, 1}, error)) << error;
    auto output = input;
    for (size_t length = 0; length < bytes.size(); ++length) {
        const auto truncated = std::string_view{bytes}.substr(0, length);
        EXPECT_FALSE(decode_information_records({&truncated, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (size_t offset : {size_t{4}, size_t{6}, size_t{64}, size_t{81}, size_t{93}, size_t{97}}) {
        auto bad = bytes;
        bad[offset] = char(255);
        const std::string_view wire = bad;
        EXPECT_FALSE(decode_information_records({&wire, 1}, {&output, 1}, error)) << offset;
        EXPECT_EQ(output, input);
    }
    bytes.push_back('x');
    const std::array<std::string_view, 2> wires{std::string_view{bytes}.substr(0, bytes.size() - 1), bytes};
    std::array<InformationRecordsView, 2> outputs{input, input};
    EXPECT_FALSE(decode_information_records(wires, outputs, error));
    EXPECT_EQ(outputs[0], input);
    EXPECT_EQ(outputs[1], input);
    const std::array inputs{input, record_test::values(1024, 2048)};
    std::array<std::string, 2> retained{"first", "second"};
    EXPECT_FALSE(encode_information_records(inputs, retained, error));
    EXPECT_EQ(retained[0], "first");
    EXPECT_EQ(retained[1], "second");
}

TEST(ViewProtocol, AreaSpatialDeltaCodecBoundsAndExactBits)
{
    AreaSpatialDelta source{{456, 1, 13}, 12, handle(ObjectType::area, 1),
        {{handle(ObjectType::placeable, 2), {-0.0f, 2, 3}, {0, 1, 0}, {1, 2, 3}}}};
    std::string wire, error;
    ASSERT_TRUE(encode_area_spatial_deltas({&source, 1}, {&wire, 1}, error)) << error;
    ASSERT_EQ(wire.size(), 96u);
    const std::string_view bytes = wire;
    AreaSpatialDelta decoded;
    ASSERT_TRUE(decode_area_spatial_deltas({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.objects[0].position.x), 0x80000000u);
    {
        auto maximum = source;
        for (uint32_t i = 1; i < area_spatial_delta_rows_limit; ++i) {
            auto row = source.objects[0];
            row.object = handle(ObjectType::placeable, i + 2);
            maximum.objects.push_back(row);
        }
        std::string encoded;
        ASSERT_TRUE(encode_area_spatial_deltas({&maximum, 1}, {&encoded, 1}, error)) << error;
        EXPECT_EQ(encoded.size(), 52u + 44u * area_spatial_delta_rows_limit);
        const std::string_view input = encoded;
        AreaSpatialDelta restored;
        ASSERT_TRUE(decode_area_spatial_deltas({&input, 1}, {&restored, 1}, error)) << error;
        EXPECT_EQ(restored, maximum);
        encoded.push_back('x');
        const std::array<std::string_view, 2> mixed{wire, encoded};
        std::array<AreaSpatialDelta, 2> outputs{source, source};
        EXPECT_FALSE(decode_area_spatial_deltas(mixed, outputs, error));
        EXPECT_EQ(outputs[0], source);
        EXPECT_EQ(outputs[1], source);
    }
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = bytes.substr(0, size);
        EXPECT_FALSE(decode_area_spatial_deltas({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, source);
    }
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = wire;
        if (mode == 0) { invalid.push_back('x'); }
        if (mode == 1) { invalid[7] = 1; }
        if (mode == 2) { invalid[48] = 17; }
        if (mode == 3) {
            for (size_t j = 84; j < 88; ++j) {
                invalid[j] = 0;
            }
        }
        const std::string_view input = invalid;
        EXPECT_FALSE(decode_area_spatial_deltas({&input, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, source);
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = source;
        if (mode == 0) { invalid.baseline = 13; }
        if (mode == 1) { invalid.objects.push_back(invalid.objects[0]); }
        if (mode == 2) { invalid.objects[0].scale.y = -1; }
        if (mode == 3) { invalid.objects[0].position.x = INFINITY; }
        if (mode == 4) { invalid.objects.clear(); }
        if (mode == 5) { invalid.objects.resize(17, source.objects[0]); }
        const std::array input{source, invalid};
        std::array<std::string, 2> output{"first", "second"};
        EXPECT_FALSE(encode_area_spatial_deltas(input, output, error));
        EXPECT_EQ(output[0], "first");
        EXPECT_EQ(output[1], "second");
    }
}

TEST(ViewProtocol, PolygonSpatialDeltasTranslateWithoutReplacingPointsAndRejectOtherTransforms)
{
    auto baseline = view_test::area();
    const auto object = handle(ObjectType::trigger, 2);
    baseline.view.objects.push_back({.object = object, .orientation = {0, 1, 0}, .scale = {2, 3, 1}});
    baseline.view.toolset.objects.push_back({.object = 0, .points = {0, 3}});
    baseline.view.toolset.points = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}};
    std::string error;
    ASSERT_TRUE(validate_area_views({&baseline, 1}, error)) << error;
    const AreaSpatialDelta translation{{456, 1, 13}, 12, baseline.view.area,
        {{object, {4, 5, 6}, {0, 1, 0}, {2, 3, 1}}}};
    auto applied = baseline;
    const auto* points = applied.view.toolset.points.data();
    ASSERT_TRUE(apply_area_spatial_deltas({&translation, 1}, {&applied, 1}, error)) << error;
    EXPECT_EQ(applied.view.toolset, baseline.view.toolset);
    EXPECT_EQ(applied.view.toolset.points.data(), points);
    EXPECT_EQ(applied.view.objects[0].position, translation.objects[0].position);
    for (int mode = 0; mode < 2; ++mode) {
        auto invalid = translation;
        if (mode == 0) {
            invalid.objects[0].orientation = {1, 0, 0};
        } else {
            invalid.objects[0].scale.x = 4;
        }
        std::array output{baseline, baseline};
        const std::array input{translation, invalid};
        EXPECT_FALSE(apply_area_spatial_deltas(input, output, error));
        for (const auto& row : output) {
            EXPECT_EQ(row.view, baseline.view);
            EXPECT_EQ(row.context, baseline.context);
        }
    }
}

TEST(ViewProtocol, AreaSpatialDeltasApplyAtomicallyWithoutReplacingAssets)
{
    auto baseline = view_test::area();
    baseline.view.objects.push_back({.object = handle(ObjectType::placeable, 2), .models = {0, 1}});
    baseline.view.models.push_back({.model = "unchanged"});
    std::string error;
    ASSERT_TRUE(validate_area_views({&baseline, 1}, error)) << error;
    const AreaSpatialDelta change{{456, 1, 13}, 12, baseline.view.area,
        {{baseline.view.objects[0].object, {4, 5, 6}, {0, 1, 0}, {2, 2, 2}}}};
    for (int mode = 0; mode < 7; ++mode) {
        std::array input{change, change};
        std::array output{baseline, baseline};
        if (mode == 0) { input[1].context.world++; }
        if (mode == 1) { input[1].context.subscription++; }
        if (mode == 2) { input[1].baseline--; }
        if (mode == 3) { input[1].area = handle(ObjectType::area, 3); }
        if (mode == 4) { input[1].objects[0].object.version++; }
        if (mode == 5) { input[1].objects[0].scale.z = 0; }
        if (mode == 6) {
            output[1].view.toolset.objects.push_back({.object = 0, .spawns = {0, 1}});
            output[1].view.toolset.spawns.push_back({{1, 2, 3}, 0});
        }
        const auto before = output;
        EXPECT_FALSE(apply_area_spatial_deltas(input, output, error)) << mode;
        for (size_t i = 0; i < output.size(); ++i) {
            EXPECT_EQ(output[i].context, before[i].context);
            EXPECT_EQ(output[i].view, before[i].view);
        }
    }
    auto applied = baseline;
    const auto* models = applied.view.models.data();
    const auto* tiles = applied.view.tiles.data();
    ASSERT_TRUE(apply_area_spatial_deltas({&change, 1}, {&applied, 1}, error)) << error;
    auto expected = baseline;
    expected.context = change.context;
    expected.view.objects[0].position = change.objects[0].position;
    expected.view.objects[0].orientation = change.objects[0].orientation;
    expected.view.objects[0].scale = change.objects[0].scale;
    EXPECT_EQ(applied.context, expected.context);
    EXPECT_EQ(applied.view, expected.view);
    EXPECT_EQ(applied.view.models.data(), models);
    EXPECT_EQ(applied.view.tiles.data(), tiles);
    EXPECT_FALSE(apply_area_spatial_deltas({&change, 1}, {&applied, 1}, error));
    EXPECT_EQ(applied.context, expected.context);
    EXPECT_EQ(applied.view, expected.view);
}

} // namespace

TEST(ViewProtocol, AreaTileDeltaCodecBoundsAndAtomicFailure)
{
    AreaTileDelta source{{456, 1, 13}, 12, handle(ObjectType::area, 1), {{0, {3, -2, 1, 1, 2, 3, 4, 5, 6, 7}}}};
    std::string wire, error;
    ASSERT_TRUE(encode_area_tile_deltas({&source, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire.size(), 75u);
    const std::string_view bytes = wire;
    AreaTileDelta decoded;
    ASSERT_TRUE(decode_area_tile_deltas({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, source);
    for (size_t length = 0; length < wire.size(); ++length) {
        const auto truncated = bytes.substr(0, length);
        EXPECT_FALSE(decode_area_tile_deltas({&truncated, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, source);
    }
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = wire;
        if (mode == 0) { invalid[4] = 2; }
        if (mode == 1) { invalid[7] = 1; }
        if (mode == 2) { invalid[49] = 9; } // count exceeds 2048
        if (mode == 3) { invalid[66] = 4; } // orientation exceeds 3
        const std::array<std::string_view, 2> inputs{bytes, invalid};
        std::array<AreaTileDelta, 2> outputs{source, source};
        EXPECT_FALSE(decode_area_tile_deltas(inputs, outputs, error));
        EXPECT_EQ(outputs[0], source);
        EXPECT_EQ(outputs[1], source);
    }
    for (int mode = 0; mode < 8; ++mode) {
        auto invalid = source;
        if (mode == 0) { invalid.tiles.clear(); }
        if (mode == 1) { invalid.tiles.push_back(invalid.tiles[0]); }
        if (mode == 2) { invalid.tiles[0].index = view_cells_limit; }
        if (mode == 3) { invalid.tiles[0].tile.id = -2; }
        if (mode == 4) { invalid.tiles[0].tile.orientation = 4; }
        if (mode == 5) { invalid.baseline = invalid.context.sequence; }
        if (mode == 6) { invalid.area.type = ObjectType::creature; }
        if (mode == 7) { invalid.tiles.resize(area_tile_delta_rows_limit + 1); }
        const std::array inputs{source, invalid};
        std::array<std::string, 2> outputs{"one", "two"};
        EXPECT_FALSE(encode_area_tile_deltas(inputs, outputs, error));
        EXPECT_EQ(outputs[0], "one");
        EXPECT_EQ(outputs[1], "two");
    }
    auto maximum = source;
    for (uint32_t i = 1; i < area_tile_delta_rows_limit; ++i) {
        maximum.tiles.push_back({i, source.tiles[0].tile});
        maximum.tiles.back().tile.liquid = pack_liquid(LiquidStyle::slime, 0x6d8224);
    }
    ASSERT_TRUE(encode_area_tile_deltas({&maximum, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(wire.size(), area_tile_delta_bytes_limit);
    const std::string_view maximum_bytes = wire;
    ASSERT_TRUE(decode_area_tile_deltas({&maximum_bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, maximum);
    wire.push_back('x');
    const std::string_view trailing = wire;
    EXPECT_FALSE(decode_area_tile_deltas({&trailing, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded, maximum);
}

TEST(ViewProtocol, AreaTileDeltasPreserveUnchangedAssetsAndRejectWholeBatch)
{
    auto baseline = view_test::area();
    baseline.view.width = 2;
    baseline.view.height = 1;
    baseline.view.tiles.resize(2);
    baseline.view.tiles[1].liquid = pack_liquid(LiquidStyle::slime);
    baseline.view.models.push_back({.model = "unchanged"});
    AreaTileDelta change{{456, 1, 13}, 12, baseline.view.area, {{1, {5, 2, 3, 1, 2, 3, 4, 5, 6, 7}}}};
    std::string error;
    for (int mode = 0; mode < 6; ++mode) {
        std::array inputs{change, change};
        std::array outputs{baseline, baseline};
        if (mode == 0) { ++inputs[1].context.world; }
        if (mode == 1) { ++inputs[1].context.subscription; }
        if (mode == 2) { --inputs[1].baseline; }
        if (mode == 3) { ++inputs[1].area.version; }
        if (mode == 4) { inputs[1].tiles[0].index = 2; }
        if (mode == 5) { outputs[1].view.width = 3; }
        const auto before = outputs;
        EXPECT_FALSE(apply_area_tile_deltas(inputs, outputs, error));
        for (size_t i = 0; i < outputs.size(); ++i) {
            EXPECT_EQ(outputs[i].context, before[i].context);
            EXPECT_EQ(outputs[i].view, before[i].view);
            EXPECT_EQ(outputs[i].tile_fields, before[i].tile_fields);
            EXPECT_EQ(outputs[i].tile_generation, before[i].tile_generation);
        }
    }
    auto output = baseline;
    const auto* tiles = output.view.tiles.data();
    const auto* models = output.view.models.data();
    ASSERT_TRUE(apply_area_tile_deltas({&change, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.context, change.context);
    EXPECT_EQ(output.view.tiles[0], baseline.view.tiles[0]);
    EXPECT_EQ(output.view.tiles[1], change.tiles[0].tile);
    EXPECT_EQ(output.view.tiles.data(), tiles);
    EXPECT_EQ(output.view.models.data(), models);
    EXPECT_EQ(output.view.models, baseline.view.models);
    EXPECT_FALSE(apply_area_tile_deltas({&change, 1}, {&output, 1}, error));
}
