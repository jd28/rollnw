#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_graphs.hpp>
#include <nw/server/workspace_identities.hpp>
#include <nw/server/workspace_store.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <type_traits>
#include <utility>

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;
namespace fs = std::filesystem;
constexpr uint64_t world = 456;
constexpr std::string_view first_uuid = "12345678-1234-4234-8234-123456789abc";
constexpr std::string_view second_uuid = "22345678-1234-4234-8234-123456789abc";

uuids::uuid uuid(std::string_view text)
{
    const auto result = uuids::uuid::from_string(text);
    EXPECT_TRUE(result.has_value());
    return result.value_or(uuids::uuid{});
}

void remove_object_uuids(Json& value)
{
    if (value.is_object()) {
        const auto object = value.find("object");
        if (object != value.end() && object->is_object()) { object->erase("uuid"); }
        for (auto& child : value) {
            remove_object_uuids(child);
        }
    } else if (value.is_array()) {
        for (auto& child : value) {
            remove_object_uuids(child);
        }
    }
}

class WorkspaceIdentities : public ::testing::Test {
protected:
    std::vector<ObjectHandle> owned;
    std::string error;

    void release()
    {
        for (const auto handle : owned) {
            const auto* object = kernel::objects().get_object_base(handle);
            if (object && object->handle() == handle) { kernel::objects().destroy(handle); }
        }
        owned.clear();
    }
    void TearDown() override { release(); }
    template <typename T>
    T* make(std::string_view name)
    {
        auto* result = kernel::objects().make<T>();
        if (!result) {
            ADD_FAILURE();
            return nullptr;
        }
        result->resref = Resref{name};
        return result;
    }
    Item* item(Inventory& inventory, std::string_view name, uint16_t x = 0, uint16_t y = 0, bool infinite = false)
    {
        auto* result = make<Item>(name);
        inventory.items.push_back({infinite, x, y, result->handle()});
        return result;
    }
    Area* area(bool populated = true, std::string_view name = "area")
    {
        auto* result = make<Area>(name);
        owned.push_back(result->handle());
        if (!populated) { return result; }
        auto* creature = make<Creature>("creature");
        result->creatures.push_back(creature);
        auto* bag = item(creature->inventory(), "bag", 2, 3);
        item(bag->inventory(), "contents", 1, 1);
        creature->equipment.equips[2] = make<Item>("boots")->handle();
        result->doors.push_back(make<Door>("door"));
        result->encounters.push_back(make<Encounter>("encounter"));
        result->items.push_back(make<Item>("placed_item"));
        auto* chest = make<Placeable>("chest");
        result->placeables.push_back(chest);
        item(chest->inventory(), "chest_contents", 4, 8);
        result->sounds.push_back(make<Sound>("sound"));
        auto* store = make<Store>("store");
        result->stores.push_back(store);
        item(store->inventory().armor, "armor", 2, 8, true);
        item(store->inventory().miscellaneous, "misc", 3, 4);
        item(store->inventory().potions, "potion", 0, 9);
        item(store->inventory().rings, "ring", 0, 2, true);
        item(store->inventory().weapons, "weapon", 1, 2);
        result->triggers.push_back(make<Trigger>("trigger"));
        result->waypoints.push_back(make<Waypoint>("waypoint"));
        return result;
    }
    Json snapshot(const Area* root)
    {
        Json result;
        serialize(root, result);
        return result;
    }
    WorkspaceGraph graph(const Area* root, uint32_t document = 10)
    {
        const WorkspaceGraphRoot input{root->handle(), document, SerializationProfile::instance};
        std::vector<WorkspaceGraph> result;
        EXPECT_TRUE(collect_workspace_graphs(kernel::objects(), world, {&input, 1}, result, error)) << error;
        return result.empty() ? WorkspaceGraph{} : std::move(result.front());
    }
    std::vector<uuids::uuid> native_ids(const WorkspaceGraph& graph)
    {
        std::vector<uuids::uuid> result;
        for (const auto& node : graph.nodes) {
            const auto* object = kernel::objects().get_object_base(node.object);
            EXPECT_NE(object, nullptr);
            result.push_back(object ? object->uuid : uuids::uuid{});
        }
        return result;
    }
    Area* reload(const Json& value)
    {
        auto* root = area(false);
        EXPECT_TRUE(deserialize(root, value));
        return root;
    }
    bool prepare(Area* root, std::string_view bytes, PreparedWorkspaceIdentities& output,
        std::string_view path = "shared/areas/area.caf.json", uint32_t document = 10)
    {
        const WorkspaceIdentitySource source{{root->handle(), document, SerializationProfile::instance}, path, bytes};
        return prepare_workspace_identities(kernel::objects(), world, {&source, 1}, output, error);
    }
    std::vector<WorkspaceDocumentIdentities> publish(PreparedWorkspaceIdentities& prepared)
    {
        std::vector<WorkspaceDocumentIdentities> result(prepared.identities().size());
        EXPECT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), result));
        return result;
    }
    std::vector<WorkspaceObjectTarget> targets(std::span<const WorkspaceDocumentIdentities> tables, const WorkspaceGraph& native)
    {
        std::vector<ObjectHandle> input;
        for (const auto& node : native.nodes) {
            input.push_back(node.object);
        }
        std::vector<WorkspaceObjectTarget> result(input.size());
        EXPECT_TRUE(identify_workspace_objects(kernel::objects(), world, tables, input, result, error)) << error;
        return result;
    }
};

