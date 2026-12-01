#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/profiles/nwn1/area_door_hooks.hpp>
#include <nw/server/catalog_views.hpp>
#include <nw/server/workspace_checkpoints.hpp>
#include <nw/server/workspace_duplicates.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_memberships.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <new>
#include <tuple>

#ifdef ROLLNW_CHECKPOINT_ALLOCATIONS
#include "server_checkpoint_allocations.hpp"
#endif

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;
constexpr uint64_t world = 463;
constexpr std::string_view path = "shared/areas/checkpoint.caf.json";
constexpr std::string_view levels = "nwn1.propsets.CreatureLevels";
constexpr std::string_view stats = "nwn1.propsets.ItemStats";
constexpr std::string_view description = "nwn1.propsets.ItemDescriptor";
constexpr std::string_view creature_stats = "nwn1.propsets.CreatureStats";

size_t events(const Json& value)
{
    if (value.is_primitive()) { return 1; }
    size_t result = 2;
    for (const auto& child : value) {
        result += events(child) + (value.is_object() ? 1 : 0);
    }
    return result;
}

class WorkspaceCheckpoints : public ::testing::Test {
protected:
    Area* area = nullptr;
    Creature* creature = nullptr;
    Item* bag = nullptr;
    Item* item = nullptr;
    Json source;
    std::string bytes, error;
    std::vector<WorkspaceDocumentIdentities> identities;
    WorkspaceCheckpointSources staging;
    std::vector<Area*> additional_areas;

    template <typename T>
    T* make(std::string_view resref, std::string_view uuid = {})
    {
        auto* object = kernel::objects().make<T>();
        EXPECT_NE(object, nullptr);
        if (!object) { return nullptr; }
        object->resref = Resref{resref};
        if (!uuid.empty()) { object->uuid = *uuids::uuid::from_string(uuid); }
        return object;
    }
    void field(ObjectHandle owner, std::string_view schema, std::string_view name, const smalls::Value& value)
    {
        auto& runtime = kernel::runtime();
        const auto type = runtime.type_id(schema, false);
        const auto* definition = runtime.get_struct_def(type);
        ASSERT_NE(definition, nullptr);
        ASSERT_TRUE(runtime.write_struct_value_field(runtime.find_propset_ref(type, owner), definition, definition->field_index(name), value));
    }
    void cell(uint32_t index, int32_t value)
    {
        auto& runtime = kernel::runtime();
        const auto type = runtime.type_id(levels, false);
        const auto* definition = runtime.get_struct_def(type);
        ASSERT_TRUE(runtime.write_propset_int_element(runtime.find_propset_ref(type, creature->handle()), definition->field_index("classes"), index, value));
    }
    void feats(std::span<const int32_t> values)
    {
        auto& runtime = kernel::runtime();
        const auto type = runtime.type_id(creature_stats, false);
        const auto* definition = runtime.get_struct_def(type);
        std::vector<smalls::Value> native_values;
        for (auto value : values) {
            native_values.push_back(smalls::Value::make_int(value));
        }
        ASSERT_TRUE(runtime.replace_propset_component_array(runtime.find_propset_ref(type, creature->handle()), definition->field_index("feats"), native_values));
    }
    WorkspacePrimitiveDescriptor feat_descriptor()
    {
        return {std::string{creature_stats}, ObjectType::creature,
            {"feats", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::primitive, "int"}}}};
    }
    Json& nested(Json& document)
    {
        return document["creatures"][0]["components"]["inventory"][0]["item"]["components"]["inventory"][0]["item"];
    }
    void SetUp() override
    {
        area = make<Area>("checkpoint");
        creature = make<Creature>("creature", "12345678-1234-4234-8234-123456789abc");
        bag = make<Item>("bag", "22345678-1234-4234-8234-123456789abc");
        item = make<Item>("item", "32345678-1234-4234-8234-123456789abc");
        ASSERT_NE(area, nullptr);
        ASSERT_NE(creature, nullptr);
        ASSERT_NE(bag, nullptr);
        ASSERT_NE(item, nullptr);
        area->creatures.push_back(creature);
        creature->inventory().items.push_back({false, 2, 3, bag->handle()});
        bag->inventory().items.push_back({false, 1, 2, item->handle()});
        area->name.add(LanguageID::english, "Area title");
        item->name.add(LanguageID::english, "Item title");
        field(item->handle(), stats, "charges", smalls::Value::make_int(3));
        cell(0, 5);
        LocString text{1000};
        text.add(LanguageID::english, "Old");
        text.add(LanguageID::french, "Preserved");
        field(item->handle(), description, "description", smalls::detail::make_value(&kernel::runtime(), kernel::strings().make_text_ref(text)));
        serialize(area, source);
        source["future_root"] = {{"preserve", Json::array({1, "two", nullptr})}};
        source["components"]["future_component"] = {{"value", 7}};
        source["creatures"][0][std::string{levels}]["levelup_classes"] = Json::array();
        auto& child = nested(source);
        child["object"]["future_object"] = "keep";
        child[std::string{stats}]["future_field"] = {{"keep", true}};
        child["components"]["future_nested_component"] = Json::array({3, 4});
        child[std::string{description}]["description"]["extension"] = "keep";
        child[std::string{description}]["description"]["strings"][0]["note"] = "keep selected row metadata";
    }
    void TearDown() override
    {
        for (auto* additional : additional_areas) {
            kernel::objects().destroy(additional->handle());
        }
        if (area) { kernel::objects().destroy(area->handle()); }
    }
    void prepare_additional(std::string_view resource_path, WorkspaceCheckpointSources& output, size_t padding = 0)
    {
        auto* additional = make<Area>("additional");
        ASSERT_NE(additional, nullptr);
        additional_areas.push_back(additional);
        Json document;
        serialize(additional, document);
        if (padding) { document["padding"] = std::string(padding, 'x'); }
        const auto encoded = document.dump();
        const WorkspaceIdentitySource input{{additional->handle(), 2, SerializationProfile::instance}, resource_path, encoded};
        PreparedWorkspaceIdentities prepared;
        ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&input, 1}, prepared, error)) << error;
        std::vector<WorkspaceDocumentIdentities> added(1);
        ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), added));
        ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&input, 1}, added, output, error)) << error;
        identities.push_back(std::move(added.front()));
    }
    void prepare()
    {
        bytes = source.dump();
        const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, path, bytes};
        PreparedWorkspaceIdentities prepared;
        ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&input, 1}, prepared, error)) << error;
        ASSERT_TRUE(prepared.changes().empty());
        identities.resize(1);
        ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), identities));
        ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&input, 1}, identities, staging, error)) << error;
    }
    WorkspaceObjectOperations operation(std::span<const ObjectHandle> owners)
    {
        WorkspaceObjectOperations result;
        result.profile = *kernel::config().profile();
        result.owners.resize(owners.size());
        EXPECT_TRUE(identify_workspace_objects(kernel::objects(), world, identities, owners, result.owners, error)) << error;
        return result;
    }
    WorkspacePrimitiveDescriptor primitive(std::string_view schema, ObjectType type, std::string_view name, uint32_t extent = 1)
    {
        return {std::string{schema}, type, {std::string{name}, smalls::PropsetPrimitive::integer, extent == 1 ? smalls::PropsetFieldShape::scalar : smalls::PropsetFieldShape::fixed_array, extent, extent, {{PropsetTypeKind::primitive, "int"}}}};
    }
    void prepare_inventory_layouts()
    {
        for (const auto* object : {bag, item}) {
            auto* layout = kernel::objects().components().get_or_create_item_layout(object->handle());
            layout->inventory_width = layout->inventory_height = 1;
        }
        ASSERT_TRUE(creature->inventory().instantiate());
        ASSERT_TRUE(bag->inventory().instantiate());
    }
    WorkspaceObjectOperations placement()
    {
        const std::array owners{bag->handle()};
        auto result = operation(owners);
        const std::array members{item->handle()};
        result.placement_items.resize(1);
        EXPECT_TRUE(identify_workspace_objects(kernel::objects(), world, identities, members, result.placement_items, error)) << error;
        result.placements.push_back({0, 0, {1, 2}, {4, 2}});
        return result;
    }
    WorkspaceObjectOperations charge()
    {
        const std::array owners{item->handle()};
        auto result = operation(owners);
        result.primitive_fields.push_back(primitive(stats, ObjectType::item, "charges"));
        result.primitives.push_back({0, 0, 1});
        result.elements = {0};
        result.before.integers = {3};
        result.after.integers = {9};
        return result;
    }
    bool overlay(const WorkspaceObjectOperations& input)
    {
        return overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, input, staging, error);
    }
    WorkspaceDirtyDocument dirty(uint64_t limit = workspace_document_limit)
    {
        return {std::string{path}, nw::server::detail::workspace_digest(bytes), 1, 1, limit};
    }
    Json encode()
    {
        const auto document = dirty();
        std::vector<WorkspaceChange> changes;
        EXPECT_TRUE(encode_workspace_checkpoint_sources({&document, 1}, staging, changes, error)) << error;
        EXPECT_EQ(changes.size(), 1u);
        return changes.empty() ? Json{} : Json::parse(changes.front().bytes);
    }
};

TEST_F(WorkspaceCheckpoints, BlueprintSourcesCaptureAcceptedOverlaysWithoutPublishingCheckpoint)
{
    Json blueprint;
    ASSERT_TRUE(object_to_component_propset_json(item, blueprint, &kernel::runtime(), SerializationProfile::blueprint));
    blueprint["object"]["future_object"] = {{"keep", 17}};
    const auto original = blueprint.dump();
    const WorkspaceIdentitySource input{{item->handle(), 2, SerializationProfile::blueprint}, "items/item.uti.json", original};
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&input, 1}, prepared, error)) << error;
    identities.resize(1);
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), identities));
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&input, 1}, identities, staging, error)) << error;
    const std::array selected{item->handle()};
    std::vector<WorkspaceBlueprintArchive> captured;
    ASSERT_TRUE(capture_workspace_blueprint_sources(kernel::objects(), world, staging, selected, captured, error)) << error;
    ASSERT_EQ(captured.size(), 1u);
    EXPECT_EQ(Json::parse(captured[0].bytes), blueprint);
    const auto edit = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(edit)) << error;
    ASSERT_TRUE(capture_workspace_blueprint_sources(kernel::objects(), world, staging, selected, captured, error)) << error;
    blueprint[std::string{stats}]["charges"] = 9;
    EXPECT_EQ(Json::parse(captured[0].bytes), blueprint);
    EXPECT_EQ(captured[0].object, item->handle());
    EXPECT_EQ(captured[0].path, input.path);
    const auto saved = captured;
    for (const auto invalid : {area->handle(), bag->handle(), ObjectHandle{}}) {
        const std::array mixed{item->handle(), invalid};
        EXPECT_FALSE(capture_workspace_blueprint_sources(kernel::objects(), world, staging, mixed, captured, error));
        EXPECT_EQ(captured, saved);
    }
    const std::array repeated{item->handle(), item->handle()};
    EXPECT_FALSE(capture_workspace_blueprint_sources(kernel::objects(), world, staging, repeated, captured, error));
    EXPECT_EQ(captured, saved);
    EXPECT_FALSE(capture_workspace_blueprint_sources(kernel::objects(), world + 1, staging, selected, captured, error));
    EXPECT_EQ(captured, saved);
    const std::array<ObjectHandle, 5> oversized{};
    EXPECT_FALSE(capture_workspace_blueprint_sources(kernel::objects(), world, staging, oversized, captured, error));
    EXPECT_EQ(captured, saved);
    // Reading the accepted overlay did not mark it drained or change its baseline.
    const WorkspaceDirtyDocument dirty{"items/item.uti.json", nw::server::detail::workspace_digest(original), 1, 1, workspace_document_limit};
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, staging, changes, error)) << error;
    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(Json::parse(changes[0].bytes), blueprint);
    ASSERT_TRUE(capture_workspace_blueprint_sources(kernel::objects(), world, staging, {}, captured, error)) << error;
    EXPECT_TRUE(captured.empty());
}

