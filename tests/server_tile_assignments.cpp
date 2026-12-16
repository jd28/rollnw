#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/AreaDoorHooks.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/object_assignments.hpp>
#include <nw/server/object_history.hpp>
#include <nw/server/tile_assignments.hpp>
#include <nw/server/workspace_checkpoints.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_history.hpp>
#include <nw/server/workspace_intents.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <limits>

namespace {
using namespace nw;
using namespace nw::server;
class TileAssignmentsTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        kernel::services().start();
        area = kernel::objects().make<Area>();
        area->width = area->height = 1;
        area->tiles.resize(1);
        tileset.tiles.resize(1);
        area->tileset = &tileset;
        area->tiles[0].height = 8;
        area->tiles[0].mainlight1 = 27;
        area->tileset_resref = Resref{"test"};
        const std::array<smalls::TileFieldDefinition, 2> fields{{{"alternate.Grid", "brightness", AreaTileField::mainlight1, {}},
            {"alternate.Grid", "height", AreaTileField::height, {}}}};
        ASSERT_TRUE(declare_tile_fields(kernel::runtime(), 17, 3, fields, bindings, error)) << error;
        ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 17, 3, {}, texts, error)) << error;
        const std::array seeds{TileSlotVersion{{area->handle(), 0, AreaTileField::height}, 9}};
        ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, versions, error, {}, {}, {}, seeds)) << error;
        grids = {{area->handle(), 1, 1, area->tileset_resref}};
        targets = {{area->handle(), 0, 1}, {area->handle(), 0, 2}};
    }
    void TearDown() override { kernel::services().shutdown(); }
    bool capture() { return capture_tile_assignments(kernel::runtime(), bindings, versions, targets, grids, targets, output, error); }
    void setup_history()
    {
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), 17, 3, {}, compiled, error)) << error;
        primitives = compiled.fields();
        ASSERT_TRUE(bind_propset_versions(kernel::runtime(), primitives, {}, primitive_versions, error)) << error;
        std::vector<ObjectHistoryReference> expired;
        ASSERT_TRUE(bind_object_history(primitives, texts, history, expired, error)) << error;
        const std::array streams{ObjectHistoryStreamRegistration{1, 0}, ObjectHistoryStreamRegistration{2, 0}};
        ASSERT_TRUE(register_object_history_streams(history, streams, error)) << error;
    }
    bool history_edit(int64_t stream, int64_t sequence, uint32_t field, int32_t desired)
    {
        if (!capture()) { return false; }
        ObjectAssignmentBatch input;
        input.propsets.world = 17;
        input.propsets.generation = 3;
        input.tiles = output;
        std::erase_if(input.tiles.fields, [&](const auto& row) { return row.target.field != field; });
        input.tiles.fields[0].desired = desired;
        PreparedObjectHistory prepared;
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
                   versions, history, {stream, sequence}, input, {}, prepared, error, &history_failure, {}, {}, {}, {}, &bindings, targets)
            && publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions, history, std::move(prepared), receipt);
    }
    bool compensate(int64_t stream, int64_t sequence, ObjectHistoryReceipt selected, bool granted = true)
    {
        PreparedObjectHistory prepared;
        return prepare_object_history_compensations(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
                   versions, history, {stream, sequence}, {selected.reference, selected.transition, selected.phase}, prepared,
                   error, &history_failure, {}, {}, {}, {}, &bindings, granted ? std::span<const TileFieldTarget>{targets} : std::span<const TileFieldTarget>{})
            && publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions, history, std::move(prepared), receipt);
    }
    void setup_identities()
    {
        nlohmann::json snapshot;
        serialize(area, snapshot);
        source = snapshot.dump();
        const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, "areas/tiles.caf.json", source};
        PreparedWorkspaceIdentities prepared;
        ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), 17, {&input, 1}, prepared, error)) << error;
        identities.clear();
        identities.resize(1);
        ASSERT_TRUE(publish_workspace_identities(kernel::objects(), 17, std::move(prepared), identities));
    }
    bool operations(WorkspaceObjectOperations& result)
    {
        if (!capture()) { return false; }
        ObjectAssignmentBatch input;
        input.propsets = {17, 3};
        input.tiles = output;
        input.tiles.fields[0].desired = 30;
        input.tiles.fields[1].desired = 9;
        PreparedObjectAssignments prepared;
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
                   versions, input, prepared, error, nullptr, {}, {}, {}, {}, &bindings, targets)
            && capture_workspace_operations(kernel::runtime(), primitives, texts, identities, prepared.effects(), result, error, &bindings);
    }
    std::vector<WorkspaceDocumentIdentities> identities;
    std::string source;
    PropsetBindings primitives;
    PropsetVersions primitive_versions;
    ObjectHistory history;
    ObjectHistoryReceipt receipt;
    AdmissionFailure history_failure = AdmissionFailure::none;
    Tileset tileset;
    Area* area = nullptr;
    TileBindings bindings;
    TextBindings texts;
    ObjectFieldVersions versions;
    std::vector<TileGridIdentity> grids;
    std::vector<TileFieldTarget> targets;
    TileAssignmentBatch output;
    std::string error;
};

TEST_F(TileAssignmentsTest, CapturesPublicOrderWithNativeVersionsWithoutMutation)
{
    ASSERT_TRUE(capture()) << error;
    ASSERT_EQ(output.fields.size(), 2u);
    EXPECT_EQ(output.grids, grids);
    EXPECT_EQ(output.world, 17u);
    EXPECT_EQ(output.generation, 3u);
    EXPECT_EQ(output.fields[0], (TileAssignment{targets[0], 1, 27, 27}));
    EXPECT_EQ(output.fields[1], (TileAssignment{targets[1], 9, 8, 8}));
    EXPECT_EQ(versions.size(), 1u);
    ASSERT_TRUE(capture()) << error;
    EXPECT_EQ(versions.size(), 1u);
    EXPECT_EQ(area->tiles[0].height, 8);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
}

TEST_F(TileAssignmentsTest, InvalidCapturesPreserveOutputAndCheckGrantsBeforeNativeReads)
{
    ASSERT_TRUE(capture()) << error;
    const auto prior = output;
    TileBindings missing;
    error.clear();
    EXPECT_FALSE(capture_tile_assignments(kernel::runtime(), missing, versions, targets, grids, targets, output, error));
    EXPECT_NE(error.find("original active Runtime"), error.npos);
    EXPECT_EQ(output, prior);
    EXPECT_FALSE(capture_tile_assignments(kernel::runtime(), bindings, versions, {}, grids, targets, output, error));
    EXPECT_NE(error.find("not granted"), error.npos);
    EXPECT_EQ(output, prior);
    const auto original = grids[0];
    for (int mode = 0; mode < 4; ++mode) {
        grids[0] = original;
        if (mode == 0) { grids[0].width = 2; }
        if (mode == 1) { grids[0].tileset = Resref{"different"}; }
        if (mode == 2) { grids[0].height = 0; }
        if (mode == 3) { grids[0].width = 65537; }
        EXPECT_FALSE(capture());
        EXPECT_EQ(output, prior);
    }
    grids[0] = original;
    targets.push_back(targets.back());
    EXPECT_FALSE(capture());
    EXPECT_EQ(output, prior);
    targets.pop_back();
    EXPECT_FALSE(capture_tile_assignments(kernel::runtime(), bindings, versions, targets, grids, {}, output, error));
    EXPECT_NE(error.find("Unused"), error.npos);
    EXPECT_EQ(output, prior);
    kernel::objects().destroy(area->handle());
    EXPECT_FALSE(capture_tile_assignments(kernel::runtime(), bindings, versions, {}, grids, targets, output, error));
    EXPECT_NE(error.find("not granted"), error.npos);
    EXPECT_FALSE(capture());
    EXPECT_NE(error.find("identity changed"), error.npos);
    EXPECT_EQ(output, prior);
}

TEST_F(TileAssignmentsTest, FieldLimitAndEmptyCapturePreserveCounterState)
{
    area->width = int32_t(tile_assignment_fields_limit);
    area->tiles.resize(tile_assignment_fields_limit);
    grids[0].width = area->width;
    targets.clear();
    for (uint32_t cell = 0; cell < tile_assignment_fields_limit; ++cell) {
        targets.push_back({area->handle(), cell, 2});
    }
    ASSERT_TRUE(capture()) << error;
    EXPECT_EQ(output.fields.size(), tile_assignment_fields_limit);
    const auto prior = output;
    targets.push_back({area->handle(), uint32_t(tile_assignment_fields_limit), 2});
    EXPECT_FALSE(capture());
    EXPECT_EQ(output, prior);
    EXPECT_EQ(versions.size(), 1u);
    ASSERT_TRUE(capture_tile_assignments(kernel::runtime(), bindings, versions, {}, {}, {}, output, error)) << error;
    EXPECT_TRUE(output.fields.empty());
    EXPECT_TRUE(output.grids.empty());
    EXPECT_EQ(output.world, 17u);
    EXPECT_EQ(versions.size(), 1u);
}

