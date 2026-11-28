#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/profiles/nwn1/area_gff_ownership.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_graphs.hpp>
#include <nw/server/workspace_insertions.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <nowide/cstdlib.hpp>

#include <algorithm>
#include <stdexcept>

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;
using Collection = WorkspaceCollection;
namespace fs = std::filesystem;
constexpr nwn1::BlueprintGffLimits blueprint_limits{100000, 1024 * 1024, 16 * 1024 * 1024};

class WorkspaceGraphs : public ::testing::Test {
protected:
    std::vector<ObjectHandle> owned;
    std::string error;
    static constexpr uint64_t world = 456;

    void release()
    {
        for (auto handle : owned) {
            auto* object = kernel::objects().get_object_base(handle);
            if (object && object->handle() == handle) { kernel::objects().destroy(handle); }
        }
        owned.clear();
    }
    void TearDown() override { release(); }
    template <typename T>
    T* make(std::string_view resref)
    {
        auto* object = kernel::objects().make<T>();
        object->resref = Resref{resref};
        return object;
    }
    Item* add_item(Inventory& inventory, std::string_view ref, uint16_t x = 0, uint16_t y = 0, bool infinite = false)
    {
        auto* item = make<Item>(ref);
        inventory.items.push_back({infinite, x, y, item->handle()});
        return item;
    }
    Area* area()
    {
        auto* root = make<Area>("area");
        owned.push_back(root->handle());
        auto* creature = make<Creature>("creature");
        root->creatures.push_back(creature);
        auto* bag = add_item(creature->inventory(), "bag", 2, 3);
        add_item(bag->inventory(), "contents", 1, 1);
        auto* boots = make<Item>("boots");
        creature->equipment.equips[2] = boots->handle();
        root->doors.push_back(make<Door>("door"));
        root->encounters.push_back(make<Encounter>("encounter"));
        root->items.push_back(make<Item>("placed_item"));
        auto* placeable = make<Placeable>("placeable");
        root->placeables.push_back(placeable);
        add_item(placeable->inventory(), "chest_contents", 4, 8);
        root->sounds.push_back(make<Sound>("sound"));
        auto* store = make<Store>("store");
        root->stores.push_back(store);
        add_item(store->inventory().armor, "armor", 2, 8, true);
        add_item(store->inventory().miscellaneous, "misc", 3, 4);
        add_item(store->inventory().potions, "potion", 0, 9);
        add_item(store->inventory().rings, "ring", 0, 2, true);
        add_item(store->inventory().weapons, "weapon", 1, 2);
        root->triggers.push_back(make<Trigger>("trigger"));
        root->waypoints.push_back(make<Waypoint>("waypoint"));
        return root;
    }
    std::vector<WorkspaceGraph> collect(ObjectHandle root, SerializationProfile profile = SerializationProfile::instance)
    {
        const WorkspaceGraphRoot input{root, 10, profile};
        std::vector<WorkspaceGraph> result;
        if (!collect_workspace_graphs(kernel::objects(), world, std::span{&input, 1}, result, error)) { throw std::runtime_error(error); }
        return result;
    }
    Json snapshot(const Area* root)
    {
        Json result;
        serialize(root, result);
        return result;
    }
    bool check(const std::vector<WorkspaceGraph>& graphs, const Json& json)
    {
        return check_workspace_snapshot_graphs(world, graphs, std::span{&json, 1}, error);
    }
    bool count_blueprints(std::span<const std::vector<uint32_t>> references, std::span<const uint32_t> roots,
        std::span<WorkspaceBlueprintCount> output, std::string& diagnostic)
    {
        const std::vector<WorkspaceBlueprintCost> costs(references.size(), {1});
        return count_workspace_blueprint_objects(references, costs, roots, output, diagnostic);
    }
};