TEST_F(WorkspaceCheckpoints, AreaMemberArchivesPreserveAcceptedOverlaysAndUnknownSubtrees)
{
    prepare();
    const auto edit = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(edit)) << error;
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> archived;
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, selected, archived, error)) << error;
    ASSERT_EQ(archived.size(), 1u);
    EXPECT_EQ(archived[0].object, creature->handle());
    EXPECT_EQ(archived[0].target.path, path);
    EXPECT_EQ(archived[0].target.uuid, creature->uuid);
    EXPECT_EQ(archived[0].collection, WorkspaceCollection::creatures);
    EXPECT_EQ(archived[0].index, 0u);
    auto expected = source;
    nested(expected)[std::string{stats}]["charges"] = 9;
    EXPECT_EQ(Json::parse(archived[0].bytes), expected["creatures"][0]);
    const auto saved = archived[0].bytes;
    const std::array duplicates{creature->handle(), creature->handle()};
    EXPECT_FALSE(capture_workspace_area_members(kernel::objects(), world, staging, duplicates, archived, error));
    for (const auto invalid : {area->handle(), bag->handle(), ObjectHandle{}}) {
        const std::array mixed{creature->handle(), invalid};
        EXPECT_FALSE(capture_workspace_area_members(kernel::objects(), world, staging, mixed, archived, error));
        ASSERT_EQ(archived.size(), 1u);
        EXPECT_EQ(archived[0].bytes, saved);
    }
    EXPECT_FALSE(capture_workspace_area_members(kernel::objects(), world + 1, staging, selected, archived, error));
    EXPECT_EQ(archived[0].bytes, saved);
    staging = {};
    EXPECT_EQ(Json::parse(archived[0].bytes), expected["creatures"][0]);
    EXPECT_EQ(area->creatures.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, WholeArrayPatchesGrowShrinkAndEmptyWithoutReplacingSiblingData)
{
    std::vector<int32_t> before{1, 2};
    feats(before);
    source["creatures"][0][std::string{creature_stats}]["feats"] = before;
    prepare();
    auto expected = source;
    const std::array owners{creature->handle()};
    for (const auto count : {300u, 1u, 0u}) {
        auto input = operation(owners);
        input.primitive_fields = {feat_descriptor()};
        input.arrays = {{0, 0, static_cast<uint32_t>(before.size()), count}};
        input.array_before.integers = before;
        for (uint32_t i = 0; i < count; ++i) {
            input.array_after.integers.push_back(static_cast<int32_t>(i + 7));
        }
        PreparedWorkspaceCheckpointUpdates update;
        ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, update, error)) << error;
        std::vector<WorkspaceAreaMemberArchive> archived;
        ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, owners, archived, error)) << error;
        ASSERT_EQ(archived.size(), 1u);
        EXPECT_EQ(Json::parse(archived[0].bytes), expected["creatures"][0]);
        feats(input.array_after.integers);
        ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(update)));
        expected["creatures"][0][std::string{creature_stats}]["feats"] = input.array_after.integers;
        EXPECT_EQ(encode(), expected);
        before = input.array_after.integers;
    }
    auto published = operation(owners);
    published.primitive_fields = {feat_descriptor()};
    published.arrays = {{0, 0, 0, 2}};
    published.array_after.integers = {8, 10};
    feats(published.array_after.integers);
    ASSERT_TRUE(overlay(published)) << error;
    expected["creatures"][0][std::string{creature_stats}]["feats"] = published.array_after.integers;
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, WholeArraySourceMismatchPreservesPreparedScalarPatch)
{
    const std::array native_values{1};
    feats(native_values);
    // Must not truncate an out-of-int32 JSON value to the matching low bits.
    source["creatures"][0][std::string{creature_stats}]["feats"] = Json::array({uint64_t{4294967297}});
    prepare();
    const auto scalar = charge();
    PreparedWorkspaceCheckpointUpdates update;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, scalar, staging, update, error)) << error;
    const std::array owners{item->handle(), creature->handle()};
    auto bad = operation(owners);
    bad.primitive_fields = scalar.primitive_fields;
    bad.primitives = scalar.primitives;
    bad.elements = scalar.elements;
    bad.before = scalar.before;
    bad.after.integers = {10};
    bad.primitive_fields.push_back(feat_descriptor());
    bad.arrays = {{1, 1, 1, 1}};
    bad.array_before.integers = {1};
    bad.array_after.integers = {2};
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, bad, staging, update, error));
    EXPECT_FALSE(error.empty());
    std::vector<WorkspaceChange> unchanged;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({}, staging, unchanged, error)) << error;
    EXPECT_TRUE(unchanged.empty());
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(update)));
    auto expected = source;
    nested(expected)[std::string{stats}]["charges"] = 9;
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, FieldCheckpointRejectsMembershipWithoutIgnoringRemoval)
{
    prepare();
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature, WorkspaceCollection::creatures, 0, true, "{}"}};
    ASSERT_TRUE(validate_workspace_operations({&record, 1}, error)) << error;
    EXPECT_FALSE(overlay(record));
    EXPECT_NE(error.find("lifecycle coordinator"), std::string::npos);
    EXPECT_EQ(area->creatures.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, RemovalAdmissionRequiresGrantAndCurrentAuthoredSubtree)
{
    prepare();
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> captured;
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, selected, captured, error)) << error;
    ASSERT_EQ(captured.size(), 1u);
    EXPECT_EQ(captured[0].area, area->handle());
    const std::array grants{WorkspaceAreaMemberGrant{area->handle(), creature->handle()}};
    PreparedWorkspaceAreaRemovals prepared;
    auto failure = AdmissionFailure::unavailable;
    ASSERT_TRUE(prepare_workspace_area_removals(kernel::objects(), world, staging, grants, captured, prepared, error, &failure)) << error;
    EXPECT_EQ(failure, AdmissionFailure::none);
    ASSERT_EQ(prepared.memberships.size(), 1u);
    EXPECT_TRUE(prepared.memberships[0].ready());
    EXPECT_EQ(prepared.archives, captured);
    EXPECT_EQ(area->creatures.size(), 1u);
    ASSERT_EQ(prepared.retained.size(), 1u);
    EXPECT_EQ(prepared.retained[0].root, creature->handle());
    EXPECT_EQ(prepared.retained[0].objects, 3u); // Creature, bag, nested item.
    EXPECT_FALSE(prepared.retained[0].attached);
    EXPECT_GT(prepared.retained[0].bytes, captured[0].bytes.size());
    const auto retained = prepared.retained;
    const std::array history_refs{WorkspaceSubtreeReference{{1, 1}, creature->handle()}};
    WorkspaceMembershipRetentionPlan retention_plan;
    ASSERT_TRUE(plan_workspace_membership_retention({}, {}, prepared.retained, history_refs, {}, 0, retention_plan, error)) << error;
    EXPECT_EQ(retention_plan.objects, 3u);
    EXPECT_GE(retention_plan.bytes, prepared.retained[0].bytes);
    EXPECT_FALSE(plan_workspace_membership_retention({}, {}, prepared.retained, history_refs, {},
        object_history_bytes_limit, retention_plan, error));
    EXPECT_EQ(retention_plan.roots, retained);
    EXPECT_FALSE(prepare_workspace_area_removals(kernel::objects(), world, staging, {}, captured, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_EQ(prepared.archives, captured);
    EXPECT_EQ(prepared.retained, retained);
    EXPECT_TRUE(prepared.memberships[0].ready());
    auto duplicate = captured;
    duplicate.push_back(captured.front());
    EXPECT_FALSE(prepare_workspace_area_removals(kernel::objects(), world, staging, grants, duplicate, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    prepared = {}; // End the exclusive native borrow before another edit.
    const auto edit = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(edit)) << error;
    EXPECT_FALSE(prepare_workspace_area_removals(kernel::objects(), world, staging, grants, captured, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_TRUE(prepared.memberships.empty());
    EXPECT_EQ(area->creatures.size(), 1u);
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, selected, captured, error)) << error;
    area->creatures.clear(); // Simulate a membership change after capture.
    EXPECT_FALSE(prepare_workspace_area_removals(kernel::objects(), world, staging, grants, captured, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_TRUE(prepared.memberships.empty());
    area->creatures.push_back(creature);
    ASSERT_TRUE(prepare_workspace_area_removals(kernel::objects(), world, staging, grants, captured, prepared, error, &failure)) << error;
    EXPECT_EQ(prepared.archives, captured);
    prepared = {};
    EXPECT_EQ(area->creatures.size(), 1u); // Discard is not removal or destruction.
    EXPECT_TRUE(kernel::objects().valid(creature->handle()));
}

TEST_F(WorkspaceCheckpoints, RemovalCapturesRejectStructuralRoundTripsAndPreserveOtherCollectionGuards)
{
    prepare();
    auto& objects = kernel::objects();
    const std::array selected{creature->handle()};
    const std::array grants{WorkspaceAreaMemberGrant{area->handle(), creature->handle()}};
    std::vector<WorkspaceAreaMemberArchive> captured;
    ASSERT_TRUE(capture_workspace_area_members(objects, world, staging, selected, captured, error)) << error;
    const auto collection = area_membership_index(ObjectType::creature);
    const auto initial = area->membership_revisions;
    EXPECT_EQ(captured[0].membership_revision, initial[collection]);
    const std::array rows{AreaMembershipRow{creature->handle(), 0}};
    PreparedAreaMemberships native;
    ASSERT_TRUE(prepare_area_memberships(objects, *area, rows, false, native, error)) << error;
    EXPECT_EQ(area->membership_revisions, initial); // Preparation/discard is inert.
    native = {};
    ASSERT_TRUE(prepare_area_memberships(objects, *area, rows, false, native, error)) << error;
    publish_area_memberships(std::move(native));
    EXPECT_EQ(area->membership_revisions[collection], initial[collection] + 1);
    ASSERT_TRUE(prepare_area_memberships(objects, *area, rows, true, native, error)) << error;
    publish_area_memberships(std::move(native));
    EXPECT_EQ(area->membership_revisions[collection], initial[collection] + 2);
    for (size_t i = 0; i < initial.size(); ++i) {
        if (i != collection) { EXPECT_EQ(area->membership_revisions[i], initial[i]); }
    }
    EXPECT_EQ(area->creatures[0]->handle(), selected[0]);
    PreparedWorkspaceAreaRemovals removal;
    auto failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare_workspace_area_removals(objects, world, staging, grants, captured, removal, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_TRUE(removal.memberships.empty());
    ASSERT_TRUE(capture_workspace_area_members(objects, world, staging, selected, captured, error)) << error;
    ASSERT_TRUE(prepare_workspace_area_removals(objects, world, staging, grants, captured, removal, error)) << error;
    removal = {};
    const auto revision = area->membership_revisions[collection];
    area->membership_revisions[collection] = UINT64_MAX;
    FieldEditFailure native_failure = FieldEditFailure::none;
    EXPECT_FALSE(prepare_area_memberships(objects, *area, rows, false, native, error, &native_failure));
    EXPECT_EQ(native_failure, FieldEditFailure::capacity);
    EXPECT_EQ(area->creatures.size(), 1u);
    EXPECT_FALSE(native.ready());
    area->membership_revisions[collection] = revision;
}

TEST_F(WorkspaceCheckpoints, RemovalRecordsUseAdmittedArchivesAndKeepTileOwnerIndices)
{
    prepare();
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> captured;
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, selected, captured, error)) << error;
    const std::array grants{WorkspaceAreaMemberGrant{area->handle(), creature->handle()}};
    PreparedWorkspaceAreaRemovals prepared;
    ASSERT_TRUE(prepare_workspace_area_removals(kernel::objects(), world, staging, grants, captured, prepared, error)) << error;
    WorkspaceObjectOperations tiles, record;
    tiles.profile = *kernel::config().profile();
    ASSERT_TRUE(build_workspace_removal_operations(prepared, tiles, record, error)) << error;
    ASSERT_EQ(record.owners.size(), 1u);
    EXPECT_EQ(record.owners[0], (WorkspaceObjectTarget{std::string{path}, {}, ObjectType::area}));
    ASSERT_EQ(record.memberships.size(), 1u);
    EXPECT_EQ(record.memberships[0].uuid, creature->uuid);
    EXPECT_EQ(record.memberships[0].archive, captured[0].bytes);
    EXPECT_TRUE(record.memberships[0].before_attached);
    tiles.owners = {{"shared/areas/other.caf.json", {}, ObjectType::area},
        {std::string{path}, {}, ObjectType::area}};
    tiles.tile_fields = {{{"nwn1.terrain.Tile", "id", {-1, 100}}, AreaTileField::id}};
    tiles.tile_grids = {{0, 1, 1, Resref{"ttr01"}}, {1, 1, 1, Resref{"ttr01"}}};
    tiles.tiles = {{0, 0, 0, 0, -1}, {1, 0, 0, 0, -1}};
    const auto original_tiles = tiles;
    ASSERT_TRUE(build_workspace_removal_operations(prepared, tiles, record, error)) << error;
    EXPECT_EQ(record.owners, original_tiles.owners);
    EXPECT_EQ(record.tile_grids, original_tiles.tile_grids);
    EXPECT_EQ(record.tiles, original_tiles.tiles);
    EXPECT_EQ(record.memberships[0].owner, 1u);
    EXPECT_EQ(tiles, original_tiles);
    std::string encoded;
    ASSERT_TRUE(encode_workspace_operations({&record, 1}, {&encoded, 1}, error)) << error;
    const std::string_view wire = encoded;
    WorkspaceObjectOperations decoded;
    ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, record);
    const auto retained = record;
    auto invalid = tiles;
    invalid.memberships = record.memberships;
    EXPECT_FALSE(build_workspace_removal_operations(prepared, invalid, record, error));
    EXPECT_EQ(record, retained);
    invalid = tiles;
    invalid.profile = "other_profile";
    EXPECT_FALSE(build_workspace_removal_operations(prepared, invalid, record, error));
    EXPECT_EQ(record, retained);
    prepared = {};
    EXPECT_FALSE(build_workspace_removal_operations(prepared, tiles, record, error));
    EXPECT_EQ(record, retained);
    EXPECT_EQ(area->creatures.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, NativeLayoutChargesUseProfileStridesAndRejectInvalidBatches)
{
    const std::array types{ObjectType::creature, ObjectType::item, ObjectType::creature};
    std::array<uint32_t, 3> layout_bytes{};
    ASSERT_TRUE(measure_workspace_object_layouts(kernel::runtime(), types, layout_bytes, error)) << error;
    EXPECT_EQ(layout_bytes[0], layout_bytes[2]);
    EXPECT_GT(layout_bytes[0], sizeof(Creature) + sizeof(ObjectArrayPayload));
    EXPECT_GT(layout_bytes[1], sizeof(Item) + sizeof(ObjectArrayPayload));
    const auto retained = layout_bytes;
    auto invalid = types;
    invalid[1] = ObjectType::area;
    EXPECT_FALSE(measure_workspace_object_layouts(kernel::runtime(), invalid, layout_bytes, error));
    EXPECT_EQ(layout_bytes, retained);
    EXPECT_FALSE(measure_workspace_object_layouts(kernel::runtime(), types, std::span{layout_bytes}.first(1), error));
    EXPECT_EQ(layout_bytes, retained);
}

TEST_F(WorkspaceCheckpoints, NativeStorageMeasuresOwnerCapacityAndRejectsInvalidBatches)
{
    auto& objects = kernel::objects();
    const std::array handles{creature->handle(), item->handle(), creature->handle()};
    std::array<size_t, 3> before{}, after{};
    ASSERT_TRUE(measure_workspace_native_storage(objects, handles, before, error)) << error;
    EXPECT_EQ(before[0], before[2]);
    creature->comment.reserve(8192);
    auto* locals = objects.components().get_or_create_locals(creature->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_string("retained", String(4096, 'v'));
    auto* geometry = objects.components().get_or_create_geometry(creature->handle());
    ASSERT_NE(geometry, nullptr);
    geometry->points.reserve(256);
    const auto count = objects.object_count();
    ASSERT_TRUE(measure_workspace_native_storage(objects, handles, after, error)) << error;
    EXPECT_GT(after[0], before[0]);
    EXPECT_EQ(after[0], after[2]);
    EXPECT_EQ(after[1], before[1]);
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_GE(after[0], creature->comment.capacity() + locals->retained_bytes() + geometry->points.capacity() * sizeof(glm::vec3));
    const auto retained = after;
    ASSERT_TRUE(measure_workspace_native_storage(objects, handles, after, error)) << error;
    EXPECT_EQ(after, retained);
    auto invalid = handles;
    invalid[1] = ObjectHandle{};
    EXPECT_FALSE(measure_workspace_native_storage(objects, invalid, after, error));
    EXPECT_EQ(after, retained);
    invalid[1] = area->handle();
    EXPECT_FALSE(measure_workspace_native_storage(objects, invalid, after, error));
    EXPECT_EQ(after, retained);
    EXPECT_FALSE(measure_workspace_native_storage(objects, handles, std::span{after}.first(1), error));
    EXPECT_EQ(after, retained);

    auto* effect = kernel::effects().create(EffectType::make(1));
    ASSERT_NE(effect, nullptr);
    const auto cleanup = create_scope_exit([&] {
        creature->effects().remove(effect);
        kernel::effects().destroy(effect);
    });
    effect->set_string(0, String(4096, 'e'));
    ASSERT_TRUE(creature->effects().add(effect));
    size_t effect_bytes = Effect::total_size();
    for (size_t i = 0; i < Effect::strings_count; ++i) {
        effect_bytes += effect->strings()[i].capacity() + 1;
    }
    const auto buffer_bytes = creature->effects().capacity() * sizeof(EffectHandle);
    ASSERT_TRUE(measure_workspace_native_storage(objects, handles, after, error)) << error;
    EXPECT_EQ(after[0], retained[0] + buffer_bytes + effect_bytes);
    EXPECT_EQ(after[0], after[2]);
    EXPECT_EQ(after[1], retained[1]);
    const auto with_effect = after;
    const auto effect_handle = creature->effects().begin()->runtime_handle;
    creature->effects().begin()->runtime_handle = {};
    EXPECT_FALSE(measure_workspace_native_storage(objects, handles, after, error));
    EXPECT_EQ(after, with_effect);
    creature->effects().begin()->runtime_handle = effect_handle;
    ASSERT_TRUE(creature->effects().remove(effect));
    ASSERT_TRUE(measure_workspace_native_storage(objects, handles, after, error)) << error;
    EXPECT_EQ(after[0], retained[0] + buffer_bytes);
}

TEST_F(WorkspaceCheckpoints, MembershipRetentionReleasesOnlyLastDetachedDependency)
{
    const auto native_count = kernel::objects().object_count();
    // Synthetic charge exercises accounting; this is not a native size estimate.
    const std::array roots{WorkspaceRetainedSubtree{creature->handle(), 3, 4096, false}};
    const std::array references{WorkspaceSubtreeReference{{1, 1}, creature->handle()},
        WorkspaceSubtreeReference{{2, 1}, creature->handle()}};
    const std::array first{ObjectHistoryReference{1, 1}};
    WorkspaceMembershipRetentionPlan plan;
    ASSERT_TRUE(plan_workspace_membership_retention({}, {}, roots, references, {}, 0, plan, error)) << error;
    ASSERT_EQ(plan.roots.size(), 1u);
    EXPECT_EQ(plan.references.size(), 2u);
    auto attached_update = roots;
    attached_update[0].attached = true;
    ASSERT_TRUE(plan_workspace_membership_retention(plan.roots, plan.references, attached_update, {}, {}, 0, plan, error)) << error;
    EXPECT_TRUE(plan.roots[0].attached);
    EXPECT_TRUE(plan.release.empty());
    ASSERT_TRUE(plan_workspace_membership_retention(roots, references, {}, {}, first, 0, plan, error)) << error;
    EXPECT_EQ(plan.roots.size(), 1u);
    EXPECT_EQ(plan.references.size(), 1u);
    EXPECT_TRUE(plan.release.empty());
    EXPECT_EQ(plan.objects, 3u);
    EXPECT_GE(plan.bytes, 4096u);
    const auto previous_roots = plan.roots;
    const auto previous_references = plan.references;
    EXPECT_FALSE(plan_workspace_membership_retention(roots, references, {}, {}, {}, object_history_bytes_limit, plan, error));
    EXPECT_EQ(plan.roots, previous_roots);
    EXPECT_EQ(plan.references, previous_references);
    EXPECT_FALSE(plan_workspace_membership_retention(roots, references, {}, references, {}, 0, plan, error));
    EXPECT_EQ(plan.references, previous_references);
    const std::array second{ObjectHistoryReference{2, 1}};
    WorkspaceMembershipRetentionPlan released;
    ASSERT_TRUE(plan_workspace_membership_retention(plan.roots, plan.references, {}, {}, second, 0, released, error)) << error;
    EXPECT_TRUE(released.roots.empty());
    EXPECT_TRUE(released.references.empty());
    EXPECT_EQ(released.release, std::vector<ObjectHandle>{creature->handle()});
    auto attached = roots;
    attached[0].attached = true;
    const std::array both{ObjectHistoryReference{1, 1}, ObjectHistoryReference{2, 1}};
    ASSERT_TRUE(plan_workspace_membership_retention(attached, references, {}, {}, both, 0, released, error)) << error;
    EXPECT_TRUE(released.release.empty());
    EXPECT_TRUE(released.roots.empty());
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    EXPECT_EQ(area->creatures[0], creature);
}

TEST_F(WorkspaceCheckpoints, LiveRetentionReleasesDetachedSubtreesAfterLastHistoryReference)
{
    auto& objects = kernel::objects();
    const auto root = creature->handle();
    const auto nested_item = item->handle();
    const auto original_count = objects.object_count();
    const auto cleanup = create_scope_exit([&] {
        if (objects.valid(root) && area->creatures.empty()) { area->creatures.push_back(objects.get<Creature>(root)); }
    });
    WorkspaceMembershipRetention retained, other;
    PreparedWorkspaceMembershipRetention prepared, discarded;
    // Test charges are synthetic; admission measurement is a separate contract.
    const std::array changes{WorkspaceRetainedSubtree{root, 3, 1024, false}};
    const std::array references{WorkspaceSubtreeReference{{1, 1}, root}, WorkspaceSubtreeReference{{2, 1}, root}};
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, changes, references, {}, 0, prepared, error)) << error;
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, changes, references, {}, 0, discarded, error)) << error;
    discarded = {};
    EXPECT_TRUE(objects.valid(root));
    EXPECT_FALSE(publish_workspace_membership_retentions(other, std::move(prepared), error));
    EXPECT_TRUE(prepared.ready());
    area->creatures.clear(); // Represents the preceding prepared native publication.
    ASSERT_TRUE(publish_workspace_membership_retentions(retained, std::move(prepared), error)) << error;
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(objects.valid(root));
    EXPECT_EQ(retained.references().size(), 2u);
    const std::array first{ObjectHistoryReference{1, 1}};
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, {}, {}, first, 0, prepared, error)) << error;
    ASSERT_TRUE(publish_workspace_membership_retentions(retained, std::move(prepared), error)) << error;
    EXPECT_TRUE(objects.valid(nested_item));
    EXPECT_EQ(retained.references().size(), 1u);
    const std::array last{ObjectHistoryReference{2, 1}};
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, {}, {}, last, 0, prepared, error)) << error;
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, {}, {}, last, 0, discarded, error)) << error;
    ASSERT_TRUE(publish_workspace_membership_retentions(retained, std::move(prepared), error)) << error;
    EXPECT_FALSE(objects.valid(root));
    EXPECT_FALSE(objects.valid(nested_item));
    EXPECT_EQ(objects.object_count(), original_count - 3);
    EXPECT_TRUE(retained.roots().empty());
    EXPECT_FALSE(publish_workspace_membership_retentions(retained, std::move(discarded), error));
    EXPECT_EQ(objects.object_count(), original_count - 3);
}

TEST_F(WorkspaceCheckpoints, LiveRetentionLeavesAttachedRootsWithTheirArea)
{
    auto& objects = kernel::objects();
    const auto root = creature->handle();
    WorkspaceMembershipRetention retained;
    PreparedWorkspaceMembershipRetention prepared;
    const std::array changes{WorkspaceRetainedSubtree{root, 3, 1024, true}};
    const std::array references{WorkspaceSubtreeReference{{1, 1}, root}};
    const std::array expired{ObjectHistoryReference{1, 1}};
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, changes, references, {}, 0, prepared, error)) << error;
    ASSERT_TRUE(publish_workspace_membership_retentions(retained, std::move(prepared), error)) << error;
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, {}, {}, expired, 0, prepared, error)) << error;
    ASSERT_TRUE(publish_workspace_membership_retentions(retained, std::move(prepared), error)) << error;
    EXPECT_TRUE(objects.valid(root));
    EXPECT_EQ(area->creatures[0], creature);
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, changes, references, {}, 0, prepared, error)) << error;
    ASSERT_TRUE(publish_workspace_membership_retentions(retained, std::move(prepared), error)) << error;
    ASSERT_TRUE(release_workspace_membership_retentions(objects, retained, error)) << error;
    EXPECT_TRUE(objects.valid(root));
    EXPECT_TRUE(retained.roots().empty());
    EXPECT_EQ(retained.bytes(), 0u);
}

TEST_F(WorkspaceCheckpoints, LiveRetentionCloseReleasesDetachedGraphsAndInvalidatesPreparations)
{
    auto& objects = kernel::objects();
    const auto root = creature->handle();
    const auto nested_item = item->handle();
    const auto cleanup = create_scope_exit([&] {
        if (objects.valid(root) && area->creatures.empty()) { area->creatures.push_back(objects.get<Creature>(root)); }
    });
    WorkspaceMembershipRetention retained;
    PreparedWorkspaceMembershipRetention prepared;
    const std::array changes{WorkspaceRetainedSubtree{root, 3, 1024, false}};
    const std::array references{WorkspaceSubtreeReference{{1, 1}, root}};
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, changes, references, {}, 0, prepared, error)) << error;
    area->creatures.clear();
    ASSERT_TRUE(publish_workspace_membership_retentions(retained, std::move(prepared), error)) << error;
    ASSERT_TRUE(prepare_workspace_membership_retentions(objects, retained, {}, {}, {}, 0, prepared, error)) << error;
    ASSERT_TRUE(release_workspace_membership_retentions(objects, retained, error)) << error;
    EXPECT_FALSE(objects.valid(root));
    EXPECT_FALSE(objects.valid(nested_item));
    EXPECT_FALSE(publish_workspace_membership_retentions(retained, std::move(prepared), error));
    EXPECT_TRUE(retained.roots().empty());
    EXPECT_EQ(retained.bytes(), 0u);
}