TEST_F(TileAssignmentsTest, CounterSeedsRebindAtomicallyAndPruneOnlyDeadOwners)
{
    TextBindings next;
    ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 17, 4, {}, next, error)) << error;
    auto seed = versions.tile_rows()[0];
    seed.version = 1;
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error, {}, {}, {}, {&seed, 1}));
    EXPECT_EQ(versions.generation(), 3u);
    EXPECT_EQ(versions.tile_rows()[0].version, 9u);
    seed.version = 9;
    const std::array duplicated{seed, seed};
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error, {}, {}, {}, duplicated));
    seed.target.tile = 1;
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error, {}, {}, {}, {&seed, 1}));
    seed.target.tile = 0;
    seed.target.field = AreaTileField::invalid;
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error, {}, {}, {}, {&seed, 1}));
    const std::vector<TileSlotVersion> oversized(object_field_versions_limit + 1);
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error, {}, {}, {}, oversized));
    EXPECT_EQ(versions.generation(), 3u);
    EXPECT_EQ(versions.size(), 1u);
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, versions, error)) << error;
    EXPECT_EQ(versions.size(), 1u);
    kernel::objects().destroy(area->handle());
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, versions, error)) << error;
    EXPECT_EQ(versions.size(), 0u);
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error)) << error;
    EXPECT_FALSE(capture()); // Bindings and ledger generations differ.
}

TEST_F(TileAssignmentsTest, PreparedPublicationEmitsOnlyChangedFieldsAndConsumesToken)
{
    ASSERT_TRUE(capture()) << error;
    output.fields[0].desired = 30;
    output.fields[1].desired = 9;
    PreparedTileAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::unavailable;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error, &failure)) << error;
    EXPECT_EQ(failure, AdmissionFailure::none);
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(area->tiles[0].height, 8);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    EXPECT_EQ(versions.size(), 1u);
    ASSERT_EQ(prepared.effects().fields.size(), 2u);
    EXPECT_EQ(prepared.effects().fields[0], (TileAssignmentEffect{targets[0], 1, 2, 27, 30}));
    EXPECT_EQ(prepared.effects().fields[1], (TileAssignmentEffect{targets[1], 9, 10, 8, 9}));
    PreparedTileAssignments moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    TileAssignmentEffects effects;
    ASSERT_TRUE(publish_tile_assignments(kernel::runtime(), versions, std::move(moved), effects));
    EXPECT_FALSE(moved.ready());
    EXPECT_EQ(area->tiles[0].height, 9);
    EXPECT_EQ(area->tiles[0].mainlight1, 30);
    ASSERT_EQ(versions.size(), 2u);
    EXPECT_EQ(versions.tile_rows()[0].target.field, AreaTileField::height);
    EXPECT_EQ(versions.tile_rows()[0].version, 10u);
    EXPECT_EQ(versions.tile_rows()[1].version, 2u);
    EXPECT_EQ(effects.grids, grids);
    const auto prior = effects;
    EXPECT_FALSE(publish_tile_assignments(kernel::runtime(), versions, std::move(moved), effects));
    EXPECT_EQ(effects, prior);
    ASSERT_TRUE(capture()) << error;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error)) << error;
    EXPECT_TRUE(prepared.effects().fields.empty());
    EXPECT_TRUE(prepared.effects().grids.empty());
    ASSERT_TRUE(publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_EQ(versions.tile_rows()[0].version, 10u);
    EXPECT_EQ(versions.tile_rows()[1].version, 2u);
}

TEST_F(TileAssignmentsTest, FailedPreparationPreservesPriorTokenAndLogicalCounters)
{
    ASSERT_TRUE(capture()) << error;
    output.fields[1].desired = 9;
    PreparedTileAssignments prepared;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error)) << error;
    const auto effects = prepared.effects();
    const auto valid = output;
    AdmissionFailure failure;
    for (int mode = 0; mode < 6; ++mode) {
        output = valid;
        if (mode == 0) { output.fields[0].version = 2; }
        if (mode == 1) { output.fields[1].expected = 7; }
        if (mode == 2) { output.fields[0].desired = 256; }
        if (mode == 3) { output.fields[0].version = 0; }
        if (mode == 4) { output.generation++; }
        if (mode == 5) { output.grids[0].tileset = Resref{"stale"}; }
        EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error, &failure));
        EXPECT_EQ(failure, mode == 2 || mode == 3 ? AdmissionFailure::rejected : AdmissionFailure::conflict);
        EXPECT_EQ(prepared.effects(), effects);
        EXPECT_TRUE(prepared.ready());
        EXPECT_EQ(area->tiles[0].height, 8);
        EXPECT_EQ(versions.size(), 1u);
        EXPECT_EQ(versions.tile_rows()[0].version, 9u);
    }
    EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), bindings, versions, {}, valid, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_EQ(prepared.effects(), effects);
    TileAssignmentEffects published;
    ASSERT_TRUE(publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), published));
    EXPECT_EQ(published, effects);
}

TEST_F(TileAssignmentsTest, PolicyRejectionAndResourceFailureNeverPublish)
{
    ASSERT_TRUE(capture()) << error;
    PreparedTileAssignments prepared;
    AdmissionFailure failure;
    tileset.tile_height = std::numeric_limits<float>::max();
    EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_FALSE(prepared.ready());
    area->tileset = nullptr;
    EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::unavailable);
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(area->tiles[0].height, 8);
    EXPECT_EQ(versions.size(), 1u);
}

TEST_F(TileAssignmentsTest, PublicationGuardsRejectWholeBatchWithoutTouchingCountersOrOutput)
{
    ASSERT_TRUE(capture()) << error;
    output.fields[0].desired = 30;
    output.fields[1].desired = 9;
    PreparedTileAssignments prepared;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error)) << error;
    TileAssignmentEffects effects{99, 99, {}, {}};
    const auto unchanged = effects;
    // Deliberately violate the exclusive interval to test final guards.
    area->tiles[0].orientation = 1;
    EXPECT_FALSE(publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_EQ(effects, unchanged);
    EXPECT_EQ(area->tiles[0].height, 8);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    EXPECT_EQ(versions.tile_rows()[0].version, 9u);
    EXPECT_EQ(versions.size(), 1u);
    area->tiles[0].orientation = 0;
    auto other = versions;
    EXPECT_FALSE(publish_tile_assignments(kernel::runtime(), other, std::move(prepared), effects));
    EXPECT_EQ(effects, unchanged);
    EXPECT_TRUE(publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), effects));
}

TEST_F(TileAssignmentsTest, VersionExhaustionAllowsNoopsButRejectsChanges)
{
    TextBindings next;
    TileBindings next_tiles;
    const std::array<smalls::TileFieldDefinition, 1> fields{{{"alternate.Grid", "height", AreaTileField::height, {}}}};
    ASSERT_TRUE(declare_tile_fields(kernel::runtime(), 17, 4, fields, next_tiles, error)) << error;
    ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 17, 4, {}, next, error)) << error;
    const std::array seeds{TileSlotVersion{{area->handle(), 0, AreaTileField::height}, INT64_MAX}};
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error, {}, {}, {}, seeds)) << error;
    const std::array selected{TileFieldTarget{area->handle(), 0, 1}};
    ASSERT_TRUE(capture_tile_assignments(kernel::runtime(), next_tiles, versions, selected, grids, selected, output, error)) << error;
    PreparedTileAssignments prepared;
    AdmissionFailure failure;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), next_tiles, versions, selected, output, prepared, error, &failure)) << error;
    EXPECT_TRUE(prepared.effects().fields.empty());
    output.fields[0].desired++;
    EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), next_tiles, versions, selected, output, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::capacity);
    EXPECT_TRUE(prepared.ready());
    EXPECT_TRUE(prepared.effects().fields.empty());
}

TEST_F(TileAssignmentsTest, DisjointFieldsRemainIndependentButChangedAndRevertedFieldConflicts)
{
    ASSERT_TRUE(capture()) << error;
    const auto original = output;
    auto height = original;
    height.fields.erase(height.fields.begin());
    height.fields[0].desired = 9;
    auto light = original;
    light.fields.resize(1);
    light.fields[0].desired = 30;
    const auto apply = [&](const TileAssignmentBatch& input) {
        PreparedTileAssignments prepared;
        TileAssignmentEffects effects;
        return prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, input, prepared, error)
            && publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), effects);
    };
    ASSERT_TRUE(apply(height)) << error;
    ASSERT_TRUE(apply(light)) << error; // Captured before the height edit, same tile.
    light.fields[0] = {targets[0], 2, 30, 27};
    ASSERT_TRUE(apply(light)) << error; // Selected-field inverse preserves height.
    EXPECT_EQ(area->tiles[0].height, 9);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    light.fields[0] = {targets[0], 1, 27, 29};
    PreparedTileAssignments prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, light, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
}