TEST_F(WorkspaceGraphs, PlacementDropsPreserveArchivesReindexAndConsumeFailedPreviews)
{
    auto* parent = area();
    parent->width = parent->height = 2;
    parent->tiles.resize(4);
    auto& objects = kernel::objects();
    auto& components = objects.components();
    const ObjectSpawnPoint spawn{.position = {1, 2, 0}, .orientation = 0.75f};
    ASSERT_TRUE(components.set_spawn_points(parent->encounters[0]->handle(), {&spawn, 1}));
    const std::array source_objects{parent->items[0]->handle(), parent->encounters[0]->handle()};
    std::array<Json, 2> sources, copied;
    for (size_t i = 0; i < sources.size(); ++i) {
        ASSERT_TRUE(object_to_component_propset_json(objects.get_object_base(source_objects[i]), sources[i],
            &kernel::runtime(), SerializationProfile::instance));
        sources[i]["object"]["uuid"] = i ? "22345678-1234-4234-8234-123456789abc" : "12345678-1234-4234-8234-123456789abc";
        sources[i]["object"]["extension"] = {{"custom", i}, {"nested", {"keep", "this"}}};
    }
    const std::array original_inputs{WorkspaceInstanceSource{&sources[0], ObjectType::item}, WorkspaceInstanceSource{&sources[1], ObjectType::encounter}};
    ASSERT_TRUE(copy_workspace_instance_archives(original_inputs, copied, error)) << error;
    const std::array inputs{WorkspaceInstanceSource{&copied[0], ObjectType::item}, WorkspaceInstanceSource{&copied[1], ObjectType::encounter}};
    PreparedWorkspaceInsertions preview, prepared;
    ViewObjectRows visual;
    const auto prepare = [&] { return prepare_workspace_placement_previews(objects, world, parent->handle(), "areas/area.caf.json", inputs, preview, visual, error); };
    ASSERT_TRUE(prepare()) << error;
    const auto selection = std::vector<ObjectHandle>{preview.selection().begin(), preview.selection().end()};
    std::array<ObjectSpatialState, 2> poses;
    for (size_t i = 0; i < poses.size(); ++i) {
        poses[i] = {.owner = selection[i], .area = parent->handle().id, .position = {float(i + 4), 5, 0}, .orientation = {0, 1, 0}, .scale = {2, 2, 2}};
    }
    // Another insertion after capture changes the current tail without changing
    // the preview source; drop preparation must not reuse its provisional index.
    parent->items.push_back(make<Item>("later_item"));
    const auto count = objects.object_count();
    AdmissionFailure failure;
    const std::array polygon{glm::vec3{0, 0, 0}, glm::vec3{1, 0, 0}, glm::vec3{0, 1, 0}};
    const std::array<std::span<const glm::vec3>, 2> points{{{}, polygon}};
    ASSERT_TRUE(prepare_workspace_placement_drops(objects, world, parent->handle(), "areas/area.caf.json", poses,
        std::move(preview), prepared, error, &failure, points))
        << error;
    EXPECT_EQ(failure, AdmissionFailure::none);
    EXPECT_TRUE(preview.roots().empty());
    EXPECT_TRUE(std::ranges::equal(prepared.selection(), selection));
    EXPECT_EQ(objects.object_count(), count);
    ASSERT_EQ(prepared.operations().memberships.size(), 2u);
    const auto saved = prepared.operations();
    for (const auto& row : saved.memberships) {
        const size_t source = row.type == ObjectType::item ? 0 : 1;
        auto expected = copied[source];
        expected["components"]["location"]["position"] = {poses[source].position.x, poses[source].position.y, poses[source].position.z};
        expected["components"]["location"]["orientation"] = {0, 1, 0};
        expected["components"]["scale"] = {2, 2, 2};
        if (source == 1) { expected["components"]["geometry"] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}; }
        if (source == 1) {
            const auto translated = spawn.position + poses[1].position;
            expected["components"]["spawn_points"][0]["position"] = {translated.x, translated.y, translated.z};
        }
        EXPECT_EQ(Json::parse(row.archive), expected);
        EXPECT_EQ(row.index, source == 0 ? 2u : 1u);
    }
    EXPECT_EQ(parent->items.size(), 2u);
    EXPECT_EQ(parent->encounters.size(), 1u);
    for (const auto owner : selection) {
        EXPECT_EQ(components.find_spatial(owner)->area, object_invalid);
    }
    // A separately owned valid output survives rejection, while every new
    // detached root in the consumed token is released.
    ASSERT_TRUE(copy_workspace_instance_archives(original_inputs, copied, error)) << error;
    ASSERT_TRUE(prepare()) << error;
    const auto failed_roots = std::vector<ObjectHandle>{preview.selection().begin(), preview.selection().end()};
    for (size_t i = 0; i < poses.size(); ++i) {
        poses[i].owner = failed_roots[i];
    }
    poses[1].position.x = -1;
    EXPECT_FALSE(prepare_workspace_placement_drops(objects, world, parent->handle(), "areas/area.caf.json", poses,
        std::move(preview), prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_TRUE(preview.roots().empty());
    for (const auto owner : failed_roots) {
        EXPECT_FALSE(objects.valid(owner));
    }
    EXPECT_EQ(prepared.operations(), saved);
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(parent->items.size(), 2u);
}

TEST_F(WorkspaceGraphs, BlueprintInstanceCompositionPreservesAllPlacedKindsAndRejectsMalformedSources)
{
    auto* parent = area();
    const std::array handles{parent->creatures[0]->handle(), parent->doors[0]->handle(),
        parent->encounters[0]->handle(), parent->items[0]->handle(), parent->placeables[0]->handle(),
        parent->sounds[0]->handle(), parent->stores[0]->handle(), parent->triggers[0]->handle(), parent->waypoints[0]->handle()};
    std::vector<Json> preview_sources;
    for (const auto handle : handles) {
        SCOPED_TRACE(static_cast<int>(handle.type));
        const auto graphs = collect(handle, SerializationProfile::blueprint);
        const auto& graph = graphs[0];
        Json instance;
        ASSERT_TRUE(object_to_component_propset_json(kernel::objects().get_object_base(handle), instance,
            &kernel::runtime(), SerializationProfile::instance));
        std::vector<Json> sources(graph.nodes.size());
        std::vector<std::string> paths(graph.nodes.size());
        std::vector<WorkspaceBlueprintSource> inputs;
        for (size_t i = 0; i < graph.nodes.size(); ++i) {
            auto* object = kernel::objects().get_object_base(graph.nodes[i].object);
            ASSERT_TRUE(object_to_component_propset_json(object, sources[i], &kernel::runtime(), SerializationProfile::blueprint));
            sources[i]["object"]["extension"] = {{"node", i}, {"uuid", "untouched extension"}};
            paths[i] = std::string{object->resref.view()} + ".uti.json";
            inputs.push_back({&sources[i], static_cast<ObjectType>(object->handle().type), paths[i]});
        }
        // Blueprint location/scale are ignored by native loading; they must not
        // replace the actual instance defaults during composition either.
        sources[0]["components"]["location"] = "ignored blueprint location";
        sources[0]["components"]["scale"] = "ignored blueprint scale";
        if (handle.type == ObjectType::creature) {
            sources[0]["components"]["equipment"][equip_index_to_string(static_cast<EquipIndex>(0))] = "";
        }
        const auto saved_sources = sources;
        const WorkspaceBlueprintInstanceSource request{&graph, &instance, inputs};
        Json composed;
        ASSERT_TRUE(compose_workspace_blueprint_instances(world, {&request, 1}, {&composed, 1}, error)) << error;
        EXPECT_EQ(sources, saved_sources);
        EXPECT_EQ(composed["components"]["location"], instance["components"]["location"]);
        EXPECT_EQ(composed["components"].contains("scale"), instance["components"].contains("scale"));
        std::vector<Json*> values;
        ASSERT_TRUE(nw::server::detail::collect_workspace_snapshot_objects(world, graph, composed, values, error)) << error;
        ASSERT_EQ(values.size(), graph.nodes.size());
        for (size_t i = 0; i < values.size(); ++i) {
            EXPECT_EQ(values[i]->at("object").at("extension"), sources[i].at("object").at("extension"));
        }
        const WorkspaceInstanceSource identity_source{&composed, static_cast<ObjectType>(handle.type)};
        std::vector<uuids::uuid> identities;
        ASSERT_TRUE(read_workspace_instance_identities({&identity_source, 1}, {&identities, 1}, error)) << error;
        EXPECT_EQ(identities.size(), graph.nodes.size());
        const auto count = kernel::objects().object_count();
        {
            PreparedWorkspaceInsertions preview;
            ViewObjectRows visuals;
            ASSERT_TRUE(prepare_workspace_placement_previews(kernel::objects(), world, parent->handle(),
                "shared/areas/area.caf.json", {&identity_source, 1}, preview, visuals, error))
                << error;
            ASSERT_EQ(preview.selection().size(), 1u);
            ASSERT_EQ(visuals.objects.size(), 1u);
            EXPECT_EQ(visuals.objects[0].object, preview.selection()[0]);
            EXPECT_EQ(preview.selection()[0].type, handle.type);
            EXPECT_EQ(kernel::objects().object_count(), count + graph.nodes.size());
            EXPECT_EQ(kernel::objects().components().find_spatial(preview.selection()[0])->area, object_invalid);
        }
        EXPECT_EQ(kernel::objects().object_count(), count);
        const auto saved = composed;
        preview_sources.push_back(composed);
        sources[0]["object"]["padding"] = std::string(workspace_operation_limit, 'x');
        EXPECT_FALSE(compose_workspace_blueprint_instances(world, {&request, 1}, {&composed, 1}, error));
        EXPECT_EQ(composed, saved);
        sources[0] = saved_sources[0];
        if (handle.type == ObjectType::creature) {
            sources[0]["components"]["equipment"]["unknown_slot"] = "";
            EXPECT_FALSE(compose_workspace_blueprint_instances(world, {&request, 1}, {&composed, 1}, error));
            EXPECT_EQ(composed, saved);
            sources[0] = saved_sources[0];
        }
        if (handle.type == ObjectType::item || handle.type == ObjectType::creature || handle.type == ObjectType::placeable) {
            sources[0]["components"]["inventory"].push_back({{"item", "missing"}, {"position", {0, 0}}});
            EXPECT_FALSE(compose_workspace_blueprint_instances(world, {&request, 1}, {&composed, 1}, error));
            EXPECT_EQ(composed, saved);
        }
    }
    // Source order differs deliberately from the durable typed-collection order.
    const std::array<size_t, 4> order{8, 3, 0, 5};
    std::vector<WorkspaceInstanceSource> selected;
    for (const auto index : order) {
        selected.push_back({&preview_sources[index], static_cast<ObjectType>(handles[index].type)});
    }
    const auto count = kernel::objects().object_count();
    {
        PreparedWorkspaceInsertions preview;
        ViewObjectRows visuals;
        ASSERT_TRUE(prepare_workspace_placement_previews(kernel::objects(), world, parent->handle(),
            "shared/areas/area.caf.json", selected, preview, visuals, error))
            << error;
        ASSERT_EQ(preview.selection().size(), order.size());
        ASSERT_EQ(visuals.objects.size(), order.size());
        for (size_t i = 0; i < order.size(); ++i) {
            EXPECT_EQ(preview.selection()[i].type, handles[order[i]].type);
            EXPECT_EQ(visuals.objects[i].object, preview.selection()[i]);
        }
        EXPECT_TRUE(std::ranges::is_sorted(preview.operations().memberships, {}, &WorkspaceMembershipOperation::collection));
        const auto retained_count = kernel::objects().object_count();
        const auto before_visuals = visuals;
        const auto before_roots = std::vector<ObjectHandle>(preview.roots().begin(), preview.roots().end());
        selected.push_back(selected[0]);
        EXPECT_FALSE(prepare_workspace_placement_previews(kernel::objects(), world, parent->handle(),
            "shared/areas/area.caf.json", selected, preview, visuals, error));
        selected.pop_back();
        EXPECT_FALSE(prepare_workspace_placement_previews(kernel::objects(), world, parent->handle(),
            "../outside.caf.json", selected, preview, visuals, error));
        EXPECT_FALSE(prepare_workspace_placement_previews(kernel::objects(), world, handles[0],
            "shared/areas/area.caf.json", selected, preview, visuals, error));
        selected[1].value = nullptr;
        EXPECT_FALSE(prepare_workspace_placement_previews(kernel::objects(), world, parent->handle(),
            "shared/areas/area.caf.json", selected, preview, visuals, error));
        EXPECT_TRUE(std::ranges::equal(preview.roots(), before_roots));
        EXPECT_EQ(visuals, before_visuals);
        EXPECT_EQ(kernel::objects().object_count(), retained_count);
        EXPECT_EQ(parent->creatures.size(), 1u);
        EXPECT_EQ(parent->items.size(), 1u);
        EXPECT_EQ(parent->sounds.size(), 1u);
        EXPECT_EQ(parent->waypoints.size(), 1u);
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(WorkspaceGraphs, ModuleSnapshotsKeepAreaReferencesOutsideTheOwnershipGraph)
{
    auto* root = make<Module>("module");
    owned.push_back(root->handle());
    root->areas = Vector<Resref>{Resref{"start"}, Resref{"other"}};
    auto graphs = collect(root->handle());
    ASSERT_EQ(graphs.size(), 1u);
    ASSERT_EQ(graphs[0].nodes.size(), 1u);
    EXPECT_EQ(graphs[0].nodes[0].object, root->handle());
    Json json;
    ASSERT_TRUE(Module::serialize(root, json));
    json["custom_metadata"] = "preserved";
    const auto original = json;
    EXPECT_TRUE(check(graphs, json)) << error;
    EXPECT_EQ(json, original);
    EXPECT_FALSE(json.contains("object"));

    auto* loaded_area = area();
    root->areas = Vector<Area*>{loaded_area};
    const auto loaded_graphs = collect(root->handle());
    ASSERT_EQ(loaded_graphs[0].nodes.size(), 1u);
    EXPECT_EQ(loaded_graphs[0].nodes[0].object, root->handle());
    // Restore references: the fixture owns and releases the Area separately.
    root->areas = Vector<Resref>{Resref{"start"}, Resref{"other"}};

    for (const auto& invalid : {Json{{"$type", "CAF"}, {"$version", 1}, {"areas", Json::array()}},
             Json{{"$type", "IFO"}, {"$version", 2}, {"areas", Json::array()}},
             Json{{"$type", "IFO"}, {"$version", 1.5}, {"areas", Json::array()}},
             Json{{"$type", "IFO"}, {"$version", 1}, {"areas", Json::array({Json::object()})}}}) {
        EXPECT_FALSE(check(graphs, invalid));
    }
    const WorkspaceGraphRoot input{root->handle(), 10, SerializationProfile::blueprint};
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&input, 1}, graphs, error));
    ASSERT_EQ(graphs.size(), 1u);
    EXPECT_EQ(graphs[0].profile, SerializationProfile::instance);
    EXPECT_EQ(graphs[0].nodes.size(), 1u);
}