TEST_F(WorkspaceCheckpoints, CombinedNativeMembershipsValidateFinalIndicesAndRestoreHandles)
{
    auto& objects = kernel::objects();
    auto* replacement = make<Creature>("replacement", "42345678-1234-4234-8234-123456789abc");
    ASSERT_NE(replacement, nullptr);
    const auto original_handle = creature->handle();
    const auto replacement_handle = replacement->handle();
    const auto cleanup = create_scope_exit([&] {
        for (const auto handle : {original_handle, replacement_handle}) {
            if (objects.valid(handle) && std::ranges::none_of(area->creatures, [&](const auto* member) { return member->handle() == handle; })) {
                objects.destroy(handle);
            }
        }
    });
    const std::array removals{AreaMembershipRow{original_handle, 0}};
    const std::array insertions{AreaMembershipRow{replacement_handle, 0}};
    const auto collection = area_membership_index(ObjectType::creature);
    const auto revision = area->membership_revisions[collection];
    PreparedAreaMemberships prepared;
    FieldEditFailure failure = FieldEditFailure::unavailable;
    ASSERT_TRUE(prepare_area_memberships(objects, *area, removals, insertions, prepared, error, &failure)) << error;
    EXPECT_EQ(failure, FieldEditFailure::none);
    EXPECT_EQ(area->creatures[0], creature);
    auto invalid = insertions;
    invalid[0].index = 1; // Valid against old size, invalid after removing its only member.
    EXPECT_FALSE(prepare_area_memberships(objects, *area, removals, invalid, prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(area->creatures[0], creature);
    EXPECT_FALSE(prepare_area_memberships(objects, *area, removals, removals, prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::target_changed);
    EXPECT_TRUE(prepared.ready());
    publish_area_memberships(std::move(prepared));
    ASSERT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(area->membership_revisions[collection], revision + 1); // One collection, two directions.
    EXPECT_EQ(area->creatures[0], replacement);
    EXPECT_TRUE(objects.valid(original_handle));
    EXPECT_TRUE(objects.valid(item->handle())); // Detachment never destroys descendants.
    ASSERT_TRUE(prepare_area_memberships(objects, *area, insertions, removals, prepared, error, &failure)) << error;
    publish_area_memberships(std::move(prepared));
    ASSERT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(area->creatures[0], creature);
    EXPECT_EQ(creature->handle(), original_handle);
    EXPECT_EQ(area->membership_revisions[collection], revision + 2);
}

TEST_F(WorkspaceCheckpoints, ColdRemovalReplayRetiresNativeSubtreesAndCheckpointIdentities)
{
    prepare();
    const auto creature_handle = creature->handle();
    const auto bag_handle = bag->handle();
    const auto item_handle = item->handle();
    const auto item_uuid = item->uuid;
    const auto count = kernel::objects().object_count();
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, true, source["creatures"][0].dump()}};
    const std::array paths{std::string{path}};
    PropsetBindings propsets;
    TextBindings texts;
    TileBindings tiles;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    auto replay = [&](const WorkspaceObjectOperations& input) {
        return replay_workspace_memberships(world, propsets, texts, tiles, primitive_versions,
            text_versions, identities, input, paths, staging, error);
    };
    auto invalid = record;
    auto changed = source["creatures"][0];
    changed["extra"] = "different archived value";
    invalid.memberships[0].archive = changed.dump();
    EXPECT_FALSE(replay(invalid));
    EXPECT_EQ(area->creatures.size(), 1u);
    std::vector<WorkspaceChange> clean;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({}, staging, clean, error)) << error;
    EXPECT_TRUE(clean.empty());
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> unchanged;
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, selected, unchanged, error)) << error;
    ASSERT_EQ(unchanged.size(), 1u);
    EXPECT_EQ(Json::parse(unchanged[0].bytes), source["creatures"][0]);
    EXPECT_EQ(kernel::objects().object_count(), count);
    invalid = record;
    invalid.memberships[0].before_attached = false;
    EXPECT_FALSE(replay(invalid));
    EXPECT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(replay(record)) << error;
    EXPECT_TRUE(area->creatures.empty());
    EXPECT_TRUE(identities[0].objects().empty());
    EXPECT_FALSE(kernel::objects().valid(creature_handle));
    EXPECT_FALSE(kernel::objects().valid(bag_handle));
    EXPECT_FALSE(kernel::objects().valid(item_handle));
    EXPECT_EQ(kernel::objects().object_count(), count - 3);
    auto expected = source;
    expected["creatures"] = Json::array();
    EXPECT_EQ(encode(), expected);
    EXPECT_FALSE(replay(record));
    EXPECT_EQ(encode(), expected);
    record.memberships[0].before_attached = false;
    ASSERT_TRUE(replay(record)) << error;
    ASSERT_EQ(area->creatures.size(), 1u);
    EXPECT_NE(area->creatures[0]->handle(), creature_handle);
    EXPECT_EQ(area->creatures[0]->uuid, record.memberships[0].uuid);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(encode(), source);
    WorkspaceObjectTarget target{std::string{path}, item_uuid, ObjectType::item};
    ObjectHandle restored;
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, identities, {&target, 1}, {&restored, 1}, error)) << error;
    EXPECT_NE(restored, item_handle);
    EXPECT_TRUE(kernel::objects().valid(restored));
    EXPECT_FALSE(replay(record));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(encode(), source);
}

TEST_F(WorkspaceCheckpoints, ColdRemovalReplayPreparesCoupledTilesBeforeRemovingObjects)
{
    Tileset tileset;
    tileset.tiles.resize(2);
    area->tileset = &tileset;
    const auto release_tileset = create_scope_exit([&] { area->tileset = nullptr; });
    area->width = area->height = 1;
    area->tileset_resref = Resref{"ttr01"};
    area->tiles.resize(1);
    source["width"] = source["height"] = 1;
    source["tileset"] = "ttr01";
    source["tiles"] = Json::array({area->tiles[0].to_json()});
    prepare();
    auto& runtime = kernel::runtime();
    PropsetViewBindings compiled;
    TextBindings texts;
    TileBindings tiles;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    ASSERT_TRUE(declare_propset_views(runtime, world, 1, {}, compiled, error)) << error;
    ASSERT_TRUE(declare_text_assignments(runtime, world, 1, {}, texts, error)) << error;
    const std::array definitions{smalls::TileFieldDefinition{"nwn1.terrain.Tile", "id", AreaTileField::id, smalls::TileIntegerDomain{-1, 100}}};
    ASSERT_TRUE(declare_tile_fields(runtime, world, 1, definitions, tiles, error)) << error;
    ASSERT_TRUE(bind_propset_versions(runtime, compiled.fields(), {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, true, source["creatures"][0].dump()}};
    record.tile_fields = {{{"nwn1.terrain.Tile", "id", {-1, 100}}, AreaTileField::id}};
    record.tile_grids = {{0, 1, 1, Resref{"ttr01"}}};
    record.tiles = {{0, 0, 0, 0, 1}};
    const std::array paths{std::string{path}};
    auto replay = [&](const WorkspaceObjectOperations& input) {
        return replay_workspace_memberships(world, compiled.fields(), texts, tiles, primitive_versions,
            text_versions, identities, input, paths, staging, error);
    };
    auto invalid = record;
    invalid.tiles[0].expected = 9;
    EXPECT_FALSE(replay(invalid));
    EXPECT_EQ(area->tiles[0].id, 0);
    EXPECT_EQ(area->creatures.size(), 1u);
    std::vector<WorkspaceChange> clean;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({}, staging, clean, error)) << error;
    EXPECT_TRUE(clean.empty());
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> unchanged;
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, selected, unchanged, error)) << error;
    ASSERT_EQ(unchanged.size(), 1u);
    EXPECT_EQ(Json::parse(unchanged[0].bytes), source["creatures"][0]);
    ASSERT_TRUE(replay(record)) << error;
    EXPECT_EQ(area->tiles[0].id, 1);
    EXPECT_TRUE(area->creatures.empty());
    auto expected = source;
    expected["tiles"][0]["id"] = 1;
    expected["creatures"] = Json::array();
    EXPECT_EQ(encode(), expected);
    const auto removed_count = kernel::objects().object_count();
    record.memberships[0].before_attached = false;
    record.tiles[0].expected = 1;
    record.tiles[0].desired = 0;
    invalid = record;
    invalid.tiles[0].expected = 9;
    EXPECT_FALSE(replay(invalid));
    EXPECT_EQ(kernel::objects().object_count(), removed_count);
    EXPECT_TRUE(area->creatures.empty());
    EXPECT_EQ(area->tiles[0].id, 1);
    EXPECT_EQ(encode(), expected);
    ASSERT_TRUE(replay(record)) << error;
    EXPECT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(area->tiles[0].id, 0);
    EXPECT_EQ(encode(), source);
}

TEST_F(WorkspaceCheckpoints, ProfileTileRemovalContextExcludesOnlySelectedDoors)
{
    Tileset tileset;
    tileset.tiles.resize(1);
    tileset.tiles[0].door_slots.push_back({.position = {0, 0, 0}, .orientation = 0, .type = 1});
    area->tileset = &tileset;
    const auto cleanup = create_scope_exit([&] { area->tileset = nullptr; });
    area->width = area->height = 1;
    area->tiles.resize(1);
    nwn1::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nwn1::build_area_door_hooks(*area, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 1u);
    auto* door = make<Door>("occupied", "42345678-1234-4234-8234-123456789abc");
    ASSERT_NE(door, nullptr);
    area->doors.push_back(door);
    ASSERT_TRUE(kernel::objects().components().set_position(door->handle(), hooks.hooks[0].position));
    ASSERT_TRUE(kernel::objects().components().set_orientation(door->handle(), hooks.hooks[0].orientation));
    std::array rows{AreaTileFieldRow{area->handle(), 0, area->tiles[0], area->tiles[0]}};
    rows[0].after.height = 1;
    auto& runtime = kernel::runtime();
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error));
    const std::array unrelated{creature->handle()};
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error, nullptr, unrelated));
    const std::array removed{door->handle()};
    ASSERT_TRUE(runtime.profile_validate_tile_rows(rows, error, nullptr, removed)) << error;
    EXPECT_EQ(area->tiles[0].height, 0);
    EXPECT_EQ(area->doors.size(), 1u);

    // Prove forwarding from prepared membership removal, not just the hook API.
    area->tileset_resref = Resref{"ttr01"};
    source["width"] = source["height"] = 1;
    source["tileset"] = "ttr01";
    source["tiles"] = Json::array({area->tiles[0].to_json()});
    Json native_area;
    serialize(area, native_area);
    ASSERT_EQ(native_area["doors"].size(), 1u);
    const auto archived_door = native_area["doors"][0];
    source["doors"] = Json::array({archived_door});
    prepare();
    PropsetViewBindings compiled;
    TextBindings texts;
    TileBindings tiles;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    ASSERT_TRUE(declare_propset_views(runtime, world, 1, {}, compiled, error)) << error;
    ASSERT_TRUE(declare_text_assignments(runtime, world, 1, {}, texts, error)) << error;
    const std::array definitions{smalls::TileFieldDefinition{"nwn1.terrain.Tile", "height", AreaTileField::height, smalls::TileIntegerDomain{0, 5}}};
    ASSERT_TRUE(declare_tile_fields(runtime, world, 1, definitions, tiles, error)) << error;
    ASSERT_TRUE(bind_propset_versions(runtime, compiled.fields(), {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, door->uuid, ObjectType::door,
        WorkspaceCollection::doors, 0, true, archived_door.dump()}};
    record.tile_fields = {{{"nwn1.terrain.Tile", "height", {0, 5}}, AreaTileField::height}};
    record.tile_grids = {{0, 1, 1, Resref{"ttr01"}}};
    record.tiles = {{0, 0, 0, 0, 1}};
    const std::array paths{std::string{path}};
    const auto replay = [&](const WorkspaceObjectOperations& input) {
        return replay_workspace_memberships(world, compiled.fields(), texts, tiles, primitive_versions,
            text_versions, identities, input, paths, staging, error);
    };
    auto unrelated_removal = record;
    unrelated_removal.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, true, source["creatures"][0].dump()}};
    EXPECT_FALSE(replay(unrelated_removal));
    EXPECT_EQ(area->tiles[0].height, 0);
    EXPECT_EQ(area->doors.size(), 1u);
    EXPECT_EQ(area->creatures.size(), 1u);
    ASSERT_TRUE(replay(record)) << error;
    EXPECT_EQ(area->tiles[0].height, 1);
    EXPECT_TRUE(area->doors.empty());
    EXPECT_FALSE(kernel::objects().valid(removed[0]));
    EXPECT_EQ(area->creatures.size(), 1u);
    auto expected = source;
    expected["doors"] = Json::array();
    expected["tiles"][0]["height"] = 1;
    EXPECT_EQ(encode(), expected);
    record.memberships[0].before_attached = false;
    record.tiles[0].expected = 1;
    record.tiles[0].desired = 0;
    auto invalid_restore = record;
    invalid_restore.tiles[0].desired = 2; // Hook would remain at the wrong height.
    const auto count = kernel::objects().object_count();
    EXPECT_FALSE(replay(invalid_restore));
    EXPECT_NE(error.find("does not match"), error.npos);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_TRUE(area->doors.empty());
    EXPECT_EQ(area->tiles[0].height, 1);
    EXPECT_EQ(encode(), expected);
    ASSERT_TRUE(replay(record)) << error;
    EXPECT_EQ(area->tiles[0].height, 0);
    ASSERT_EQ(area->doors.size(), 1u);
    EXPECT_EQ(area->doors[0]->uuid, record.memberships[0].uuid);
    EXPECT_EQ(encode(), source);
}

TEST_F(WorkspaceCheckpoints, MembershipCheckpointTransactionPublishesCollectionsTilesAndIdentityIndexes)
{
    area->width = area->height = 1;
    area->tileset_resref = Resref{"ttr01"};
    area->tiles.resize(1);
    source["width"] = source["height"] = 1;
    source["tileset"] = "ttr01";
    source["tiles"] = Json::array({area->tiles[0].to_json()});
    prepare();
    const auto ensure_owned = create_scope_exit([&] {
        if (area->creatures.empty()) { area->creatures.push_back(creature); }
    });
    auto& runtime = kernel::runtime();
    auto& strings = kernel::strings();
    std::vector<WorkspaceObjectIdentity> retained(identities[0].objects().begin(), identities[0].objects().end());
    const std::array bindings{WorkspaceMembershipCheckpointBindings{retained}};
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, true, source["creatures"][0].dump()}};
    record.tile_fields = {{{"nwn1.terrain.Tile", "id", {-1, 100}}, AreaTileField::id}};
    record.tile_grids = {{0, 1, 1, Resref{"ttr01"}}};
    record.tiles = {{0, 0, 0, 0, 1}};
    PreparedWorkspaceCheckpointUpdates prepared, stale;
    ASSERT_TRUE(prepare_workspace_membership_checkpoints(runtime, strings, identities, record, bindings, staging, prepared, error)) << error;
    ASSERT_TRUE(prepare_workspace_membership_checkpoints(runtime, strings, identities, record, bindings, staging, stale, error)) << error;
    EXPECT_EQ(identities[0].objects().size(), 3u);
    EXPECT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(area->tiles[0].id, 0);
    auto invalid = record;
    invalid.memberships[0].archive = "{}";
    EXPECT_FALSE(prepare_workspace_membership_checkpoints(runtime, strings, identities, invalid, bindings, staging, prepared, error));
    EXPECT_TRUE(prepared.ready());
    // Simulate the matching native stores in the exclusive accepted interval.
    area->creatures.clear();
    area->tiles[0].id = 1;
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(stale)));
    EXPECT_TRUE(identities[0].objects().empty());
    auto removed = encode();
    EXPECT_TRUE(removed["creatures"].empty());
    EXPECT_EQ(removed["tiles"][0]["id"], 1);
    EXPECT_EQ(removed["future_root"], source["future_root"]);

    record.memberships[0].before_attached = false;
    record.tiles[0].expected = 1;
    record.tiles[0].desired = 0;
    ASSERT_TRUE(prepare_workspace_membership_checkpoints(runtime, strings, identities, record, bindings, staging, prepared, error)) << error;
    area->creatures.push_back(creature);
    area->tiles[0].id = 0;
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(identities[0].objects().size(), 3u);
    EXPECT_EQ(encode(), source);
    const auto edit = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(edit)) << error;
    auto after = encode();
    EXPECT_EQ(nested(after)[std::string{stats}]["charges"], 9);
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> archived;
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, staging, selected, archived, error)) << error;
    EXPECT_EQ(Json::parse(archived[0].bytes), after["creatures"][0]);
}

TEST_F(WorkspaceCheckpoints, CandidateIdentityTablesRetireRemovedObjectsAndBindRestoredHandles)
{
    prepare();
    auto& objects = kernel::objects();
    Json replacement = Json::array();
    WorkspaceSnapshotCollection collection{WorkspaceCollection::creatures, &replacement};
    WorkspaceSnapshotGraphSource graph_source{{area->handle(), 1, SerializationProfile::instance},
        &source, {&collection, 1}, identities[0].objects()};
    std::array<WorkspaceSnapshotGraph, 1> candidate;
    ASSERT_TRUE(prepare_workspace_snapshot_graphs(objects, world, {&graph_source, 1}, candidate, error)) << error;
    WorkspaceSnapshotIdentitySource table_source{path, &candidate[0]};
    std::array<WorkspaceDocumentIdentities, 1> tables;
    ASSERT_TRUE(prepare_workspace_snapshot_identities(objects, world, {&table_source, 1}, tables, error)) << error;
    EXPECT_TRUE(tables[0].objects().empty());
    WorkspaceObjectTarget target{std::string{path}, item->uuid, ObjectType::item};
    ObjectHandle resolved = creature->handle();
    EXPECT_FALSE(resolve_workspace_objects(objects, world, tables, {&target, 1}, {&resolved, 1}, error));
    EXPECT_EQ(resolved, creature->handle());

    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, false, source["creatures"][0].dump()}};
    std::array<ObjectHandle, 1> restored;
    ASSERT_TRUE(reconstruct_workspace_memberships(objects, world, record, restored, error)) << error;
    const auto cleanup = create_scope_exit([&] { objects.destroy(restored[0]); });
    const WorkspaceGraphRoot restored_root{restored[0], 1, SerializationProfile::instance};
    std::vector<WorkspaceGraph> restored_graph;
    ASSERT_TRUE(collect_workspace_graphs(objects, world, {&restored_root, 1}, restored_graph, error)) << error;
    std::vector<WorkspaceObjectIdentity> bindings;
    for (const auto& node : restored_graph[0].nodes) {
        bindings.push_back({objects.get_object_base(node.object)->uuid, node.object});
    }
    std::sort(bindings.begin(), bindings.end(), [](const auto& a, const auto& b) { return a.uuid < b.uuid; });
    graph_source.identities = bindings;
    replacement = source["creatures"];
    ASSERT_TRUE(prepare_workspace_snapshot_graphs(objects, world, {&graph_source, 1}, candidate, error)) << error;
    ASSERT_TRUE(prepare_workspace_snapshot_identities(objects, world, {&table_source, 1}, tables, error)) << error;
    ASSERT_TRUE(resolve_workspace_objects(objects, world, tables, {&target, 1}, {&resolved, 1}, error)) << error;
    EXPECT_NE(resolved, item->handle());
    EXPECT_EQ(objects.get_object_base(resolved)->uuid, item->uuid);
    WorkspaceObjectTarget identified;
    ASSERT_TRUE(identify_workspace_objects(objects, world, tables, {&resolved, 1}, {&identified, 1}, error)) << error;
    EXPECT_EQ(identified, target);
    table_source.path = "../escape.caf.json";
    EXPECT_FALSE(prepare_workspace_snapshot_identities(objects, world, {&table_source, 1}, tables, error));
    ObjectHandle retained;
    ASSERT_TRUE(resolve_workspace_objects(objects, world, tables, {&target, 1}, {&retained, 1}, error)) << error;
    EXPECT_EQ(retained, resolved);
    EXPECT_EQ(area->creatures[0], creature);
}

TEST_F(WorkspaceCheckpoints, CandidateMembershipGraphsUseStagedCollectionsWithoutNativeMutation)
{
    prepare();
    Json replacement = Json::array();
    WorkspaceSnapshotCollection collection{WorkspaceCollection::creatures, &replacement};
    WorkspaceSnapshotGraphSource input{{area->handle(), 1, SerializationProfile::instance},
        &source, {&collection, 1}, identities[0].objects()};
    std::array<WorkspaceSnapshotGraph, 1> candidate;
    ASSERT_TRUE(prepare_workspace_snapshot_graphs(kernel::objects(), world, {&input, 1}, candidate, error)) << error;
    EXPECT_EQ(candidate[0].graph.nodes.size(), 1u);
    EXPECT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(source["creatures"].size(), 1u);
    replacement = source["creatures"];
    ASSERT_TRUE(prepare_workspace_snapshot_graphs(kernel::objects(), world, {&input, 1}, candidate, error)) << error;
    ASSERT_EQ(candidate[0].graph.nodes.size(), 4u);
    EXPECT_EQ(candidate[0].graph.nodes[1].object, creature->handle());
    EXPECT_EQ(candidate[0].graph.nodes[2].object, bag->handle());
    EXPECT_EQ(candidate[0].graph.nodes[3].object, item->handle());
    EXPECT_EQ(candidate[0].nodes[1], &replacement[0]);
    const auto saved_graph = candidate[0].graph.nodes;
    const auto saved_pointers = candidate[0].nodes;
    const auto bindings = input.identities;
    input.identities = {};
    EXPECT_FALSE(prepare_workspace_snapshot_graphs(kernel::objects(), world, {&input, 1}, candidate, error));
    EXPECT_EQ(candidate[0].graph.nodes, saved_graph);
    EXPECT_EQ(candidate[0].nodes, saved_pointers);
    input.identities = bindings;
    replacement.push_back(replacement[0]);
    EXPECT_FALSE(prepare_workspace_snapshot_graphs(kernel::objects(), world, {&input, 1}, candidate, error));
    EXPECT_EQ(candidate[0].graph.nodes, saved_graph);
    replacement.erase(replacement.begin() + 1);
    ASSERT_TRUE(prepare_workspace_snapshot_graphs(kernel::objects(), world, {&input, 1}, candidate, error)) << error;
    auto* child = candidate[0].nodes[1];
    source["creatures"].swap(replacement);
    EXPECT_EQ(child, &source["creatures"][0]);
    EXPECT_EQ(candidate[0].nodes[3], &nested(source));
    EXPECT_EQ(area->creatures[0], creature);
}

