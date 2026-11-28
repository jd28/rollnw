#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/AreaTileFields.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/profiles/nwn1/area_door_hooks.hpp>
#include <nw/profiles/nwn1/area_tile_validation.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace {
using namespace nw;
using Status = nwn1::AreaTileValidationStatus;
class NwnTileValidation : public ::testing::Test {
protected:
    void SetUp() override
    {
        kernel::services().start();
        tileset.tiles.resize(1);
        area = kernel::objects().make<Area>();
        area->tileset = &tileset;
        area->width = area->height = 1;
        area->tiles.resize(1);
    }
    void TearDown() override { kernel::services().shutdown(); }
    Tileset tileset;
    Area* area = nullptr;
    std::string error;
};

TEST_F(NwnTileValidation, DoorPlacementBatchesClaimHooksWithoutMutatingNativeObjects)
{
    tileset.tiles[0].door_slots.push_back({.position = {0, 0, 0}, .orientation = 0, .type = 1});
    nwn1::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nwn1::build_area_door_hooks(*area, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 1u);
    auto* first = kernel::objects().make<Door>();
    auto* second = kernel::objects().make<Door>();
    std::array rows{
        ObjectSpatialState{.owner = first->handle(), .position = hooks.hooks[0].position, .orientation = hooks.hooks[0].orientation},
        ObjectSpatialState{.owner = second->handle(), .position = hooks.hooks[0].position, .orientation = hooks.hooks[0].orientation}};
    const auto validate = [&](size_t count, bool exclude = false) {
        return nwn1::validate_area_door_hook_transforms(area->handle(), {rows.data(), count}, exclude, error);
    };
    error = "previous failure";
    EXPECT_TRUE(validate(0)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_TRUE(validate(1)) << error;
    EXPECT_FALSE(validate(2));
    EXPECT_NE(error.find("unoccupied"), error.npos);
    EXPECT_TRUE(area->doors.empty());
    ASSERT_TRUE(kernel::objects().components().set_position(first->handle(), hooks.hooks[0].position));
    area->doors.push_back(first);
    EXPECT_FALSE(validate(1));
    EXPECT_TRUE(validate(1, true)) << error;
    EXPECT_FALSE(validate(2, true));
    EXPECT_EQ(area->doors.size(), 1u);
    rows[0].orientation.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(validate(1, true));
    EXPECT_NE(error.find("nonfinite"), error.npos);
    rows[0].orientation = hooks.hooks[0].orientation;
    rows[0].position.z += 1;
    EXPECT_FALSE(validate(1, true));
    EXPECT_NE(error.find("does not match"), error.npos);
    rows[0].position.x = std::numeric_limits<float>::max();
    EXPECT_FALSE(validate(1, true));
    EXPECT_FALSE(nwn1::nearest_area_door_hook(hooks, rows[0].position, -1));
    rows[0].position.x = -std::numeric_limits<float>::max();
    EXPECT_FALSE(nwn1::nearest_area_door_hook(hooks, rows[0].position, -1));
    rows[0].owner = area->handle(); // This policy only constrains doors.
    EXPECT_TRUE(validate(1));
    EXPECT_FALSE(nwn1::validate_area_door_hook_transforms(ObjectHandle{}, {}, false, error));
}

TEST_F(NwnTileValidation, SelectedProfileChecksInsertionsAgainstCandidateTilesBeforePublication)
{
    tileset.tiles[0].door_slots.push_back({.position = {0, 0, 0}, .orientation = 0, .type = 1});
    nwn1::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nwn1::build_area_door_hooks(*area, hooks, error)) << error;
    auto* door = kernel::objects().make<Door>();
    ASSERT_TRUE(kernel::objects().components().set_position(door->handle(), hooks.hooks[0].position));
    ASSERT_TRUE(kernel::objects().components().set_orientation(door->handle(), hooks.hooks[0].orientation));
    const std::array objects{door->handle()};
    auto& runtime = kernel::runtime();
    auto status = smalls::ProfileValidationStatus::unavailable;
    EXPECT_TRUE(runtime.profile_validate_area_insertions(area->handle(), objects, {}, error, &status)) << error;
    EXPECT_EQ(status, smalls::ProfileValidationStatus::accepted);
    area->tiles[0].height = 1;
    EXPECT_FALSE(runtime.profile_validate_area_insertions(area->handle(), objects, {}, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    std::array rows{AreaTileFieldRow{area->handle(), 0, area->tiles[0], AreaTile{}}};
    EXPECT_TRUE(runtime.profile_validate_area_insertions(area->handle(), objects, rows, error, &status)) << error;
    EXPECT_EQ(area->tiles[0].height, 1);
    EXPECT_TRUE(area->doors.empty());
    auto* occupant = kernel::objects().make<Door>();
    ASSERT_TRUE(kernel::objects().components().set_position(occupant->handle(), hooks.hooks[0].position));
    area->doors.push_back(occupant);
    EXPECT_FALSE(runtime.profile_validate_area_insertions(area->handle(), objects, rows, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    EXPECT_EQ(area->doors.size(), 1u);
    EXPECT_EQ(area->tiles[0].height, 1);
    const std::array repeated{door->handle(), door->handle()};
    EXPECT_FALSE(runtime.profile_validate_area_insertions(area->handle(), repeated, {}, error));
    rows[0].before.height = 9;
    EXPECT_FALSE(runtime.profile_validate_area_insertions(area->handle(), objects, rows, error));
}

TEST_F(NwnTileValidation, NativeCandidatesRequireProfileGeometryValidation)
{
    const std::array fields{AreaTileField::id, AreaTileField::orientation, AreaTileField::height};
    const std::array<int32_t, 3> values{3, 99, INT32_MAX};
    for (size_t i = 0; i < fields.size(); ++i) {
        if (fields[i] == AreaTileField::height) { tileset.tile_height = std::numeric_limits<float>::max(); }
        const std::array edits{AreaTileFieldAssignment{{area->handle(), 0, fields[i]}, 0, values[i]}};
        PreparedAreaTileFields prepared;
        ASSERT_TRUE(prepare_area_tile_fields(edits, kernel::services().generation(), prepared, error)) << error;
        EXPECT_EQ(nwn1::validate_area_tile_rows(*area, prepared.rows(), error), Status::invalid);
        EXPECT_NE(error.find("tile=0"), std::string::npos);
        EXPECT_EQ(area->tiles[0], AreaTile{});
    }
    tileset.tile_height = 5;
    std::array rows{AreaTileFieldRow{area->handle(), 0, area->tiles[0], {.id = kAreaTileVoidId}}};
    EXPECT_EQ(nwn1::validate_area_tile_rows(*area, rows, error), Status::valid) << error;
    rows[0].after.animloop1 = 1;
    EXPECT_EQ(nwn1::validate_area_tile_rows(*area, rows, error), Status::invalid);
    rows[0].after = rows[0].before;
    rows[0].before.height = 1;
    EXPECT_EQ(nwn1::validate_area_tile_rows(*area, rows, error), Status::stale);
    rows[0].before = area->tiles[0];
    rows[0].owner = ObjectHandle{};
    EXPECT_EQ(nwn1::validate_area_tile_rows(*area, rows, error), Status::invalid);
}

TEST_F(NwnTileValidation, OccupiedHooksRejectGeometryButPermitLightingAndCoordinatedExclusion)
{
    tileset.tiles[0].door_slots.push_back({.position = {0, 0, 0}, .orientation = 0, .type = 1});
    nwn1::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nwn1::build_area_door_hooks(*area, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 1u);
    auto* door = kernel::objects().make<Door>();
    ASSERT_TRUE(kernel::objects().components().set_position(door->handle(), hooks.hooks[0].position));
    area->doors.push_back(door);
    std::array rows{AreaTileFieldRow{area->handle(), 0, area->tiles[0], area->tiles[0]}};
    rows[0].after.height = 1;
    EXPECT_EQ(nwn1::validate_area_tile_rows(*area, rows, error), Status::invalid);
    EXPECT_NE(error.find("occupied door hook"), std::string::npos);
    EXPECT_EQ(area->tiles[0].height, 0);
    const std::array removed{door->handle()};
    EXPECT_EQ(nwn1::validate_area_tile_rows(*area, rows, error, removed), Status::valid) << error;
    EXPECT_EQ(area->doors.size(), 1u); // Validation never performs the removal.
    rows[0].after = rows[0].before;
    rows[0].after.mainlight1 = 31;
    EXPECT_EQ(nwn1::validate_area_tile_rows(*area, rows, error), Status::valid) << error;
    EXPECT_EQ(area->tiles[0].mainlight1, 0);
}

TEST_F(NwnTileValidation, SelectedProfileForwardsGeometryAndOccupiedHookChecks)
{
    auto& runtime = kernel::runtime();
    std::array rows{AreaTileFieldRow{area->handle(), 0, area->tiles[0], area->tiles[0]}};
    rows[0].after.height = 1;
    ASSERT_TRUE(runtime.profile_validate_tile_rows(rows, error)) << error;
    EXPECT_EQ(area->tiles[0].height, 0);
    rows[0].after.orientation = 4;
    auto outcome = smalls::ProfileValidationStatus::accepted;
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("tileset or transform range"), error.npos);
    rows[0].after.orientation = 0;
    tileset.tiles[0].door_slots.push_back({.position = {0, 0, 0}, .orientation = 0, .type = 1});
    nwn1::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nwn1::build_area_door_hooks(*area, hooks, error)) << error;
    auto* door = kernel::objects().make<Door>();
    ASSERT_TRUE(kernel::objects().components().set_position(door->handle(), hooks.hooks[0].position));
    area->doors.push_back(door);
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error));
    EXPECT_NE(error.find("occupied door hook"), error.npos);
    rows[0].after = rows[0].before;
    rows[0].after.mainlight1 = 31;
    ASSERT_TRUE(runtime.profile_validate_tile_rows(rows, error)) << error;
    EXPECT_EQ(area->tiles[0].mainlight1, 0);
    EXPECT_EQ(area->doors.size(), 1u);
}