TEST_F(WorkspaceGraphs, AllAreaCollectionsNestedItemsAndStoreMetadataAreBound)
{
    auto* root = area();
    const auto count = kernel::objects().object_count();
    auto graphs = collect(root->handle());
    ASSERT_EQ(graphs.size(), 1u);
    ASSERT_EQ(graphs[0].nodes.size(), 19u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto json = snapshot(root);
    ASSERT_TRUE(check(graphs, json)) << error;
    for (size_t i = 1; i <= 9; ++i) {
        EXPECT_EQ(graphs[0].nodes[i].parent, 0u);
        EXPECT_EQ(graphs[0].nodes[i].collection, static_cast<Collection>(i));
    }
    const auto bag = std::ranges::find(graphs[0].nodes, Resref{"bag"}, &WorkspaceGraphNode::resref);
    ASSERT_NE(bag, graphs[0].nodes.end());
    EXPECT_EQ(bag->x, 2);
    EXPECT_EQ(bag->y, 3);
    const auto contents = std::ranges::find(graphs[0].nodes, Resref{"contents"}, &WorkspaceGraphNode::resref);
    ASSERT_NE(contents, graphs[0].nodes.end());
    EXPECT_EQ(contents->parent, bag - graphs[0].nodes.begin());
    EXPECT_TRUE(std::ranges::none_of(graphs[0].nodes, &WorkspaceGraphNode::reference));
}

TEST_F(WorkspaceGraphs, BlueprintRuntimeReferencesRemainDistinctFromAuthoredInlineItems)
{
    auto* root = kernel::objects().load_file<Creature>(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/drorry.utc.json");
    ASSERT_NE(root, nullptr);
    owned.push_back(root->handle());
    auto graphs = collect(root->handle(), SerializationProfile::blueprint);
    ASSERT_EQ(graphs.size(), 1u);
    ASSERT_EQ(graphs[0].nodes.size(), 9u);
    EXPECT_FALSE(graphs[0].nodes[0].reference);
    for (size_t i = 1; i < graphs[0].nodes.size(); ++i) {
        EXPECT_TRUE(graphs[0].nodes[i].reference);
        EXPECT_EQ(graphs[0].nodes[i].object.type, ObjectType::item);
    }
    Json expanded, authored;
    ASSERT_TRUE(serialize(root, expanded, SerializationProfile::instance));
    ASSERT_TRUE(serialize(root, authored, SerializationProfile::blueprint));
    ASSERT_TRUE(check(graphs, expanded)) << error;
    EXPECT_FALSE(check(graphs, authored)); // The replica needs complete instance state.
    auto* replica = kernel::objects().load_instance<Creature>(expanded);
    ASSERT_NE(replica, nullptr);
    owned.push_back(replica->handle());
    WorkspaceReplicaMap map;
    const auto local = replica->handle();
    ASSERT_TRUE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error)) << error;
    EXPECT_EQ(map.objects.size(), 9u);
    Json after;
    ASSERT_TRUE(serialize(root, after, SerializationProfile::blueprint));
    EXPECT_EQ(authored, after); // Collection/mapping never expands the authored source.
}

TEST_F(WorkspaceGraphs, StandaloneGffBlueprintBatchPreservesExpandedOwnership)
{
    auto& objects = kernel::objects();
    const auto initial_count = objects.object_count();
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    std::vector<WorkspaceGraphRoot> input;
    std::vector<Json> snapshots;
    std::vector<std::vector<Resref>> references;
    const auto append = [&]<typename T>(const char* filename) {
        SCOPED_TRACE(filename);
        const auto before = objects.object_count();
        Gff gff{base / filename};
        const nwn1::BlueprintGffSource legacy{&gff, filename};
        std::vector<Resref> legacy_references;
        auto limits = blueprint_limits;
        ASSERT_TRUE(nwn1::read_blueprint_gff_references(std::span{&legacy, 1}, limits, std::span{&legacy_references, 1}, error)) << error;
        EXPECT_EQ(objects.object_count(), before);
        auto* root = objects.load_file<T>(base / filename);
        ASSERT_NE(root, nullptr);
        owned.push_back(root->handle());
        input.push_back({root->handle(), static_cast<uint32_t>(input.size() + 1), SerializationProfile::blueprint});
        ASSERT_TRUE(serialize(root, snapshots.emplace_back(), SerializationProfile::instance));
        Json authored;
        ASSERT_TRUE(serialize(root, authored, SerializationProfile::blueprint));
        const WorkspaceBlueprintSource source{&authored, T::object_type, filename};
        std::vector<Resref> native_references;
        const auto loaded = objects.object_count();
        ASSERT_TRUE(read_workspace_blueprint_references(std::span{&source, 1}, std::span{&native_references, 1}, error)) << error;
        EXPECT_EQ(objects.object_count(), loaded);
        EXPECT_EQ(native_references, legacy_references);
        references.push_back(std::move(native_references));
    };
    append.operator()<Creature>("nw_chicken.utc");
    append.operator()<Door>("door_ttr_002.utd");
    append.operator()<Encounter>("boundelementallo.ute");
    append.operator()<Item>("cloth028.uti");
    append.operator()<Placeable>("arrowcorpse001.utp");
    append.operator()<Sound>("blue_bell.uts");
    append.operator()<Store>("storethief002.utm");
    append.operator()<Trigger>("pl_spray_sewage.utt");
    append.operator()<Waypoint>("wp_behexit001.utw");
    ASSERT_EQ(input.size(), 9u);

    auto* empty_area = make<Area>("area");
    owned.push_back(empty_area->handle());
    input.push_back({empty_area->handle(), 10, SerializationProfile::instance});
    snapshots.push_back(snapshot(empty_area));
    const auto loaded_count = objects.object_count();
    std::vector<WorkspaceGraph> graphs;
    ASSERT_TRUE(collect_workspace_graphs(objects, world, input, graphs, error)) << error;
    ASSERT_EQ(graphs.size(), input.size());
    size_t nodes = 0;
    for (size_t i = 0; i < graphs.size(); ++i) {
        const auto& graph = graphs[i];
        EXPECT_EQ(graph.document, input[i].document);
        EXPECT_EQ(graph.nodes[0].object, input[i].object);
        EXPECT_FALSE(graph.nodes[0].reference);
        std::vector<Resref> direct;
        for (size_t n = 1; n < graph.nodes.size(); ++n) {
            EXPECT_TRUE(graph.nodes[n].reference);
            EXPECT_EQ(graph.nodes[n].object.type, ObjectType::item);
            if (!graph.nodes[n].parent) { direct.push_back(graph.nodes[n].resref); }
        }
        if (i < references.size()) { EXPECT_EQ(direct, references[i]); }
        nodes += graph.nodes.size();
    }
    EXPECT_GT(graphs[6].nodes.size(), 1u); // Actual Store stock was materialized.
    EXPECT_EQ(nodes, loaded_count - initial_count);
    ASSERT_TRUE(check_workspace_snapshot_graphs(world, graphs, snapshots, error)) << error;

    // The same native types also occur as instance roots; only provenance changes.
    for (auto& root : input) {
        root.profile = SerializationProfile::instance;
    }
    ASSERT_TRUE(collect_workspace_graphs(objects, world, input, graphs, error)) << error;
    for (const auto& graph : graphs) {
        EXPECT_TRUE(std::ranges::none_of(graph.nodes, &WorkspaceGraphNode::reference));
    }
    ASSERT_TRUE(check_workspace_snapshot_graphs(world, graphs, snapshots, error)) << error;
    EXPECT_EQ(objects.object_count(), loaded_count);
    release();
    EXPECT_EQ(objects.object_count(), initial_count);
}