TEST_F(TileAssignmentsTest, FullCounterBudgetPermitsExistingChangesButNotNewSlots)
{
    area->width = 10001;
    area->tiles.resize(10001);
    grids[0].width = area->width;
    std::vector<TileSlotVersion> seeds;
    for (uint32_t cell = 0; cell < 10000; ++cell) {
        for (uint8_t field = 0; field < 10; ++field) {
            seeds.push_back({{area->handle(), cell, AreaTileField(field)}, 2});
        }
    }
    TextBindings next;
    ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 17, 4, {}, next, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), next, {}, versions, error, {}, {}, {}, seeds)) << error;
    const std::array<smalls::TileFieldDefinition, 1> fields{{{"alternate.Grid", "height", AreaTileField::height, {}}}};
    ASSERT_TRUE(declare_tile_fields(kernel::runtime(), 17, 4, fields, bindings, error)) << error;
    targets = {{area->handle(), 10000, 1}};
    ASSERT_TRUE(capture()) << error;
    output.fields[0].desired = 1;
    PreparedTileAssignments prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::capacity);
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(area->tiles[10000].height, 0);
    EXPECT_EQ(versions.size(), object_field_versions_limit);
    targets[0].tile = 0;
    ASSERT_TRUE(capture()) << error;
    output.fields[0].desired = 9;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error, &failure)) << error;
    TileAssignmentEffects effects;
    ASSERT_TRUE(publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_EQ(area->tiles[0].height, 9);
    EXPECT_EQ(versions.size(), object_field_versions_limit);
}

TEST_F(TileAssignmentsTest, PreparationFieldLimitAndEmptyBatchAreAtomic)
{
    area->width = int32_t(tile_assignment_fields_limit);
    area->tiles.resize(tile_assignment_fields_limit);
    grids[0].width = area->width;
    targets.clear();
    for (uint32_t cell = 0; cell < tile_assignment_fields_limit; ++cell) {
        targets.push_back({area->handle(), cell, 2});
    }
    ASSERT_TRUE(capture()) << error;
    for (auto& row : output.fields) {
        ++row.desired;
    }
    PreparedTileAssignments prepared;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error)) << error;
    EXPECT_EQ(prepared.effects().fields.size(), tile_assignment_fields_limit);
    output.fields.push_back(output.fields.back());
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_EQ(prepared.effects().fields.size(), tile_assignment_fields_limit);
    TileAssignmentEffects effects;
    ASSERT_TRUE(publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_EQ(area->tiles.back().height, 1);
    EXPECT_EQ(versions.size(), tile_assignment_fields_limit);
    output = {bindings.world(), bindings.generation(), {}, {}};
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, {}, output, prepared, error)) << error;
    ASSERT_TRUE(publish_tile_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_TRUE(effects.grids.empty());
}

TEST_F(TileAssignmentsTest, CombinedDurableHistoryRemapsTileOwnersAndPreservesBothGuardColumns)
{
    ASSERT_NO_FATAL_FAILURE(setup_history());
    auto& objects = kernel::objects();
    auto* other = objects.make<Area>();
    other->width = other->height = 1;
    other->tiles = area->tiles;
    other->tileset = area->tileset;
    other->tileset_resref = area->tileset_resref;
    auto* first = objects.make<Item>();
    auto* second = objects.make<Item>();
    area->items.push_back(first);
    other->items.push_back(second);
    nlohmann::json first_source, second_source;
    serialize(area, first_source);
    serialize(other, second_source);
    const auto first_bytes = first_source.dump(), second_bytes = second_source.dump();
    const std::array sources{
        WorkspaceIdentitySource{{area->handle(), 1, SerializationProfile::instance}, "areas/first.caf.json", first_bytes},
        WorkspaceIdentitySource{{other->handle(), 2, SerializationProfile::instance}, "areas/second.caf.json", second_bytes}};
    PreparedWorkspaceIdentities identified;
    ASSERT_TRUE(prepare_workspace_identities(objects, 17, sources, identified, error)) << error;
    identities.resize(2);
    ASSERT_TRUE(publish_workspace_identities(objects, 17, std::move(identified), identities));
    nlohmann::json first_archive, second_archive;
    ASSERT_TRUE(serialize(first, first_archive, SerializationProfile::instance));
    ASSERT_TRUE(serialize(second, second_archive, SerializationProfile::instance));
    ObjectMembershipEffects removal;
    removal.members = {{area->handle(), first->handle(), 0, true, first_archive.dump()},
        {other->handle(), second->handle(), 0, true, second_archive.dump()}};
    removal.collections = {{area->handle(), ObjectType::item, 1, 2}, {other->handle(), ObjectType::item, 1, 2}};
    const std::array selected{TileFieldTarget{other->handle(), 0, 1}};
    const std::array selected_grids{TileGridIdentity{other->handle(), 1, 1, other->tileset_resref}};
    const auto integer = [](std::string_view bytes, size_t offset, size_t width) {
        uint64_t result = 0;
        for (size_t i = 0; i < width; ++i) {
            result |= uint64_t(static_cast<uint8_t>(bytes[offset + i])) << (8 * i);
        }
        return result;
    };
    std::string previous_events;
    for (int64_t sequence = 1; sequence <= 3; ++sequence) {
        ObjectAssignmentBatch input;
        input.propsets = {17, 3};
        ASSERT_TRUE(capture_tile_assignments(kernel::runtime(), bindings, versions, selected, selected_grids,
            selected, input.tiles, error))
            << error;
        input.tiles.fields[0].desired = sequence == 2 ? 27 : 30;
        PreparedObjectAssignments tiles;
        ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
            versions, input, tiles, error, nullptr, {}, {}, {}, {}, &bindings, selected))
            << error;
        PreparedObjectHistory prepared;
        const ObjectHistorySelection selection{receipt.reference, receipt.transition, receipt.phase};
        ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, sequence},
            sequence == 1 ? removal : ObjectMembershipEffects{}, {}, prepared, error,
            sequence == 1 ? nullptr : &selection, std::move(tiles)))
            << error;
        WorkspaceHistoryChanges durable;
        durable.encoded_operations = "preserved";
        EXPECT_FALSE(prepare_workspace_history(kernel::runtime(), primitives, texts, identities, history, prepared, durable, error));
        EXPECT_EQ(durable.encoded_operations, "preserved");
        ASSERT_TRUE(prepare_workspace_history(kernel::runtime(), primitives, texts, identities, history, prepared, durable, error, &bindings)) << error;
        ASSERT_EQ(durable.operations.owners.size(), 2u);
        ASSERT_EQ(durable.operations.memberships.size(), 2u);
        ASSERT_EQ(durable.operations.tile_grids.size(), 1u);
        EXPECT_EQ(durable.operations.tile_grids[0].owner, 1u);
        EXPECT_EQ(durable.operations.owners[1].path, "areas/second.caf.json");
        EXPECT_EQ(durable.operations.memberships[1].uuid, second->uuid);
        EXPECT_EQ(durable.operations.memberships[1].before_attached, sequence != 2);
        ASSERT_EQ(durable.operations.tiles.size(), 1u);
        EXPECT_EQ(durable.operations.tiles[0].expected, sequence == 2 ? 30 : 27);
        EXPECT_EQ(durable.operations.tiles[0].desired, sequence == 2 ? 27 : 30);
        ASSERT_EQ(durable.history.size(), 1u);
        const auto& row = durable.history[0];
        ASSERT_EQ(row.events.size(), 140u);
        EXPECT_EQ(integer(row.events, 4, 2), 1u);
        EXPECT_EQ(integer(row.events, 96, 4), 1u);
        EXPECT_EQ(integer(row.events, 100, 4), 2u);
        for (size_t offset : {116u, 124u, 132u}) {
            EXPECT_EQ(integer(row.events, offset, 8), uint64_t(sequence + 1));
        }
        if (sequence > 1) { EXPECT_EQ(row.expected_events, previous_events); }
        previous_events = row.events;
        ASSERT_EQ(row.inverse.size(), 64u + durable.encoded_operations.size() + 24u);
        for (size_t offset : {0u, 8u, 16u}) {
            EXPECT_EQ(integer(row.inverse, 64 + durable.encoded_operations.size() + offset, 8), uint64_t(sequence));
        }
        WorkspaceObjectOperations decoded;
        const std::string_view wire = durable.encoded_operations;
        ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded, durable.operations);
        EXPECT_EQ(other->tiles[0].mainlight1, sequence == 2 ? 30 : 27);
        ASSERT_TRUE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions,
            history, std::move(prepared), receipt));
        EXPECT_EQ(other->tiles[0].mainlight1, sequence == 2 ? 27 : 30);
        EXPECT_EQ(area->items.size(), sequence == 2 ? 1u : 0u);
        EXPECT_EQ(other->items.size(), sequence == 2 ? 1u : 0u);
        EXPECT_EQ(area->tiles[0].mainlight1, 27);
    }
}