TEST_F(WorkspaceIdentities, ModuleRootUsesDocumentPathWithoutUuidBootstrap)
{
    auto* root = make<Module>("module");
    owned.push_back(root->handle());
    root->areas = Vector<Resref>{Resref{"start"}};
    Json document;
    ASSERT_TRUE(Module::serialize(root, document));
    const auto bytes = document.dump();
    const WorkspaceIdentitySource source{{root->handle(), 10, SerializationProfile::instance}, "shared/module.ifo.json", bytes};
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&source, 1}, prepared, error)) << error;
    EXPECT_TRUE(prepared.changes().empty());
    auto tables = publish(prepared);
    ASSERT_EQ(tables.size(), 1u);
    EXPECT_TRUE(tables[0].objects().empty());
    EXPECT_TRUE(root->uuid.is_nil());
    const auto handle = root->handle();
    WorkspaceObjectTarget target;
    ASSERT_TRUE(identify_workspace_objects(kernel::objects(), world, tables, {&handle, 1}, {&target, 1}, error)) << error;
    EXPECT_EQ(target.path, source.path);
    EXPECT_EQ(target.type, ObjectType::module);
    EXPECT_TRUE(target.uuid.is_nil());
    ObjectHandle resolved;
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, tables, {&target, 1}, {&resolved, 1}, error)) << error;
    EXPECT_EQ(resolved, handle);

    auto invalid = source;
    invalid.path = "shared/module.utc.json";
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, {&invalid, 1}, prepared, error));
    invalid = source;
    invalid.root.profile = SerializationProfile::blueprint;
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, {&invalid, 1}, prepared, error));
    invalid = source;
    const auto wrong_format = Json{{"$type", "CAF"}, {"$version", 1}, {"areas", Json::array()}}.dump();
    invalid.bytes = wrong_format;
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, {&invalid, 1}, prepared, error));
    EXPECT_TRUE(root->uuid.is_nil());
}

TEST_F(WorkspaceIdentities, AllAreaCollectionsAndNestedOwnershipReceiveStagedStableIdentities)
{
    auto* root = area();
    root->creatures[0]->uuid = uuid(first_uuid);
    root->items[0]->uuid = uuid(second_uuid);
    const auto native = graph(root);
    ASSERT_EQ(native.nodes.size(), 19u);
    const auto before = native_ids(native);
    auto source = snapshot(root);
    source["doors"][0]["object"]["uuid"] = "00000000-0000-0000-0000-000000000000";
    source["creatures"][0]["object"]["uuid"] = "12345678-1234-4234-8234-123456789ABC";
    source["unknown"] = {{"preserve", {1, 2, "three"}}, {"uuid", "opaque metadata"}};
    const auto bytes = source.dump();
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(root, bytes, prepared)) << error;
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(native_ids(native), before);
    ASSERT_EQ(prepared.changes().size(), 1u);
    EXPECT_EQ(prepared.changes()[0].expected_digest, nw::server::detail::workspace_digest(bytes));
    EXPECT_EQ(prepared.changes()[0].path, "shared/areas/area.caf.json");
    const auto replacement = Json::parse(prepared.changes()[0].bytes);
    EXPECT_EQ(replacement["creatures"][0]["object"]["uuid"], source["creatures"][0]["object"]["uuid"]);
    EXPECT_EQ(replacement["items"][0]["object"]["uuid"], source["items"][0]["object"]["uuid"]);
    auto stripped_before = source;
    auto stripped_after = replacement;
    remove_object_uuids(stripped_before);
    remove_object_uuids(stripped_after);
    EXPECT_EQ(stripped_after, stripped_before);
    EXPECT_EQ(replacement["unknown"], source["unknown"]);
    RecordProperty("identity_row_bytes", static_cast<int>(sizeof(WorkspaceObjectIdentity)));
    RecordProperty("identity_document_header_bytes", static_cast<int>(sizeof(WorkspaceDocumentIdentities)));
    RecordProperty("prepared_identity_bytes", static_cast<int>(sizeof(PreparedWorkspaceIdentities)));
    RecordProperty("source_bytes", static_cast<int>(bytes.size()));
    RecordProperty("replacement_bytes", static_cast<int>(prepared.changes()[0].bytes.size()));
    auto tables = publish(prepared);
    EXPECT_FALSE(prepared.ready());
    ASSERT_EQ(tables.size(), 1u);
    ASSERT_EQ(tables[0].objects().size(), native.nodes.size() - 1);
    std::set<uuids::uuid> unique;
    for (size_t i = 1; i < native.nodes.size(); ++i) {
        const auto current = kernel::objects().get_object_base(native.nodes[i].object)->uuid;
        EXPECT_FALSE(current.is_nil());
        EXPECT_TRUE(unique.insert(current).second);
    }
    EXPECT_TRUE(root->uuid.is_nil());
    EXPECT_EQ(root->creatures[0]->uuid, uuid(first_uuid));
    EXPECT_EQ(root->items[0]->uuid, uuid(second_uuid));
    const auto stable = targets(tables, native);
    std::vector<ObjectHandle> restored(stable.size());
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, tables, stable, restored, error)) << error;
    for (size_t i = 0; i < restored.size(); ++i) {
        EXPECT_EQ(restored[i], native.nodes[i].object);
    }
}