TEST_F(WorkspaceGraphs, StandaloneContainersPreserveCoordinatesAndRejectSharedOwnership)
{
    auto& objects = kernel::objects();
    const auto initial_count = objects.object_count();
    auto* item = make<Item>("item");
    auto* placeable = make<Placeable>("placeable");
    auto* store = make<Store>("store");
    owned = {item->handle(), placeable->handle(), store->handle()};
    auto* bag = add_item(item->inventory(), "bag", 2, 3);
    auto* leaf = add_item(bag->inventory(), "leaf", 1, 2);
    add_item(placeable->inventory(), "chest_item", 4, 8);
    auto* armor = add_item(store->inventory().armor, "armor", 2, 8, true);
    add_item(armor->inventory(), "armor_child", 1, 1);
    add_item(store->inventory().miscellaneous, "misc", 3, 4);
    add_item(store->inventory().potions, "potion", 0, 9);
    add_item(store->inventory().rings, "ring", 0, 2, true);
    add_item(store->inventory().weapons, "weapon", 1, 2);
    const std::array input{
        WorkspaceGraphRoot{item->handle(), 1, SerializationProfile::blueprint},
        WorkspaceGraphRoot{placeable->handle(), 2, SerializationProfile::blueprint},
        WorkspaceGraphRoot{store->handle(), 3, SerializationProfile::blueprint}};
    std::array<Json, 3> snapshots;
    ASSERT_TRUE(serialize(item, snapshots[0], SerializationProfile::instance));
    ASSERT_TRUE(serialize(placeable, snapshots[1], SerializationProfile::instance));
    ASSERT_TRUE(serialize(store, snapshots[2], SerializationProfile::instance));
    std::vector<WorkspaceGraph> graphs;
    ASSERT_TRUE(collect_workspace_graphs(objects, world, input, graphs, error)) << error;
    ASSERT_EQ(graphs.size(), 3u);
    ASSERT_EQ(graphs[0].nodes.size(), 3u);
    ASSERT_EQ(graphs[1].nodes.size(), 2u);
    ASSERT_EQ(graphs[2].nodes.size(), 7u);
    EXPECT_EQ(graphs[0].nodes[2].object, leaf->handle());
    EXPECT_EQ(graphs[0].nodes[2].parent, 1u);
    EXPECT_TRUE(graphs[0].nodes[2].reference);
    EXPECT_EQ(graphs[0].nodes[1].x, 2);
    EXPECT_EQ(graphs[0].nodes[1].y, 3);
    EXPECT_TRUE(graphs[2].nodes[1].infinite);
    EXPECT_TRUE(graphs[2].nodes[4].infinite);
    EXPECT_EQ(graphs[2].nodes[6].parent, 1u);
    EXPECT_FALSE(graphs[2].nodes[6].infinite);
    ASSERT_TRUE(check_workspace_snapshot_graphs(world, graphs, snapshots, error)) << error;

    auto changed = snapshots;
    changed[2]["components"]["store_inventory"]["armor"][0]["infinite"] = false;
    EXPECT_FALSE(check_workspace_snapshot_graphs(world, graphs, changed, error));
    changed = snapshots;
    changed[0]["components"]["inventory"][0]["item"] = "bag";
    EXPECT_FALSE(check_workspace_snapshot_graphs(world, graphs, changed, error));

    const auto saved = graphs;
    const auto loaded_count = objects.object_count();
    // Sharing a descendant between documents must not publish a partial batch.
    auto& stock = store->inventory().weapons.items;
    stock.push_back({false, 0, 0, leaf->handle()});
    EXPECT_FALSE(collect_workspace_graphs(objects, world, input, graphs, error));
    stock.pop_back();
    ASSERT_EQ(graphs.size(), saved.size());
    for (size_t i = 0; i < graphs.size(); ++i) {
        EXPECT_EQ(graphs[i].nodes, saved[i].nodes);
    }
    EXPECT_NE(error.find("document=3"), std::string::npos) << error;
    EXPECT_EQ(objects.object_count(), loaded_count);
    ASSERT_TRUE(collect_workspace_graphs(objects, world, input, graphs, error)) << error;
    release();
    EXPECT_EQ(objects.object_count(), initial_count);
}

TEST_F(WorkspaceGraphs, StandaloneRootProfilesAndTypesRemainRestricted)
{
    auto* root = make<Item>("item");
    owned.push_back(root->handle());
    auto graphs = collect(root->handle(), SerializationProfile::blueprint);
    const auto saved = graphs;
    Json json;
    ASSERT_TRUE(serialize(root, json, SerializationProfile::instance));
    for (auto profile : {SerializationProfile::any, SerializationProfile::savegame, static_cast<SerializationProfile>(255)}) {
        const WorkspaceGraphRoot input{root->handle(), 10, profile};
        EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&input, 1}, graphs, error));
        EXPECT_EQ(graphs[0].nodes, saved[0].nodes);
        EXPECT_EQ(graphs[0].profile, saved[0].profile);
        auto invalid = saved;
        invalid[0].profile = profile;
        EXPECT_FALSE(check(invalid, json));
    }
    for (auto type : {ObjectType::invalid, ObjectType::module, ObjectType::player, ObjectType::tile,
             ObjectType::projectile, ObjectType::areaofeffect, ObjectType::portal, ObjectType::gui}) {
        auto invalid = saved;
        invalid[0].nodes[0].object.type = type;
        EXPECT_FALSE(check(invalid, json));
    }
    auto* area_root = make<Area>("area");
    owned.push_back(area_root->handle());
    const WorkspaceGraphRoot area_input{area_root->handle(), 20, SerializationProfile::blueprint};
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&area_input, 1}, graphs, error));
    EXPECT_EQ(graphs[0].nodes, saved[0].nodes);
}