TEST_F(TileAssignmentsTest, MembershipHistoryPublishesTilesAndMembersTogetherAndChecksInverse)
{
    ASSERT_NO_FATAL_FAILURE(setup_history());
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    area->items.push_back(item);
    ObjectMembershipEffects removal;
    removal.members = {{area->handle(), item->handle(), 0, true, "{}"}};
    removal.collections = {{area->handle(), ObjectType::item, 1, 2}};
    const auto prepare_tiles = [&](int32_t value, PreparedObjectAssignments& prepared) {
        if (!capture()) { return false; }
        ObjectAssignmentBatch input;
        input.propsets = {17, 3};
        input.tiles = output;
        input.tiles.fields[0].desired = value;
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
            versions, input, prepared, error, nullptr, {}, {}, {}, {}, &bindings, targets);
    };
    PreparedObjectAssignments tiles;
    ASSERT_TRUE(prepare_tiles(30, tiles)) << error;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, removal, {}, prepared, error,
        nullptr, std::move(tiles)))
        << error;
    EXPECT_FALSE(tiles.ready());
    EXPECT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    EXPECT_EQ(history.find({1, 1}), nullptr);
    ObjectAssignmentBatch empty;
    empty.propsets = {17, 3};
    PreparedObjectAssignments non_tile;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, empty, non_tile, error))
        << error;
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, removal, {}, prepared, error,
        nullptr, std::move(non_tile)));
    EXPECT_TRUE(prepared.ready());
    auto* foreign = kernel::objects().make<Area>();
    foreign->width = foreign->height = 1;
    foreign->tiles = area->tiles;
    foreign->tileset = area->tileset;
    foreign->tileset_resref = area->tileset_resref;
    const std::array foreign_grids{TileGridIdentity{foreign->handle(), 1, 1, foreign->tileset_resref}};
    const std::array foreign_targets{TileFieldTarget{foreign->handle(), 0, 1}};
    ObjectAssignmentBatch foreign_input;
    foreign_input.propsets = {17, 3};
    ASSERT_TRUE(capture_tile_assignments(kernel::runtime(), bindings, versions, foreign_targets, foreign_grids,
        foreign_targets, foreign_input.tiles, error))
        << error;
    foreign_input.tiles.fields[0].desired = 30;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, foreign_input, tiles, error, nullptr, {}, {}, {}, {}, &bindings, foreign_targets))
        << error;
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, removal, {}, prepared, error,
        nullptr, std::move(tiles)));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(foreign->tiles[0].mainlight1, 27);
    ObjectHistoryChanges described;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, described, error)) << error;
    ASSERT_EQ(described.effects->tiles.fields.size(), 1u); // Unchanged height is not retained as an effect.
    ASSERT_EQ(described.memberships->members.size(), 1u);
    ASSERT_TRUE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions,
        history, std::move(prepared), receipt));
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(area->tiles[0].mainlight1, 30);
    for (int64_t sequence = 2; sequence <= 3; ++sequence) {
        const ObjectHistorySelection selection{receipt.reference, receipt.transition, receipt.phase};
        EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, sequence}, {}, {}, prepared, error, &selection));
        ASSERT_TRUE(prepare_tiles(29, tiles)) << error;
        EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, sequence}, {}, {}, prepared, error,
            &selection, std::move(tiles)));
        EXPECT_EQ(area->tiles[0].mainlight1, sequence == 2 ? 30 : 27);
        EXPECT_EQ(area->items.size(), sequence == 2 ? 0u : 1u);
        ASSERT_TRUE(prepare_tiles(sequence == 2 ? 27 : 30, tiles)) << error;
        ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, sequence}, {}, {}, prepared, error,
            &selection, std::move(tiles)))
            << error;
        ASSERT_TRUE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions,
            history, std::move(prepared), receipt));
        EXPECT_EQ(area->tiles[0].mainlight1, sequence == 2 ? 27 : 30);
        EXPECT_EQ(area->items.size(), sequence == 2 ? 1u : 0u);
    }
    const ObjectHistorySelection selection{receipt.reference, receipt.transition, receipt.phase};
    ASSERT_TRUE(prepare_tiles(27, tiles)) << error;
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 4}, {}, {}, prepared, error,
        &selection, std::move(tiles)))
        << error;
    ASSERT_TRUE(history_edit(2, 1, 1, 29)) << error;
    EXPECT_FALSE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions,
        history, std::move(prepared), receipt));
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(area->tiles[0].mainlight1, 29);
    EXPECT_TRUE(kernel::objects().valid(item->handle()));
}

TEST_F(TileAssignmentsTest, SharedHistorySupportsDisjointStreamsAndPersonalUndoRedo)
{
    setup_history();
    ASSERT_TRUE(history_edit(1, 1, 2, 9)) << error;
    const auto height = receipt;
    ASSERT_TRUE(history_edit(2, 1, 1, 30)) << error;
    const auto light = receipt;
    ASSERT_TRUE(compensate(1, 2, height)) << error;
    const auto height_undo = receipt;
    EXPECT_EQ(area->tiles[0].height, 8);
    EXPECT_EQ(area->tiles[0].mainlight1, 30);
    ASSERT_TRUE(compensate(2, 2, light)) << error;
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    ASSERT_TRUE(compensate(1, 3, height_undo)) << error;
    EXPECT_EQ(area->tiles[0].height, 9);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    const auto* entry = history.find(height.reference);
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(entry->tile_guards.size(), 1u);
    EXPECT_EQ(entry->owners, std::vector<ObjectHandle>{area->handle()});
    EXPECT_GT(entry->bytes, sizeof(TileAssignmentEffect));
}

TEST_F(TileAssignmentsTest, SharedHistoryRebasesOnlyTheRequestingStreamsMatchingTileFields)
{
    setup_history();
    ASSERT_TRUE(history_edit(1, 1, 2, 9)) << error;
    const auto first = receipt;
    ASSERT_TRUE(history_edit(1, 2, 2, 10)) << error;
    const auto second = receipt;
    ASSERT_TRUE(compensate(1, 3, second)) << error;
    const auto second_undo = receipt;
    ASSERT_TRUE(compensate(1, 4, first)) << error;
    const auto first_undo = receipt;
    EXPECT_EQ(area->tiles[0].height, 8);
    ASSERT_TRUE(compensate(1, 5, first_undo)) << error;
    ASSERT_TRUE(compensate(1, 6, second_undo)) << error;
    EXPECT_EQ(area->tiles[0].height, 10);
    const auto second_redo = receipt;
    ASSERT_TRUE(history_edit(2, 1, 2, 11)) << error;
    const auto foreign = receipt;
    ASSERT_TRUE(compensate(2, 2, foreign)) << error;
    const auto serial = history.mutation_serial();
    EXPECT_FALSE(compensate(1, 7, second_redo));
    EXPECT_EQ(history_failure, AdmissionFailure::conflict);
    EXPECT_EQ(history.mutation_serial(), serial);
    EXPECT_EQ(area->tiles[0].height, 10);
}

TEST_F(TileAssignmentsTest, SharedHistoryRechecksGrantsAndOccupiedHookPolicyOnUndo)
{
    setup_history();
    tileset.tiles[0].door_slots.push_back({.position = {0, 0, 0}, .orientation = 0, .type = 1});
    ASSERT_TRUE(history_edit(1, 1, 2, 9)) << error;
    const auto original = receipt;
    const auto serial = history.mutation_serial();
    EXPECT_FALSE(compensate(1, 2, original, false));
    EXPECT_EQ(history_failure, AdmissionFailure::rejected);
    EXPECT_EQ(history.mutation_serial(), serial);
    nw::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nw::build_area_door_hooks(*area, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 1u);
    auto* door = kernel::objects().make<Door>();
    ASSERT_TRUE(kernel::objects().components().set_position(door->handle(), hooks.hooks[0].position));
    area->doors.push_back(door);
    EXPECT_FALSE(compensate(1, 2, original));
    EXPECT_EQ(history_failure, AdmissionFailure::rejected);
    EXPECT_EQ(history.mutation_serial(), serial);
    EXPECT_EQ(history.find(original.reference)->phase, ObjectHistoryPhase::applied);
    EXPECT_EQ(area->tiles[0].height, 9);
    area->doors.clear();
    ASSERT_TRUE(compensate(1, 2, original)) << error;
    EXPECT_EQ(area->tiles[0].height, 8);
}