TEST_F(WorkspaceIdentities, PreparedReplacementOwnsInputAndInitializedSourcesNeedNoReplacement)
{
    auto* root = area();
    PreparedWorkspaceIdentities prepared;
    {
        auto source = snapshot(root).dump(2);
        std::string path = "shared/areas/owned.caf.json";
        ASSERT_TRUE(prepare(root, source, prepared, path)) << error;
        source.assign(4096, 'x');
        path.assign(4096, 'y');
    }
    const auto accepted = prepared.changes()[0].bytes;
    auto tables = publish(prepared);
    EXPECT_EQ(tables[0].path(), "shared/areas/owned.caf.json");
    const std::string original = " \n" + Json::parse(accepted).dump(3) + "\n\t";
    ASSERT_TRUE(prepare(root, original, prepared, "shared/areas/owned.caf.json")) << error;
    EXPECT_TRUE(prepared.changes().empty());
    const auto ids = std::vector<WorkspaceObjectIdentity>{prepared.identities()[0].objects().begin(), prepared.identities()[0].objects().end()};
    auto rebound = publish(prepared);
    EXPECT_EQ((std::vector<WorkspaceObjectIdentity>{rebound[0].objects().begin(), rebound[0].objects().end()}), ids);
}

TEST_F(WorkspaceIdentities, RootUsesPathAndPreservesUnusedSourceUuidWithoutAssigningIt)
{
    auto* root = area(false);
    root->uuid = uuid(first_uuid);
    auto source = snapshot(root);
    source["object"]["uuid"] = second_uuid;
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(root, source.dump(), prepared)) << error;
    EXPECT_TRUE(prepared.changes().empty());
    auto tables = publish(prepared);
    EXPECT_EQ(root->uuid, uuid(first_uuid));
    const WorkspaceObjectTarget target{"shared/areas/area.caf.json", {}, ObjectType::area};
    ObjectHandle resolved{};
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, tables, {&target, 1}, {&resolved, 1}, error)) << error;
    EXPECT_EQ(resolved, root->handle());
    auto wrong = target;
    wrong.uuid = uuid(first_uuid);
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, {&wrong, 1}, {&resolved, 1}, error));
    auto* populated = area();
    source = snapshot(populated);
    source["object"]["uuid"] = second_uuid;
    ASSERT_TRUE(prepare(populated, source.dump(), prepared)) << error;
    EXPECT_EQ(Json::parse(prepared.changes()[0].bytes)["object"]["uuid"].get<std::string>(), second_uuid);
}

TEST_F(WorkspaceIdentities, BlueprintRootUsesPathWithoutStampingReferencedInventory)
{
    auto* root = make<Item>("bag");
    owned.push_back(root->handle());
    auto* referenced = item(root->inventory(), "contents");
    Json blueprint;
    ASSERT_TRUE(object_to_component_propset_json(root, blueprint, &kernel::runtime(), SerializationProfile::blueprint));
    const auto bytes = blueprint.dump();
    auto* area_root = area();
    const auto area_bytes = snapshot(area_root).dump();
    const std::array sources{
        WorkspaceIdentitySource{{root->handle(), 1, SerializationProfile::blueprint}, "shared/bag.uti.json", bytes},
        WorkspaceIdentitySource{{area_root->handle(), 2}, "shared/area.caf.json", area_bytes}};
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error)) << error;
    ASSERT_EQ(prepared.changes().size(), 1u); // Only inline Area descendants need UUIDs.
    EXPECT_EQ(prepared.changes()[0].path, "shared/area.caf.json");
    auto tables = publish(prepared);
    ASSERT_EQ(tables.size(), 2u);
    EXPECT_TRUE(tables[0].objects().empty());
    EXPECT_TRUE(root->uuid.is_nil());
    EXPECT_TRUE(referenced->uuid.is_nil());
    const WorkspaceObjectTarget target{"shared/bag.uti.json", {}, ObjectType::item};
    ObjectHandle resolved;
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, tables, {&target, 1}, {&resolved, 1}, error)) << error;
    EXPECT_EQ(resolved, root->handle());
}

TEST_F(WorkspaceIdentities, DuplicateBinaryUuidsRejectAlternateSpellingsButSeparateDocumentsCanReuseThem)
{
    auto* first = area();
    first->creatures[0]->uuid = first->doors[0]->uuid = uuid(first_uuid);
    auto source = snapshot(first);
    const std::array<std::string, 2> spellings{"12345678-1234-4234-8234-123456789ABC", "{12345678-1234-4234-8234-123456789abc}"};
    PreparedWorkspaceIdentities prepared;
    const auto before = native_ids(graph(first));
    for (const auto& spelling : spellings) {
        source["doors"][0]["object"]["uuid"] = spelling;
        EXPECT_FALSE(prepare(first, source.dump(), prepared));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(native_ids(graph(first)), before);
    }
    first->doors[0]->uuid = {};
    auto* second = area();
    second->creatures[0]->uuid = uuid(first_uuid);
    const auto one = snapshot(first).dump();
    const auto two = snapshot(second).dump();
    const std::array sources{WorkspaceIdentitySource{{first->handle(), 1}, "one.caf.json", one},
        WorkspaceIdentitySource{{second->handle(), 2}, "two.caf.json", two}};
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error)) << error;
    auto tables = publish(prepared);
    const std::array requested{WorkspaceObjectTarget{"one.caf.json", uuid(first_uuid), ObjectType::creature},
        WorkspaceObjectTarget{"two.caf.json", uuid(first_uuid), ObjectType::creature}};
    std::array<ObjectHandle, 2> result{};
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, tables, requested, result, error)) << error;
    EXPECT_EQ(result[0], first->creatures[0]->handle());
    EXPECT_EQ(result[1], second->creatures[0]->handle());
}