TEST_F(WorkspaceCheckpoints, MembershipCollectionUpdatesPreserveOrderMetadataAndPriorOutput)
{
    const auto original = source["creatures"][0];
    auto middle = original;
    middle["object"]["uuid"] = "42345678-1234-4234-8234-123456789abc";
    middle["components"]["inventory"] = Json::array();
    middle["future_marker"] = "untouched";
    auto last = middle;
    last["object"]["uuid"] = "52345678-1234-4234-8234-123456789abc";
    Json collection = Json::array({original, middle, last});
    const auto saved = collection;
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature,
                              WorkspaceCollection::creatures, 0, true, original.dump()},
        {0, *uuids::uuid::from_string("52345678-1234-4234-8234-123456789abc"), ObjectType::creature,
            WorkspaceCollection::creatures, 2, true, last.dump()}};
    WorkspaceMembershipCollectionSource selected{0, WorkspaceCollection::creatures, &collection};
    std::vector<WorkspaceMembershipCollectionUpdate> updates;
    ASSERT_TRUE(prepare_workspace_membership_collections(record, {&selected, 1}, updates, error)) << error;
    ASSERT_EQ(updates.size(), 1u);
    EXPECT_EQ(updates[0].values, Json::array({middle}));
    EXPECT_LT(updates[0].after.bytes, updates[0].before.bytes);
    EXPECT_EQ(collection, saved);
    const auto retained = updates[0].values;
    collection[0]["future_changed"] = true;
    EXPECT_FALSE(prepare_workspace_membership_collections(record, {&selected, 1}, updates, error));
    EXPECT_EQ(updates[0].values, retained);
    collection = retained;
    for (auto& row : record.memberships) {
        row.before_attached = false;
    }
    ASSERT_TRUE(prepare_workspace_membership_collections(record, {&selected, 1}, updates, error)) << error;
    EXPECT_EQ(updates[0].values, saved);
    EXPECT_EQ(collection, retained);
    record.memberships[1].index = 9;
    EXPECT_FALSE(prepare_workspace_membership_collections(record, {&selected, 1}, updates, error));
    EXPECT_EQ(updates[0].values, saved);
    EXPECT_FALSE(prepare_workspace_membership_collections(record, {}, updates, error));
    EXPECT_EQ(updates[0].values, saved);
}

TEST_F(WorkspaceCheckpoints, RestorationPreparationRejectsLiveCollisionsAndPublishesOnlyWhenConsumed)
{
    prepare();
    auto& objects = kernel::objects();
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, false, source["creatures"][0].dump()}};
    std::array<ObjectHandle, 1> restored;
    ASSERT_TRUE(reconstruct_workspace_memberships(objects, world, record, restored, error)) << error;
    const auto cleanup = create_scope_exit([&] {
        area->creatures.clear();
        objects.destroy(restored[0]);
        area->creatures.push_back(creature);
    });
    std::vector<PreparedAreaMemberships> prepared;
    EXPECT_FALSE(prepare_workspace_area_restorations(objects, world, identities, record, restored, prepared, error));
    EXPECT_TRUE(prepared.empty());
    ASSERT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(area->creatures[0], creature);
    auto distinct_root = record;
    const auto changed_uuid = *uuids::uuid::from_string("42345678-1234-4234-8234-123456789abc");
    distinct_root.memberships[0].uuid = changed_uuid;
    auto distinct_archive = source["creatures"][0];
    distinct_archive["object"]["uuid"] = uuids::to_string(changed_uuid);
    distinct_root.memberships[0].archive = distinct_archive.dump();
    auto* restored_creature = objects.get<Creature>(restored[0]);
    ASSERT_NE(restored_creature, nullptr);
    restored_creature->uuid = changed_uuid;
    // Root identity is free, but the nested bag/item still collide.
    EXPECT_FALSE(prepare_workspace_area_restorations(objects, world, identities, distinct_root, restored, prepared, error));
    EXPECT_TRUE(prepared.empty());
    restored_creature->uuid = creature->uuid;
    area->creatures.clear();
    ASSERT_TRUE(prepare_workspace_area_restorations(objects, world, identities, record, restored, prepared, error)) << error;
    ASSERT_EQ(prepared.size(), 1u);
    EXPECT_TRUE(prepared[0].ready());
    EXPECT_TRUE(area->creatures.empty());
    auto invalid = record;
    invalid.memberships[0].index = 9;
    EXPECT_FALSE(prepare_workspace_area_restorations(objects, world, identities, invalid, restored, prepared, error));
    EXPECT_TRUE(prepared[0].ready());
    EXPECT_TRUE(area->creatures.empty());
    publish_area_memberships(std::move(prepared[0]));
    ASSERT_EQ(area->creatures.size(), 1u);
    EXPECT_EQ(area->creatures[0]->handle(), restored[0]);
    EXPECT_FALSE(prepare_workspace_area_restorations(objects, world, identities, record, restored, prepared, error));
}

TEST_F(WorkspaceCheckpoints, MembershipReconstructionIsDetachedAndRollsBackFailedBatch)
{
    auto& objects = kernel::objects();
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    record.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, false, source["creatures"][0].dump()}};
    const auto count = objects.object_count();
    const auto tags = objects.tag_count();
    std::array<ObjectHandle, 1> restored;
    ASSERT_TRUE(reconstruct_workspace_memberships(objects, world, record, restored, error)) << error;
    EXPECT_NE(restored[0], creature->handle());
    EXPECT_EQ(objects.object_count(), count + 3);
    EXPECT_EQ(area->creatures.size(), 1u);
    auto* root = objects.get<Creature>(restored[0]);
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->uuid, creature->uuid);
    const auto restored_bag = root->inventory().items[0].item.as<ObjectHandle>();
    const auto* bag_object = objects.get<Item>(restored_bag);
    ASSERT_NE(bag_object, nullptr);
    EXPECT_EQ(bag_object->uuid, bag->uuid);
    const auto* nested_item = objects.get<Item>(bag_object->inventory().items[0].item.as<ObjectHandle>());
    ASSERT_NE(nested_item, nullptr);
    EXPECT_EQ(nested_item->uuid, item->uuid);
    objects.destroy(restored[0]);
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(objects.tag_count(), tags);

    // The first row materializes before the second row fails native field load.
    record.owners.push_back({"shared/areas/other.caf.json", {}, ObjectType::area});
    auto invalid = record.memberships[0];
    invalid.owner = 1;
    auto archive = source["creatures"][0];
    archive["object"]["tag"] = Json::array({1, 2});
    invalid.archive = archive.dump();
    record.memberships.push_back(invalid);
    const std::array expected{creature->handle(), item->handle()};
    auto output = expected;
    EXPECT_FALSE(reconstruct_workspace_memberships(objects, world, record, output, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output, expected);
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(objects.tag_count(), tags);
    EXPECT_EQ(area->creatures.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, MembershipArchiveDecodingPreservesSubtreesAndRejectsInvalidIdentities)
{
    WorkspaceObjectOperations record;
    record.profile = *kernel::config().profile();
    record.owners = {{std::string{path}, {}, ObjectType::area}};
    const auto original = source["creatures"][0];
    record.memberships = {{0, creature->uuid, ObjectType::creature,
        WorkspaceCollection::creatures, 0, true, original.dump()}};
    std::vector<Json> decoded;
    ASSERT_TRUE(decode_workspace_membership_archives(record, decoded, error)) << error;
    ASSERT_EQ(decoded.size(), 1u);
    EXPECT_EQ(decoded[0], original);
    const auto retained = decoded;
    const auto reject = [&](const Json& archive) {
        record.memberships[0].archive = archive.dump();
        EXPECT_FALSE(decode_workspace_membership_archives(record, decoded, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(decoded, retained);
    };
    auto invalid = original;
    invalid["object"]["uuid"] = uuids::to_string(bag->uuid);
    reject(invalid);
    invalid = original;
    invalid["components"]["inventory"][0]["item"]["object"].erase("uuid");
    reject(invalid);
    invalid = original;
    invalid["components"]["inventory"][0]["item"]["object"]["uuid"] = uuids::to_string(creature->uuid);
    reject(invalid);
    invalid = original;
    invalid["components"]["inventory"][0]["item"] = "blueprint";
    reject(invalid);
    invalid = original;
    invalid["$type"] = "UTC";
    reject(invalid);
    record.memberships[0].archive = "{";
    EXPECT_FALSE(decode_workspace_membership_archives(record, decoded, error));
    EXPECT_EQ(decoded, retained);

    record.memberships[0].archive = original.dump();
    auto second = record.memberships[0];
    second.index = 1;
    second.uuid = *uuids::uuid::from_string("42345678-1234-4234-8234-123456789abc");
    auto second_archive = original;
    second_archive["object"]["uuid"] = uuids::to_string(second.uuid);
    second.archive = second_archive.dump();
    record.memberships.push_back(second);
    // Different roots still cannot share a descendant inside one document.
    EXPECT_FALSE(decode_workspace_membership_archives(record, decoded, error));
    EXPECT_EQ(decoded, retained);
    record.owners.push_back({"shared/areas/other.caf.json", {}, ObjectType::area});
    record.memberships[1].owner = 1;
    ASSERT_TRUE(decode_workspace_membership_archives(record, decoded, error)) << error;
    EXPECT_EQ(decoded.size(), 2u);
    EXPECT_EQ(area->creatures.size(), 1u);
    EXPECT_TRUE(kernel::objects().valid(item->handle()));
}

TEST_F(WorkspaceCheckpoints, AreaMemberArchivesRejectOversizedSubtreesBeforePublication)
{
    source["creatures"][0]["future_payload"] = std::string(workspace_operation_limit, 'x');
    prepare();
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> archived(1);
    archived[0].bytes = "previous";
    EXPECT_FALSE(capture_workspace_area_members(kernel::objects(), world, staging, selected, archived, error));
    ASSERT_EQ(archived.size(), 1u);
    EXPECT_EQ(archived[0].bytes, "previous");
    EXPECT_EQ(area->creatures.size(), 1u);
}

TEST(WorkspaceModuleCheckpoints, TextEditsPreserveNativeIfoReferencesAndMetadata)
{
    auto& objects = kernel::objects();
    auto* module = objects.make<Module>();
    ASSERT_NE(module, nullptr);
    const auto release = create_scope_exit([&] { objects.destroy(module->handle()); });
    module->areas = Vector<Resref>{Resref{"start"}};
    module->name.add(LanguageID::english, "Before");
    module->name.add(LanguageID::french, "Preserved");
    module->description.add(LanguageID::english, "Description");
    module->locals.set_float("light", 1.25f);
    Json source;
    ASSERT_TRUE(Module::serialize(module, source));
    source["future_metadata"] = {{"keep", true}};
    source["name"]["strings"][0]["note"] = "keep";
    const auto bytes = source.dump();
    const WorkspaceIdentitySource input{{module->handle(), 1, SerializationProfile::instance}, "shared/module.ifo.json", bytes};
    std::string error;
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare_workspace_identities(objects, world, {&input, 1}, prepared, error)) << error;
    std::vector<WorkspaceDocumentIdentities> identities(1);
    ASSERT_TRUE(publish_workspace_identities(objects, world, std::move(prepared), identities));
    WorkspaceCheckpointSources staging;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(objects, world, {&input, 1}, identities, staging, error)) << error;

    WorkspaceObjectOperations edit;
    edit.profile = *kernel::config().profile();
    edit.owners = {{std::string{input.path}, {}, ObjectType::module}};
    edit.text_fields = {{{"module_name", ObjectTextStorage::module_name}, ObjectType::module},
        {{"module_description", ObjectTextStorage::module_description}, ObjectType::module}};
    edit.localized = {{0, 0, 0, true, true, "Before", "After"},
        {0, 1, 0, true, true, "Description", "Updated description"}};
    edit.strrefs = {{0, 1, UINT32_MAX, 42}};
    edit.variables = {{0, {{"light", ScalarVariableType::floating, 0, 1.25f}, {"light", ScalarVariableType::floating, 0, 2.5f}, true, true}}};
    std::string encoded;
    ASSERT_TRUE(encode_workspace_operations({&edit, 1}, {&encoded, 1}, error)) << error;
    const std::string_view wire = encoded;
    WorkspaceObjectOperations decoded;
    ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.owners, edit.owners);
    auto invalid = edit;
    invalid.owners[0].uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
    EXPECT_FALSE(validate_workspace_operations({&invalid, 1}, error));
    module->name.add(LanguageID::english, "After");
    module->description.add(LanguageID::english, "Updated description");
    module->description.set_strref(42);
    module->locals.set_float("light", 2.5f);
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, decoded, staging, error)) << error;
    const WorkspaceDirtyDocument dirty{std::string{input.path}, nw::server::detail::workspace_digest(bytes), 1, 1, workspace_document_limit};
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, staging, changes, error)) << error;
    ASSERT_EQ(changes.size(), 1u);
    auto expected = source;
    expected["name"]["strings"][0]["string"] = "After";
    expected["description"]["strings"][0]["string"] = "Updated description";
    expected["description"]["strref"] = 42;
    expected["locals"]["light"]["float"] = 2.5f;
    EXPECT_EQ(Json::parse(changes[0].bytes), expected);
    EXPECT_EQ(changes[0].path, input.path);
    EXPECT_TRUE(module->uuid.is_nil());
}

TEST_F(WorkspaceCheckpoints, VariablePatchesPreserveSiblingTypesReferencesAndUnknownMetadata)
{
    auto* locals = kernel::objects().components().get_or_create_locals(item->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_int("shared", 7);
    locals->set_string("shared", "keep");
    locals->set_object("shared", static_cast<ObjectID>(42));
    locals->set_location("shared", {});
    locals->set_int("remove", 1);
    nested(source)["components"]["locals"] = locals->to_json(SerializationProfile::instance);
    nested(source)["components"]["locals"]["shared"]["future_note"] = "keep metadata";
    prepare();
    const std::array owners{item->handle(), area->handle()};
    auto input = operation(owners);
    input.variables = {
        {0, {{"shared", ScalarVariableType::integer, 7}, {"shared", ScalarVariableType::integer, 23}, true, true}},
        {0, {{"remove", ScalarVariableType::integer, 1}, {"remove", ScalarVariableType::integer}, true, false}},
        {1, {{"added", ScalarVariableType::string}, {"added", ScalarVariableType::string, 0, 0, "new"}, false, true}}};
    PreparedWorkspaceCheckpointUpdates update;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, update, error)) << error;
    auto invalid = input;
    invalid.variables.back().values.expected_present = true;
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, invalid, staging, update, error));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(update)));
    auto expected = source;
    nested(expected)["components"]["locals"]["shared"]["integer"] = 23;
    nested(expected)["components"]["locals"].erase("remove");
    expected["components"]["locals"]["added"] = {{"string", "new"}};
    EXPECT_EQ(encode(), expected);
    EXPECT_EQ(locals->get_int("shared"), 7); // Checkpoint preparation never mutates native fields.
}

TEST_F(WorkspaceCheckpoints, PreservesUnknownSubtreesNestedOwnershipAndUnselectedNativeChanges)
{
    prepare();
    auto input = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    // This deliberately unselected change must never leak into the checkpoint.
    field(item->handle(), stats, "cost", smalls::Value::make_int(888));
    ASSERT_TRUE(overlay(input)) << error;
    auto expected = source;
    nested(expected)[std::string{stats}]["charges"] = 9;
    const auto encoded = encode();
    EXPECT_EQ(encoded, expected);
    Json native;
    serialize(area, native);
    EXPECT_FALSE(native["creatures"][0][std::string{levels}].contains("levelup_classes"));
    EXPECT_NE(encoded, native);
    auto* reloaded = make<Area>("reload");
    ASSERT_NE(reloaded, nullptr);
    EXPECT_TRUE(deserialize(reloaded, encoded));
    kernel::objects().destroy(reloaded->handle());
}

TEST_F(WorkspaceCheckpoints, SparseArraysPreserveExistingGapsAndMaterializeMissingNativeDefaults)
{
    source["creatures"][0][std::string{levels}]["classes"] = Json::array({5});
    prepare();
    const std::array owners{creature->handle()};
    auto input = operation(owners);
    input.primitive_fields.push_back(primitive(levels, ObjectType::creature, "classes", 8));
    input.primitives.push_back({0, 0, 2});
    input.elements = {2, 6};
    input.before.integers = {0, 0};
    input.after.integers = {7, 11};
    cell(2, 7);
    cell(6, 11);
    ASSERT_TRUE(overlay(input)) << error;
    auto expected = source;
    expected["creatures"][0][std::string{levels}]["classes"] = Json::array({5, 0, 7, 0, 0, 0, 11});
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, MissingAndNullSelectedFieldsMaterializeWithoutReplacingSiblings)
{
    nested(source)[std::string{stats}].erase("charges");
    field(item->handle(), stats, "charges", smalls::Value::make_int(0));
    source["creatures"][0][std::string{levels}]["classes"] = nullptr;
    cell(0, 0);
    prepare();
    auto input = charge();
    input.before.integers = {0};
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(input)) << error;
    const std::array owners{creature->handle()};
    auto array = operation(owners);
    array.primitive_fields.push_back(primitive(levels, ObjectType::creature, "classes", 8));
    array.primitives.push_back({0, 0, 1});
    array.elements = {3};
    array.before.integers = {0};
    array.after.integers = {12};
    cell(3, 12);
    ASSERT_TRUE(overlay(array)) << error;
    auto expected = source;
    nested(expected)[std::string{stats}]["charges"] = 9;
    expected["creatures"][0][std::string{levels}]["classes"] = Json::array({0, 0, 0, 12});
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, TextSlotsPreserveTranslationsAndExtensionMetadata)
{
    prepare();
    const std::array owners{item->handle(), area->handle()};
    auto input = operation(owners);
    input.text_fields = {{{"description", ObjectTextStorage::propset_text_ref, std::string{description}, "description"}, ObjectType::item},
        {{"item_name", ObjectTextStorage::object_name}, ObjectType::invalid},
        {{"area_name", ObjectTextStorage::area_name}, ObjectType::area}};
    input.localized = {{0, 0, 0, true, true, "Old", "Écriture 日本語"},
        {0, 1, 0, true, true, "Item title", "Item renamed"}, {1, 2, 0, true, true, "Area title", "Area renamed"}};
    input.strrefs = {{0, 0, 1000, 99}};
    LocString text{99};
    text.add(LanguageID::english, "Écriture 日本語");
    text.add(LanguageID::french, "Preserved");
    field(item->handle(), description, "description", smalls::detail::make_value(&kernel::runtime(), kernel::strings().make_text_ref(text)));
    item->name.add(LanguageID::english, "Item renamed");
    area->name.add(LanguageID::english, "Area renamed");
    ASSERT_TRUE(overlay(input)) << error;
    auto expected = source;
    auto& destination = nested(expected)[std::string{description}]["description"];
    destination["strings"][0]["string"] = "Écriture 日本語";
    destination["strref"] = 99;
    nested(expected)["object"]["name"]["strings"][0]["string"] = "Item renamed";
    expected["name"]["strings"][0]["string"] = "Area renamed";
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, AbsentVersusEmptyTranslationsAndTextShorthand)
{
    nested(source)[std::string{description}]["description"] = "Old";
    LocString original;
    original.add(LanguageID::english, "Old");
    field(item->handle(), description, "description", smalls::detail::make_value(&kernel::runtime(), kernel::strings().make_text_ref(original)));
    prepare();
    const std::array owners{item->handle()};
    auto input = operation(owners);
    input.text_fields = {{{"description", ObjectTextStorage::propset_text_ref, std::string{description}, "description"}, ObjectType::item}};
    input.localized = {{0, 0, 0, true, false, "Old", ""},
        {0, 0, Language::to_runtime_id(LanguageID::french, true), false, true, "", ""}};
    LocString text;
    text.add(LanguageID::french, "", true);
    field(item->handle(), description, "description", smalls::detail::make_value(&kernel::runtime(), kernel::strings().make_text_ref(text)));
    ASSERT_TRUE(overlay(input)) << error;
    auto expected = source;
    nested(expected)[std::string{description}]["description"] = text;
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, RejectsWrongCutAndInvalidatesStaging)
{
    prepare();
    const auto input = charge();
    EXPECT_FALSE(overlay(input));
    EXPECT_FALSE(staging.ready());
    const auto document = dirty();
    std::vector<WorkspaceChange> output{{"sentinel", "digest", "bytes"}};
    EXPECT_FALSE(encode_workspace_checkpoint_sources({&document, 1}, staging, output, error));
    EXPECT_EQ(output.front().bytes, "bytes");
}