TEST_F(TileAssignmentsTest, SharedNoopHasNoHistoryEntryAndMixedFamiliesAreRejected)
{
    setup_history();
    ASSERT_TRUE(history_edit(1, 1, 2, 8)) << error;
    EXPECT_FALSE(receipt.changed);
    EXPECT_TRUE(history.streams()[0].entries.empty());
    EXPECT_EQ(versions.tile_rows()[0].version, 9u);
    ASSERT_TRUE(capture()) << error;
    ObjectAssignmentBatch input;
    input.propsets = {17, 3};
    input.tiles = output;
    input.tiles.fields[0].desired = 30;
    PreparedObjectAssignments prepared;
    EXPECT_FALSE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, input, prepared, error, &history_failure));
    EXPECT_EQ(history_failure, AdmissionFailure::rejected); // No implicit tile binding/grant.
    input.spatial.push_back({{area->handle(), ObjectSpatialField::position}, 1, {}, {1, 0, 0}});
    EXPECT_FALSE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, input, prepared, error, &history_failure, {}, {}, {}, {}, &bindings, targets));
    EXPECT_EQ(history_failure, AdmissionFailure::rejected);
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
}

TEST_F(TileAssignmentsTest, WireSupportsTilesWhileDurablePreparationRequiresExplicitBindings)
{
    setup_history();
    ASSERT_TRUE(capture()) << error;
    ObjectAssignmentBatch input;
    input.propsets = {17, 3};
    input.tiles = output;
    input.tiles.fields[0].desired = 30;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, history, {1, 1}, input, {}, prepared, error, &history_failure, {}, {}, {}, {}, &bindings, targets))
        << error;
    WorkspaceHistoryChanges durable;
    EXPECT_FALSE(prepare_workspace_history(kernel::runtime(), primitives, texts, {}, history, prepared, durable, error));
    EXPECT_NE(error.find("Durable tile history format"), error.npos);
    ObjectAssignmentBatch reversed;
    EXPECT_FALSE(reverse_object_assignments(primitives, texts, prepared.effects(), reversed, error));
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, prepared.effects(), reversed, error, &bindings)) << error;
    EXPECT_EQ(reversed.tiles.fields[0].expected, 30);
    EXPECT_EQ(reversed.tiles.fields[0].desired, 27);
    EXPECT_EQ(reversed.tiles.fields[0].version, 2u);
    WorkspaceIntent intent;
    intent.assignments = input;
    intent.store_token = std::string(64, 'a');
    intent.stream = intent.sequence = 1;
    std::string encoded = "unchanged";
    ASSERT_TRUE(encode_workspace_intents({&intent, 1}, {&encoded, 1}, error)) << error;
    const auto previous = encoded;
    WorkspaceCaptureReply reply;
    reply.request = 1;
    reply.status = WorkspaceCaptureStatus::ready;
    reply.assignments = input;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&encoded, 1}, error));
    EXPECT_EQ(encoded, previous);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    EXPECT_TRUE(history.streams()[0].entries.empty());
}

TEST_F(TileAssignmentsTest, EffectPackingRejectsMalformedMetadataAtomically)
{
    ASSERT_TRUE(capture()) << error;
    output.fields[0].desired = 30;
    output.fields[1].desired = 9;
    PreparedTileAssignments prepared;
    ASSERT_TRUE(prepare_tile_assignments(kernel::runtime(), bindings, versions, targets, output, prepared, error)) << error;
    const auto valid = prepared.effects();
    TileAssignmentBatch packed;
    ASSERT_TRUE(forward_tile_assignments(bindings, valid, packed, error)) << error;
    EXPECT_EQ(packed, output);
    ASSERT_TRUE(reverse_tile_assignments(bindings, valid, packed, error)) << error;
    const auto inverse = packed;
    EXPECT_EQ(packed.fields[0], (TileAssignment{targets[0], 2, 30, 27}));
    EXPECT_EQ(packed.fields[1], (TileAssignment{targets[1], 10, 9, 8}));
    for (int mode = 0; mode < 10; ++mode) {
        auto bad = valid;
        if (mode == 0) { bad.world++; }
        if (mode == 1) { bad.fields[0].before_version = 0; }
        if (mode == 2) { bad.fields[0].after_version++; }
        if (mode == 3) { bad.fields[0].desired = 256; }
        if (mode == 4) { bad.fields[0].target.field = 0; }
        if (mode == 5) { bad.fields[0].target.tile = 1; }
        if (mode == 6) { bad.fields.push_back(bad.fields.back()); }
        if (mode == 7) { bad.fields.clear(); }
        if (mode == 8) { bad.grids[0].width = 0; }
        if (mode == 9) { bad.fields.resize(tile_assignment_fields_limit + 1); }
        EXPECT_FALSE(forward_tile_assignments(bindings, bad, packed, error)) << mode;
        EXPECT_EQ(packed, inverse);
        EXPECT_FALSE(reverse_tile_assignments(bindings, bad, packed, error)) << mode;
        EXPECT_EQ(packed, inverse);
    }
    EXPECT_EQ(area->tiles[0].height, 8);
    EXPECT_EQ(versions.tile_rows()[0].version, 9u);
}

TEST_F(TileAssignmentsTest, SharedPublicationFailurePreservesHistoryAndUnusedPrimitiveValuesReject)
{
    setup_history();
    ASSERT_TRUE(capture()) << error;
    ObjectAssignmentBatch input;
    input.propsets = {17, 3};
    input.tiles = output;
    input.tiles.fields[0].desired = 30;
    PreparedObjectHistory prepared;
    input.propsets.expected.integers.push_back(1);
    EXPECT_FALSE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, history, {1, 1}, input, {}, prepared, error, &history_failure, {}, {}, {}, {}, &bindings, targets));
    EXPECT_EQ(history_failure, AdmissionFailure::rejected);
    input.propsets.expected.integers.clear();
    ASSERT_TRUE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, history, {1, 1}, input, {}, prepared, error, &history_failure, {}, {}, {}, {}, &bindings, targets))
        << error;
    const auto serial = history.mutation_serial();
    const auto before = receipt;
    area->tiles[0].height++; // Deliberately violate the exclusive interval.
    EXPECT_FALSE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions, history, std::move(prepared), receipt));
    EXPECT_EQ(receipt, before);
    EXPECT_EQ(history.mutation_serial(), serial);
    EXPECT_TRUE(history.streams()[0].entries.empty());
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    EXPECT_EQ(versions.size(), 1u);
}

TEST_F(TileAssignmentsTest, DurableTileCodecRoundtripsAndRejectsMalformedRecordsAtomically)
{
    setup_history();
    setup_identities();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    ASSERT_EQ(record.owners.size(), 1u);
    EXPECT_EQ(record.owners[0].path, "areas/tiles.caf.json");
    EXPECT_TRUE(record.owners[0].uuid.is_nil());
    std::string encoded;
    ASSERT_TRUE(encode_workspace_operations({&record, 1}, {&encoded, 1}, error)) << error;
    EXPECT_EQ(uint8_t(encoded[4]), 1);
    WorkspaceObjectOperations decoded;
    std::string_view wire = encoded;
    ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, record);
    for (size_t cut = 0; cut < encoded.size(); ++cut) {
        wire = std::string_view{encoded}.substr(0, cut);
        EXPECT_FALSE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << cut;
        EXPECT_EQ(decoded, record);
    }
    for (int mode = 0; mode < 12; ++mode) {
        auto bad = record;
        if (mode == 0) { bad.tiles[0].cell = 1; }
        if (mode == 1) { bad.tiles[0].field = 10; }
        if (mode == 2) { bad.tiles[0].desired = bad.tiles[0].expected; }
        if (mode == 3) { bad.tile_fields[0].field.domain.maximum = 256; }
        if (mode == 4) { bad.tile_fields[1].storage = bad.tile_fields[0].storage; }
        if (mode == 5) {
            bad.tile_fields[1].field.schema = bad.tile_fields[0].field.schema;
            bad.tile_fields[1].field.field = bad.tile_fields[0].field.field;
        }
        if (mode == 6) { bad.tiles.push_back(bad.tiles.back()); }
        if (mode == 7) { bad.tile_grids[0].width = 0; }
        if (mode == 8) { bad.tile_grids.push_back(bad.tile_grids[0]); }
        if (mode == 9) { bad.tiles.clear(); }
        if (mode == 10) { bad.owners[0].type = ObjectType::item; }
        if (mode == 11) { bad.strrefs.push_back({0, 0, 1, 2}); }
        std::string result = "preserved";
        EXPECT_FALSE(encode_workspace_operations({&bad, 1}, {&result, 1}, error)) << mode;
        EXPECT_EQ(result, "preserved");
    }
    for (int mode = 0; mode < 3; ++mode) {
        auto bad = encoded;
        if (mode == 0) { bad += 'x'; }
        if (mode == 1) { bad[4] = 8; }
        if (mode == 2) { bad[6] = 1; }
        wire = bad;
        EXPECT_FALSE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error));
        EXPECT_EQ(decoded, record);
    }
}