TEST_F(WorkspaceIdentities, MalformedUuidTopologyAndNativeSourceMismatchPreservePriorPreparation)
{
    auto* root = area();
    const auto valid = snapshot(root);
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(root, valid.dump(), prepared)) << error;
    const auto staged = prepared.changes()[0].bytes;
    const auto original = native_ids(graph(root));
    for (size_t variation = 0; variation < 10; ++variation) {
        auto changed = valid;
        if (variation == 0) { changed["items"][0]["object"]["uuid"] = "invalid"; }
        if (variation == 1) { changed["items"][0]["object"]["uuid"] = 1; }
        if (variation == 2) { changed["items"][0]["object"]["uuid"] = first_uuid; }
        if (variation == 3) { changed["creatures"][0]["components"]["inventory"][0]["item"] = "bag"; }
        if (variation == 4) { changed["stores"][0]["components"]["store_inventory"]["armor"][0]["infinite"] = false; }
        if (variation == 5) { changed["doors"] = Json::array(); }
        if (variation == 6) { changed["items"][0]["object"]["resref"] = "different"; }
        if (variation == 7) { changed["creatures"][0]["components"]["equipment"]["unknown"] = nullptr; }
        if (variation == 8) { changed["$type"] = "ARE"; }
        if (variation == 9) { changed["$version"] = -1; }
        EXPECT_FALSE(prepare(root, changed.dump(), prepared)) << variation;
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(prepared.ready());
        EXPECT_EQ(prepared.changes()[0].bytes, staged);
        EXPECT_EQ(native_ids(graph(root)), original);
    }
}

TEST_F(WorkspaceIdentities, PathsDuplicateDocumentsAndUnsupportedRootsRejectBeforeNativeMutation)
{
    auto* root = area();
    const auto bytes = snapshot(root).dump();
    PreparedWorkspaceIdentities prepared;
    for (const auto path : {"", "/area.caf.json", "../area.caf.json", "areas/../area.caf.json", "areas\\area.caf.json", ".git/area.caf.json", "con/area.caf.json"}) {
        EXPECT_FALSE(prepare(root, bytes, prepared, path)) << path;
    }
    auto* second = area();
    const auto second_bytes = snapshot(second).dump();
    std::array sources{WorkspaceIdentitySource{{root->handle(), 1}, "areas/one.caf.json", bytes},
        WorkspaceIdentitySource{{second->handle(), 2}, "areas/two.caf.json", second_bytes}};
    sources[1].path = "AREAS/ONE.CAF.JSON";
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error));
    sources[1].path = "areas/two.caf.json";
    sources[1].root.document = 1;
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error));
    sources[1].root.document = 2;
    sources[1].root.object = root->handle();
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error));
    sources[1].root = {second->handle(), 2, SerializationProfile::blueprint};
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error));
    sources[1].root = {root->items[0]->handle(), 2, SerializationProfile::blueprint};
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error));
    EXPECT_TRUE(std::ranges::all_of(native_ids(graph(root)), [](const auto& id) { return id.is_nil(); }));
}

TEST_F(WorkspaceIdentities, SourceBudgetsAndPostimageGrowthRejectWithoutAssigningUuids)
{
    auto* root = area();
    const auto before = native_ids(graph(root));
    PreparedWorkspaceIdentities prepared;
    EXPECT_FALSE(prepare(root, std::string(workspace_document_limit + 1, ' '), prepared));
    const auto valid = snapshot(root).dump();
    std::string deep = valid.substr(0, valid.size() - 1) + ",\"deep\":" + std::string(300, '[') + "0" + std::string(300, ']') + "}";
    EXPECT_FALSE(prepare(root, deep, prepared));
    EXPECT_FALSE(prepare(root, "{\"object\":", prepared));
    {
        auto growth = snapshot(root);
        growth["padding"] = "";
        const auto fixed_bytes = growth.dump().size();
        growth["padding"] = std::string(workspace_document_limit - fixed_bytes - 16, 'x');
        const auto bytes = growth.dump();
        ASSERT_EQ(bytes.size(), workspace_document_limit - 16);
        EXPECT_FALSE(prepare(root, bytes, prepared));
        EXPECT_FALSE(prepared.ready());
    }
    {
        auto* empty = area(false);
        auto source = snapshot(empty);
        source["padding"] = "";
        const auto fixed_bytes = source.dump().size();
        source["padding"] = std::string(workspace_document_limit - fixed_bytes - 128, 'x');
        const auto bytes = source.dump();
        const std::array paths{"one.caf.json", "two.caf.json", "three.caf.json", "four.caf.json", "five.caf.json"};
        std::array<WorkspaceIdentitySource, 5> sources;
        for (size_t i = 0; i < sources.size(); ++i) {
            sources[i] = {{i ? area(false)->handle() : empty->handle(), static_cast<uint32_t>(i + 1)}, paths[i], bytes};
        }
        EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error));
    }
    {
        auto* first = area(false);
        auto* second = area(false);
        auto bytes = snapshot(first).dump();
        bytes.pop_back();
        bytes += ",\"samples\":[";
        bytes.reserve(bytes.size() + 1200001);
        for (size_t i = 0; i < 600000; ++i) {
            if (i) { bytes += ','; }
            bytes += '0';
        }
        bytes += "]}";
        ASSERT_TRUE(prepare(first, bytes, prepared, "events-one.caf.json", 1)) << error;
        ASSERT_TRUE(prepared.changes().empty());
        const std::array sources{WorkspaceIdentitySource{{first->handle(), 1}, "events-one.caf.json", bytes},
            WorkspaceIdentitySource{{second->handle(), 2}, "events-two.caf.json", bytes}};
        EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error));
        EXPECT_NE(error.find("events"), error.npos) << error;
        ASSERT_TRUE(prepared.ready());
        ASSERT_EQ(prepared.identities().size(), 1u);
        EXPECT_EQ(prepared.identities()[0].root(), first->handle());
        EXPECT_TRUE(prepared.changes().empty());
        EXPECT_TRUE(first->uuid.is_nil());
        EXPECT_TRUE(second->uuid.is_nil());
    }
    EXPECT_EQ(native_ids(graph(root)), before);
}