TEST_F(NwnTileValidation, SelectedProfileValidatesEveryAreaWithoutPublishing)
{
    auto* other = kernel::objects().make<Area>();
    other->width = other->height = 1;
    other->tiles.resize(1);
    other->tileset = &tileset;
    std::array rows{
        AreaTileFieldRow{area->handle(), 0, area->tiles[0], area->tiles[0]},
        AreaTileFieldRow{other->handle(), 0, other->tiles[0], other->tiles[0]}};
    rows[0].after.height = 1;
    rows[1].after.orientation = 4;
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error));
    EXPECT_EQ(area->tiles[0].height, 0);
    EXPECT_EQ(other->tiles[0].orientation, 0);
    rows[1].after.orientation = 3;
    ASSERT_TRUE(kernel::runtime().profile_validate_tile_rows(rows, error)) << error;
    EXPECT_EQ(other->tiles[0].orientation, 0);
}

TEST_F(NwnTileValidation, UnavailableTilesetIsNotAPolicyRejection)
{
    std::array rows{AreaTileFieldRow{area->handle(), 0, area->tiles[0], area->tiles[0]}};
    rows[0].after.height = 1;
    auto outcome = smalls::ProfileValidationStatus::accepted;
    area->tileset = nullptr;
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::unavailable);
    EXPECT_NE(error.find("tileset"), error.npos);
    area->tileset = &tileset;
    tileset.tile_height = 0;
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::unavailable);
    EXPECT_EQ(area->tiles[0], AreaTile{});
}