TEST_F(TileAssignmentsTest, DurableTileRowLimitIsBoundedBeforeDecodeAllocation)
{
    setup_history();
    setup_identities();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    record.tile_fields.resize(1);
    record.tile_grids[0].width = int32_t(tile_assignment_fields_limit);
    record.tiles.clear();
    for (uint32_t cell = 0; cell < tile_assignment_fields_limit; ++cell) {
        record.tiles.push_back({0, cell, 0, 27, 30});
    }
    std::string encoded;
    ASSERT_TRUE(encode_workspace_operations({&record, 1}, {&encoded, 1}, error)) << error;
    WorkspaceObjectOperations decoded;
    std::string_view wire = encoded;
    ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, record);
    const auto offset = encoded.size() - 20 * record.tiles.size() - 4;
    encoded[offset] = 1; // 2048 -> 2049 in the final little-endian row count.
    wire = encoded;
    EXPECT_FALSE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error));
    EXPECT_EQ(decoded, record);
    record.tiles.push_back({0, uint32_t(tile_assignment_fields_limit), 0, 27, 30});
    std::string preserved = "preserved";
    EXPECT_FALSE(encode_workspace_operations({&record, 1}, {&preserved, 1}, error));
    EXPECT_EQ(preserved, "preserved");
}

TEST_F(TileAssignmentsTest, DurableReplayRebindsRootsAndFieldIdsWithoutOverwritingUnrelatedNativeFields)
{
    setup_history();
    area->tiles[0].animloop1 = 1;
    setup_identities();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    const auto old_handle = area->handle();
    kernel::objects().destroy(old_handle);
    area = kernel::objects().make<Area>();
    ASSERT_TRUE(deserialize(area, nlohmann::json::parse(source)));
    area->tileset = &tileset;
    ASSERT_NE(area->handle(), old_handle);
    setup_identities();
    // Recompile under a new schema generation, inserting an earlier public ID.
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 17, 4, {}, compiled, error)) << error;
    primitives = compiled.fields();
    ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 17, 4, {}, texts, error)) << error;
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), primitives, {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, versions, error)) << error;
    const std::array<smalls::TileFieldDefinition, 3> fields{{{"alternate.Grid", "alpha", AreaTileField::orientation, {}},
        {"alternate.Grid", "brightness", AreaTileField::mainlight1, {}}, {"alternate.Grid", "height", AreaTileField::height, {}}}};
    ASSERT_TRUE(declare_tile_fields(kernel::runtime(), 17, 4, fields, bindings, error)) << error;
    const std::array<std::string, 1> paths{"areas/tiles.caf.json"};
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), primitives, texts, identities,
        primitive_versions, versions, record, paths, prepared, error, &bindings))
        << error;
    EXPECT_EQ(area->tiles[0].height, 8);
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, versions, std::move(prepared), effects));
    EXPECT_EQ(area->tiles[0].height, 9);
    EXPECT_EQ(area->tiles[0].mainlight1, 30);
    EXPECT_EQ(area->tiles[0].animloop1, 1);
    EXPECT_EQ(effects.tiles.fields[0].target.owner, area->handle());
    EXPECT_EQ(effects.tiles.fields[0].target.field, 2u);
    EXPECT_EQ(effects.tiles.fields[1].target.field, 3u);
}

TEST_F(TileAssignmentsTest, DurableReplayRejectsChangedDescriptorsGridsAndValuesWithoutPublication)
{
    setup_history();
    setup_identities();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    const std::array<std::string, 1> paths{"areas/tiles.caf.json"};
    PreparedObjectAssignments prepared;
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = record;
        if (mode == 0) { bad.tile_fields[1].field.field = "missing"; }
        if (mode == 1) { bad.tile_fields[1].storage = AreaTileField::orientation; }
        if (mode == 2) { --bad.tile_fields[1].field.domain.maximum; }
        if (mode == 3) { bad.tile_grids[0].tileset = Resref{"different"}; }
        if (mode == 4) { bad.tile_grids[0].width = 2; }
        if (mode == 5) { --bad.tiles[1].expected; }
        EXPECT_FALSE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), primitives, texts, identities,
            primitive_versions, versions, bad, paths, prepared, error, &bindings))
            << mode;
        EXPECT_FALSE(prepared.ready());
        EXPECT_EQ(area->tiles[0].height, 8);
        EXPECT_EQ(area->tiles[0].mainlight1, 27);
        EXPECT_EQ(versions.size(), 1u);
    }
    EXPECT_FALSE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), primitives, texts, identities,
        primitive_versions, versions, record, paths, prepared, error));
    EXPECT_NE(error.find("explicit tile bindings"), error.npos);
    WorkspaceCheckpointSources sources;
    const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, "areas/tiles.caf.json", source};
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, {&input, 1}, identities, sources, error)) << error;
    PreparedWorkspaceCheckpointUpdates updates;
    EXPECT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, updates, error)) << error;
    EXPECT_TRUE(updates.ready());
}
TEST_F(TileAssignmentsTest, TileCheckpointsPreserveUnknownSourceDataAndMatchRecoveryOverlay)
{
    setup_history();
    setup_identities();
    auto original = nlohmann::json::parse(source);
    original["extension"] = {"keep", 17};
    original["tiles"][0]["extension"] = {{"nested", true}};
    source = original.dump();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, "areas/tiles.caf.json", source};
    WorkspaceCheckpointSources sources, replay;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, {&input, 1}, identities, sources, error)) << error;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, {&input, 1}, identities, replay, error)) << error;
    PreparedWorkspaceCheckpointUpdates updates;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, updates, error)) << error;
    EXPECT_EQ(area->tiles[0].height, 8);
    EXPECT_EQ(area->tiles[0].mainlight1, 27);
    const std::array<std::string, 1> paths{"areas/tiles.caf.json"};
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), primitives, texts, identities,
        primitive_versions, versions, record, paths, prepared, error, &bindings))
        << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, versions, std::move(prepared), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(updates)));
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, record, replay, error)) << error;
    const WorkspaceDirtyDocument dirty{"areas/tiles.caf.json", nw::server::detail::workspace_digest(source), 1, 1, workspace_document_limit};
    std::vector<WorkspaceChange> changes, recovered;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, sources, changes, error)) << error;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, replay, recovered, error)) << error;
    original["tiles"][0]["height"] = 9;
    original["tiles"][0]["mainlight1"] = 30;
    ASSERT_EQ(changes.size(), 1u);
    ASSERT_EQ(recovered.size(), 1u);
    EXPECT_EQ(nlohmann::json::parse(changes[0].bytes), original);
    EXPECT_EQ(recovered[0].bytes, changes[0].bytes);
}