TEST_F(WorkspaceIdentities, PublicationChecksEveryExpectedUuidAndOutputShapeBeforeTheFirstStore)
{
    auto* root = area();
    const auto native = graph(root);
    auto* last = kernel::objects().get_object_base(native.nodes.back().object);
    ASSERT_NE(last, nullptr);
    last->uuid = uuid(first_uuid);
    const auto original = native_ids(native);
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(root, snapshot(root).dump(), prepared)) << error;
    std::array<WorkspaceDocumentIdentities, 1> output;
    EXPECT_FALSE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), {}));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(native_ids(native), original);
    EXPECT_FALSE(publish_workspace_identities(kernel::objects(), world + 1, std::move(prepared), output));
    EXPECT_TRUE(prepared.ready());
    GlobalMemory memory;
    ObjectManager wrong_receiver{&memory};
    EXPECT_FALSE(publish_workspace_identities(wrong_receiver, world, std::move(prepared), output));
    EXPECT_TRUE(prepared.ready());
    last->uuid = uuid(second_uuid);
    EXPECT_FALSE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), output));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(output[0].world(), 0u);
    auto changed = original;
    changed.back() = uuid(second_uuid);
    EXPECT_EQ(native_ids(native), changed);
    last->uuid = uuid(first_uuid);
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), output));
    EXPECT_FALSE(prepared.ready());
    EXPECT_FALSE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), output));
}

TEST_F(WorkspaceIdentities, RecycledNativeSlotsRejectPreparedUuidsWithoutTouchingReplacementObjects)
{
    auto* root = area();
    const auto old = root->items[0]->handle();
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(root, snapshot(root).dump(), prepared)) << error;
    root->items.clear();
    kernel::objects().destroy(old);
    auto* replacement = make<Item>("placed_item");
    root->items.push_back(replacement);
    EXPECT_EQ(replacement->handle().id, old.id);
    EXPECT_NE(replacement->handle(), old);
    std::array<WorkspaceDocumentIdentities, 1> output;
    EXPECT_FALSE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), output));
    EXPECT_TRUE(prepared.ready());
    EXPECT_TRUE(replacement->uuid.is_nil());
    EXPECT_TRUE(root->creatures[0]->uuid.is_nil());
    EXPECT_EQ(output[0].world(), 0u);
}

TEST_F(WorkspaceIdentities, LookupRejectsLateUnknownStaleAndTypeMismatchedTargetsAtomically)
{
    auto* root = area();
    const auto native = graph(root);
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(root, snapshot(root).dump(), prepared)) << error;
    auto tables = publish(prepared);
    const auto requests = targets(tables, native);
    std::array<WorkspaceObjectTarget, 2> selected{requests[0], requests.back()};
    std::array<ObjectHandle, 2> output{root->handle(), root->handle()};
    const auto sentinel = output;
    auto bad = selected;
    bad[1].uuid = uuid(first_uuid);
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, bad, output, error));
    EXPECT_EQ(output, sentinel);
    bad = selected;
    bad[1].type = ObjectType::area;
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, bad, output, error));
    EXPECT_EQ(output, sentinel);
    bad = selected;
    bad[1].path = "other.caf.json";
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, bad, output, error));
    EXPECT_EQ(output, sentinel);
    auto* changed = kernel::objects().get_object_base(native.nodes.back().object);
    const auto original = changed->uuid;
    changed->uuid = uuid(first_uuid);
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, selected, output, error));
    EXPECT_EQ(output, sentinel);
    const std::array handles{native.nodes[0].object, native.nodes.back().object};
    auto identified = selected;
    EXPECT_FALSE(identify_workspace_objects(kernel::objects(), world, tables, handles, identified, error));
    EXPECT_EQ(identified, selected);
    changed->uuid = original;
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world + 1, tables, selected, output, error));
    EXPECT_EQ(output, sentinel);
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, selected, std::span{output}.first(1), error));
    EXPECT_EQ(output, sentinel);
    const auto stale_item = root->items[0]->handle();
    const auto item_uuid = root->items[0]->uuid;
    root->items.clear();
    kernel::objects().destroy(stale_item);
    auto* replacement = make<Item>("placed_item");
    replacement->uuid = item_uuid;
    root->items.push_back(replacement);
    selected[1] = {"shared/areas/area.caf.json", item_uuid, ObjectType::item};
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, selected, output, error));
    EXPECT_EQ(output, sentinel);
    const std::array stale_handles{root->handle(), stale_item};
    EXPECT_FALSE(identify_workspace_objects(kernel::objects(), world, tables, stale_handles, identified, error));
}