TEST_F(WorkspaceCheckpoints, RejectsUUIDMismatchAndPreservesPriorPreparedSources)
{
    prepare();
    auto bad = source;
    nested(bad)["object"]["uuid"] = "42345678-1234-4234-8234-123456789abc";
    const auto encoded = bad.dump();
    const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, path, encoded};
    EXPECT_FALSE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&input, 1}, identities, staging, error));
    EXPECT_TRUE(staging.ready());
    EXPECT_EQ(staging.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, RejectsDuplicateSelectedTranslations)
{
    auto& translations = nested(source)[std::string{description}]["description"]["strings"];
    translations.push_back(translations.front());
    prepare();
    const std::array owners{item->handle()};
    auto input = operation(owners);
    input.text_fields = {{{"description", ObjectTextStorage::propset_text_ref, std::string{description}, "description"}, ObjectType::item}};
    input.localized = {{0, 0, 0, true, true, "Old", "New"}};
    LocString text{1000};
    text.add(LanguageID::english, "New");
    field(item->handle(), description, "description", smalls::detail::make_value(&kernel::runtime(), kernel::strings().make_text_ref(text)));
    EXPECT_FALSE(overlay(input));
    EXPECT_FALSE(staging.ready());
}

TEST_F(WorkspaceCheckpoints, EncodingReservationAndDirtyMembershipFailuresPreserveOutput)
{
    prepare();
    auto input = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(input)) << error;
    std::vector<WorkspaceChange> output{{"sentinel", "digest", "bytes"}};
    auto document = dirty(1);
    EXPECT_FALSE(encode_workspace_checkpoint_sources({&document, 1}, staging, output, error));
    EXPECT_EQ(output.front().bytes, "bytes");
    document = dirty();
    document.base_digest = "wrong";
    EXPECT_FALSE(encode_workspace_checkpoint_sources({&document, 1}, staging, output, error));
    EXPECT_EQ(output.front().path, "sentinel");
    document = dirty();
    document.path = "shared/areas/other.caf.json";
    EXPECT_FALSE(encode_workspace_checkpoint_sources({&document, 1}, staging, output, error));
    EXPECT_EQ(output.front().bytes, "bytes");
}

TEST_F(WorkspaceCheckpoints, AdoptsCleanSourcesAndEncodesOnlyTouchedDocuments)
{
    prepare();
    auto input = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(input)) << error;
    WorkspaceCheckpointSources added;
    prepare_additional("shared/areas/second.caf.json", added);
    ASSERT_TRUE(adopt_workspace_checkpoint_sources(staging, std::move(added), error)) << error;
    EXPECT_FALSE(added.ready());
    EXPECT_EQ(added.size(), 0u);
    EXPECT_EQ(staging.size(), 2u);
    auto expected = source;
    nested(expected)[std::string{stats}]["charges"] = 9;
    EXPECT_EQ(encode(), expected);
    const std::array<std::string_view, 1> clean{"shared/areas/second.caf.json"};
    ASSERT_TRUE(discard_workspace_checkpoint_sources(staging, clean, error)) << error;
    EXPECT_EQ(staging.size(), 1u);
    EXPECT_EQ(encode(), expected);
    const std::array<std::string_view, 1> dirty_path{path};
    EXPECT_FALSE(discard_workspace_checkpoint_sources(staging, dirty_path, error));
    EXPECT_EQ(staging.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, AdoptionAndDiscardRejectEntireInvalidBatch)
{
    prepare();
    WorkspaceCheckpointSources duplicate;
    prepare_additional(path, duplicate);
    EXPECT_FALSE(adopt_workspace_checkpoint_sources(staging, std::move(duplicate), error));
    EXPECT_TRUE(duplicate.ready());
    EXPECT_EQ(staging.size(), 1u);
    EXPECT_EQ(duplicate.size(), 1u);
    const std::array<std::string_view, 2> missing{path, "shared/areas/missing.caf.json"};
    EXPECT_FALSE(discard_workspace_checkpoint_sources(staging, missing, error));
    const std::array<std::string_view, 2> repeated{path, path};
    EXPECT_FALSE(discard_workspace_checkpoint_sources(staging, repeated, error));
    EXPECT_EQ(staging.size(), 1u);
    WorkspaceCheckpointSources first;
    ASSERT_TRUE(adopt_workspace_checkpoint_sources(first, std::move(duplicate), error)) << error;
    EXPECT_TRUE(first.ready());
    EXPECT_FALSE(duplicate.ready());
}

TEST_F(WorkspaceCheckpoints, AdoptionInvalidatesPreparedUpdatesWithoutChangingSources)
{
    prepare();
    auto input = charge();
    PreparedWorkspaceCheckpointUpdates updates;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, updates, error)) << error;
    WorkspaceCheckpointSources added;
    prepare_additional("shared/areas/second.caf.json", added);
    ASSERT_TRUE(adopt_workspace_checkpoint_sources(staging, std::move(added), error)) << error;
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(updates)));
    std::vector<WorkspaceChange> empty{{"sentinel", {}, {}}};
    EXPECT_TRUE(encode_workspace_checkpoint_sources({}, staging, empty, error)) << error;
    EXPECT_TRUE(empty.empty());
}

TEST_F(WorkspaceCheckpoints, AdoptionRejectsSharedGraphsAndDirtySources)
{
    prepare();
    constexpr std::string_view other_path = "shared/areas/alias.caf.json";
    const WorkspaceIdentitySource input{{area->handle(), 2, SerializationProfile::instance}, other_path, bytes};
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&input, 1}, prepared, error)) << error;
    std::vector<WorkspaceDocumentIdentities> aliases(1);
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), aliases));
    WorkspaceCheckpointSources alias;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&input, 1}, aliases, alias, error)) << error;
    EXPECT_FALSE(adopt_workspace_checkpoint_sources(staging, std::move(alias), error));
    EXPECT_TRUE(alias.ready());
    EXPECT_EQ(staging.size(), 1u);
    const auto edit = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(edit)) << error;
    WorkspaceCheckpointSources empty;
    EXPECT_FALSE(adopt_workspace_checkpoint_sources(empty, std::move(staging), error));
    EXPECT_TRUE(staging.ready());
    EXPECT_FALSE(empty.ready());
    EXPECT_EQ(staging.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, AdoptionEnforcesCombinedDocumentLimit)
{
    prepare();
    for (size_t i = 1; i < workspace_file_limit; ++i) {
        WorkspaceCheckpointSources added;
        prepare_additional("shared/areas/extra" + std::to_string(i) + ".caf.json", added);
        ASSERT_TRUE(adopt_workspace_checkpoint_sources(staging, std::move(added), error)) << error;
    }
    ASSERT_EQ(staging.size(), workspace_file_limit);
    WorkspaceCheckpointSources excess;
    prepare_additional("shared/areas/excess.caf.json", excess);
    EXPECT_FALSE(adopt_workspace_checkpoint_sources(staging, std::move(excess), error));
    EXPECT_TRUE(excess.ready());
    EXPECT_EQ(staging.size(), workspace_file_limit);
}

TEST_F(WorkspaceCheckpoints, FrozenBaselineClearsTouchedOnceAndPreservesNextEdits)
{
    prepare();
    auto input = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(input)) << error;
    const auto first_dirty = dirty();
    std::vector<WorkspaceChange> frozen;
    PreparedWorkspaceCheckpointBatch checkpoint;
    ASSERT_TRUE(prepare_workspace_checkpoint_batch({&first_dirty, 1}, staging, frozen, checkpoint, error)) << error;
    ASSERT_TRUE(checkpoint.ready());
    ASSERT_TRUE(publish_workspace_checkpoint_batch(staging, std::move(checkpoint)));
    EXPECT_FALSE(checkpoint.ready());
    EXPECT_FALSE(publish_workspace_checkpoint_batch(staging, std::move(checkpoint)));
    std::vector<WorkspaceChange> output;
    EXPECT_TRUE(encode_workspace_checkpoint_sources({}, staging, output, error)) << error;
    EXPECT_TRUE(output.empty());
    auto next = input;
    next.before.integers = {9};
    next.after.integers = {12};
    field(item->handle(), stats, "charges", smalls::Value::make_int(12));
    ASSERT_TRUE(overlay(next)) << error;
    auto next_dirty = dirty();
    next_dirty.base_digest = nw::server::detail::workspace_digest(frozen.front().bytes);
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&next_dirty, 1}, staging, output, error)) << error;
    auto encoded = Json::parse(output.front().bytes);
    EXPECT_EQ(nested(encoded)[std::string{stats}]["charges"], 12);
    EXPECT_FALSE(encode_workspace_checkpoint_sources({&first_dirty, 1}, staging, output, error));
}

TEST_F(WorkspaceCheckpoints, FrozenCutSurvivesLaterEditsAndUnrelatedAdoptionRemoval)
{
    prepare();
    auto input = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(input)) << error;
    const auto first_dirty = dirty();
    std::vector<WorkspaceChange> frozen;
    PreparedWorkspaceCheckpointBatch checkpoint;
    ASSERT_TRUE(prepare_workspace_checkpoint_batch({&first_dirty, 1}, staging, frozen, checkpoint, error)) << error;
    WorkspaceCheckpointSources added;
    prepare_additional("shared/areas/second.caf.json", added);
    ASSERT_TRUE(adopt_workspace_checkpoint_sources(staging, std::move(added), error)) << error;
    const std::array<std::string_view, 1> clean{"shared/areas/second.caf.json"};
    ASSERT_TRUE(discard_workspace_checkpoint_sources(staging, clean, error)) << error;
    auto next = input;
    next.before.integers = {9};
    next.after.integers = {15};
    field(item->handle(), stats, "charges", smalls::Value::make_int(15));
    ASSERT_TRUE(overlay(next)) << error;
    PreparedWorkspaceCheckpointBatch moved = std::move(checkpoint);
    EXPECT_FALSE(checkpoint.ready());
    WorkspaceCheckpointSources wrong;
    EXPECT_FALSE(publish_workspace_checkpoint_batch(wrong, std::move(moved)));
    EXPECT_TRUE(moved.ready());
    ASSERT_TRUE(publish_workspace_checkpoint_batch(staging, std::move(moved)));
    auto next_dirty = dirty();
    next_dirty.base_digest = nw::server::detail::workspace_digest(frozen.front().bytes);
    std::vector<WorkspaceChange> output;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&next_dirty, 1}, staging, output, error)) << error;
    auto encoded = Json::parse(output.front().bytes);
    EXPECT_EQ(nested(encoded)[std::string{stats}]["charges"], 15);
    EXPECT_TRUE(encoded.contains("future_root"));
}

TEST_F(WorkspaceCheckpoints, FailedFreezePreservesPriorTokenAndResetInvalidatesIt)
{
    prepare();
    auto input = charge();
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(overlay(input)) << error;
    auto document = dirty();
    std::vector<WorkspaceChange> frozen;
    PreparedWorkspaceCheckpointBatch checkpoint;
    ASSERT_TRUE(prepare_workspace_checkpoint_batch({&document, 1}, staging, frozen, checkpoint, error)) << error;
    const auto original = frozen.front().bytes;
    document.checkpoint_bytes = 1;
    EXPECT_FALSE(prepare_workspace_checkpoint_batch({&document, 1}, staging, frozen, checkpoint, error));
    EXPECT_TRUE(checkpoint.ready());
    EXPECT_EQ(frozen.front().bytes, original);
    WorkspaceCheckpointSources moved = std::move(staging);
    staging = std::move(moved);
    EXPECT_FALSE(publish_workspace_checkpoint_batch(staging, std::move(checkpoint)));
}

TEST_F(WorkspaceCheckpoints, FrozenImageReservationSurvivesShrinkAndDiscard)
{
    prepare();
    const std::array owners{area->handle()};
    auto grow = operation(owners);
    grow.text_fields = {{{"area_name", ObjectTextStorage::area_name}, ObjectType::area}};
    const std::string large(4096, 'a');
    grow.localized = {{0, 0, 0, true, true, "Area title", large}};
    area->name.add(LanguageID::english, large);
    ASSERT_TRUE(overlay(grow)) << error;
    const auto document = dirty();
    std::vector<WorkspaceChange> frozen;
    PreparedWorkspaceCheckpointBatch checkpoint;
    ASSERT_TRUE(prepare_workspace_checkpoint_batch({&document, 1}, staging, frozen, checkpoint, error)) << error;
    const auto frozen_bytes = frozen.front().bytes.size();
    ASSERT_GT(frozen_bytes, bytes.size());
    checkpoint = {}; // A discarded freeze conservatively retains its floor.
    auto shrink = grow;
    shrink.localized.front().expected = large;
    shrink.localized.front().desired = "Small";
    area->name.add(LanguageID::english, "Small");
    ASSERT_TRUE(overlay(shrink)) << error;
    auto input = charge();
    PreparedWorkspaceCheckpointUpdates next;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, next, error)) << error;
    ASSERT_EQ(next.documents().size(), 1u);
    EXPECT_EQ(next.documents().front().checkpoint_bytes, frozen_bytes);
    // A later successful freeze/drain releases the old conservative floor.
    ASSERT_TRUE(prepare_workspace_checkpoint_batch({&document, 1}, staging, frozen, checkpoint, error)) << error;
    ASSERT_TRUE(publish_workspace_checkpoint_batch(staging, std::move(checkpoint)));
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, next, error)) << error;
    EXPECT_LT(next.documents().front().checkpoint_bytes, frozen_bytes);
    EXPECT_EQ(next.documents().front().base_digest, nw::server::detail::workspace_digest(frozen.front().bytes));
}

TEST_F(WorkspaceCheckpoints, RejectsDefaultGapGrowthBeforeStructuralBudgetExceeded)
{
    source["creatures"][0][std::string{levels}]["classes"] = Json::array({5});
    source["retained_extension"] = Json::array();
    auto& retained = source["retained_extension"];
    retained.get_ref<Json::array_t&>().resize(catalog_area_json_events_limit - events(source) - 3, 0);
    prepare();
    const std::array owners{creature->handle()};
    auto input = operation(owners);
    input.primitive_fields.push_back(primitive(levels, ObjectType::creature, "classes", 8));
    input.primitives.push_back({0, 0, 1});
    input.elements = {7};
    input.before.integers = {0};
    input.after.integers = {12};
    cell(7, 12);
    EXPECT_FALSE(overlay(input));
    EXPECT_FALSE(staging.ready());
    EXPECT_NE(error.find("structural budget"), std::string::npos) << error;
}

class WorkspacePreparedCheckpoints : public WorkspaceCheckpoints {
protected:
    PropsetBindings propsets;
    TextBindings texts;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    std::vector<PropsetRequestedField> primitive_grants;
    std::vector<TextFieldSelection> text_grants;

    void SetUp() override
    {
        WorkspaceCheckpoints::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        const smalls::PropsetViewDefinition view{"checkpoint_fields", {{std::string{stats}, "charges"}, {std::string{stats}, "cost"}, {std::string{creature_stats}, "abilities"}, {std::string{creature_stats}, "cr"}}};
        const std::array assignments{
            smalls::PropsetAssignmentDefinition{std::string{stats}, "charges"},
            smalls::PropsetAssignmentDefinition{std::string{stats}, "cost"},
            smalls::PropsetAssignmentDefinition{std::string{creature_stats}, "abilities"},
            smalls::PropsetAssignmentDefinition{std::string{creature_stats}, "cr"}};
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), world, 1, {&view, 1}, compiled, error, {}, assignments)) << error;
        propsets = compiled.fields();
        const std::array declarations{
            smalls::TextAssignmentDefinition{"description", ObjectTextStorage::propset_text_ref, std::string{description}, "description"},
            smalls::TextAssignmentDefinition{"root_name", ObjectTextStorage::object_name},
            smalls::TextAssignmentDefinition{"area_name", ObjectTextStorage::area_name},
            smalls::TextAssignmentDefinition{"tag", ObjectTextStorage::object_tag},
            smalls::TextAssignmentDefinition{"comment", ObjectTextStorage::object_comment}};
        ASSERT_TRUE(declare_text_assignments(kernel::runtime(), world, 1, declarations, texts, error)) << error;
        ASSERT_TRUE(bind_propset_versions(kernel::runtime(), propsets, {}, primitive_versions, error)) << error;
        ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error)) << error;
    }
    void ability(uint32_t index, int32_t value)
    {
        auto& runtime = kernel::runtime();
        const auto type = runtime.type_id(creature_stats, false);
        const auto* definition = runtime.get_struct_def(type);
        ASSERT_TRUE(runtime.write_propset_int_element(runtime.find_propset_ref(type, creature->handle()), definition->field_index("abilities"), index, value));
    }
    WorkspaceObjectOperations prime_operation()
    {
        const std::array owners{area->handle()};
        auto input = operation(owners);
        input.text_fields = {{{"area_name", ObjectTextStorage::area_name}, ObjectType::area}};
        input.localized = {{0, 0, 0, true, true, "Area title", "Primed area"}};
        return input;
    }
    void prime()
    {
        prepare();
        ASSERT_FALSE(HasFatalFailure());
        area->name.add(LanguageID::english, "Primed area");
        ASSERT_TRUE(overlay(prime_operation())) << error;
    }
    void copy_sources(WorkspaceCheckpointSources& output)
    {
        const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, path, bytes};
        ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&input, 1}, identities, output, error)) << error;
        const auto prime = prime_operation();
        ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, prime, output, error)) << error;
    }
    PropsetRequestedField request(ObjectHandle owner, std::string_view schema, std::string_view name, uint32_t first = 0, uint32_t count = 1)
    {
        const auto& schemas = propsets.manifest().schemas;
        const auto type = std::ranges::find(schemas, schema, &PropsetSchema::name);
        EXPECT_NE(type, schemas.end());
        if (type == schemas.end()) { return {{ObjectHandle{}, 0, 0}, 0, 1}; }
        const auto field = std::ranges::find(type->fields, name, &PropsetSchemaField::name);
        EXPECT_NE(field, type->fields.end());
        return {{owner, uint32_t(type - schemas.begin() + 1), uint32_t(field - type->fields.begin() + 1)}, first, count};
    }
    TextFieldSelection text(ObjectHandle owner, std::string_view name, uint32_t translation = 0)
    {
        const auto fields = texts.fields();
        const auto found = std::ranges::find(fields, name, &TextFieldDescription::name);
        EXPECT_NE(found, fields.end());
        return {owner, uint32_t(found - fields.begin() + 1), translation};
    }
    ObjectAssignmentBatch capture(std::span<const PropsetRequestedField> selected, std::span<const TextFieldSelection> localized = {})
    {
        primitive_grants.assign(selected.begin(), selected.end());
        text_grants.assign(localized.begin(), localized.end());
        std::ranges::sort(primitive_grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
        std::ranges::sort(text_grants);
        ObjectAssignmentBatch output;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, selected, localized, output, error))
            << error;
        return output;
    }
    bool prepare_native(const ObjectAssignmentBatch& batch, PreparedObjectAssignments& output)
    {
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, batch, output, error);
    }
    WorkspaceObjectOperations recorded(const PreparedObjectAssignments& native)
    {
        WorkspaceObjectOperations output;
        EXPECT_TRUE(capture_workspace_operations(kernel::runtime(), propsets, texts, identities, native.effects(), output, error)) << error;
        return output;
    }
    bool update(const WorkspaceObjectOperations& input, PreparedWorkspaceCheckpointUpdates& output)
    {
        return prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, output, error);
    }
    bool publish_native(PreparedObjectAssignments& native)
    {
        ObjectAssignmentEffects effects;
        return publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(native), effects);
    }
    Json native_snapshot()
    {
        Json result;
        serialize(area, result);
        return result;
    }
    std::string encoded(WorkspaceCheckpointSources& sources)
    {
        const auto document = dirty();
        std::vector<WorkspaceChange> output;
        EXPECT_TRUE(encode_workspace_checkpoint_sources({&document, 1}, sources, output, error)) << error;
        return output.empty() ? std::string{} : output.front().bytes;
    }
    void reservation(const PreparedWorkspaceCheckpointUpdates& update, const Json& expected)
    {
        ASSERT_TRUE(update.ready());
        ASSERT_EQ(update.documents().size(), 1u);
        const auto& document = update.documents().front();
        EXPECT_EQ(document.path, path);
        EXPECT_EQ(document.base_digest, nw::server::detail::workspace_digest(bytes));
        EXPECT_EQ(document.checkpoint_bytes, std::max(bytes.size(), nw::server::detail::encode_workspace_json(expected, workspace_document_limit).size()));
    }
};