TEST_F(TileAssignmentsTest, TileCheckpointRejectsMalformedAndStaleSourcesWithoutNativePublication)
{
    setup_history();
    setup_identities();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    const auto original = nlohmann::json::parse(source);
    for (int mode = 0; mode < 10; ++mode) {
        SCOPED_TRACE(mode);
        auto malformed = original;
        auto& tile = malformed["tiles"][0];
        if (mode == 0) { tile["height"] = uint64_t{4294967304}; }
        if (mode == 1) { tile["height"] = std::numeric_limits<uint64_t>::max(); }
        if (mode == 2) { tile["height"] = std::numeric_limits<int64_t>::min(); }
        if (mode == 3) { tile["height"] = 8.0; }
        if (mode == 4) { tile["height"] = true; }
        if (mode == 5) { tile.erase("height"); }
        if (mode == 6) { tile["mainlight1"] = 26; }
        if (mode == 7) { malformed["width"] = 2; }
        if (mode == 8) { malformed["tileset"] = "different"; }
        if (mode == 9) { malformed["tiles"].push_back(tile); }
        const auto bytes = malformed.dump();
        const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, "areas/tiles.caf.json", bytes};
        WorkspaceCheckpointSources sources;
        ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, {&input, 1}, identities, sources, error)) << error;
        PreparedWorkspaceCheckpointUpdates updates;
        EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, updates, error));
        EXPECT_FALSE(updates.ready());
        EXPECT_EQ(area->tiles[0].height, 8);
        EXPECT_EQ(area->tiles[0].mainlight1, 27);
    }
}
TEST_F(TileAssignmentsTest, TileCheckpointsMapEveryNativeMemberAndPreserveUnselectedCells)
{
    setup_history();
    area->width = 2;
    area->tiles.resize(2);
    setup_identities();
    auto expected = nlohmann::json::parse(source);
    expected["tiles"][1]["extension"] = "unselected";
    source = expected.dump();
    EXPECT_FALSE(expected["tiles"][0].contains("liquid"));
    constexpr std::array<std::string_view, area_tile_field_count> members{
        "id", "height", "orientation", "animloop1", "animloop2", "animloop3",
        "mainlight1", "mainlight2", "srclight1", "srclight2", "liquid"};
    const std::array<int32_t, area_tile_field_count> desired{1, 9, 1, 1, 1, 1, 30, 1, 1, 1,
        int32_t(pack_liquid(LiquidStyle::glacial, 0x34e9ff))};
    std::vector<smalls::TileFieldDefinition> definitions;
    for (size_t i = 0; i < members.size(); ++i) {
        definitions.push_back({"alternate.Grid", "field" + std::to_string(i), static_cast<AreaTileField>(i), {}});
    }
    definitions.back().field = "last";
    ASSERT_TRUE(declare_tile_fields(kernel::runtime(), 17, 3, definitions, bindings, error)) << error;
    WorkspaceObjectOperations record;
    // Capture durable root identity using the ordinary batch capture path.
    grids = {{area->handle(), 2, 1, area->tileset_resref}};
    targets.clear();
    for (uint32_t i = 0; i < members.size(); ++i) {
        targets.push_back({area->handle(), 0, i + 1});
    }
    ASSERT_TRUE(capture()) << error;
    ObjectAssignmentEffects effects;
    effects.propsets.world = 17;
    effects.propsets.generation = 3;
    effects.tiles.world = 17;
    effects.tiles.generation = 3;
    effects.tiles.grids = grids;
    std::vector<AreaTileFieldAssignment> native;
    for (size_t i = 0; i < members.size(); ++i) {
        const auto& row = output.fields[i];
        effects.tiles.fields.push_back({row.target, row.version, row.version + 1, row.expected, desired[i]});
        native.push_back({{area->handle(), 0, static_cast<AreaTileField>(i)}, row.expected, desired[i]});
        expected["tiles"][0][members[i]] = desired[i];
    }
    ASSERT_TRUE(capture_workspace_operations(kernel::runtime(), primitives, texts, identities, effects, record, error, &bindings)) << error;
    const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, "areas/tiles.caf.json", source};
    WorkspaceCheckpointSources sources;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, {&input, 1}, identities, sources, error)) << error;
    PreparedWorkspaceCheckpointUpdates updates;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, updates, error)) << error;
    PreparedAreaTileFields prepared;
    ASSERT_TRUE(prepare_area_tile_fields(native, kernel::services().generation(), prepared, error)) << error;
    ASSERT_TRUE(publish_area_tile_fields(std::move(prepared)));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(updates)));
    const WorkspaceDirtyDocument dirty{"areas/tiles.caf.json", nw::server::detail::workspace_digest(source), 1, 1, workspace_document_limit};
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, sources, changes, error)) << error;
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(nlohmann::json::parse(changes[0].bytes), expected);
}
TEST_F(TileAssignmentsTest, TileCheckpointTokensSurviveFailedPreparationButRejectStalePublication)
{
    setup_history();
    setup_identities();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, "areas/tiles.caf.json", source};
    WorkspaceCheckpointSources sources, other;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, {&input, 1}, identities, sources, error)) << error;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, {&input, 1}, identities, other, error)) << error;
    PreparedWorkspaceCheckpointUpdates updates, stale;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, updates, error)) << error;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, stale, error)) << error;
    auto bad = record;
    ++bad.tiles.back().expected;
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, bad, sources, updates, error));
    EXPECT_TRUE(updates.ready());
    EXPECT_TRUE(sources.ready());
    EXPECT_FALSE(publish_workspace_checkpoint_updates(other, std::move(updates)));
    EXPECT_TRUE(updates.ready());
    const std::array<std::string, 1> paths{"areas/tiles.caf.json"};
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), primitives, texts, identities,
        primitive_versions, versions, record, paths, native, error, &bindings))
        << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, versions, std::move(native), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(updates)));
    EXPECT_FALSE(publish_workspace_checkpoint_updates(sources, std::move(stale)));
    EXPECT_FALSE(publish_workspace_checkpoint_updates(sources, std::move(updates)));
    const WorkspaceDirtyDocument dirty{"areas/tiles.caf.json", nw::server::detail::workspace_digest(source), 1, 1, workspace_document_limit};
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, sources, changes, error)) << error;
    auto expected = nlohmann::json::parse(source);
    expected["tiles"][0]["height"] = 9;
    expected["tiles"][0]["mainlight1"] = 30;
    EXPECT_EQ(nlohmann::json::parse(changes[0].bytes), expected);
    // A failed overlay after native publication fences that staging lifetime.
    EXPECT_FALSE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, bad, other, error));
    EXPECT_FALSE(other.ready());
}