TEST_F(NwnTileValidation, DirectNativeCallsRejectMalformedColumnsBeforeNarrowing)
{
    auto& runtime = kernel::runtime();
    auto* script = runtime.load_module_from_source("test.terrain_native", R"(
import core.terrain_native as Native;
import core.replication as R;
fn check(owner: object, mode: int): R.Validation {
    var owners: array!(object) = {owner};
    var cells: array!(int) = {0};
    var before: array!(int) = {0,0,0,0,0,0,0,0,0,0};
    var after: array!(int) = {0,0,0,0,0,0,0,0,0,0};
    if (mode == 0) { after[3] = -1; }
    if (mode == 1) { after[3] = 256; }
    if (mode == 2) { cells[0] = -1; }
    if (mode == 3) { before = {}; }
    return Native.validate_rows(owners, cells, before, after, {});
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    for (int mode = 0; mode < 6; ++mode) {
        const auto result = runtime.execute_script(script, "check", {smalls::Value::make_object(mode == 5 ? ObjectHandle{} : area->handle()), smalls::Value::make_int(mode)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        ASSERT_EQ(result.value.type_id, runtime.type_id("core.replication.Validation", false));
        smalls::Runtime::ScopedRoots roots{runtime, 1};
        roots.add(result.value);
        runtime.gc()->collect_full();
        const auto message = runtime.read_struct_field(result.value.data.hptr, result.value.type_id, "diagnostic");
        const auto diagnostic = runtime.get_string_view(message.data.hptr);
        EXPECT_EQ(diagnostic.empty(), mode == 4) << diagnostic;
        const auto status = runtime.read_struct_field(result.value.data.hptr, result.value.type_id, "status").data.ival;
        const auto expected = mode == 4 ? smalls::ProfileValidationStatus::accepted
            : mode == 5                 ? smalls::ProfileValidationStatus::conflict
                                        : smalls::ProfileValidationStatus::unavailable;
        EXPECT_EQ(status, int32_t(expected));
        EXPECT_EQ(area->tiles[0], AreaTile{});
    }
}
} // namespace