TEST_F(WorkspacePreparedCheckpoints, PrepareAndDiscardDoNotChangeSourcesOrNativeValues)
{
    prime();
    const auto before = encode(), native_before = native_snapshot();
    const auto selected = request(item->handle(), stats, "charges");
    auto batch = capture({&selected, 1});
    batch.propsets.desired.integers[0] = 9;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    auto operation = recorded(native);
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(operation, prepared)) << error;
    auto expected = before;
    nested(expected)[std::string{stats}]["charges"] = 9;
    reservation(prepared, expected);
    EXPECT_EQ(encode(), before);
    EXPECT_EQ(native_snapshot(), native_before);
    prepared = {};
    native = {};
    EXPECT_EQ(encode(), before);
    EXPECT_EQ(native_snapshot(), native_before);
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    ASSERT_TRUE(update(recorded(native), prepared)) << error;
    ASSERT_TRUE(publish_native(native));
    EXPECT_EQ(encode(), before);
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(prepared.documents().empty());
    EXPECT_EQ(encode(), expected);
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspacePreparedCheckpoints, MultipleInsertionsAccountForEmptyAndNonemptyParents)
{
    for (const bool empty : {false, true}) {
        SCOPED_TRACE(empty);
        auto& parent = nested(source)[std::string{stats}];
        if (empty) { parent = Json::object(); }
        parent.erase("charges");
        parent.erase("cost");
        field(item->handle(), stats, "charges", smalls::Value::make_int(0));
        field(item->handle(), stats, "cost", smalls::Value::make_int(0));
        prime();
        const auto before = encode();
        const std::array selected{request(item->handle(), stats, "charges"), request(item->handle(), stats, "cost")};
        auto batch = capture(selected);
        ASSERT_EQ(batch.propsets.desired.integers.size(), 2u);
        batch.propsets.desired.integers = {9, 71};
        PreparedObjectAssignments native;
        ASSERT_TRUE(prepare_native(batch, native)) << error;
        PreparedWorkspaceCheckpointUpdates prepared;
        ASSERT_TRUE(update(recorded(native), prepared)) << error;
        auto expected = before;
        nested(expected)[std::string{stats}]["charges"] = 9;
        nested(expected)[std::string{stats}]["cost"] = 71;
        reservation(prepared, expected);
        EXPECT_EQ(encode(), before);
        ASSERT_TRUE(publish_native(native));
        ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
        EXPECT_EQ(encode(), expected);

        // A later update resolves the same nested UUID after sibling insertions.
        batch = capture(std::span{selected}.first(1));
        batch.propsets.desired.integers[0] = 10;
        ASSERT_TRUE(prepare_native(batch, native)) << error;
        ASSERT_TRUE(update(recorded(native), prepared)) << error;
        nested(expected)[std::string{stats}]["charges"] = 10;
        reservation(prepared, expected);
        ASSERT_TRUE(publish_native(native));
        ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
        EXPECT_EQ(encode(), expected);
    }
}

TEST_F(WorkspacePreparedCheckpoints, MissingNullAndShortArraysPrepareNativeDefaultGaps)
{
    for (const bool null_array : {false, true}) {
        SCOPED_TRACE(null_array);
        nested(source)[std::string{stats}].erase("charges");
        field(item->handle(), stats, "charges", smalls::Value::make_int(0));
        source["creatures"][0][std::string{creature_stats}]["abilities"] = null_array ? Json{} : Json::array({5});
        for (uint32_t i = 0; i < 6; ++i) {
            ability(i, i == 0 && !null_array ? 5 : 0);
        }
        prime();
        const auto before = encode(), native_before = native_snapshot();
        const std::array selected{request(item->handle(), stats, "charges"), request(creature->handle(), creature_stats, "abilities", 1, 5)};
        auto batch = capture(selected);
        ASSERT_EQ(batch.propsets.desired.integers.size(), 6u);
        batch.propsets.desired.integers = {9, 7, 0, 0, 0, 11};
        PreparedObjectAssignments native;
        ASSERT_TRUE(prepare_native(batch, native)) << error;
        PreparedWorkspaceCheckpointUpdates prepared;
        ASSERT_TRUE(update(recorded(native), prepared)) << error;
        auto expected = before;
        nested(expected)[std::string{stats}]["charges"] = 9;
        expected["creatures"][0][std::string{creature_stats}]["abilities"] = Json::array({null_array ? 0 : 5, 7, 0, 0, 0, 11});
        reservation(prepared, expected);
        EXPECT_EQ(encode(), before);
        EXPECT_EQ(native_snapshot(), native_before);
        ASSERT_TRUE(publish_native(native));
        ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
        EXPECT_EQ(encode(), expected);
    }
}

TEST_F(WorkspacePreparedCheckpoints, CombinedTextAndStrrefPreserveExtensionsAndTranslations)
{
    prime();
    const auto before = encode(), native_before = native_snapshot();
    const auto french = Language::to_runtime_id(LanguageID::french, false);
    const auto feminine = Language::to_runtime_id(LanguageID::french, true);
    const std::array selected{text(item->handle(), "description"), text(item->handle(), "description", french),
        text(item->handle(), "description", feminine), text(item->handle(), "description", UINT32_MAX),
        text(area->handle(), "root_name"), text(area->handle(), "area_name")};
    auto batch = capture({}, selected);
    ASSERT_EQ(batch.localized.size(), 5u);
    ASSERT_EQ(batch.strrefs.size(), 1u);
    batch.localized[0].desired = "Écriture \"日本語\"\nnext";
    batch.localized[1].desired_present = false;
    batch.localized[1].desired.clear();
    batch.localized[2].desired_present = true;
    batch.localized[2].desired.clear();
    batch.localized[3].desired = "Root renamed";
    batch.localized[4].desired = "Area renamed";
    batch.strrefs[0].desired = 99;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(recorded(native), prepared)) << error;
    auto expected = before;
    auto& destination = nested(expected)[std::string{description}]["description"];
    destination["strings"][0]["string"] = batch.localized[0].desired;
    destination["strings"].erase(destination["strings"].begin() + 1);
    destination["strings"].push_back(Json{{"lang", feminine}, {"string", ""}});
    destination["strref"] = 99;
    expected["object"]["name"]["strings"][0]["string"] = "Root renamed";
    expected["name"]["strings"][0]["string"] = "Area renamed";
    reservation(prepared, expected);
    EXPECT_EQ(encode(), before);
    EXPECT_EQ(native_snapshot(), native_before);
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspacePreparedCheckpoints, MissingNullAndShorthandTextsMaterializeOnlySelectedField)
{
    for (int shape = 0; shape < 3; ++shape) {
        SCOPED_TRACE(shape);
        auto& parent = nested(source)[std::string{description}];
        LocString original;
        if (shape == 0) {
            parent.erase("description");
        } else if (shape == 1) {
            parent["description"] = nullptr;
        } else {
            parent["description"] = "Old";
            original.add(LanguageID::english, "Old");
        }
        field(item->handle(), description, "description", smalls::detail::make_value(&kernel::runtime(), kernel::strings().make_text_ref(original)));
        prime();
        const auto before = encode();
        const std::array selected{text(item->handle(), "description"), text(item->handle(), "description", UINT32_MAX)};
        auto batch = capture({}, selected);
        batch.localized[0].desired_present = true;
        batch.localized[0].desired = "New";
        batch.strrefs[0].desired = 99;
        PreparedObjectAssignments native;
        ASSERT_TRUE(prepare_native(batch, native)) << error;
        PreparedWorkspaceCheckpointUpdates prepared;
        ASSERT_TRUE(update(recorded(native), prepared)) << error;
        LocString desired{99};
        desired.add(LanguageID::english, "New");
        auto expected = before;
        nested(expected)[std::string{description}]["description"] = desired;
        reservation(prepared, expected);
        EXPECT_EQ(encode(), before);
        ASSERT_TRUE(publish_native(native));
        ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
        EXPECT_EQ(encode(), expected);
    }
}

TEST_F(WorkspacePreparedCheckpoints, FloatSignedZeroAndEscapedValuesHaveExactReservations)
{
    field(creature->handle(), creature_stats, "cr", smalls::Value::make_float(1.25f));
    source["creatures"][0][std::string{creature_stats}]["cr"] = 1.25f;
    source["unknown\"key\n日本語"] = "kept";
    prime();
    const auto selected = request(creature->handle(), creature_stats, "cr");
    auto batch = capture({&selected, 1});
    ASSERT_EQ(batch.propsets.desired.reals.size(), 1u);
    batch.propsets.desired.reals[0] = -0.0f;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(recorded(native), prepared)) << error;
    auto expected = encode();
    expected["creatures"][0][std::string{creature_stats}]["cr"] = -0.0f;
    reservation(prepared, expected);
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    const auto result = encode();
    EXPECT_EQ(result, expected);
    EXPECT_EQ(std::bit_cast<uint32_t>(result["creatures"][0][std::string{creature_stats}]["cr"].get<float>()), 0x80000000u);
}

TEST_F(WorkspacePreparedCheckpoints, LatePreparationFailurePreservesPriorTokenAndSources)
{
    prime();
    const auto before = encode(), native_before = native_snapshot();
    const auto selected = request(item->handle(), stats, "charges");
    auto batch = capture({&selected, 1});
    batch.propsets.desired.integers[0] = 9;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    const auto good = recorded(native);
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(good, prepared)) << error;
    const auto reserved = prepared.documents().front().checkpoint_bytes;
    auto bad = good;
    bad.primitive_fields.push_back(primitive(stats, ObjectType::item, "cost"));
    bad.primitives.push_back({0, 1, 1});
    bad.elements.push_back(0);
    bad.before.integers.push_back(999);
    bad.after.integers.push_back(111);
    ASSERT_TRUE(validate_workspace_operations({&bad, 1}, error)) << error;
    EXPECT_FALSE(update(bad, prepared));
    EXPECT_FALSE(error.empty());
    ASSERT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.documents().front().checkpoint_bytes, reserved);
    EXPECT_EQ(encode(), before);
    EXPECT_EQ(native_snapshot(), native_before);
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    auto expected = before;
    nested(expected)[std::string{stats}]["charges"] = 9;
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspacePreparedCheckpoints, WrongOwnerRetryAndMovedTokenPublishOnlyOnce)
{
    prime();
    WorkspaceCheckpointSources other;
    copy_sources(other);
    const auto before = encoded(staging), other_before = encoded(other);
    const auto selected = request(item->handle(), stats, "charges");
    auto batch = capture({&selected, 1});
    batch.propsets.desired.integers[0] = 9;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(recorded(native), prepared)) << error;
    EXPECT_FALSE(publish_workspace_checkpoint_updates(other, std::move(prepared)));
    ASSERT_TRUE(prepared.ready());
    EXPECT_EQ(encoded(staging), before);
    EXPECT_EQ(encoded(other), other_before);
    PreparedWorkspaceCheckpointUpdates moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(moved.ready());
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(moved)));
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(moved)));
    EXPECT_EQ(encoded(other), other_before);
    auto expected = Json::parse(before);
    nested(expected)[std::string{stats}]["charges"] = 9;
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspacePreparedCheckpoints, SourceMoveReinitializationAndPublicationInvalidateOutstandingTokens)
{
    prime();
    const auto before = encoded(staging);
    const auto native_before = native_snapshot();
    const auto selected = request(item->handle(), stats, "charges");
    auto batch = capture({&selected, 1});
    batch.propsets.desired.integers[0] = 9;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    const auto operation = recorded(native);
    PreparedWorkspaceCheckpointUpdates old;
    ASSERT_TRUE(update(operation, old)) << error;
    WorkspaceCheckpointSources moved{std::move(staging)};
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(old)));
    EXPECT_FALSE(publish_workspace_checkpoint_updates(moved, std::move(old)));
    EXPECT_EQ(encoded(moved), before);
    staging = std::move(moved);
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(old)));
    EXPECT_EQ(encoded(staging), before);

    ASSERT_TRUE(update(operation, old)) << error;
    const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, path, bytes};
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&input, 1}, identities, staging, error)) << error;
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(old)));
    ASSERT_TRUE(overlay(prime_operation())) << error;
    EXPECT_EQ(encoded(staging), before);
    EXPECT_EQ(native_snapshot(), native_before);

    PreparedWorkspaceCheckpointUpdates first, second;
    ASSERT_TRUE(update(operation, first)) << error;
    ASSERT_TRUE(update(operation, second)) << error;
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(first)));
    const auto committed = encoded(staging);
    EXPECT_FALSE(publish_workspace_checkpoint_updates(staging, std::move(second)));
    EXPECT_EQ(encoded(staging), committed);
}

TEST_F(WorkspacePreparedCheckpoints, ProfileChangesRejectPublicationWithoutSourceWrites)
{
    prime();
    const auto before = encoded(staging);
    const auto native_before = native_snapshot();
    const auto selected = request(item->handle(), stats, "charges");
    auto batch = capture({&selected, 1});
    batch.propsets.desired.integers[0] = 9;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(recorded(native), prepared)) << error;
    const auto original = kernel::config().options();
    auto changed = original;
    changed.profile = "different_profile";
    kernel::config().initialize(changed);
    const auto published = publish_workspace_checkpoint_updates(staging, std::move(prepared));
    kernel::config().initialize(original);
    EXPECT_FALSE(published);
    EXPECT_EQ(encoded(staging), before);
    EXPECT_EQ(native_snapshot(), native_before);
}

TEST_F(WorkspacePreparedCheckpoints, EncodedByteLimitRejectsBeforeNativeOrSourcePublication)
{
    source["padding"] = "";
    auto primed = source;
    primed["name"]["strings"][0]["string"] = "Primed area";
    const auto overhead = nw::server::detail::encode_workspace_json(primed, workspace_document_limit).size();
    ASSERT_LT(overhead, workspace_document_limit);
    source["padding"] = std::string(workspace_document_limit - overhead, 'x');
    prime();
    const auto before = encoded(staging);
    ASSERT_EQ(before.size(), workspace_document_limit);
    const auto native_before = native_snapshot();
    const auto selected = request(item->handle(), stats, "charges");
    auto batch = capture({&selected, 1});
    batch.propsets.desired.integers[0] = INT32_MAX;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    EXPECT_FALSE(update(recorded(native), prepared));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(staging.ready());
    EXPECT_EQ(encoded(staging), before);
    EXPECT_EQ(native_snapshot(), native_before);
}

TEST_F(WorkspacePreparedCheckpoints, DefaultGapEventLimitRejectsBeforeNativeOrSourcePublication)
{
    source["creatures"][0][std::string{creature_stats}]["abilities"] = Json::array({5});
    for (uint32_t i = 0; i < 6; ++i) {
        ability(i, i == 0 ? 5 : 0);
    }
    source["retained_extension"] = Json::array();
    source["retained_extension"].get_ref<Json::array_t&>().resize(catalog_area_json_events_limit - events(source) - 3, 0);
    prime();
    const auto before = encoded(staging);
    const auto native_before = native_snapshot();
    const auto selected = request(creature->handle(), creature_stats, "abilities", 5, 1);
    auto batch = capture({&selected, 1});
    batch.propsets.desired.integers[0] = 12;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    EXPECT_FALSE(update(recorded(native), prepared));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(staging.ready());
    EXPECT_EQ(encoded(staging), before);
    EXPECT_EQ(native_snapshot(), native_before);
}

TEST_F(WorkspacePreparedCheckpoints, TextMaterializationRejectsAbsoluteDepthOverflowBeforeWrites)
{
    // The existing Area/Creature/bag/item path has graph depth3 and JSON depth10.
    for (size_t i = 0; i < 61; ++i) {
        const auto uuid = "42345678-1234-4234-8234-" + std::to_string(100000000000ull + i);
        auto* child = make<Item>("deep_item", uuid);
        ASSERT_NE(child, nullptr);
        item->inventory().items.push_back({false, 0, 0, child->handle()});
        item = child;
    }
    field(item->handle(), description, "description", smalls::detail::make_value(&kernel::runtime(), kernel::strings().make_text_ref(LocString{})));
    serialize(area, source);
    auto* leaf = &nested(source);
    uint32_t depth = 10;
    for (size_t i = 0; i < 61; ++i) {
        leaf = &leaf->at("components").at("inventory").at(0).at("item");
        depth += 4;
    }
    ASSERT_EQ(depth, 254u);
    const auto uuid = leaf->at("object").at("uuid");
    *leaf = Json{{"object", {{"resref", "deep_item"}, {"uuid", uuid}}},
        {"components", Json::object()}, {std::string{description}, {{"description", nullptr}}}};
    const nw::server::detail::WorkspaceJsonMeasure selected_source{leaf, depth};
    nw::server::detail::WorkspaceJsonMetrics metrics;
    ASSERT_TRUE(nw::server::detail::measure_workspace_json({&selected_source, 1}, {&metrics, 1}, error)) << error;
    prime();
    const auto before = encoded(staging);
    const auto native_before = native_snapshot();
    const auto selected = text(item->handle(), "description");
    auto batch = capture({}, {&selected, 1});
    ASSERT_EQ(batch.localized.size(), 1u);
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "New translation";
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    EXPECT_FALSE(update(recorded(native), prepared));
    EXPECT_NE(error.find("depth"), std::string::npos) << error;
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(staging.ready());
    EXPECT_EQ(encoded(staging), before);
    EXPECT_EQ(native_snapshot(), native_before);
}