TEST_F(WorkspaceGraphs, BlueprintJsonReferencesRejectMalformedOwnershipAtomically)
{
    const auto before = kernel::objects().object_count();
    const Json good = {{"object", {{"resref", "root"}}}, {"components", {{"inventory", Json::array({{{"item", "bag"}, {"position", {2, 3}}}, {{"item", "bag"}, {"position", {4, 5}}}})}, {"equipment", {{"head", "helm"}, {"chest", ""}}}}}};
    std::array<WorkspaceBlueprintSource, 2> input{{{&good, ObjectType::creature, "good.utc"}, {&good, ObjectType::creature, "bad.utc"}}};
    std::array<std::vector<Resref>, 2> output;
    ASSERT_TRUE(read_workspace_blueprint_references(input, output, error)) << error;
    EXPECT_EQ(output[0], (std::vector<Resref>{Resref{"bag"}, Resref{"bag"}, Resref{"helm"}}));
    const auto saved = output;
    for (int variation = 0; variation < 11; ++variation) {
        SCOPED_TRACE(variation);
        auto bad = good;
        auto& components = bad["components"];
        if (variation == 0) { components["inventory"][0]["item"] = Json::object(); }
        if (variation == 1) { components["inventory"][0]["item"] = ""; }
        if (variation == 2) { components["inventory"][0]["item"] = std::string(Resref::maximum_size + 1, 'a'); }
        if (variation == 3) { components["inventory"][0]["item"] = std::string{"bad\0ref", 7}; }
        if (variation == 4) { components["inventory"][0]["position"][0] = -1; }
        if (variation == 5) { components["inventory"][0]["position"][1] = 65536; }
        if (variation == 6) { components["inventory"][0]["position"][1] = 2.5; }
        if (variation == 7) { components["inventory"][0]["infinite"] = true; }
        if (variation == 8) { components["equipment"]["unknown"] = "item"; }
        if (variation == 9) { components.erase("equipment"); }
        if (variation == 10) { components["store_inventory"] = Json::object(); }
        input[1].value = &bad;
        EXPECT_FALSE(read_workspace_blueprint_references(input, output, error));
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find("bad.utc"), error.npos) << error;
    }
    input[1].value = &good;
    input[1].type = ObjectType::area;
    EXPECT_FALSE(read_workspace_blueprint_references(input, output, error));
    input[1].type = ObjectType::creature;
    input[1].value = nullptr;
    EXPECT_FALSE(read_workspace_blueprint_references(input, output, error));
    EXPECT_EQ(output, saved);
    auto large = good;
    auto& inventory = large["components"]["inventory"];
    inventory = Json::array_t(workspace_binding_limit / workspace_graph_limit + 1, good["components"]["inventory"][0]);
    large["components"]["equipment"] = nullptr;
    std::array<WorkspaceBlueprintSource, workspace_graph_limit> batch;
    batch.fill({&large, ObjectType::creature, "repeated.utc"});
    std::array<std::vector<Resref>, workspace_graph_limit> results;
    EXPECT_FALSE(read_workspace_blueprint_references(batch, results, error));
    EXPECT_NE(error.find("reference count"), error.npos) << error;
    for (const auto& row : results) {
        EXPECT_TRUE(row.empty());
    }
    EXPECT_TRUE(read_workspace_blueprint_references({}, {}, error));
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(WorkspaceGraphs, BlueprintGffReferencesRejectMalformedOwnershipAndBudgets)
{
    const auto before = kernel::objects().object_count();
    GffBuilder builder{"UTC"};
    builder.top.add_field("TemplateResRef", Resref{"root"});
    builder.top.add_list("ItemList").push_back(0).add_field("InventoryRes", Resref{"bag"}).add_field("Repos_PosX", uint16_t{2}).add_field("Repos_Posy", uint16_t{3});
    auto& equipment = builder.top.add_list("Equip_ItemList");
    equipment.push_back(4).add_field("EquippedRes", Resref{});
    equipment.push_back(1).add_field("EquippedRes", Resref{"helm"});
    builder.build();
    ResourceData data;
    data.bytes = builder.to_byte_array();
    Gff gff{std::move(data)};
    std::array input{nwn1::BlueprintGffSource{&gff, "good.utc"}, nwn1::BlueprintGffSource{&gff, "bad.utc"}};
    std::array<std::vector<Resref>, 2> output;
    auto remaining = blueprint_limits;
    ASSERT_TRUE(nwn1::read_blueprint_gff_references(input, remaining, output, error)) << error;
    EXPECT_EQ(remaining.references, blueprint_limits.references - 4);
    EXPECT_LT(remaining.entries, blueprint_limits.entries);
    EXPECT_LT(remaining.payload_bytes, blueprint_limits.payload_bytes);
    EXPECT_EQ(output[0], (std::vector<Resref>{Resref{"bag"}, Resref{"helm"}}));
    const auto saved = output;
    const auto rejects = [&](std::string_view message, nwn1::BlueprintGffLimits limits = blueprint_limits) {
        const auto old_limits = limits;
        EXPECT_FALSE(nwn1::read_blueprint_gff_references(input, limits, output, error));
        EXPECT_EQ(limits, old_limits);
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find(message), error.npos) << error;
        EXPECT_EQ(kernel::objects().object_count(), before);
    };
    auto limits = blueprint_limits;
    limits.references = 3; // The second source must reject after the first succeeded.
    rejects("reference budget", limits);
    EXPECT_NE(error.find("bad.utc"), error.npos) << error;
    limits = blueprint_limits;
    limits.entries = 1;
    rejects("table/edge work", limits);
    limits = blueprint_limits;
    limits.payload_bytes = 1;
    rejects("payload budget", limits);
    for (size_t i = 0; i < gff.head_->field_count; ++i) {
        auto& field = gff.fields_[i];
        const auto original = field;
        const auto name = gff.labels_[field.label_idx].view();
        if (name == "Repos_PosX") {
            field.type = SerializationType::int32;
            field.data_or_offset = UINT32_MAX;
            rejects("coordinates");
        } else if (name == "InventoryRes") {
            field.data_or_offset = UINT32_MAX;
            rejects("payload span");
        } else if (name == "Equip_ItemList") {
            auto& child = gff.list_indices_[field.data_or_offset / 4 + 1];
            const auto index = child;
            child = 0;
            rejects("Shared or cyclic");
            child = index;
            const auto id = gff.structs_[index].type;
            gff.structs_[index].type = 1;
            rejects("equipment slot");
            gff.structs_[index].type = id;
        }
        field = original;
    }
    input[1].blueprint = nullptr;
    rejects("Invalid legacy blueprint GFF");
    input[1].blueprint = &gff;
    const auto saved_remaining = remaining;
    EXPECT_TRUE(nwn1::read_blueprint_gff_references({}, remaining, {}, error));
    EXPECT_EQ(remaining, saved_remaining);
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(WorkspaceGraphs, BlueprintGffReferencesNormalizeStoresAndRejectAmbiguousItems)
{
    const auto before = kernel::objects().object_count();
    const auto read = [&](GffBuilder& builder, std::vector<Resref>& output) {
        builder.build();
        ResourceData data;
        data.bytes = builder.to_byte_array();
        Gff gff{std::move(data)};
        const nwn1::BlueprintGffSource input{&gff, "generated-blueprint"};
        auto limits = blueprint_limits;
        return nwn1::read_blueprint_gff_references(std::span{&input, 1}, limits, std::span{&output, 1}, error);
    };
    GffBuilder good{"UTM"};
    good.top.add_field("ResRef", Resref{"store"});
    auto& buckets = good.top.add_list("StoreList");
    for (uint32_t i : {4, 2, 1, 3, 0}) {
        buckets.push_back(i).add_list("ItemList").push_back(0).add_field("InventoryRes", Resref{fmt::format("item_{}", i)}).add_field("Repos_PosX", uint16_t{0}).add_field("Repos_Posy", uint16_t{0});
    }
    std::vector<Resref> output;
    ASSERT_TRUE(read(good, output)) << error;
    EXPECT_EQ(output, (std::vector<Resref>{Resref{"item_0"}, Resref{"item_1"}, Resref{"item_2"}, Resref{"item_3"}, Resref{"item_4"}}));
    const auto saved = output;
    for (int variation = 0; variation < 6; ++variation) {
        SCOPED_TRACE(variation);
        GffBuilder bad{variation < 2 ? "UTM" : "UTI"};
        bad.top.add_field("TemplateResRef", Resref{"root"});
        if (variation < 2) {
            auto& rows = bad.top.add_list("StoreList");
            for (uint32_t i = 0; i < 5; ++i) {
                rows.push_back(i == 4 ? (variation == 0 ? 0 : 99) : i);
            }
        } else {
            auto& item = bad.top.add_list("ItemList").push_back(0).add_field("Repos_PosX", uint16_t{0}).add_field("Repos_Posy", uint16_t{0});
            if (variation == 2) { item.add_field("TemplateResRef", Resref{"inline"}); }
            if (variation == 3) { item.add_field("InventoryRes", Resref{}); }
            if (variation == 4) { item.add_field("InventoryRes", Resref{"item"}).add_field("Infinite", true); }
            if (variation == 5) { item.add_field("InventoryRes", String{"wrong_type"}); }
        }
        EXPECT_FALSE(read(bad, output));
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find("generated-blueprint"), error.npos) << error;
    }
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(WorkspaceGraphs, BlueprintCountsReuseSourceCountsButRetainEveryObjectUse)
{
    const auto before = kernel::objects().object_count();
    const std::array<std::vector<uint32_t>, 4> references{{{1, 1, 2}, {3}, {3}, {}}};
    const std::array<uint32_t, 2> roots{0, 2};
    std::array<WorkspaceBlueprintCount, 2> counts;
    ASSERT_TRUE(count_blueprints(references, roots, counts, error)) << error;
    EXPECT_EQ(counts[0], (WorkspaceBlueprintCount{7, 2, {7}}));
    EXPECT_EQ(counts[1], (WorkspaceBlueprintCount{2, 1, {2}}));
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_TRUE(count_blueprints({}, {}, {}, error));
}