TEST_F(TileAssignmentsTest, TileCheckpointsPublishMultipleAreaDocumentsAtomically)
{
    setup_history();
    setup_identities();
    WorkspaceObjectOperations record;
    ASSERT_TRUE(operations(record)) << error;
    auto* second = kernel::objects().make<Area>();
    ASSERT_TRUE(deserialize(second, nlohmann::json::parse(source)));
    second->tileset = &tileset;
    const std::array<WorkspaceIdentitySource, 2> inputs{{{{area->handle(), 1, SerializationProfile::instance}, "areas/tiles.caf.json", source},
        {{second->handle(), 2, SerializationProfile::instance}, "areas/tiles2.caf.json", source}}};
    PreparedWorkspaceIdentities identity_token;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), 17, inputs, identity_token, error)) << error;
    identities.clear();
    identities.resize(2);
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), 17, std::move(identity_token), identities));
    record.owners.push_back({"areas/tiles2.caf.json", {}, ObjectType::area});
    record.tile_grids.push_back({1, 1, 1, area->tileset_resref});
    const auto first_rows = record.tiles;
    for (auto row : first_rows) {
        row.grid = 1;
        record.tiles.push_back(row);
    }
    WorkspaceCheckpointSources sources;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 17, inputs, identities, sources, error)) << error;
    PreparedWorkspaceCheckpointUpdates updates;
    // A stale second area rejects the whole batch, including the first area.
    ++second->tiles[0].height;
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, updates, error));
    EXPECT_FALSE(updates.ready());
    --second->tiles[0].height;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, sources, updates, error)) << error;
    const std::array<std::string, 2> paths{"areas/tiles.caf.json", "areas/tiles2.caf.json"};
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), primitives, texts, identities,
        primitive_versions, versions, record, paths, native, error, &bindings))
        << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, versions, std::move(native), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(updates)));
    const std::array<WorkspaceDirtyDocument, 2> dirty{{{paths[0], nw::server::detail::workspace_digest(source), 1, 1, workspace_document_limit},
        {paths[1], nw::server::detail::workspace_digest(source), 1, 1, workspace_document_limit}}};
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources(dirty, sources, changes, error)) << error;
    auto expected = nlohmann::json::parse(source);
    expected["tiles"][0]["height"] = 9;
    expected["tiles"][0]["mainlight1"] = 30;
    ASSERT_EQ(changes.size(), 2u);
    for (const auto& change : changes) {
        EXPECT_EQ(nlohmann::json::parse(change.bytes), expected);
    }
}
TEST_F(TileAssignmentsTest, DurableTileHistoryEncodesGuardsCompensationRebasesAndRetirement)
{
    setup_history();
    setup_identities();
    const auto integer = [](std::string_view bytes, size_t offset, size_t width) {
        uint64_t result = 0;
        for (size_t i = 0; i < width; ++i) {
            result |= uint64_t(static_cast<uint8_t>(bytes[offset + i])) << (8 * i);
        }
        return result;
    };
    WorkspaceHistoryChanges first, second;
    for (int64_t sequence = 1; sequence <= 2; ++sequence) {
        ASSERT_TRUE(capture()) << error;
        ObjectAssignmentBatch input;
        input.propsets = {17, 3};
        input.tiles = output;
        input.tiles.fields.erase(input.tiles.fields.begin());
        input.tiles.fields[0].desired = static_cast<int32_t>(8 + sequence);
        PreparedObjectHistory prepared;
        ASSERT_TRUE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
            versions, history, {1, sequence}, input, {}, prepared, error, nullptr, {}, {}, {}, {}, &bindings, targets))
            << error;
        auto& durable = sequence == 1 ? first : second;
        ASSERT_TRUE(prepare_workspace_history(kernel::runtime(), primitives, texts, identities, history, prepared, durable, error, &bindings)) << error;
        ASSERT_EQ(durable.history.size(), 1u);
        const auto& row = durable.history[0];
        ASSERT_EQ(row.events.size(), 124u);
        EXPECT_EQ(integer(row.events, 4, 2), 1u);
        EXPECT_EQ(integer(row.events, 96, 4), 1u);
        EXPECT_EQ(integer(row.events, 116, 8), 9u + sequence);
        ASSERT_EQ(row.inverse.size(), 64u + durable.encoded_operations.size() + 8u);
        EXPECT_EQ(integer(row.inverse, 4, 2), 1u);
        EXPECT_EQ(integer(row.inverse, 44, 4), 1u);
        EXPECT_EQ(row.inverse.substr(64, durable.encoded_operations.size()), durable.encoded_operations);
        EXPECT_EQ(integer(row.inverse, 64 + durable.encoded_operations.size(), 8), 8u + sequence);
        WorkspaceObjectOperations decoded;
        const std::string_view encoded = durable.encoded_operations;
        ASSERT_TRUE(decode_workspace_operations({&encoded, 1}, {&decoded, 1}, error)) << error;
        ASSERT_EQ(decoded.tiles.size(), 1u);
        EXPECT_EQ(decoded.tiles[0].desired, 8 + sequence);
        ASSERT_TRUE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions, history, std::move(prepared), receipt));
    }
    PreparedObjectHistory compensation;
    ASSERT_TRUE(prepare_object_history_compensations(kernel::runtime(), kernel::strings(), primitives, texts, {}, {}, primitive_versions,
        versions, history, {1, 3}, {receipt.reference, receipt.transition, receipt.phase}, compensation, error, nullptr,
        {}, {}, {}, {}, &bindings, targets))
        << error;
    WorkspaceHistoryChanges undo;
    ASSERT_TRUE(prepare_workspace_history(kernel::runtime(), primitives, texts, identities, history, compensation, undo, error, &bindings)) << error;
    ASSERT_EQ(undo.history.size(), 2u);
    EXPECT_EQ(undo.history[0].expected_events, second.history[0].events);
    EXPECT_EQ(undo.history[1].kind, WorkspaceHistoryMutationKind::metadata);
    EXPECT_EQ(undo.history[1].expected_events, first.history[0].events);
    EXPECT_EQ(integer(undo.history[1].events, 116, 8), 12u);
    ASSERT_TRUE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, versions, history, std::move(compensation), receipt));
    const ObjectHistoryReference reference{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&reference, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1u);
    EXPECT_EQ(retired[0].expected_events, undo.history[1].events);
    EXPECT_EQ(area->tiles[0].height, 9);
}
TEST_F(TileAssignmentsTest, TileWireRoundtripsBaselinesAndRejectsEveryTruncatedIntent)
{
    ASSERT_TRUE(capture()) << error;
    WorkspaceIntent intent;
    intent.store_token = std::string(64, 'a');
    intent.stream = intent.sequence = 1;
    intent.assignments.propsets = {17, 3};
    intent.assignments.tiles = output;
    intent.assignments.tiles.fields[1].desired = -7;
    std::string encoded;
    ASSERT_TRUE(encode_workspace_intents({&intent, 1}, {&encoded, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(encoded[4]), 1u);
    WorkspaceIntent decoded;
    std::string_view wire = encoded;
    ASSERT_TRUE(decode_workspace_intents({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments.tiles, intent.assignments.tiles);
    for (size_t size = 0; size < encoded.size(); ++size) {
        wire = std::string_view{encoded}.substr(0, size);
        EXPECT_FALSE(decode_workspace_intents({&wire, 1}, {&decoded, 1}, error)) << size;
        EXPECT_EQ(decoded.assignments.tiles, intent.assignments.tiles);
    }
    // Two 28-byte tile rows precede the empty array/dependency/record/discard counts (68 bytes).
    const size_t rows_offset = encoded.size() - 68 - 2 * 28;
    for (int mode = 0; mode < 4; ++mode) {
        auto malformed = encoded;
        if (mode == 0) { malformed[rows_offset] = char{16}; }
        if (mode == 1) {
            malformed[rows_offset - 4] = char{1};
            malformed[rows_offset - 3] = char{8}; // 2049 rows.
        }
        if (mode == 2) { malformed[4] = char{2}; }
        if (mode == 3) { malformed.push_back('x'); }
        wire = malformed;
        EXPECT_FALSE(decode_workspace_intents({&wire, 1}, {&decoded, 1}, error)) << mode;
        EXPECT_EQ(decoded.assignments.tiles, intent.assignments.tiles);
    }
    WorkspaceCaptureReply reply;
    reply.request = 7;
    reply.status = WorkspaceCaptureStatus::ready;
    reply.assignments.propsets = {17, 3};
    reply.assignments.tiles = output;
    ASSERT_TRUE(encode_workspace_capture_replies({&reply, 1}, {&encoded, 1}, error)) << error;
    wire = encoded;
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured, reply);
    reply.status = WorkspaceCaptureStatus::denied;
    const auto prior = encoded;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&encoded, 1}, error));
    EXPECT_EQ(encoded, prior);
}

TEST_F(TileAssignmentsTest, TileWireFitsFullFieldBatchAndRejectsInvalidMetadataAtomically)
{
    ASSERT_TRUE(capture()) << error;
    WorkspaceIntent input;
    input.store_token = std::string(64, 'a');
    input.stream = input.sequence = 1;
    input.assignments.propsets = {17, 3};
    auto& tiles = input.assignments.tiles;
    tiles = output;
    tiles.grids[0].width = 2048;
    tiles.fields.clear();
    for (uint32_t cell = 0; cell < tile_assignment_fields_limit; ++cell) {
        tiles.fields.push_back({{area->handle(), cell, 1}, 1, -1, 2});
    }
    std::string encoded;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&encoded, 1}, error)) << error;
    EXPECT_LT(encoded.size(), 65536u);
    std::string_view wire = encoded;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.assignments.tiles, tiles);
    for (int mode = 0; mode < 8; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = input;
        auto& batch = bad.assignments.tiles;
        if (mode == 0) { batch.fields.push_back(batch.fields.back()); }
        if (mode == 1) { batch.fields[1].target = batch.fields[0].target; }
        if (mode == 2) { batch.grids[0].width = 0; }
        if (mode == 3) { batch.fields[0].version = 0; }
        if (mode == 4) { batch.fields[0].target.field = 0; }
        if (mode == 5) { ++batch.generation; }
        if (mode == 6) { batch.fields[0].target.tile = 2048; }
        if (mode == 7) { batch.fields.clear(); }
        const auto before = encoded;
        EXPECT_FALSE(encode_workspace_intents({&bad, 1}, {&encoded, 1}, error));
        EXPECT_EQ(encoded, before);
    }
}
TEST_F(TileAssignmentsTest, TileCaptureQueriesRoundtripAndRejectMalformedFramesAtomically)
{
    WorkspaceCaptureQuery query;
    query.request = 19;
    query.world = 17;
    query.generation = 3;
    query.tile_grids = grids;
    query.tiles = targets;
    std::string encoded;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(encoded[4]), 1u);
    std::string_view wire = encoded;
    WorkspaceCaptureQuery decoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
    for (size_t size = 0; size < encoded.size(); ++size) {
        wire = std::string_view{encoded}.substr(0, size);
        EXPECT_FALSE(decode_workspace_capture_queries({&wire, 1}, {&decoded, 1}, error)) << size;
        EXPECT_EQ(decoded, query);
    }
    const size_t rows_offset = encoded.size() - 12 - 2 * 12;
    for (int mode = 0; mode < 4; ++mode) {
        auto malformed = encoded;
        if (mode == 0) { malformed[rows_offset] = char{16}; }
        if (mode == 1) {
            malformed[rows_offset - 4] = char{1};
            malformed[rows_offset - 3] = char{8};
        }
        if (mode == 2) { malformed[4] = char{2}; }
        if (mode == 3) { malformed.push_back('x'); }
        wire = malformed;
        EXPECT_FALSE(decode_workspace_capture_queries({&wire, 1}, {&decoded, 1}, error)) << mode;
        EXPECT_EQ(decoded, query);
    }
    for (int mode = 0; mode < 7; ++mode) {
        auto bad = query;
        if (mode == 0) { bad.tiles.push_back(bad.tiles.back()); }
        if (mode == 1) { bad.tiles.clear(); }
        if (mode == 2) { bad.tile_grids.clear(); }
        if (mode == 3) { bad.tile_grids.push_back(bad.tile_grids.back()); }
        if (mode == 4) { bad.tiles[0].tile = 1; }
        if (mode == 5) { bad.spawns.push_back(area->handle()); }
        if (mode == 6) {
            auto unused = bad.tile_grids.back();
            ++unused.owner.version;
            bad.tile_grids.push_back(unused);
        }
        const auto previous = encoded;
        EXPECT_FALSE(encode_workspace_capture_queries({&bad, 1}, {&encoded, 1}, error)) << mode;
        EXPECT_EQ(encoded, previous);
    }
    query.tile_grids[0].width = 2048;
    query.tiles.clear();
    for (uint32_t cell = 0; cell < tile_assignment_fields_limit; ++cell) {
        query.tiles.push_back({area->handle(), cell, 1});
    }
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
    EXPECT_LT(encoded.size(), 65536u);
    wire = encoded;
    ASSERT_TRUE(decode_workspace_capture_queries({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, query);
}
} // namespace