TEST_F(WorkspacePreparedCheckpoints, ShrinkingOversizedFormattedSourcesSupportsLiveAndColdUpdates)
{
    auto expected = source;
    expected["name"]["strings"][0]["string"] = "Primed area";
    auto& translations = nested(expected)[std::string{description}]["description"]["strings"];
    translations.erase(translations.begin());

    // Compact unknown metadata expands only through indentation. Removing its
    // selected translation must be possible without encoding the oversized state.
    Json extension = Json::array();
    extension.get_ref<Json::array_t&>().resize(200000, 0);
    for (size_t i = 0; i < 80; ++i) {
        Json outer = Json::array();
        outer.push_back(std::move(extension));
        extension = std::move(outer);
    }
    nested(source)[std::string{description}]["description"]["strings"][0]["metadata"] = std::move(extension);
    const nw::server::detail::WorkspaceJsonMeasure measure{&source, 0};
    nw::server::detail::WorkspaceJsonMetrics metrics;
    ASSERT_TRUE(nw::server::detail::measure_workspace_json({&measure, 1}, {&metrics, 1}, error, size_t{2} * 1024 * 1024 * 1024)) << error;
    ASSERT_GT(metrics.bytes, 64u * 1024 * 1024);
    ASSERT_LT(metrics.events, 1048576u);

    prime();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_LT(bytes.size(), 1024u * 1024);
    ASSERT_TRUE(staging.ready());
    WorkspaceCheckpointSources replay;
    copy_sources(replay);
    ASSERT_FALSE(HasFatalFailure());
    // The first cold operation changed only the area title, so its retained
    // intermediate state still exceeds the checkpoint limit before this deletion.
    ASSERT_TRUE(replay.ready());

    const auto native_before = native_snapshot();
    const auto selected = text(item->handle(), "description");
    auto batch = capture({}, {&selected, 1});
    ASSERT_EQ(batch.localized.size(), 1u);
    ASSERT_TRUE(batch.localized[0].expected_present);
    batch.localized[0].desired_present = false;
    batch.localized[0].desired.clear();
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    const auto operation = recorded(native);
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(operation, prepared)) << error;
    reservation(prepared, expected);
    ASSERT_EQ(prepared.documents().size(), 1u);
    EXPECT_EQ(prepared.documents().front().checkpoint_bytes, bytes.size());
    EXPECT_EQ(native_snapshot(), native_before);
    EXPECT_EQ(source.dump(), bytes);
    EXPECT_TRUE(staging.ready());

    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(encode(), expected);
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, operation, replay, error)) << error;
    EXPECT_EQ(Json::parse(encoded(replay)), expected);
}

#ifdef ROLLNW_CHECKPOINT_ALLOCATIONS
TEST_F(WorkspacePreparedCheckpoints, CompletePublicationDoesNotAllocateForReplacementsOrInsertions)
{
    nw::test::CheckpointAllocationScope control;
    void* memory = ::operator new(32);
    static_cast<volatile unsigned char*>(memory)[0] = 7;
    const auto observed = control.stop();
    ::operator delete(memory);
    ASSERT_GE(observed, 1u);

    auto& parent = nested(source)[std::string{stats}];
    parent.erase("charges");
    parent.erase("cost");
    field(item->handle(), stats, "charges", smalls::Value::make_int(0));
    field(item->handle(), stats, "cost", smalls::Value::make_int(0));
    prime();
    const std::array selected{request(item->handle(), stats, "charges"), request(item->handle(), stats, "cost")};
    const auto title = text(area->handle(), "area_name");
    auto batch = capture(selected, {&title, 1});
    batch.propsets.desired.integers = {9, 71};
    batch.localized[0].desired = "Updated area";
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(recorded(native), prepared)) << error;
    auto expected = encode();
    nested(expected)[std::string{stats}]["charges"] = 9;
    nested(expected)[std::string{stats}]["cost"] = 71;
    expected["name"]["strings"][0]["string"] = "Updated area";
    reservation(prepared, expected);
    ASSERT_TRUE(publish_native(native));
    nw::test::CheckpointAllocationScope allocations;
    const auto published = publish_workspace_checkpoint_updates(staging, std::move(prepared));
    const auto count = allocations.stop();
    EXPECT_TRUE(published);
    EXPECT_EQ(count, 0u);
    EXPECT_EQ(encode(), expected);
}
#endif

} // namespace

TEST_F(WorkspacePreparedCheckpoints, PlainStringsPreparePublishAndOverlayOnlySelectedFields)
{
    prime();
    const auto before = encode(), native_before = native_snapshot();
    const std::array selected{text(item->handle(), "tag", plain_text_selector),
        text(item->handle(), "comment", plain_text_selector)};
    auto batch = capture({}, selected);
    ASSERT_EQ(batch.strings.size(), 2u);
    batch.strings[0].desired = "checkpoint_tag";
    batch.strings[1].desired = "Notes \"日本語\"\nnext";
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    const auto operation = recorded(native);
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(operation, prepared)) << error;
    auto expected = before;
    nested(expected)["object"]["tag"] = batch.strings[0].desired;
    nested(expected)["object"]["comment"] = batch.strings[1].desired;
    reservation(prepared, expected);
    EXPECT_EQ(encode(), before);
    EXPECT_EQ(native_snapshot(), native_before);
    WorkspaceCheckpointSources replay_sources;
    copy_sources(replay_sources);
    auto invalid = operation;
    invalid.strings.back().expected = "Wrong prior value";
    EXPECT_FALSE(update(invalid, prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(encode(), before);
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(encode(), expected);
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, operation, replay_sources, error)) << error;
    EXPECT_EQ(Json::parse(encoded(replay_sources)), expected);
    EXPECT_EQ(kernel::objects().get_by_tag("checkpoint_tag"), item);
}

TEST_F(WorkspacePreparedCheckpoints, SpatialUpdatesPreserveSourcesAndMatchColdOverlay)
{
    ASSERT_TRUE(kernel::objects().components().set_position(creature->handle(), glm::vec3{0.0f}));
    prime();
    const auto before = encode();
    const std::array selected{ObjectSpatialTarget{creature->handle(), ObjectSpatialField::position},
        ObjectSpatialTarget{creature->handle(), ObjectSpatialField::orientation}, ObjectSpatialTarget{creature->handle(), ObjectSpatialField::scale}};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, selected, selected))
        << error;
    batch.spatial[0].desired = {-0.0f, 2.0f, 3.0f};
    batch.spatial[1].desired = {1.0f, 0.0f, 0.0f};
    batch.spatial[2].desired = glm::vec3{2.0f};
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, batch, native, error, nullptr, selected))
        << error;
    const auto operation = recorded(native);
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(operation, prepared)) << error;
    auto expected = before;
    auto& components = expected["creatures"][0]["components"];
    components["location"]["position"] = {-0.0f, 2.0f, 3.0f};
    components["location"]["orientation"] = {1.0f, 0.0f, 0.0f};
    components["scale"] = {2.0f, 2.0f, 2.0f};
    reservation(prepared, expected);
    EXPECT_EQ(encode(), before);
    auto invalid = operation;
    invalid.spatial.back().expected = glm::vec3{3.0f};
    EXPECT_FALSE(update(invalid, prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(encode(), before);
    WorkspaceCheckpointSources replay_sources;
    copy_sources(replay_sources);
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(encode(), expected);
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, operation, replay_sources, error)) << error;
    const auto cold = Json::parse(encoded(replay_sources));
    EXPECT_EQ(cold, expected);
    EXPECT_EQ(std::bit_cast<uint32_t>(cold["creatures"][0]["components"]["location"]["position"][0].get<float>()), 0x80000000u);
}

TEST_F(WorkspacePreparedCheckpoints, SpawnUpdatesPreserveSourcesAndMatchColdOverlay)
{
    auto& components = kernel::objects().components();
    const auto owner = creature->handle();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{0, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    prime();
    const auto before = encode();
    const std::array selected{owner};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, selected, selected))
        << error;
    batch.spawns[0].desired[0].position.x = -0.0f;
    batch.spawns[0].desired[0].orientation = 1.0f;
    PreparedObjectAssignments native;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, batch, native, error, nullptr, {}, selected))
        << error;
    const auto operation = recorded(native);
    PreparedWorkspaceCheckpointUpdates prepared;
    ASSERT_TRUE(update(operation, prepared)) << error;
    auto expected = before;
    expected["creatures"][0]["components"]["spawn_points"] = Json::array({{{"position", {-0.0f, 2.0f, 3.0f}}, {"orientation", 1.0f}}});
    reservation(prepared, expected);
    EXPECT_EQ(encode(), before);
    auto invalid = operation;
    invalid.spawns[0].expected[0].orientation = 9;
    EXPECT_FALSE(update(invalid, prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(encode(), before);
    WorkspaceCheckpointSources replay_sources;
    copy_sources(replay_sources);
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(encode(), expected);
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, operation, replay_sources, error)) << error;
    const auto cold = Json::parse(encoded(replay_sources));
    EXPECT_EQ(cold, expected);
    EXPECT_EQ(std::bit_cast<uint32_t>(cold["creatures"][0]["components"]["spawn_points"][0]["position"][0].get<float>()), 0x80000000u);

    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, selected, selected))
        << error;
    batch.spawns[0].desired.clear();
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, batch, native, error, nullptr, {}, selected))
        << error;
    ASSERT_TRUE(update(recorded(native), prepared)) << error;
    expected["creatures"][0]["components"]["spawn_points"] = Json::array();
    reservation(prepared, expected);
    ASSERT_TRUE(publish_native(native));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared)));
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, PlacementUpdatesPreserveCompleteSourceAndSupportInverseOverlay)
{
    prepare_inventory_layouts();
    auto& wrapper = source["creatures"][0]["components"]["inventory"][0]["item"]["components"]["inventory"][0];
    wrapper["future_row_metadata"] = {{"preserve", true}};
    prepare();
    const auto input = placement();
    PreparedWorkspaceCheckpointUpdates updates;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, updates, error)) << error;
    std::vector<WorkspaceChange> clean;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({}, staging, clean, error)) << error;
    EXPECT_TRUE(clean.empty());
    const InventoryPlacementAssignment move{{bag->handle(), item->handle()}, {1, 2}, {4, 2}};
    PreparedInventoryPlacements native;
    ASSERT_TRUE(prepare_inventory_placements({&move, 1}, kernel::services().generation(), native, error)) << error;
    ASSERT_TRUE(publish_inventory_placements(std::move(native)));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(updates)));
    auto expected = source;
    expected["creatures"][0]["components"]["inventory"][0]["item"]["components"]["inventory"][0]["position"] = {4, 2};
    EXPECT_EQ(encode(), expected);
    auto inverse = input;
    std::swap(inverse.placements[0].expected, inverse.placements[0].desired);
    const InventoryPlacementAssignment reverse{move.target, move.desired, move.expected};
    ASSERT_TRUE(prepare_inventory_placements({&reverse, 1}, kernel::services().generation(), native, error)) << error;
    ASSERT_TRUE(publish_inventory_placements(std::move(native)));
    ASSERT_TRUE(overlay(inverse)) << error;
    EXPECT_EQ(encode(), source);
    EXPECT_FALSE(overlay(inverse));
    EXPECT_FALSE(staging.ready());
}

TEST_F(WorkspaceCheckpoints, FailedPlacementBatchPreservesSourcesAndPriorPreparedUpdate)
{
    prepare_inventory_layouts();
    prepare();
    auto valid = placement();
    PreparedWorkspaceCheckpointUpdates updates;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, valid, staging, updates, error)) << error;
    auto invalid = valid;
    const auto additional_owner = creature->handle();
    const auto additional_item = bag->handle();
    invalid.owners.resize(2);
    invalid.placement_items.resize(2);
    ASSERT_TRUE(identify_workspace_objects(kernel::objects(), world, identities, {&additional_owner, 1}, {&invalid.owners[1], 1}, error)) << error;
    ASSERT_TRUE(identify_workspace_objects(kernel::objects(), world, identities, {&additional_item, 1}, {&invalid.placement_items[1], 1}, error)) << error;
    invalid.placements.push_back({1, 1, {9, 3}, {4, 3}});
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, invalid, staging, updates, error));
    EXPECT_TRUE(updates.ready());
    std::vector<WorkspaceChange> clean;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({}, staging, clean, error)) << error;
    EXPECT_TRUE(clean.empty());
    const InventoryPlacementAssignment move{{bag->handle(), item->handle()}, {1, 2}, {4, 2}};
    PreparedInventoryPlacements native;
    ASSERT_TRUE(prepare_inventory_placements({&move, 1}, kernel::services().generation(), native, error)) << error;
    ASSERT_TRUE(publish_inventory_placements(std::move(native)));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(updates)));
    auto expected = source;
    expected["creatures"][0]["components"]["inventory"][0]["item"]["components"]["inventory"][0]["position"] = {4, 2};
    EXPECT_EQ(encode(), expected);
}

TEST_F(WorkspaceCheckpoints, DuplicatePreparationPreservesExtensionsAndOwnsDetachedCopies)
{
    auto& objects = kernel::objects();
    area->width = area->height = 1;
    area->tiles.resize(1);
    source["width"] = source["height"] = 1;
    source["tiles"] = Json::array({area->tiles[0].to_json()});
    ASSERT_TRUE(objects.components().set_area(creature->handle(), area->handle().id));
    ASSERT_TRUE(objects.components().set_position(creature->handle(), glm::vec3{0}));
    source["creatures"][0]["components"]["location"]["extension"] = "keep location";
    prepare();
    const std::array selected{creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> captured;
    ASSERT_TRUE(capture_workspace_area_members(objects, world, staging, selected, captured, error)) << error;
    const auto count = objects.object_count();
    const auto tags = objects.tag_count();
    {
        PreparedWorkspaceInsertions copies;
        ASSERT_TRUE(prepare_workspace_area_duplicates(objects, world, staging, captured, copies, error)) << error;
        ASSERT_EQ(copies.roots().size(), 1u);
        ASSERT_EQ(copies.selection().size(), 1u);
        EXPECT_EQ(copies.selection()[0], copies.roots()[0]);
        EXPECT_EQ(objects.object_count(), count + 3);
        EXPECT_EQ(area->creatures.size(), 1u);
        EXPECT_EQ(objects.components().find_spatial(copies.roots()[0])->area, object_invalid);
        const auto record = copies.operations();
        ASSERT_EQ(record.memberships.size(), 1u);
        EXPECT_FALSE(record.memberships[0].before_attached);
        EXPECT_EQ(record.memberships[0].index, 1u);
        auto archive = Json::parse(record.memberships[0].archive);
        const auto original = Json::parse(captured[0].bytes);
        std::array<WorkspaceInstanceSource, 2> input{{{&original, ObjectType::creature}, {&archive, ObjectType::creature}}};
        std::array<std::vector<uuids::uuid>, 2> uuids;
        ASSERT_TRUE(read_workspace_instance_identities(input, uuids, error)) << error;
        ASSERT_EQ(uuids[0].size(), 3u);
        ASSERT_EQ(uuids[1].size(), 3u);
        for (const auto id : uuids[1]) {
            EXPECT_EQ(std::ranges::find(uuids[0], id), uuids[0].end());
        }
        EXPECT_EQ(archive["components"]["location"]["position"], Json::array({1.5, 1.5, 0}));
        archive["components"]["location"]["position"] = original["components"]["location"]["position"];
        archive["object"]["uuid"] = original["object"]["uuid"];
        auto& copied_bag = archive["components"]["inventory"][0]["item"];
        const auto& original_bag = original["components"]["inventory"][0]["item"];
        copied_bag["object"]["uuid"] = original_bag["object"]["uuid"];
        copied_bag["components"]["inventory"][0]["item"]["object"]["uuid"] = original_bag["components"]["inventory"][0]["item"]["object"]["uuid"];
        EXPECT_EQ(archive, original);
        std::vector<WorkspaceAreaMemberArchive> after;
        ASSERT_TRUE(capture_workspace_area_members(objects, world, staging, selected, after, error)) << error;
        EXPECT_EQ(after, captured);
        EXPECT_EQ(objects.components().find_spatial(creature->handle())->position, glm::vec3{0});
        // A late policy failure destroys its newly loaded subtree and preserves
        // the earlier successful output token, which still owns its copies.
        area->width = 0;
        EXPECT_FALSE(prepare_workspace_area_duplicates(objects, world, staging, captured, copies, error));
        EXPECT_EQ(objects.object_count(), count + 3);
        EXPECT_EQ(copies.operations(), record);
        EXPECT_TRUE(objects.valid(copies.roots()[0]));
        EXPECT_FALSE(prepare_workspace_area_duplicates(objects, world, staging, {}, copies, error));
        const std::array repeated{captured[0], captured[0]};
        EXPECT_FALSE(prepare_workspace_area_duplicates(objects, world, staging, repeated, copies, error));
        auto oversized = captured;
        oversized[0].bytes.resize(workspace_operation_limit + 1, ' ');
        EXPECT_FALSE(prepare_workspace_area_duplicates(objects, world, staging, oversized, copies, error));
        auto stale = captured;
        ++stale[0].membership_revision;
        EXPECT_FALSE(prepare_workspace_area_duplicates(objects, world, staging, stale, copies, error));
        EXPECT_EQ(objects.object_count(), count + 3);
    }
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(objects.tag_count(), tags);
    EXPECT_EQ(area->creatures.size(), 1u);
}

TEST_F(WorkspaceCheckpoints, DuplicatePreparationKeepsSelectionOrderAndTransfersToMembership)
{
    auto& objects = kernel::objects();
    area->width = area->height = 1;
    area->tiles.resize(1);
    source["width"] = source["height"] = 1;
    source["tiles"] = Json::array({area->tiles[0].to_json()});
    auto* loose = make<Item>("loose", "42345678-1234-4234-8234-123456789abc");
    area->items.push_back(loose);
    ASSERT_TRUE(objects.components().set_area(loose->handle(), area->handle().id));
    ASSERT_TRUE(objects.components().set_position(loose->handle(), glm::vec3{0}));
    ASSERT_TRUE(objects.components().set_area(creature->handle(), area->handle().id));
    ASSERT_TRUE(objects.components().set_position(creature->handle(), glm::vec3{0}));
    Json item_archive;
    ASSERT_TRUE(object_to_component_propset_json(loose, item_archive, &kernel::runtime(), SerializationProfile::instance));
    source["items"] = Json::array({item_archive});
    prepare();
    const std::array selected{loose->handle(), creature->handle()};
    std::vector<WorkspaceAreaMemberArchive> captured;
    ASSERT_TRUE(capture_workspace_area_members(objects, world, staging, selected, captured, error)) << error;
    PreparedWorkspaceInsertions copies;
    ASSERT_TRUE(prepare_workspace_area_duplicates(objects, world, staging, captured, copies, error)) << error;
    ASSERT_EQ(copies.roots().size(), 2u);
    EXPECT_EQ(copies.selection()[0], copies.roots()[1]);
    EXPECT_EQ(copies.selection()[1], copies.roots()[0]);
    std::vector<PreparedAreaMemberships> native;
    ASSERT_TRUE(prepare_workspace_area_restorations(objects, world, identities, copies.operations(), copies.roots(), native, error)) << error;
    ASSERT_EQ(native.size(), 1u);
    const auto first = copies.selection()[0], second = copies.selection()[1];
    publish_area_memberships(std::move(native[0]));
    copies.release_roots();
    EXPECT_TRUE(copies.roots().empty());
    EXPECT_EQ(area->items.back()->handle(), first);
    EXPECT_EQ(area->creatures.back()->handle(), second);
    EXPECT_EQ(area->items.size(), 2u);
    EXPECT_EQ(area->creatures.size(), 2u);
}

TEST_F(WorkspaceCheckpoints, DuplicatePreparationPreservesEncounterSpawnExtensions)
{
    auto& objects = kernel::objects();
    area->width = area->height = 1;
    area->tiles.resize(1);
    source["width"] = source["height"] = 1;
    source["tiles"] = Json::array({area->tiles[0].to_json()});
    auto* encounter = make<Encounter>("encounter", "52345678-1234-4234-8234-123456789abc");
    area->encounters.push_back(encounter);
    ASSERT_TRUE(objects.components().set_area(encounter->handle(), area->handle().id));
    ASSERT_TRUE(objects.components().set_position(encounter->handle(), glm::vec3{2, 2, 0}));
    const std::array spawns{ObjectSpawnPoint{.position = {3, 3, 0}, .orientation = 0.5f}};
    ASSERT_TRUE(objects.components().set_spawn_points(encounter->handle(), spawns));
    Json archive;
    ASSERT_TRUE(object_to_component_propset_json(encounter, archive, &kernel::runtime(), SerializationProfile::instance));
    archive["components"]["spawn_points"][0]["extension"] = Json::array({"preserve", 3});
    source["encounters"] = Json::array({archive});
    prepare();
    const std::array selected{encounter->handle()};
    std::vector<WorkspaceAreaMemberArchive> captured;
    ASSERT_TRUE(capture_workspace_area_members(objects, world, staging, selected, captured, error)) << error;
    PreparedWorkspaceInsertions copies;
    ASSERT_TRUE(prepare_workspace_area_duplicates(objects, world, staging, captured, copies, error)) << error;
    const auto result = Json::parse(copies.operations().memberships[0].archive);
    auto expected = archive;
    expected["object"]["uuid"] = result["object"]["uuid"];
    expected["components"]["location"]["position"] = Json::array({3.5, 3.5, 0});
    expected["components"]["spawn_points"][0]["position"] = Json::array({4.5, 4.5, 0});
    EXPECT_EQ(result, expected);
    EXPECT_EQ(objects.components().find_geometry(encounter->handle())->spawn_points[0], spawns[0]);
    const auto* geometry = objects.components().find_geometry(copies.roots()[0]);
    ASSERT_NE(geometry, nullptr);
    ASSERT_EQ(geometry->spawn_points.size(), 1u);
    EXPECT_EQ(geometry->spawn_points[0].position, (glm::vec3{4.5f, 4.5f, 0}));
}

TEST_F(WorkspaceCheckpoints, SubtreeMeasurementCountsOwnedNodesAndRejectsOverlapAtomically)
{
    auto& objects = kernel::objects();
    const std::array input{WorkspaceSubtreeChargeSource{creature->handle(), 100, true}};
    std::vector<WorkspaceRetainedSubtree> roots;
    std::vector<ObjectHandle> descendants;
    ASSERT_TRUE(measure_workspace_subtrees(objects, world, input, roots, descendants, error)) << error;
    ASSERT_EQ(roots.size(), 1u);
    EXPECT_EQ(roots[0].root, creature->handle());
    EXPECT_EQ(roots[0].objects, 3u);
    EXPECT_TRUE(roots[0].attached);
    EXPECT_GT(roots[0].bytes, 100u);
    ASSERT_EQ(descendants.size(), 3u);
    EXPECT_TRUE(std::ranges::is_sorted(descendants));
    EXPECT_NE(std::ranges::find(descendants, bag->handle()), descendants.end());
    EXPECT_NE(std::ranges::find(descendants, item->handle()), descendants.end());
    const auto prior_roots = roots;
    const auto prior_descendants = descendants;
    const std::array overlap{input[0], WorkspaceSubtreeChargeSource{bag->handle(), 10, false}};
    EXPECT_FALSE(measure_workspace_subtrees(objects, world, overlap, roots, descendants, error));
    EXPECT_EQ(roots, prior_roots);
    EXPECT_EQ(descendants, prior_descendants);
    auto oversized = input;
    oversized[0].archive_bytes = object_history_bytes_limit + 1;
    EXPECT_FALSE(measure_workspace_subtrees(objects, world, oversized, roots, descendants, error));
    const std::vector<WorkspaceSubtreeChargeSource> too_many(129, input[0]);
    EXPECT_FALSE(measure_workspace_subtrees(objects, world, too_many, roots, descendants, error));
    auto stale = input;
    ++stale[0].root.version;
    EXPECT_FALSE(measure_workspace_subtrees(objects, world, stale, roots, descendants, error));
    EXPECT_EQ(roots, prior_roots);
    EXPECT_EQ(descendants, prior_descendants);
    ASSERT_TRUE(measure_workspace_subtrees(objects, world, {}, roots, descendants, error));
    EXPECT_TRUE(roots.empty());
    EXPECT_TRUE(descendants.empty());
}

TEST_F(WorkspaceCheckpoints, DependenciesValidateWithoutDirtyingTheirSourceDocument)
{
    prepare();
    auto* other = make<Area>("dependency");
    ASSERT_NE(other, nullptr);
    additional_areas.push_back(other);
    auto* dependency = make<Item>("dependency_item", "42345678-1234-4234-8234-123456789abc");
    ASSERT_NE(dependency, nullptr);
    other->items.push_back(dependency);
    field(dependency->handle(), stats, "charges", smalls::Value::make_int(5));
    Json document;
    serialize(other, document);
    const auto other_bytes = document.dump();
    constexpr std::string_view other_path = "shared/areas/dependency.caf.json";
    const WorkspaceIdentitySource source_row{{other->handle(), 2, SerializationProfile::instance}, other_path, other_bytes};
    PreparedWorkspaceIdentities prepared_identities;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&source_row, 1}, prepared_identities, error)) << error;
    std::vector<WorkspaceDocumentIdentities> added_identities(1);
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared_identities), added_identities));
    WorkspaceCheckpointSources added;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&source_row, 1}, added_identities, added, error)) << error;
    identities.push_back(std::move(added_identities.front()));
    ASSERT_TRUE(adopt_workspace_checkpoint_sources(staging, std::move(added), error)) << error;

    auto input = charge();
    WorkspaceObjectTarget target;
    const auto handle = dependency->handle();
    ASSERT_TRUE(identify_workspace_objects(kernel::objects(), world, identities, {&handle, 1}, {&target, 1}, error)) << error;
    input.owners.push_back(target);
    input.dependencies.fields = {{uint32_t(input.owners.size() - 1), 0, 1}};
    input.dependencies.elements = {0};
    input.dependencies.expected.integers = {6};
    PreparedWorkspaceCheckpointUpdates updates;
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, updates, error));
    EXPECT_FALSE(updates.ready());
    std::vector<WorkspaceChange> clean;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({}, staging, clean, error)) << error;
    EXPECT_TRUE(clean.empty());
    input.dependencies.expected.integers[0] = 5;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, input, staging, updates, error)) << error;
    ASSERT_EQ(updates.documents().size(), 1u);
    EXPECT_EQ(updates.documents()[0].path, path);
    field(item->handle(), stats, "charges", smalls::Value::make_int(9));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(updates)));
    auto expected = source;
    nested(expected)[std::string{stats}]["charges"] = 9;
    EXPECT_EQ(encode(), expected);
    const std::array<std::string_view, 1> read_only{other_path};
    ASSERT_TRUE(discard_workspace_checkpoint_sources(staging, read_only, error)) << error;
    EXPECT_EQ(staging.size(), 1u);
    Json preserved;
    serialize(other, preserved);
    EXPECT_EQ(preserved, document);
}