TEST_F(WorkspaceGraphs, BlueprintCountsRejectCyclesMissingSourcesAndInvalidBatches)
{
    const auto before = kernel::objects().object_count();
    const std::array<uint32_t, 1> roots{0};
    std::array<WorkspaceBlueprintCount, 1> output{{{55, 4}}};
    const auto saved = output;
    const std::array<std::vector<std::vector<uint32_t>>, 4> invalid{{{{0}}, {{1}, {0}}, {{}, {2}, {1}}, {{1}}}};
    for (const auto& sources : invalid) {
        EXPECT_FALSE(count_blueprints(sources, roots, output, error));
        EXPECT_EQ(output, saved);
    }
    const std::array<std::vector<uint32_t>, 1> leaf;
    const std::array<uint32_t, 2> duplicate{0, 0};
    std::array<WorkspaceBlueprintCount, 2> pair{{{55, 4}, {55, 4}}};
    EXPECT_FALSE(count_blueprints(leaf, duplicate, pair, error));
    EXPECT_EQ(pair[0], saved[0]);
    EXPECT_EQ(pair[1], saved[0]);
    EXPECT_FALSE(count_blueprints(leaf, roots, {}, error));
    const std::array<uint32_t, 1> missing_root{1};
    EXPECT_FALSE(count_blueprints(leaf, missing_root, output, error));
    std::vector<std::vector<uint32_t>> oversized(workspace_binding_limit + 1);
    EXPECT_FALSE(count_blueprints(oversized, roots, output, error));
    EXPECT_EQ(output, saved);
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(WorkspaceGraphs, BlueprintCountsBoundDepthMultiplicationAndAggregateObjects)
{
    const auto before = kernel::objects().object_count();
    std::vector<std::vector<uint32_t>> references(workspace_graph_depth_limit + 1);
    for (uint32_t i = 1; i < references.size(); ++i) {
        references[i].push_back(i - 1);
    }
    std::array<uint32_t, 1> root{workspace_graph_depth_limit};
    std::array<WorkspaceBlueprintCount, 1> output;
    ASSERT_TRUE(count_blueprints(references, root, output, error)) << error;
    EXPECT_EQ(output[0], (WorkspaceBlueprintCount{workspace_graph_depth_limit + 1, workspace_graph_depth_limit, {workspace_graph_depth_limit + 1}}));
    const auto saved = output;
    references.push_back({workspace_graph_depth_limit});
    ++root[0];
    EXPECT_FALSE(count_blueprints(references, root, output, error));
    EXPECT_EQ(output, saved); // Depth must include already memoized child paths.
    std::reverse(references.begin(), references.end());
    for (uint32_t i = 0; i + 1 < references.size(); ++i) {
        references[i] = {i + 1};
    }
    references.back().clear();
    root[0] = 0;
    EXPECT_FALSE(count_blueprints(references, root, output, error));
    EXPECT_EQ(output, saved); // The explicit traversal stack is bounded as well.

    references = {std::vector<uint32_t>(workspace_binding_limit - 1, 1), {}};
    ASSERT_TRUE(count_blueprints(references, root, output, error)) << error;
    EXPECT_EQ(output[0].objects, workspace_binding_limit);
    const std::array<uint32_t, 2> roots{0, 1};
    std::array<WorkspaceBlueprintCount, 2> batch{{{55, 4}, {55, 4}}};
    EXPECT_FALSE(count_blueprints(references, roots, batch, error));
    EXPECT_EQ(batch[0], (WorkspaceBlueprintCount{55, 4}));
    EXPECT_EQ(batch[1], (WorkspaceBlueprintCount{55, 4}));
    references[0].push_back(1);
    EXPECT_FALSE(count_blueprints(references, root, output, error));
    EXPECT_EQ(output[0].objects, workspace_binding_limit);
    references[0].push_back(1);
    EXPECT_FALSE(count_blueprints(references, root, output, error));

    references.assign(18, {});
    for (uint32_t i = 1; i < references.size(); ++i) {
        references[i] = {i - 1, i - 1};
    }
    root[0] = 17;
    EXPECT_FALSE(count_blueprints(references, root, output, error));
    EXPECT_EQ(output[0].objects, workspace_binding_limit);
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(WorkspaceGraphs, BlueprintBudgetsChargeRepeatedSourcesAndRootBatches)
{
    struct Budget {
        uint32_t WorkspaceBlueprintCost::* field;
        uint32_t limit;
        const char* diagnostic;
    };
    const std::array budgets{
        Budget{&WorkspaceBlueprintCost::source_bytes, workspace_blueprint_bytes_limit, "source byte budget"},
        Budget{&WorkspaceBlueprintCost::payload_bytes, workspace_blueprint_bytes_limit, "payload byte budget"},
        Budget{&WorkspaceBlueprintCost::entries, workspace_blueprint_entries_limit, "structural entry budget"},
        Budget{&WorkspaceBlueprintCost::fixed_bytes, workspace_blueprint_bytes_limit, "fixed layout byte budget"}};
    const std::array<std::vector<uint32_t>, 2> references{{{1, 1}, {}}};
    const std::array<uint32_t, 1> roots{0};
    for (const auto& budget : budgets) {
        SCOPED_TRACE(budget.diagnostic);
        std::array<WorkspaceBlueprintCost, 2> costs{{{1}, {1}}};
        costs[0].*budget.field = 2;
        costs[1].*budget.field = (budget.limit - 2) / 2;
        std::array<WorkspaceBlueprintCount, 1> output;
        ASSERT_TRUE(count_workspace_blueprint_objects(references, costs, roots, output, error)) << error;
        EXPECT_EQ(output[0].objects, 3u);
        EXPECT_EQ(output[0].depth, 1u);
        EXPECT_EQ(output[0].cost.*budget.field, budget.limit);
        const auto saved = output;
        ++(costs[1].*budget.field);
        EXPECT_FALSE(count_workspace_blueprint_objects(references, costs, roots, output, error));
        EXPECT_NE(error.find(budget.diagnostic), error.npos) << error;
        EXPECT_NE(error.find("expanded source=0 referenced_source=1"), error.npos) << error;
        EXPECT_EQ(output, saved);
        --(costs[1].*budget.field);
        const std::array<uint32_t, 2> both{0, 1};
        std::array<WorkspaceBlueprintCount, 2> batch{{saved[0], saved[0]}};
        EXPECT_FALSE(count_workspace_blueprint_objects(references, costs, both, batch, error));
        EXPECT_NE(error.find(budget.diagnostic), error.npos) << error;
        EXPECT_NE(error.find("root batch index=1 source=1"), error.npos) << error;
        EXPECT_EQ(batch[0], saved[0]);
        EXPECT_EQ(batch[1], saved[0]);
        costs[0].*budget.field = UINT32_MAX;
        EXPECT_FALSE(count_workspace_blueprint_objects(references, costs, roots, output, error));
        EXPECT_NE(error.find(budget.diagnostic), error.npos) << error;
        EXPECT_EQ(output, saved);
        costs[0].source_bytes = 0;
        EXPECT_FALSE(count_workspace_blueprint_objects(references, costs, roots, output, error));
        EXPECT_NE(error.find("Empty blueprint source"), error.npos) << error;
        EXPECT_EQ(output, saved);
        EXPECT_FALSE(count_workspace_blueprint_objects(references, {}, roots, output, error));
        EXPECT_EQ(output, saved);
    }
}

TEST_F(WorkspaceGraphs, NativeGffAreaRoundTripPairsIndependentAllocatedHandles)
{
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    ASSERT_TRUE(are.valid() && git.valid() && gic.valid());
    auto* root = kernel::objects().make<Area>();
    owned.push_back(root->handle());
    ASSERT_TRUE(deserialize(root, are.toplevel(), git.toplevel(), gic.toplevel()));
    const auto graphs = collect(root->handle());
    ASSERT_EQ(graphs.size(), 1u);
    const auto bytes = snapshot(root);
    ASSERT_TRUE(check(graphs, bytes)) << error;
    // Allocate an unrelated object between server and replica to prove positions
    // identify matching objects independently of allocator slots.
    auto* unrelated = make<Item>("unrelated");
    owned.push_back(unrelated->handle());
    auto* replica = kernel::objects().make<Area>();
    owned.push_back(replica->handle());
    ASSERT_TRUE(deserialize(replica, bytes));
    const auto local = replica->handle();
    WorkspaceReplicaMap map;
    ASSERT_TRUE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error)) << error;
    EXPECT_EQ(map.objects.size(), graphs[0].nodes.size());
    std::vector<ObjectHandle> request, resolved(map.objects.size());
    for (const auto& row : graphs[0].nodes) {
        request.push_back(row.object);
    }
    ASSERT_TRUE(resolve_workspace_replicas(kernel::objects(), map, world, request, resolved, error)) << error;
    EXPECT_EQ(resolved[0], local);
    for (size_t i = 0; i < request.size(); ++i) {
        EXPECT_NE(request[i], resolved[i]);
        EXPECT_EQ(request[i].type, resolved[i].type);
    }
}

TEST_F(WorkspaceGraphs, NativeLoaderSkippedChildCannotPublishAPartialReplicaMap)
{
    auto* root = kernel::objects().load_file<Creature>(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/drorry.utc.json");
    ASSERT_NE(root, nullptr);
    owned.push_back(root->handle());
    const auto graphs = collect(root->handle(), SerializationProfile::blueprint);
    Json expanded;
    ASSERT_TRUE(serialize(root, expanded, SerializationProfile::instance));
    expanded["components"]["inventory"][0]["item"] = Json::object();
    auto* incomplete = kernel::objects().load_instance<Creature>(expanded);
    ASSERT_NE(incomplete, nullptr); // Existing loader warns but keeps the root.
    owned.push_back(incomplete->handle());
    EXPECT_EQ(incomplete->inventory().items.size() + 1, root->inventory().items.size());
    const auto local = incomplete->handle();
    WorkspaceReplicaMap map;
    EXPECT_FALSE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error));
    EXPECT_TRUE(map.objects.empty());
    EXPECT_EQ(map.world, 0u);
}