TEST_F(WorkspaceIdentities, JoinedTablesRejectDuplicatePathsRootsAndSharedLiveDescendants)
{
    auto* first = area();
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(first, snapshot(first).dump(), prepared, "first.caf.json")) << error;
    auto tables = publish(prepared);
    const auto target = targets(tables, graph(first)).back();
    ObjectHandle output{};
    ASSERT_TRUE(prepare(first, snapshot(first).dump(), prepared, "alias.caf.json")) << error;
    auto alias = publish(prepared);
    tables.push_back(std::move(alias[0]));
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, {&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, ObjectHandle{});
    tables.pop_back();
    auto* second = area(false);
    ASSERT_TRUE(prepare(second, snapshot(second).dump(), prepared, "FIRST.CAF.JSON", 20)) << error;
    auto duplicate_path = publish(prepared);
    tables.push_back(std::move(duplicate_path[0]));
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, {&target, 1}, {&output, 1}, error));
    tables.pop_back();
    second->items.push_back(first->items[0]);
    const auto remove_shared_owner = create_scope_exit([&] { second->items.clear(); });
    ASSERT_TRUE(prepare(second, snapshot(second).dump(), prepared, "second.caf.json", 20)) << error;
    auto shared = publish(prepared);
    tables.push_back(std::move(shared[0]));
    const WorkspaceObjectTarget shared_target{"first.caf.json", first->items[0]->uuid, ObjectType::item};
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, {&shared_target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, ObjectHandle{});
}

TEST_F(WorkspaceIdentities, MovesEmptyBatchesAndLookupRequestBoundsRemainExplicit)
{
    static_assert(!std::is_copy_constructible_v<PreparedWorkspaceIdentities>);
    static_assert(std::is_nothrow_move_constructible_v<PreparedWorkspaceIdentities>);
    auto* root = area();
    const auto bytes = snapshot(root).dump();
    const auto original = native_ids(graph(root));
    {
        PreparedWorkspaceIdentities discarded;
        ASSERT_TRUE(prepare(root, bytes, discarded)) << error;
    }
    EXPECT_EQ(native_ids(graph(root)), original);
    PreparedWorkspaceIdentities prepared;
    std::array<WorkspaceDocumentIdentities, 1> unprepared_output;
    EXPECT_FALSE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), unprepared_output));
    ASSERT_TRUE(prepare(root, bytes, prepared)) << error;
    PreparedWorkspaceIdentities moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    auto& self = moved;
    moved = std::move(self);
    auto tables = publish(moved);
    WorkspaceDocumentIdentities moved_table{std::move(tables[0])};
    EXPECT_EQ(tables[0].world(), 0u);
    EXPECT_TRUE(tables[0].objects().empty());
    tables[0] = std::move(moved_table);
    auto& same = tables[0];
    tables[0] = std::move(same);
    std::vector<ObjectHandle> requests(workspace_identity_requests_limit, root->handle());
    std::vector<WorkspaceObjectTarget> output(requests.size());
    ASSERT_TRUE(identify_workspace_objects(kernel::objects(), world, tables, requests, output, error)) << error;
    EXPECT_TRUE(std::ranges::all_of(output, [](const auto& target) { return target.uuid.is_nil(); }));
    requests.push_back(root->handle());
    output.emplace_back();
    const auto sentinel = output;
    EXPECT_FALSE(identify_workspace_objects(kernel::objects(), world, tables, requests, output, error));
    EXPECT_EQ(output, sentinel);
    std::vector<WorkspaceDocumentIdentities> too_many(workspace_graph_limit + 1);
    EXPECT_FALSE(identify_workspace_objects(kernel::objects(), world, too_many, {}, {}, error));
    const WorkspaceIdentitySource source{{root->handle(), 10}, "area.caf.json", bytes};
    std::vector<WorkspaceIdentitySource> excessive(workspace_file_limit + 1, source);
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), world, excessive, prepared, error));
    EXPECT_FALSE(prepare_workspace_identities(kernel::objects(), 0, {}, prepared, error));
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {}, prepared, error)) << error;
    EXPECT_TRUE(prepared.ready());
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), {}));
    ASSERT_TRUE(identify_workspace_objects(kernel::objects(), world, {}, {}, {}, error)) << error;
}

TEST_F(WorkspaceIdentities, ReloadedHandlesAndReorderedArraysResolveByUuidRatherThanOrdinal)
{
    auto* original = area();
    original->items.push_back(make<Item>("second_item"));
    original->creatures.push_back(make<Creature>("second_creature"));
    const auto old_graph = graph(original);
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(original, snapshot(original).dump(), prepared)) << error;
    auto tables = publish(prepared);
    const auto requested = targets(tables, old_graph);
    auto saved = snapshot(original);
    std::reverse(saved["items"].begin(), saved["items"].end());
    std::reverse(saved["creatures"].begin(), saved["creatures"].end());
    auto* restored = reload(saved);
    ASSERT_NE(restored->handle(), original->handle());
    ASSERT_EQ(restored->items[0]->resref.view(), "second_item");
    ASSERT_EQ(restored->creatures[0]->resref.view(), "second_creature");
    ASSERT_TRUE(prepare(restored, saved.dump(), prepared)) << error;
    EXPECT_TRUE(prepared.changes().empty());
    auto rebound = publish(prepared);
    std::vector<ObjectHandle> resolved(requested.size());
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, rebound, requested, resolved, error)) << error;
    EXPECT_EQ(resolved[0], restored->handle());
    for (size_t i = 1; i < resolved.size(); ++i) {
        const auto* before = kernel::objects().get_object_base(old_graph.nodes[i].object);
        const auto* after = kernel::objects().get_object_base(resolved[i]);
        ASSERT_NE(after, nullptr);
        EXPECT_NE(resolved[i], old_graph.nodes[i].object);
        EXPECT_EQ(after->uuid, requested[i].uuid);
        EXPECT_EQ(after->uuid, before->uuid);
        EXPECT_EQ(after->resref, before->resref);
    }
}