TEST_F(WorkspacePreparedCheckpoints, NativeItemVisualsRoundtripUndoReplayAndCheckpointJson)
{
    field(item->handle(), stats, "base_item", smalls::Value::make_int(16)); // Armor: supports model_colors, model_parts[0..18], part_colors[0..113].
    nested(source)[std::string{stats}]["base_item"] = 16;
    auto* visuals = kernel::objects().components().get_or_create_item_visuals(item->handle());
    ASSERT_NE(visuals, nullptr);
    visuals->model_colors[2] = 11;
    visuals->model_parts[5] = 1;
    visuals->part_colors[17] = 255;
    // Refresh source JSON so item_visuals starts with these initial values while preserving fixture extensions.
    nested(source)["components"]["item_visuals"] = kernel::objects().components().item_visuals_to_json(item->handle());
    prime();

    const smalls::PropsetViewDefinition view{"checkpoint_fields", {{std::string{stats}, "charges"}}};
    const std::array assignments{
        smalls::PropsetAssignmentDefinition{std::string{stats}, "charges"},
        smalls::PropsetAssignmentDefinition{std::string{smalls::item_visuals_schema_name}, "model_colors", 0, 255},
        smalls::PropsetAssignmentDefinition{std::string{smalls::item_visuals_schema_name}, "model_parts", 0, 65535},
        smalls::PropsetAssignmentDefinition{std::string{smalls::item_visuals_schema_name}, "part_colors", 0, 255}};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), world, 2, {&view, 1}, compiled, error, {}, assignments)) << error;
    propsets = compiled.fields();
    // RNPS v11 roundtrip with native item visual schema.
    std::string encoded_manifest;
    ASSERT_TRUE(encode_propset_manifests({&propsets.manifest(), 1}, {&encoded_manifest, 1}, error)) << error;
    PropsetManifest decoded_manifest;
    std::string_view manifest_view{encoded_manifest};
    ASSERT_TRUE(decode_propset_manifests({&manifest_view, 1}, {&decoded_manifest, 1}, error)) << error;
    EXPECT_EQ(decoded_manifest, propsets.manifest());

    ASSERT_TRUE(declare_text_assignments(kernel::runtime(), world, 2, {}, texts, error)) << error;
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), propsets, {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error)) << error;

    auto before_json = encode();
    const std::array selected{
        request(item->handle(), smalls::item_visuals_schema_name, "model_colors", 2, 1),
        request(item->handle(), smalls::item_visuals_schema_name, "model_parts", 5, 1),
        request(item->handle(), smalls::item_visuals_schema_name, "part_colors", 17, 1)};
    auto batch = capture(selected);
    ASSERT_EQ(batch.propsets.expected.integers, (std::vector<int32_t>{11, 1, 255}));
    // Out-of-range color (> 255) must reject atomically.
    batch.propsets.desired.integers = {256, 2, 12};
    PreparedObjectAssignments native;
    EXPECT_FALSE(prepare_native(batch, native));
    EXPECT_FALSE(native.ready());

    batch.propsets.desired.integers = {88, 2, 15};
    ASSERT_TRUE(prepare_native(batch, native)) << error;
    const auto op = recorded(native);
    // RNOP encode/decode roundtrip (no new journal version).
    std::string encoded_op;
    ASSERT_TRUE(encode_workspace_operations({&op, 1}, {&encoded_op, 1}, error)) << error;
    WorkspaceObjectOperations decoded_op;
    std::string_view op_view{encoded_op};
    ASSERT_TRUE(decode_workspace_operations({&op_view, 1}, {&decoded_op, 1}, error)) << error;
    EXPECT_EQ(decoded_op, op);

    PreparedWorkspaceCheckpointUpdates prepared_checkpoint;
    ASSERT_TRUE(update(op, prepared_checkpoint)) << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(native), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared_checkpoint)));

    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->model_colors[2], 88u);
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->model_parts[5], 2u);
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->part_colors[17], 15u);
    auto after_json = encode();
    auto expected_after = before_json;
    nested(expected_after)["components"]["item_visuals"] = kernel::objects().components().item_visuals_to_json(item->handle());
    EXPECT_EQ(after_json, expected_after);
    EXPECT_EQ(nested(after_json)["components"]["item_visuals"]["model_colors"][2], 88);
    EXPECT_EQ(nested(after_json)["components"]["item_visuals"]["model_parts"][5], 2);
    EXPECT_EQ(nested(after_json)["components"]["item_visuals"]["part_colors"][17], 15);

    // Cold checkpoint replay matches live checkpoint output.
    WorkspaceCheckpointSources cold_sources;
    copy_sources(cold_sources);
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, decoded_op, cold_sources, error)) << error;
    EXPECT_EQ(Json::parse(encoded(cold_sources)), after_json);

    // Reverse (undo) restores exact native visual arrays and exact JSON.
    ObjectAssignmentBatch reversed;
    ASSERT_TRUE(reverse_object_assignments(propsets, texts, effects, reversed, error)) << error;
    ASSERT_TRUE(prepare_native(reversed, native)) << error;
    const auto undo_op = recorded(native);
    ASSERT_TRUE(update(undo_op, prepared_checkpoint)) << error;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(native), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared_checkpoint)));
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->model_colors[2], 11u);
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->model_parts[5], 1u);
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->part_colors[17], 255u);
    EXPECT_EQ(encode(), before_json);
    EXPECT_EQ(nested(before_json)["components"]["item_visuals"], kernel::objects().components().item_visuals_to_json(item->handle()));

    // Durable crash replay (prepare_workspace_operations) reapplies decoded_op cleanly.
    const std::array paths{std::string{path}};
    ASSERT_TRUE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), propsets, texts, identities,
        primitive_versions, text_versions, decoded_op, paths, native, error))
        << error;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(native), effects));
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->model_colors[2], 88u);
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->model_parts[5], 2u);
    EXPECT_EQ(kernel::objects().components().find_item_visuals(item->handle())->part_colors[17], 15u);
}

TEST_F(WorkspacePreparedCheckpoints, NativeItemPropertiesRoundtripUndoReplayAndCheckpointJson)
{
    auto* props = kernel::objects().components().get_or_create_item_properties(item->handle());
    ASSERT_NE(props, nullptr);
    props->entries = {
        ItemProperty{.type = 6, .subtype = 0, .cost_table = 2, .cost_value = 1, .param_table = 255, .param_value = 0, .tag = "legacy_tag"},
    };
    nested(source)["components"]["item_properties"] = kernel::objects().components().item_properties_to_json(item->handle());
    prime();

    const smalls::PropsetViewDefinition view{"checkpoint_fields", {{std::string{stats}, "charges"}}};
    const std::array assignments{
        smalls::PropsetAssignmentDefinition{std::string{stats}, "charges"},
        smalls::PropsetAssignmentDefinition{std::string{smalls::item_properties_schema_name}, "entries"}};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), world, 2, {&view, 1}, compiled, error, {}, assignments)) << error;
    propsets = compiled.fields();
    // RNPS manifest roundtrip with native item properties schema.
    std::string encoded_manifest;
    ASSERT_TRUE(encode_propset_manifests({&propsets.manifest(), 1}, {&encoded_manifest, 1}, error)) << error;
    PropsetManifest decoded_manifest;
    std::string_view manifest_view{encoded_manifest};
    ASSERT_TRUE(decode_propset_manifests({&manifest_view, 1}, {&decoded_manifest, 1}, error)) << error;
    EXPECT_EQ(decoded_manifest, propsets.manifest());

    ASSERT_TRUE(declare_text_assignments(kernel::runtime(), world, 2, {}, texts, error)) << error;
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), propsets, {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error)) << error;

    const auto target = request(item->handle(), smalls::item_properties_schema_name, "entries").target;
    const std::array record_grants{target};
    const auto before_json = encode();

    auto batch = capture({});
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), propsets, record_grants, primitive_versions,
        record_grants, batch.records, error))
        << error;
    ASSERT_EQ(batch.records.fields.size(), 1u);
    EXPECT_EQ(batch.records.fields[0].expected.count, 1u);
    EXPECT_EQ(batch.records.fields[0].expected.integers, (std::vector<int32_t>{6, 0, 2, 1, 255, 0}));
    EXPECT_EQ(batch.records.fields[0].expected.strings, (std::vector<std::string>{"legacy_tag"}));

    const auto prepare_records = [&](const ObjectAssignmentBatch& input, PreparedObjectAssignments& output) {
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
            primitive_versions, text_versions, input, output, error, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {},
            ObjectAssignmentOrigin::edit, record_grants);
    };

    // Out-of-range uint16 field (> 65535) and NUL-byte tag reject atomically.
    PreparedObjectAssignments native;
    batch.records.fields[0].desired.total = batch.records.fields[0].desired.count = 1;
    batch.records.fields[0].desired.integers = {65536, 0, 2, 1, 255, 0};
    batch.records.fields[0].desired.strings = {"legacy_tag"};
    EXPECT_FALSE(prepare_records(batch, native));
    EXPECT_FALSE(native.ready());

    batch.records.fields[0].desired.integers = {6, 0, 2, 1, 255, 0};
    batch.records.fields[0].desired.strings = {std::string{"bad\0tag", 7}};
    EXPECT_FALSE(prepare_records(batch, native));
    EXPECT_FALSE(native.ready());

    // Valid edit: replace legacy row with a new row (empty tag) + a second row (column-major).
    batch.records.fields[0].desired.total = batch.records.fields[0].desired.count = 2;
    for (size_t c = 0; c < 6; ++c) {
        batch.records.fields[0].desired.columns[c].offset = static_cast<uint32_t>(c * 2);
    }
    batch.records.fields[0].desired.integers = {
        6,
        12,
        0,
        5,
        2,
        0,
        3,
        0,
        255,
        255,
        0,
        0,
    };
    batch.records.fields[0].desired.strings = {"", ""};
    ASSERT_TRUE(prepare_records(batch, native)) << error;
    const auto op = recorded(native);
    // RNOP encode/decode roundtrip (no new journal version).
    std::string encoded_op;
    ASSERT_TRUE(encode_workspace_operations({&op, 1}, {&encoded_op, 1}, error)) << error;
    WorkspaceObjectOperations decoded_op;
    std::string_view op_view{encoded_op};
    ASSERT_TRUE(decode_workspace_operations({&op_view, 1}, {&decoded_op, 1}, error)) << error;
    EXPECT_EQ(decoded_op, op);

    PreparedWorkspaceCheckpointUpdates prepared_checkpoint;
    ASSERT_TRUE(update(op, prepared_checkpoint)) << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(native), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared_checkpoint)));

    const auto* live_props = kernel::objects().components().find_item_properties(item->handle());
    ASSERT_NE(live_props, nullptr);
    ASSERT_EQ(live_props->entries.size(), 2u);
    EXPECT_EQ(live_props->entries[0].type, 6u);
    EXPECT_EQ(live_props->entries[0].cost_value, 3u);
    EXPECT_EQ(live_props->entries[0].tag, "");
    EXPECT_EQ(live_props->entries[1].type, 12u);
    EXPECT_EQ(live_props->entries[1].subtype, 5u);

    auto after_json = encode();
    auto expected_after = before_json;
    nested(expected_after)["components"]["item_properties"] = kernel::objects().components().item_properties_to_json(item->handle());
    EXPECT_EQ(after_json, expected_after);
    EXPECT_EQ(nested(after_json)["components"]["item_properties"].size(), 2u);
    EXPECT_EQ(nested(after_json)["components"]["item_properties"][0]["type"], 6);
    EXPECT_EQ(nested(after_json)["components"]["item_properties"][0]["cost_value"], 3);
    EXPECT_EQ(nested(after_json)["components"]["item_properties"][1]["type"], 12);
    EXPECT_EQ(nested(after_json)["components"]["item_properties"][1]["subtype"], 5);

    // Cold checkpoint replay matches live checkpoint output.
    WorkspaceCheckpointSources cold_sources;
    copy_sources(cold_sources);
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, decoded_op, cold_sources, error)) << error;
    EXPECT_EQ(Json::parse(encoded(cold_sources)), after_json);

    // Reverse (undo) restores exact legacy row + tag and exact checkpoint JSON.
    ObjectAssignmentBatch reversed;
    ASSERT_TRUE(reverse_object_assignments(propsets, texts, effects, reversed, error)) << error;
    ASSERT_TRUE(prepare_records(reversed, native)) << error;
    const auto undo_op = recorded(native);
    ASSERT_TRUE(update(undo_op, prepared_checkpoint)) << error;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(native), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(staging, std::move(prepared_checkpoint)));
    live_props = kernel::objects().components().find_item_properties(item->handle());
    ASSERT_NE(live_props, nullptr);
    ASSERT_EQ(live_props->entries.size(), 1u);
    EXPECT_EQ(live_props->entries[0].type, 6u);
    EXPECT_EQ(live_props->entries[0].cost_value, 1u);
    EXPECT_EQ(live_props->entries[0].tag, "legacy_tag");
    EXPECT_EQ(encode(), before_json);

    // Durable crash replay (prepare_workspace_operations) reapplies decoded_op cleanly.
    const std::array paths{std::string{path}};
    ASSERT_TRUE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), propsets, texts, identities,
        primitive_versions, text_versions, decoded_op, paths, native, error))
        << error;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(native), effects));
    live_props = kernel::objects().components().find_item_properties(item->handle());
    ASSERT_NE(live_props, nullptr);
    ASSERT_EQ(live_props->entries.size(), 2u);
    EXPECT_EQ(live_props->entries[0].cost_value, 3u);
    EXPECT_EQ(live_props->entries[1].type, 12u);
    EXPECT_EQ(live_props->entries[1].subtype, 5u);
}