TEST_F(WorkspaceGraphs, SnapshotDroppedExtraReorderedAndMalformedChildrenReject)
{
    auto* root = area();
    const auto graphs = collect(root->handle());
    const auto original = snapshot(root);
    for (int variation = 0; variation < 11; ++variation) {
        auto changed = original;
        if (variation == 0) { changed["creatures"].clear(); }
        if (variation == 1) { changed["doors"].push_back(changed["doors"][0]); }
        if (variation == 2) { changed["creatures"][0]["components"]["inventory"][0]["position"][0] = -1; }
        if (variation == 3) { changed["creatures"][0]["components"]["inventory"][0]["position"][1] = 65536; }
        if (variation == 4) { changed["creatures"][0]["components"]["inventory"][0]["position"][0] = 7; }
        if (variation == 5) { changed["stores"][0]["components"]["store_inventory"]["armor"][0]["infinite"] = false; }
        if (variation == 6) { changed["creatures"][0]["components"]["equipment"]["unknown"] = changed["creatures"][0]["components"]["equipment"]["boots"]; }
        if (variation == 7) { changed["creatures"][0]["components"]["equipment"]["boots"] = "boots"; }
        if (variation == 8) { changed["creatures"][0]["components"]["inventory"][0]["item"]["components"]["inventory"].clear(); }
        if (variation == 9) { changed["object"]["resref"] = "other"; }
        if (variation == 10) { changed["items"][0]["components"]["equipment"] = Json::object(); }
        EXPECT_FALSE(check(graphs, changed)) << variation;
        EXPECT_FALSE(error.empty()) << variation;
    }
    EXPECT_TRUE(check(graphs, original)) << error;
}

TEST_F(WorkspaceGraphs, NativeSharedOwnershipCyclesAndUnresolvedReferencesRejectAtomically)
{
    auto* root = area();
    auto saved = collect(root->handle());
    ASSERT_EQ(saved.size(), 1u);
    const auto expected = saved[0].nodes;
    const WorkspaceGraphRoot input{root->handle(), 10, SerializationProfile::instance};
    const auto rejects = [&] {
        EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&input, 1}, saved, error));
        EXPECT_EQ(saved[0].nodes, expected);
    };
    root->items.push_back(root->items[0]);
    rejects();
    root->items.pop_back();
    auto* bag = inventory_item_ptr(root->creatures[0]->inventory().items[0]);
    bag->inventory().items.push_back({false, 0, 0, bag->handle()});
    rejects();
    bag->inventory().items.pop_back();
    root->creatures[0]->inventory().items.push_back({false, 0, 0, Resref{"missing"}});
    rejects();
    root->creatures[0]->inventory().items.pop_back();
    root->creatures[0]->equipment.equips[0] = Resref{"missing"};
    rejects();
    root->creatures[0]->equipment.equips[0] = EquipItem{};
    root->doors.push_back(nullptr);
    rejects();
    root->doors.pop_back();
}

TEST_F(WorkspaceGraphs, StaleAndForgedNativeHandlesNeverCreateBindings)
{
    auto* root = area();
    auto previous = collect(root->handle());
    const auto rows = previous[0].nodes;
    auto forged = root->handle();
    forged.type = ObjectType::creature;
    const WorkspaceGraphRoot input{forged, 10, SerializationProfile::instance};
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&input, 1}, previous, error));
    EXPECT_EQ(previous[0].nodes, rows);
    const auto item = root->items[0]->handle();
    auto forged_item = item;
    forged_item.type = ObjectType::creature;
    root->creatures[0]->equipment.equips[0] = forged_item;
    const WorkspaceGraphRoot proper{root->handle(), 10, SerializationProfile::instance};
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&proper, 1}, previous, error));
    root->creatures[0]->equipment.equips[0] = EquipItem{};
    kernel::objects().destroy(item);
    root->items.clear();
    root->creatures[0]->equipment.equips[0] = item;
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&proper, 1}, previous, error));
    root->creatures[0]->equipment.equips[0] = EquipItem{};
}

TEST_F(WorkspaceGraphs, IndependentDocumentBatchPreservesDocumentMembership)
{
    auto* a = area();
    auto* b = area();
    const std::array input{WorkspaceGraphRoot{a->handle(), 10}, WorkspaceGraphRoot{b->handle(), 20}};
    std::vector<WorkspaceGraph> graphs;
    ASSERT_TRUE(collect_workspace_graphs(kernel::objects(), world, input, graphs, error)) << error;
    const auto a_local = area()->handle(), b_local = area()->handle();
    const std::array locals{a_local, b_local};
    WorkspaceReplicaMap map;
    ASSERT_TRUE(bind_workspace_replicas(kernel::objects(), world, graphs, locals, map, error)) << error;
    EXPECT_EQ(std::ranges::count(map.objects, 10u, &WorkspaceReplicaBinding::document), 19);
    EXPECT_EQ(std::ranges::count(map.objects, 20u, &WorkspaceReplicaBinding::document), 19);
    auto duplicate = input;
    duplicate[1].document = 10;
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, duplicate, graphs, error));
    ASSERT_EQ(graphs.size(), 2u);
    EXPECT_EQ(graphs[1].document, 20u);
    duplicate = input;
    duplicate[1].object = input[0].object;
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, duplicate, graphs, error));
    EXPECT_EQ(graphs[1].document, 20u);
}

TEST_F(WorkspaceGraphs, ReplicaOwnershipMismatchPreservesPreviousMap)
{
    auto* root = area();
    auto graphs = collect(root->handle());
    auto* replica = area();
    const auto local = replica->handle();
    WorkspaceReplicaMap map;
    ASSERT_TRUE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error)) << error;
    const auto saved = map.objects;
    replica->creatures[0]->inventory().items[0].pos_x = 9;
    EXPECT_FALSE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error));
    EXPECT_EQ(map.objects, saved);
    replica->creatures[0]->inventory().items[0].pos_x = 2;
    replica->items.push_back(make<Item>("extra"));
    EXPECT_FALSE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error));
    EXPECT_EQ(map.objects, saved);
}

TEST_F(WorkspaceGraphs, MalformedManifestCoordinatesAndIdentityReject)
{
    auto* root = area();
    const auto original = collect(root->handle());
    const auto json = snapshot(root);
    const auto local = area()->handle();
    for (int variation = 0; variation < 13; ++variation) {
        auto graphs = original;
        auto& rows = graphs[0].nodes;
        if (variation == 0) { rows[0].parent = 0; }
        if (variation == 1) { rows[1].parent = 1; }
        if (variation == 2) { rows[1].index = 1; }
        if (variation == 3) { rows[2].object = rows[1].object; }
        if (variation == 4) { rows[1].object.type = ObjectType::door; }
        if (variation == 5) { rows[1].reference = true; }
        if (variation == 6) { rows[1].collection = static_cast<Collection>(255); }
        if (variation == 7) { rows[1].infinite = true; }
        if (variation == 8) { rows[1].object.version = ObjectHandle::max_version; }
        if (variation == 9) { graphs[0].world = 457; }
        if (variation == 10) { graphs[0].document = 0; }
        if (variation == 11) { std::swap(rows[1], rows[2]); }
        if (variation == 12) { graphs[0].profile = SerializationProfile::blueprint; }
        EXPECT_FALSE(check(graphs, json)) << variation;
        WorkspaceReplicaMap map;
        EXPECT_FALSE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error)) << variation;
        EXPECT_TRUE(map.objects.empty());
    }
}

TEST_F(WorkspaceGraphs, LookupChecksWholeBatchIncarnationTypesAndLocalSlotReuse)
{
    auto* root = area();
    const auto graphs = collect(root->handle());
    const auto local = area()->handle();
    WorkspaceReplicaMap map;
    ASSERT_TRUE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error));
    std::array inputs{root->handle(), root->items[0]->handle()};
    std::array<ObjectHandle, 2> outputs{inputs};
    const auto saved = outputs;
    EXPECT_FALSE(resolve_workspace_replicas(kernel::objects(), map, world + 1, inputs, outputs, error));
    EXPECT_EQ(outputs, saved);
    const auto second = inputs[1];
    inputs[1].type = ObjectType::creature;
    EXPECT_FALSE(resolve_workspace_replicas(kernel::objects(), map, world, inputs, outputs, error));
    EXPECT_EQ(outputs, saved);
    inputs[1] = second;
    auto* local_area = kernel::objects().get<Area>(local);
    const auto old = local_area->items[0]->handle();
    kernel::objects().destroy(old);
    local_area->items.clear();
    auto* replacement = make<Item>("placed_item");
    local_area->items.push_back(replacement);
    EXPECT_EQ(replacement->handle().id, old.id);
    EXPECT_NE(replacement->handle(), old);
    EXPECT_FALSE(resolve_workspace_replicas(kernel::objects(), map, world, inputs, outputs, error));
    EXPECT_EQ(outputs, saved);
}