TEST_F(WorkspaceIdentities, MaximumDocumentBatchesAndRetainedTableCountRemainAccepted)
{
    std::vector<WorkspaceDocumentIdentities> tables;
    std::vector<ObjectHandle> handles;
    for (size_t batch = 0; batch < workspace_graph_limit / workspace_file_limit; ++batch) {
        std::array<std::string, workspace_file_limit> paths, bytes;
        std::array<WorkspaceIdentitySource, workspace_file_limit> sources;
        for (size_t i = 0; i < sources.size(); ++i) {
            auto* root = area(false);
            handles.push_back(root->handle());
            const auto index = batch * workspace_file_limit + i;
            paths[i] = "areas/" + std::to_string(index) + ".caf.json";
            bytes[i] = snapshot(root).dump();
            sources[i] = {{root->handle(), static_cast<uint32_t>(index + 1)}, paths[i], bytes[i]};
        }
        PreparedWorkspaceIdentities prepared;
        ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, sources, prepared, error)) << error;
        EXPECT_TRUE(prepared.changes().empty());
        auto published = publish(prepared);
        for (auto& table : published) {
            tables.push_back(std::move(table));
        }
    }
    ASSERT_EQ(tables.size(), workspace_graph_limit);
    std::vector<WorkspaceObjectTarget> requested(handles.size());
    ASSERT_TRUE(identify_workspace_objects(kernel::objects(), world, tables, handles, requested, error)) << error;
    std::vector<ObjectHandle> resolved(requested.size());
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, tables, requested, resolved, error)) << error;
    EXPECT_EQ(resolved, handles);
}

TEST_F(WorkspaceIdentities, DurableAcceptanceRecoversIdentitiesWhenRestartPrecedesNativePublication)
{
    const auto temporary = fs::temp_directory_path() / ("rollnw-identities-test-" + nw::server::detail::workspace_random_token());
    const auto remove_temporary = create_scope_exit([&] { fs::remove_all(temporary); });
    const auto project = temporary / "project with spaces";
    fs::create_directories(project / "shared/areas");
    const auto write = [&](std::string_view path, std::string_view bytes) {
        std::ofstream output{project / fs::path{path}, std::ios::binary};
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        EXPECT_TRUE(output.good());
    };
    write("rollnw.json", Json{{"format", "rollnw.module"}, {"version", 1}, {"module", "shared/module.ifo.json"}, {"roots", {{"shared", "shared"}}}}.dump());
    write("shared/module.ifo.json", R"({"$type":"IFO","name":"module"})");
    auto* original = area();
    const auto old_root_handle = original->handle();
    const auto original_ids = native_ids(graph(original));
    const auto original_bytes = snapshot(original).dump();
    const std::string path = "shared/areas/area.caf.json";
    write(path, original_bytes);
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(original, original_bytes, prepared)) << error;
    ASSERT_EQ(prepared.changes().size(), 1u);
    const auto accepted_bytes = prepared.changes()[0].bytes;
    std::vector<WorkspaceObjectTarget> requested{{path, {}, ObjectType::area}};
    for (const auto& row : prepared.identities()[0].objects()) {
        requested.push_back({path, row.uuid, static_cast<ObjectType>(row.object.type)});
    }
    WorkspaceStore store;
    ASSERT_TRUE(store.create(project, error)) << error;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const WorkspaceStreamGrant grant{"identity-bootstrap", now};
    WorkspaceStream stream;
    ASSERT_TRUE(store.create_streams({&grant, 1}, {&stream, 1}, error)) << error;
    WorkspaceCommit commit;
    commit.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(accepted_bytes)};
    commit.changes.assign(prepared.changes().begin(), prepared.changes().end());
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_changes({&commit, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed) << outcome.diagnostic;
    EXPECT_EQ(store.pending_sequence(), 1);
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / path, workspace_document_limit), original_bytes);
    EXPECT_EQ(native_ids(graph(original)), original_ids);
    // Simulate losing all process-local state after durable acceptance, before
    // either the native UUID assignments or pending filesystem replacement.
    prepared = {};
    release();
    store.close();
    const auto old_service_generation = kernel::services().generation();
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    EXPECT_NE(kernel::services().generation(), old_service_generation);
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(store.files_sequence(), 1);
    const auto recovered = nw::server::detail::read_workspace_file(project / path, workspace_document_limit);
    EXPECT_EQ(recovered, accepted_bytes);
    WorkspaceOutcome remembered;
    ASSERT_TRUE(store.query_outcomes({&commit.request, 1}, {&remembered, 1}, error)) << error;
    EXPECT_EQ(remembered.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(remembered.commit, outcome.commit);
    auto* restored = area(false);
    if (restored->handle() == old_root_handle) { restored = area(false); }
    ASSERT_TRUE(deserialize(restored, Json::parse(recovered)));
    EXPECT_NE(restored->handle(), old_root_handle);
    const auto restarted_world = world + 1;
    const WorkspaceIdentitySource restored_source{{restored->handle(), 20}, path, recovered};
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), restarted_world, {&restored_source, 1}, prepared, error)) << error;
    EXPECT_TRUE(prepared.changes().empty());
    std::array<WorkspaceDocumentIdentities, 1> tables;
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), restarted_world, std::move(prepared), tables));
    std::vector<ObjectHandle> resolved(requested.size());
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), restarted_world, tables, requested, resolved, error)) << error;
    EXPECT_EQ(resolved[0], restored->handle());
    for (size_t i = 1; i < resolved.size(); ++i) {
        EXPECT_EQ(kernel::objects().get_object_base(resolved[i])->uuid, requested[i].uuid);
    }
    RecordProperty("recovered_descendants", static_cast<int>(requested.size() - 1));
}