TEST_F(WorkspaceGraphs, ServiceReplacementInvalidatesOldReplicaMap)
{
    const auto root = area()->handle();
    const auto graphs = collect(root);
    const auto local = area()->handle();
    WorkspaceReplicaMap map;
    ASSERT_TRUE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error));
    release();
    kernel::services().shutdown();
    kernel::services().start();
    ObjectHandle output{};
    EXPECT_FALSE(resolve_workspace_replicas(kernel::objects(), map, world, std::span{&root, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, ObjectHandle{});
}

TEST_F(WorkspaceGraphs, BoundsAndEmptyBatchesAreExplicit)
{
    auto* root = make<Creature>("root");
    owned.push_back(root->handle());
    auto* container = add_item(root->inventory(), "item");
    for (uint32_t depth = 1; depth < workspace_graph_depth_limit; ++depth) {
        container = add_item(container->inventory(), "item");
    }
    auto graphs = collect(root->handle());
    ASSERT_EQ(graphs.size(), 1u);
    EXPECT_EQ(graphs[0].nodes.size(), workspace_graph_depth_limit + 1);
    add_item(container->inventory(), "too_deep");
    const WorkspaceGraphRoot input{root->handle(), 10};
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, std::span{&input, 1}, graphs, error));
    EXPECT_EQ(graphs[0].nodes.size(), workspace_graph_depth_limit + 1);
    std::vector<WorkspaceGraphRoot> too_many(workspace_graph_limit + 1, input);
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), world, too_many, graphs, error));
    EXPECT_FALSE(collect_workspace_graphs(kernel::objects(), 0, {}, graphs, error));
    EXPECT_TRUE(collect_workspace_graphs(kernel::objects(), world, {}, graphs, error));
    EXPECT_TRUE(graphs.empty());
    EXPECT_TRUE(check_workspace_snapshot_graphs(world, {}, {}, error));
    WorkspaceReplicaMap map;
    EXPECT_TRUE(bind_workspace_replicas(kernel::objects(), world, {}, {}, map, error));
    EXPECT_TRUE(resolve_workspace_replicas(kernel::objects(), map, world, {}, {}, error));
}

TEST_F(WorkspaceGraphs, OversizedManifestAndBatchCapacityMismatchReject)
{
    auto* root = area();
    auto graphs = collect(root->handle());
    const auto json = snapshot(root);
    EXPECT_FALSE(check_workspace_snapshot_graphs(world, graphs, {}, error));
    graphs[0].nodes.resize(workspace_binding_limit + 1);
    EXPECT_FALSE(check(graphs, json));
    graphs = collect(root->handle());
    graphs.resize(workspace_graph_limit + 1, graphs[0]);
    std::vector<Json> snapshots(graphs.size(), Json::object());
    EXPECT_FALSE(check_workspace_snapshot_graphs(world, graphs, snapshots, error));
    WorkspaceReplicaMap map;
    EXPECT_FALSE(bind_workspace_replicas(kernel::objects(), world, graphs, {}, map, error));
    EXPECT_TRUE(map.objects.empty());
}

TEST_F(WorkspaceGraphs, OptionalRealCafCorpusPreservesCompleteGraphShape)
{
    const auto* corpus = nowide::getenv("ROLLNW_WORKSPACE_CORPUS");
    if (!corpus || !*corpus) { GTEST_SKIP() << "Set ROLLNW_WORKSPACE_CORPUS for read-only real CAF checks"; }
    const std::array names{"pl_krooks.caf.json", "z_loot_gen.caf.json"};
    for (const auto* name : names) {
        const auto path = fs::path{corpus} / "shared/areas" / name;
        const auto bytes = server::detail::read_workspace_file(path, workspace_document_limit);
        const auto digest = server::detail::workspace_digest(bytes);
        const auto source = Json::parse(bytes);
        auto* root = kernel::objects().make<Area>();
        owned.push_back(root->handle());
        ASSERT_TRUE(deserialize(root, source));
        auto graphs = collect(root->handle());
        ASSERT_EQ(graphs.size(), 1u);
        ASSERT_TRUE(check(graphs, source)) << error;
        const auto serialized = snapshot(root);
        ASSERT_TRUE(check(graphs, serialized)) << error;
        auto* replica = kernel::objects().make<Area>();
        owned.push_back(replica->handle());
        ASSERT_TRUE(deserialize(replica, serialized));
        const auto local = replica->handle();
        WorkspaceReplicaMap map;
        ASSERT_TRUE(bind_workspace_replicas(kernel::objects(), world, graphs, std::span{&local, 1}, map, error)) << error;
        RecordProperty(std::string{name} + "_objects", static_cast<int>(map.objects.size()));
        RecordProperty(std::string{name} + "_source_bytes", static_cast<int>(bytes.size()));
        RecordProperty(std::string{name} + "_sha256", digest);
        EXPECT_EQ(server::detail::workspace_digest(server::detail::read_workspace_file(path, workspace_document_limit)), digest);
        release();
    }
}
Json copy_item_archive(std::string_view uuid)
{
    return Json{{"object", {{"resref", "copy_source"}, {"uuid", uuid}}}, {"components", Json::object()}};
}

TEST(WorkspaceInstanceCopies, FreshOwnedIdentitiesPreserveUnknownDataAndSources)
{
    constexpr std::string_view root_id = "11111111-1111-4111-8111-111111111111";
    constexpr std::string_view child_id = "22222222-2222-4222-8222-222222222222";
    auto source = copy_item_archive(root_id);
    source["components"]["inventory"] = Json::array({{{"position", Json::array({2, 3})}, {"item", copy_item_archive(child_id)}}});
    source["extension"] = {{"uuid", root_id}, {"object", {{"uuid", child_id}}}, {"values", {1, "untouched", nullptr}}};
    const auto before = source;
    const std::array<WorkspaceInstanceSource, 2> input{{{&source, ObjectType::item}, {&source, ObjectType::item}}};
    std::array<Json, 2> copies;
    std::string error;
    ASSERT_TRUE(copy_workspace_instance_archives(input, copies, error)) << error;
    EXPECT_EQ(source, before);
    const std::array<WorkspaceInstanceSource, 2> copied{{{&copies[0], ObjectType::item}, {&copies[1], ObjectType::item}}};
    std::array<std::vector<uuids::uuid>, 2> ids;
    ASSERT_TRUE(read_workspace_instance_identities(copied, ids, error)) << error;
    std::vector<uuids::uuid> all;
    for (size_t i = 0; i < copies.size(); ++i) {
        ASSERT_EQ(ids[i].size(), 2u);
        for (const auto& id : ids[i]) {
            EXPECT_NE(uuids::to_string(id), root_id);
            EXPECT_NE(uuids::to_string(id), child_id);
            EXPECT_FALSE(id.is_nil());
            all.push_back(id);
        }
        auto restored = copies[i];
        restored["object"]["uuid"] = root_id;
        restored["components"]["inventory"][0]["item"]["object"]["uuid"] = child_id;
        EXPECT_EQ(restored, before);
    }
    std::sort(all.begin(), all.end());
    EXPECT_EQ(std::adjacent_find(all.begin(), all.end()), all.end());
}

TEST(WorkspaceInstanceCopies, InvalidLaterRootPreservesEveryOutput)
{
    const auto source = copy_item_archive("11111111-1111-4111-8111-111111111111");
    auto bad = source;
    const std::array<WorkspaceInstanceSource, 2> input{{{&source, ObjectType::item}, {&bad, ObjectType::item}}};
    std::array<Json, 2> copies{Json{"first"}, Json{"second"}};
    const auto before = copies;
    std::string error;
    for (const char* id : {"bad", "00000000-0000-0000-0000-000000000000"}) {
        bad["object"]["uuid"] = id;
        EXPECT_FALSE(copy_workspace_instance_archives(input, copies, error));
        EXPECT_EQ(copies, before);
    }
    bad = source;
    bad["components"]["inventory"] = Json::array({{{"position", Json::array({0, 0})}, {"item", source}}});
    EXPECT_FALSE(copy_workspace_instance_archives(input, copies, error));
    EXPECT_NE(error.find("Duplicate instance archive UUID"), std::string::npos);
    EXPECT_EQ(copies, before);
    bad["components"]["inventory"][0]["item"] = "referenced_blueprint";
    EXPECT_FALSE(copy_workspace_instance_archives(input, copies, error));
    EXPECT_EQ(copies, before);
    bad = source;
    bad["$type"] = "UTI";
    EXPECT_FALSE(copy_workspace_instance_archives(input, copies, error));
    EXPECT_EQ(copies, before);
}

TEST(WorkspaceInstanceCopies, BatchBoundsAndRootTypesRejectBeforePublication)
{
    const auto source = copy_item_archive("11111111-1111-4111-8111-111111111111");
    std::vector<WorkspaceInstanceSource> input(129, {&source, ObjectType::item});
    std::vector<Json> output(129, "unchanged");
    const auto before = output;
    std::string error;
    EXPECT_FALSE(copy_workspace_instance_archives(input, output, error));
    EXPECT_EQ(output, before);
    EXPECT_FALSE(copy_workspace_instance_archives(std::span{input}.first(1), output, error));
    input[0].type = ObjectType::area;
    EXPECT_FALSE(copy_workspace_instance_archives(std::span{input}.first(1), std::span{output}.first(1), error));
    input[0] = {};
    EXPECT_FALSE(copy_workspace_instance_archives(std::span{input}.first(1), std::span{output}.first(1), error));
    EXPECT_EQ(output, before);
    EXPECT_TRUE(copy_workspace_instance_archives({}, {}, error)) << error;
}
} // namespace