TEST_F(WorkspaceIdentities, AlternateProfileRoundTripsInlineObjectUuidsWithoutNwnPropsets)
{
    const auto prior_options = kernel::config().options();
    const auto package = fs::path{"stdlib"} / "workspace_identities_test";
    const auto restore = create_scope_exit([&] {
        release();
        kernel::services().shutdown();
        fs::remove_all(package);
        kernel::config().initialize(prior_options);
        kernel::services().start();
    });
    kernel::services().shutdown();
    fs::create_directories(package / "data_specs");
    std::ofstream{package / "resources.json"} << "[]";
    std::ofstream{package / "package.json"} << R"({"name":"workspace-identities-test","version":"1.0.0"})";
    std::ofstream{package / "propsets.smalls"} << R"(
[[propset(Item)]] type State { charge: int; };
)";
    std::ofstream{package / "combat.smalls"} << R"(
import core.effects as E;
[[value_type]] type Attack {
    attack_type: int; attack_result: int; attack_roll: int; attack_bonus: int;
    armor_class: int; nth_attack: int; damage_total: int; critical_multiplier: int;
    critical_threat: int; concealment: int; iteration_penalty: int;
    is_ranged: bool; target_is_creature: bool;
    effects_to_apply: array!(E.Effect); effects_to_remove: array!(E.Effect);
};
fn resolve_attack(_attacker: Creature, _target: object): Attack { var result: Attack; return result; }
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";
    std::ofstream{package / "profile.smalls"} << R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
    ConfigOptions options;
    options.profile = "workspace_identities_test";
    options.include_install = options.include_user = false;
    kernel::config().initialize(std::move(options));
    kernel::config().set_init_module("");
    ASSERT_NO_THROW(kernel::services().start());
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureStats", false), smalls::invalid_type_id);
    auto* original = area(false);
    original->items.push_back(make<Item>("custom_item"));
    original->items[0]->uuid = uuid(first_uuid);
    auto& runtime = kernel::runtime();
    const auto schema = runtime.type_id("workspace_identities_test.propsets.State", false);
    ASSERT_NE(schema, smalls::invalid_type_id);
    const auto component = runtime.find_propset_ref(schema, original->items[0]->handle());
    ASSERT_NE(component.type_id, smalls::invalid_type_id);
    ASSERT_TRUE(runtime.write_struct_value_field(component, runtime.get_struct_def(schema), 0, smalls::Value::make_int(37)));
    auto source = snapshot(original);
    EXPECT_EQ(source["items"][0]["object"]["uuid"].get<std::string>(), first_uuid);
    EXPECT_EQ(source["items"][0]["workspace_identities_test.propsets.State"]["charge"], 37);
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(original, source.dump(), prepared)) << error;
    EXPECT_TRUE(prepared.changes().empty());
    auto tables = publish(prepared);
    const auto requested = targets(tables, graph(original));
    auto* restored = reload(source);
    ASSERT_TRUE(prepare(restored, source.dump(), prepared)) << error;
    EXPECT_TRUE(prepared.changes().empty());
    auto rebound = publish(prepared);
    std::array<ObjectHandle, 2> resolved;
    ASSERT_TRUE(resolve_workspace_objects(kernel::objects(), world, rebound, requested, resolved, error)) << error;
    EXPECT_EQ(resolved[0], restored->handle());
    EXPECT_EQ(resolved[1], restored->items[0]->handle());
    EXPECT_EQ(restored->items[0]->uuid, uuid(first_uuid));
    EXPECT_EQ(snapshot(restored)["items"][0]["workspace_identities_test.propsets.State"]["charge"], 37);
}

TEST_F(WorkspaceIdentities, ServiceReplacementInvalidatesPreparedTokensAndRetainedTables)
{
    auto* first = area();
    PreparedWorkspaceIdentities prepared;
    ASSERT_TRUE(prepare(first, snapshot(first).dump(), prepared)) << error;
    auto tables = publish(prepared);
    const auto requested = targets(tables, graph(first));
    auto* second = area();
    ASSERT_TRUE(prepare(second, snapshot(second).dump(), prepared, "second.caf.json", 20)) << error;
    const auto prior_generation = kernel::services().generation();
    release();
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    EXPECT_NE(kernel::services().generation(), prior_generation);
    std::array<WorkspaceDocumentIdentities, 1> output;
    EXPECT_FALSE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), output));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(output[0].world(), 0u);
    std::vector<ObjectHandle> resolved(requested.size());
    const auto sentinel = resolved;
    EXPECT_FALSE(resolve_workspace_objects(kernel::objects(), world, tables, requested, resolved, error));
    EXPECT_EQ(resolved, sentinel);
}

} // namespace

TEST_F(WorkspaceIdentities, MissingIdentityReportsLiveTargetAndKeepsOutput)
{
    auto* root = area(false);
    const auto handle = root->handle();
    WorkspaceObjectTarget output{"unchanged.caf.json", {}, ObjectType::area};
    const auto sentinel = output;
    EXPECT_FALSE(identify_workspace_objects(kernel::objects(), world, {}, {&handle, 1}, {&output, 1}, error));
    EXPECT_EQ(output, sentinel);
    EXPECT_TRUE(error.starts_with(fmt::format(
        "Object {} (type {}) has no durable workspace identity in 0 document(s)",
        handle.to_ull(), static_cast<uint32_t>(handle.type))))
        << error;
    EXPECT_NE(error.find("[server/identities] identify object="), std::string::npos);
}
