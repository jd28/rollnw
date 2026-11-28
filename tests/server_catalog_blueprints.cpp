#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/catalog_blueprints.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <type_traits>

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;
namespace fs = std::filesystem;

static_assert(!std::is_copy_constructible_v<CatalogBlueprintSources>);
static_assert(std::is_nothrow_move_constructible_v<CatalogBlueprintSources>);
static_assert(std::is_nothrow_move_assignable_v<CatalogBlueprintSources>);
static_assert(std::is_same_v<decltype(std::declval<CatalogBlueprintSources&>().data()), const CatalogBlueprintData&>);
static_assert(!std::is_constructible_v<CatalogBlueprintSources, CatalogBlueprintData>);

struct CountedDirectory : Container {
    StaticDirectory directory;
    mutable std::map<std::string, size_t> reads;
    BrowserCatalog* invalidate = nullptr;
    bool unfreeze_during_read = false;
    explicit CountedDirectory(const fs::path& path)
        : Container{kernel::global_allocator()}
        , directory{path}
    {
    }
    ResourceData demand(const ContainerKey* key, size_t max_bytes = SIZE_MAX) const override
    {
        auto result = directory.demand(key, max_bytes);
        ++reads[result.name.filename()];
        if (invalidate) { ++invalidate->generation; }
        if (unfreeze_during_read) { kernel::resman().unfreeze(); }
        return result;
    }
    const String& name() const override { return directory.name(); }
    const String& path() const override { return directory.path(); }
    size_t size() const override { return directory.size(); }
    bool valid() const noexcept override { return directory.valid(); }
    void visit(std::function<void(Resource, const ContainerKey*)> visitor) const override { directory.visit(std::move(visitor)); }
};

class CatalogBlueprintReading : public ::testing::Test {
protected:
    fs::path directory;
    BrowserCatalog catalog;
    CatalogBlueprintSources output;
    std::unique_ptr<CountedDirectory> mounted;
    std::string error;
    size_t before = 0;

    void SetUp() override
    {
        directory = fs::temp_directory_path() / ("rollnw-catalog-blueprints-" + server::detail::workspace_random_token());
        fs::create_directories(directory / "dependencies");
        catalog.world = 789;
        before = kernel::objects().object_count();
        output = CatalogBlueprintSources{123, 0, 0, 0};
    }
    void TearDown() override
    {
        EXPECT_EQ(kernel::objects().object_count(), before);
        output = {};
        catalog = {};
        kernel::services().shutdown(); // Release registry borrows before removing the container.
        mounted.reset();
        fs::remove_all(directory);
    }
    static Json item(std::initializer_list<const char*> references = {})
    {
        Json inventory = Json::array();
        for (auto reference : references) {
            inventory.push_back({{"item", reference}, {"position", {0, 0}}});
        }
        return {{"object", {{"resref", "source"}}}, {"components", {{"inventory", inventory}}}};
    }
    static std::string legacy_item(const char* reference)
    {
        GffBuilder builder{"UTI"};
        builder.top.add_field("TemplateResRef", Resref{"source"});
        if (reference) {
            builder.top.add_list("ItemList").push_back(0).add_field("InventoryRes", Resref{reference}).add_field("Repos_PosX", uint16_t{0}).add_field("Repos_Posy", uint16_t{0});
        }
        builder.build();
        return std::string{builder.to_byte_array().string_view()};
    }
    uint32_t add(std::string path, const std::string& bytes, std::string format = "json")
    {
        const auto id = static_cast<uint32_t>(catalog.resources.size() + 1);
        const auto file = directory / (std::to_string(id) + ".source");
        std::ofstream{file, std::ios::binary} << bytes;
        const auto resource = Resource::from_path(path_from_string(path));
        catalog.resources.push_back({id, static_cast<uint32_t>(bytes.size()), static_cast<uint32_t>(resource.type), std::move(path), "source", std::move(format), false});
        catalog.sources.push_back({file, fs::last_write_time(file)});
        return id;
    }
    void dependency(const char* name, const std::string& bytes)
    {
        std::ofstream{directory / "dependencies" / name, std::ios::binary} << bytes;
    }
    CountedDirectory* mount()
    {
        mounted = std::make_unique<CountedDirectory>(directory / "dependencies");
        auto& resources = kernel::resman();
        resources.unfreeze();
        EXPECT_TRUE(resources.add_custom_container(mounted.get(), false));
        resources.build_registry();
        return mounted.get();
    }
    void mount_base()
    {
        auto& resources = kernel::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.add_base_container(directory, "dependencies"));
        resources.build_registry();
    }
    bool read(uint32_t id) { return read_catalog_blueprints(catalog, std::span{&id, 1}, output, error); }
    Json snapshot() const
    {
        Json result = {{"world", output.data().world}, {"generation", output.data().generation}, {"services", output.data().service_generation},
            {"resources", output.data().resource_generation}, {"documents", output.data().documents}, {"references", output.data().references},
            {"sources", Json::array()}, {"costs", Json::array()}, {"counts", Json::array()}};
        for (const auto& source : output.data().sources) {
            result["sources"].push_back({source.name.filename(), source.bytes});
        }
        for (const auto& cost : output.data().costs) {
            result["costs"].push_back({cost.source_bytes, cost.payload_bytes, cost.entries, cost.fixed_bytes});
        }
        for (const auto& count : output.data().counts) {
            const auto& cost = count.cost;
            result["counts"].push_back({count.objects, count.depth, cost.source_bytes, cost.payload_bytes, cost.entries, cost.fixed_bytes});
        }
        return result;
    }
    void rejects(uint32_t id, std::string_view message)
    {
        const auto saved = snapshot();
        EXPECT_FALSE(read(id));
        EXPECT_NE(error.find(message), error.npos) << error;
        EXPECT_EQ(snapshot(), saved);
        EXPECT_EQ(kernel::objects().object_count(), before);
    }
};

TEST_F(CatalogBlueprintReading, ExactRootsRemainSeparateFromWinningDependencies)
{
    const auto root = item({"sb_shared", "sb_shared"}).dump();
    const auto other = item().dump();
    const auto winner = item({"sb_leaf"}).dump();
    const std::array ids{add("left/sb_shared.uti.json", root), add("right/sb_shared.uti.json", other)};
    dependency("sb_shared.uti.json", winner);
    dependency("sb_leaf.uti.json", other);
    auto* container = mount();
    ASSERT_TRUE(read_catalog_blueprints(catalog, ids, output, error)) << error;
    ASSERT_EQ(output.data().sources.size(), 4u);
    EXPECT_EQ(output.data().sources[0].bytes.string_view(), root);
    EXPECT_EQ(output.data().sources[1].bytes.string_view(), other);
    EXPECT_EQ(output.data().sources[2].bytes.string_view(), winner);
    EXPECT_EQ(output.data().references, (std::vector<std::vector<uint32_t>>{{2, 2}, {}, {3}, {}}));
    EXPECT_EQ(output.data().counts[0].objects, 5u);
    EXPECT_EQ(output.data().counts[0].depth, 2u);
    EXPECT_EQ(output.data().counts[0].cost.source_bytes, root.size() + 2 * winner.size() + 2 * other.size());
    ASSERT_EQ(output.data().costs.size(), output.data().sources.size());
    EXPECT_EQ(output.data().counts[0].cost.fixed_bytes, 5 * output.data().costs[0].fixed_bytes);
    EXPECT_EQ(output.data().counts[0].cost.payload_bytes, output.data().costs[0].payload_bytes + 2 * output.data().costs[2].payload_bytes + 2 * output.data().costs[3].payload_bytes);
    EXPECT_EQ(output.data().counts[0].cost.entries, output.data().costs[0].entries + 2 * output.data().costs[2].entries + 2 * output.data().costs[3].entries);
    EXPECT_EQ(output.data().counts[1].objects, 1u);
    EXPECT_EQ(container->reads.at("sb_shared.uti"), 1u);
    EXPECT_EQ(container->reads.at("sb_leaf.uti"), 1u);
    EXPECT_EQ(output.data().world, catalog.world);
    EXPECT_EQ(output.data().generation, catalog.generation);
    EXPECT_EQ(output.data().service_generation, kernel::services().generation());
    EXPECT_EQ(output.data().resource_generation, kernel::resman().generation());
    EXPECT_EQ(kernel::objects().object_count(), before);
    const auto saved = snapshot();
    fs::remove_all(directory / "dependencies");
    fs::remove(catalog.sources[0].path);
    EXPECT_EQ(snapshot(), saved); // Frozen output owns its data, not the files.
    rejects(ids[0], "filesystem error");
}

TEST_F(CatalogBlueprintReading, NativeDependenciesReadEachWinnerOnce)
{
    const auto root = add("root.uti.json", item({"sb_bag", "sb_bag"}).dump());
    dependency("sb_bag.uti.json", item({"sb_leaf"}).dump());
    dependency("sb_leaf.uti.json", item().dump());
    auto* container = mount();
    ASSERT_TRUE(read(root)) << error;
    EXPECT_EQ(output.data().counts[0].objects, 5u);
    EXPECT_EQ(output.data().counts[0].depth, 2u);
    EXPECT_EQ(output.data().sources.size(), 3u);
    EXPECT_EQ(container->reads.at("sb_bag.uti"), 1u);
    EXPECT_EQ(container->reads.at("sb_leaf.uti"), 1u);
}

TEST_F(CatalogBlueprintReading, ActualNativeCreatureUsesInstalledDependencies)
{
    const auto file = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/drorry.utc.json";
    const auto bytes = ByteArray::from_file(file);
    const auto id = add("drorry.utc.json", std::string{bytes.string_view()});
    ASSERT_TRUE(read(id)) << error;
    EXPECT_EQ(output.data().counts[0].objects, 9u);
    EXPECT_EQ(output.data().sources[0].bytes, bytes);
    EXPECT_LT(output.data().sources.size(), output.data().counts[0].objects); // Repeated potions share one source.
}

TEST_F(CatalogBlueprintReading, NineImportedTypesMatchExistingNativeOwnershipCounts)
{
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    std::vector<uint32_t> ids, expected;
    const auto append = [&]<typename T>(const char* name) {
        auto* object = kernel::objects().load_file<T>(base / name);
        ASSERT_NE(object, nullptr);
        Json json;
        ASSERT_TRUE(serialize(object, json, SerializationProfile::blueprint));
        ids.push_back(add(std::string{name} + ".json", json.dump()));
        const WorkspaceGraphRoot input{object->handle(), ids.back(), SerializationProfile::blueprint};
        std::vector<WorkspaceGraph> graphs;
        EXPECT_TRUE(collect_workspace_graphs(kernel::objects(), catalog.world, std::span{&input, 1}, graphs, error)) << error;
        if (!graphs.empty()) { expected.push_back(static_cast<uint32_t>(graphs[0].nodes.size())); }
        kernel::objects().destroy(object->handle());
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
    ASSERT_EQ(expected.size(), ids.size());
    for (size_t first = 0; first < ids.size(); first += browser_request_limit) {
        const auto count = std::min(size_t{browser_request_limit}, ids.size() - first);
        ASSERT_TRUE(read_catalog_blueprints(catalog, std::span{ids}.subspan(first, count), output, error)) << error;
        for (size_t n = 0; n < count; ++n) {
            EXPECT_EQ(output.data().counts[n].objects, expected[first + n]);
        }
        EXPECT_EQ(kernel::objects().object_count(), before);
    }
}

TEST_F(CatalogBlueprintReading, LegacyAssetAdmissionUsesWinningLayerAndNeverFallsBack)
{
    const auto root = add("root.uti.json", item({"sb_asset"}).dump());
    const auto bytes = legacy_item(nullptr);
    dependency("sb_asset.uti", bytes);
    mount_base();
    ASSERT_TRUE(read(root)) << error;
    ASSERT_EQ(output.data().counts[0].objects, 2u);
    const auto exact = add("sb_asset.uti", bytes, "gff");
    rejects(exact, "Invalid catalog blueprint source");
    rejects(add("disguised.uti.json", bytes), "Native JSON blueprint required");
    auto& resources = kernel::resman();
    fs::create_directories(directory / "hak" / "fixture");
    std::ofstream{directory / "hak/fixture/sb_asset.uti", std::ios::binary} << bytes;
    resources.unfreeze();
    ASSERT_EQ(resources.load_module_haks({"fixture"}, {directory / "hak"}), 1u);
    resources.build_registry();
    ASSERT_TRUE(read(root)) << error;
    const Resource key{Resref{"sb_asset"}, ResourceType::uti};
    ResourceLayer layer{};
    ASSERT_TRUE(resources.resource_layers({&key, 1}, {&layer, 1}));
    EXPECT_EQ(layer, ResourceLayer::module_dependency);
    rejects(exact, "Invalid catalog blueprint source");
    // Same GFF bytes at higher override precedence must fail, not use the HAK.
    fs::create_directories(directory / "override");
    std::ofstream{directory / "override/sb_asset.uti", std::ios::binary} << bytes;
    resources.unfreeze();
    ASSERT_TRUE(resources.add_override_container(directory, "override"));
    resources.build_registry();
    rejects(root, "allowed only from installed HAK/base");
    // The resource-root route obeys the same policy and preserves publication.
    const std::array roots{BlueprintResourceRoot{1, key}};
    const auto saved = snapshot();
    EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error));
    EXPECT_EQ(snapshot(), saved);
    fs::create_directories(directory / "custom");
    std::ofstream{directory / "custom/sb_asset.uti", std::ios::binary} << bytes;
    mounted = std::make_unique<CountedDirectory>(directory / "custom");
    resources.unfreeze();
    ASSERT_TRUE(resources.add_custom_container(mounted.get(), false));
    resources.build_registry();
    rejects(root, "allowed only from installed HAK/base");
    EXPECT_EQ(mounted->reads.at("sb_asset.uti"), 1u);
}

TEST_F(CatalogBlueprintReading, ModuleLegacyWinnersRejectEvenWithBaseCopy)
{
    dependency("sb_asset.uti", legacy_item(nullptr));
    mount_base();
    fs::create_directories(directory / "module");
    std::ofstream{directory / "module/module.ifo.json"} << "{}";
    std::ofstream{directory / "module/sb_asset.uti", std::ios::binary} << legacy_item(nullptr);
    auto& resources = kernel::resman();
    resources.unfreeze();
    ASSERT_TRUE(resources.load_module(directory / "module"));
    resources.build_registry();
    const Resource key{Resref{"sb_asset"}, ResourceType::uti};
    ResourceLayer layer{};
    ASSERT_TRUE(resources.resource_layers({&key, 1}, {&layer, 1}));
    ASSERT_EQ(layer, ResourceLayer::module);
    const std::array roots{BlueprintResourceRoot{1, key}};
    const auto saved = snapshot();
    EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error));
    EXPECT_NE(error.find("allowed only from installed HAK/base"), error.npos) << error;
    EXPECT_EQ(snapshot(), saved);
}

TEST_F(CatalogBlueprintReading, MissingAndCyclicReferencesPreservePublishedSources)
{
    const auto good = add("good.uti.json", item().dump());
    const auto root = add("root.uti.json", item({"sb_a"}).dump());
    dependency("sb_a.uti.json", item({"sb_a"}).dump());
    dependency("sb_b.uti.json", item({"sb_a"}).dump());
    mount();
    ASSERT_TRUE(read(good)) << error;
    rejects(root, "Cyclic blueprint");
    dependency("sb_a.uti.json", item({"sb_b"}).dump());
    rejects(root, "Cyclic blueprint");
    dependency("sb_a.uti.json", item({"sb_missing"}).dump());
    rejects(root, "unavailable");
    dependency("sb_a.uti.json", "");
    rejects(root, "empty/invalid");
}

TEST_F(CatalogBlueprintReading, RootAndDependencyByteLimitsRejectBeforeLargeReads)
{
    const auto root = add("root.uti.json", item({"sb_large"}).dump());
    dependency("sb_large.uti.json", "{}");
    fs::resize_file(directory / "dependencies/sb_large.uti.json", size_t{workspace_blueprint_bytes_limit} + 1);
    mount();
    rejects(root, "byte budget");
    catalog.resources[0].size = catalog_read_bytes_limit + 1;
    rejects(root, "16 MiB");
}

TEST_F(CatalogBlueprintReading, RepeatedPayloadsExceedBudgetWithoutExpandingNativeObjects)
{
    auto root = item({"sb_leaf"});
    root["components"]["inventory"] = Json::array_t(9000, root["components"]["inventory"][0]);
    const auto id = add("root.uti.json", root.dump());
    auto leaf = item();
    leaf["padding"] = std::string(8192, 'x');
    dependency("sb_leaf.uti.json", leaf.dump());
    auto* container = mount();
    rejects(id, "source byte budget");
    EXPECT_EQ(container->reads.at("sb_leaf.uti"), 1u);
}

TEST_F(CatalogBlueprintReading, JsonEventBudgetIsSharedAcrossRoots)
{
    auto large = item();
    large["bulk"] = Json::array_t(workspace_blueprint_entries_limit / 2, 0);
    const auto text = large.dump();
    const std::array ids{add("one.uti.json", text), add("two.uti.json", text)};
    const auto saved = snapshot();
    EXPECT_FALSE(read_catalog_blueprints(catalog, ids, output, error));
    EXPECT_NE(error.find("JSON complexity"), error.npos) << error;
    EXPECT_EQ(snapshot(), saved);
}

TEST_F(CatalogBlueprintReading, RepeatedJsonStructuresExceedExpandedWorkBudget)
{
    auto root = item({"sb_leaf"});
    root["components"]["inventory"] = Json::array_t(1024, root["components"]["inventory"][0]);
    const auto id = add("root.uti.json", root.dump());
    auto leaf = item();
    leaf["bulk"] = Json::array_t(1024, 0);
    dependency("sb_leaf.uti.json", leaf.dump());
    auto* container = mount();
    rejects(id, "structural entry budget");
    EXPECT_NE(error.find("expanded source=0 referenced_source=1"), error.npos) << error;
    EXPECT_EQ(container->reads.at("sb_leaf.uti"), 1u);
}

TEST_F(CatalogBlueprintReading, JsonCostsCountDecodedKeysStringsAndParserEvents)
{
    const std::string text = R"({"object":{"resref":"source"},"components":{"inventory":[]},"label":"\u00e9\n"})";
    const auto id = add("root.uti.json", text);
    ASSERT_TRUE(read(id)) << error;
    ASSERT_EQ(output.data().costs.size(), 1u);
    EXPECT_EQ(output.data().costs[0].source_bytes, text.size());
    EXPECT_EQ(output.data().costs[0].payload_bytes, 45u); // Keys, source, UTF-8 e-acute and newline.
    EXPECT_EQ(output.data().costs[0].entries, 15u);       // Keys, values and container start/end events.
    EXPECT_GT(output.data().costs[0].fixed_bytes, sizeof(Item));
    EXPECT_EQ(output.data().counts[0].cost, output.data().costs[0]);
}

TEST_F(CatalogBlueprintReading, FixedChargesFollowCurrentPersistentAndTransientProfileLayouts)
{
    const auto id = add("root.uti.json", item().dump());
    ASSERT_TRUE(read(id)) << error;
    const auto original = output.data().costs[0];
    const auto services = output.data().service_generation;
    auto& runtime = kernel::runtime();
    auto* script = runtime.load_module_from_source("test.blueprint_layouts", R"(
[[propset(Item)]] type Extra { charge: int; };
[[transient, propset(Item)]] type Scratch { a: int; b: int; c: int; };
[[propset(Creature)]] type Unrelated { charge: int; };
[[propset]] type Optional { charge: int; };
)");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(runtime.get_or_compile_module(script), nullptr);
    runtime.prime_propset_pools();
    ASSERT_TRUE(read(id)) << error;
    EXPECT_EQ(output.data().service_generation, services); // Service generation alone does not fence new schemas.
    EXPECT_EQ(output.data().costs[0].fixed_bytes, original.fixed_bytes + 32 + 40);
    EXPECT_EQ(output.data().costs[0].payload_bytes, original.payload_bytes);
    EXPECT_EQ(output.data().costs[0].entries, original.entries);
    EXPECT_EQ(output.data().costs[0].source_bytes, original.source_bytes);
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogBlueprintReading, JsonDepthAndGffTableAllocationBoundsRejectMalformedSources)
{
    const auto id = add("deep.uti.json", std::string(catalog_blueprint_json_depth_limit + 2, '[') + "0" + std::string(catalog_blueprint_json_depth_limit + 2, ']'));
    rejects(id, "JSON complexity");
    auto legacy = legacy_item(nullptr);
    GffHeader header;
    std::memcpy(&header, legacy.data(), sizeof(header));
    header.field_count = UINT32_MAX;
    std::memcpy(legacy.data(), &header, sizeof(header));
    rejects(add("bad.uti", legacy, "gff"), "Invalid catalog blueprint source");
    dependency("sb_bad.uti", legacy);
    mount_base();
    const std::array roots{BlueprintResourceRoot{1, {Resref{"sb_bad"}, ResourceType::uti}}};
    EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error));
    EXPECT_NE(error.find("table allocation budget"), error.npos) << error;
    rejects(add("bad_json.uti.json", "{"), "parse error");
    rejects(add("inline.uti.json", R"({"object":{"resref":"x"},"components":{"inventory":[{"item":{},"position":[0,0]}]}})"), "requires item resource references");
}

TEST_F(CatalogBlueprintReading, GffPayloadBudgetIsSharedAcrossDependencyReads)
{
    GffBuilder builder{"UTI"};
    builder.top.add_field("TemplateResRef", Resref{"source"});
    for (size_t i = 0; i < 32; ++i) {
        builder.top.add_field(fmt::format("Padding{}", i), i ? String{} : String(1024 * 1024, 'x'));
    }
    builder.build();
    auto bytes = builder.to_byte_array();
    GffHeader header;
    ASSERT_TRUE(bytes.read_at(0, &header, sizeof(header)));
    uint32_t shared = UINT32_MAX;
    for (size_t i = 0; i < header.field_count; ++i) {
        const size_t offset = header.field_offset + i * sizeof(GffFieldEntry);
        GffFieldEntry field;
        ASSERT_TRUE(bytes.read_at(offset, &field, sizeof(field)));
        if (field.type != SerializationType::string) { continue; }
        if (shared == UINT32_MAX) { shared = field.data_or_offset; }
        field.data_or_offset = shared; // Every field charges the same encoded payload again.
        std::memcpy(bytes.data() + offset, &field, sizeof(field));
    }
    ASSERT_NE(shared, UINT32_MAX);
    const std::string text{bytes.string_view()};

    const auto root = add("root.uti.json", item({"sb_a", "sb_b"}).dump());
    const auto repeated = add("repeated.uti.json", item({"sb_a", "sb_a"}).dump());
    dependency("sb_a.uti", text);
    dependency("sb_b.uti", text);
    mount_base();
    const std::array roots{BlueprintResourceRoot{1, {Resref{"sb_a"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error; // Each source fits its own payload budget.
    EXPECT_GT(output.data().costs[0].payload_bytes, 32u * 1024 * 1024);
    EXPECT_LT(output.data().costs[0].source_bytes, 2u * 1024 * 1024);
    rejects(repeated, "payload byte budget"); // One acquired winner still costs twice when used twice.
    EXPECT_NE(error.find("expanded source=0 referenced_source=1"), error.npos) << error;
    rejects(root, "encoded payload budget");
}

TEST_F(CatalogBlueprintReading, InvalidCatalogBatchesAndChangedGenerationsAreAtomic)
{
    const auto id = add("root.uti.json", item({"sb_leaf"}).dump());
    dependency("sb_leaf.uti.json", item().dump());
    auto* container = mount();
    ASSERT_TRUE(read(id)) << error;
    const auto saved = snapshot();
    const std::array<uint32_t, 2> duplicates{id, id};
    EXPECT_FALSE(read_catalog_blueprints(catalog, duplicates, output, error));
    const std::array<uint32_t, browser_request_limit + 1> oversized{};
    EXPECT_FALSE(read_catalog_blueprints(catalog, oversized, output, error));
    EXPECT_EQ(snapshot(), saved);
    rejects(0, "Unknown");
    rejects(99, "Unknown");
    catalog.world = 0;
    rejects(id, "Invalid blueprint catalog");
    catalog.world = saved["world"].get<uint64_t>();
    catalog.generation = 0;
    rejects(id, "Invalid blueprint catalog");
    catalog.generation = saved["generation"].get<uint64_t>();
    container->invalidate = &catalog;
    rejects(id, "generations changed");
    container->invalidate = nullptr;
    --catalog.generation;
    const auto row = catalog.resources[0];
    for (int variation = 0; variation < 7; ++variation) {
        SCOPED_TRACE(variation);
        if (variation == 0) { catalog.resources[0].id = 2; }
        if (variation == 1) { catalog.resources[0].path = "../root.uti.json"; }
        if (variation == 2) { catalog.resources[0].type = ResourceType::caf; }
        if (variation == 3) { catalog.resources[0].format = "tiles"; }
        if (variation == 4) { catalog.resources[0].size = 0; }
        if (variation == 5) {
            catalog.resources[0].path = "root.bic.json";
            catalog.resources[0].type = ResourceType::bic;
        }
        if (variation == 6) { catalog.resources[0].format = "gff"; }
        EXPECT_FALSE(read(id));
        EXPECT_EQ(snapshot(), saved);
        catalog.resources[0] = row;
    }
    std::ofstream{catalog.sources[0].path, std::ios::app} << ' ';
    rejects(id, "Module changed");
    kernel::resman().unfreeze();
    rejects(id, "not frozen");
    kernel::resman().build_registry();
    ASSERT_TRUE(read_catalog_blueprints(catalog, {}, output, error)) << error;
    EXPECT_TRUE(output.data().sources.empty());
    EXPECT_TRUE(output.data().documents.empty());
    EXPECT_TRUE(output.data().counts.empty());
}

TEST_F(CatalogBlueprintReading, ResourceRootsPreserveRegistryWinnersRepeatedRowsAndSharedDependencies)
{
    const auto exact = item().dump();
    const auto winner = item({"sb_bag", "sb_bag"}).dump();
    const auto id = add("sb_root.uti.json", exact);
    dependency("sb_root.uti.json", winner);
    dependency("sb_bag.uti.json", item({"sb_leaf"}).dump());
    dependency("sb_leaf.uti.json", exact);
    auto* container = mount();
    ASSERT_TRUE(read(id)) << error;
    EXPECT_EQ(output.data().sources[0].bytes.string_view(), exact);
    EXPECT_TRUE(container->reads.empty());
    const std::array roots{BlueprintResourceRoot{19, {Resref{"sb_root"}, ResourceType::uti}},
        BlueprintResourceRoot{43, {Resref{"sb_root"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    EXPECT_EQ(output.data().documents, (std::vector<uint32_t>{19, 43}));
    ASSERT_EQ(output.data().sources.size(), 4u);
    EXPECT_EQ(output.data().sources[0].bytes.string_view(), winner);
    EXPECT_EQ(output.data().sources[1].bytes.string_view(), winner);
    EXPECT_EQ(output.data().references, (std::vector<std::vector<uint32_t>>{{2, 2}, {2, 2}, {3}, {}}));
    EXPECT_EQ(output.data().counts[0].objects, 5u);
    EXPECT_EQ(output.data().counts[0], output.data().counts[1]);
    EXPECT_EQ(container->reads.at("sb_root.uti"), 2u);
    EXPECT_EQ(container->reads.at("sb_bag.uti"), 1u);
    EXPECT_EQ(container->reads.at("sb_leaf.uti"), 1u);
    const auto saved = snapshot();
    fs::remove_all(directory);
    EXPECT_EQ(snapshot(), saved);
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogBlueprintReading, InvalidResourceRootBatchesRejectBeforeReadingAnySource)
{
    dependency("sb_root.uti.json", item().dump());
    auto* container = mount();
    const std::array roots{BlueprintResourceRoot{1, {Resref{"sb_root"}, ResourceType::uti}},
        BlueprintResourceRoot{browser_catalog_limit, {Resref{"sb_root"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    const auto saved = snapshot();
    container->reads.clear();
    for (int variation = 0; variation < 7; ++variation) {
        auto invalid = roots;
        if (variation == 0) { invalid[1].id = 0; }
        if (variation == 1) { invalid[1].id = browser_catalog_limit + 1; }
        if (variation == 2) { invalid[1].id = roots[0].id; }
        if (variation == 3) { invalid[1].resource.resref = {}; }
        if (variation == 4) { invalid[1].resource.type = ResourceType::mdl; }
        if (variation == 5) { invalid[1].resource.type = ResourceType::caf; }
        if (variation == 6) { invalid[1].resource.type = ResourceType::bic; }
        EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, invalid, output, error)) << variation;
        EXPECT_NE(error.find("root=1"), error.npos) << error;
        EXPECT_EQ(snapshot(), saved);
    }
    EXPECT_FALSE(read_resource_blueprints(0, catalog.generation, roots, output, error));
    EXPECT_FALSE(read_resource_blueprints(catalog.world, 0, roots, output, error));
    const std::array<BlueprintResourceRoot, browser_request_limit + 1> oversized{};
    EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, oversized, output, error));
    kernel::resman().unfreeze();
    EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error));
    EXPECT_NE(error.find("not frozen"), error.npos);
    EXPECT_TRUE(container->reads.empty());
    EXPECT_EQ(snapshot(), saved);
    kernel::resman().build_registry();
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, {}, output, error)) << error;
    EXPECT_TRUE(output.data().documents.empty() && output.data().sources.empty() && output.data().counts.empty());
}

TEST_F(CatalogBlueprintReading, ResourceReadFailuresAndEpochChangesPreserveFrozenOutputs)
{
    dependency("sb_good.uti.json", item().dump());
    dependency("sb_cycle.uti.json", item({"sb_cycle"}).dump());
    dependency("sb_missing_child.uti.json", item({"sb_absent"}).dump());
    dependency("sb_empty.uti", "");
    dependency("sb_bad.uti.json", "{");
    dependency("sb_large.uti", "");
    fs::resize_file(directory / "dependencies/sb_large.uti", catalog_read_bytes_limit + 1);
    auto* container = mount();
    const std::array good{BlueprintResourceRoot{1, {Resref{"sb_good"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, good, output, error)) << error;
    const auto saved = snapshot();
    for (const auto name : {"sb_absent", "sb_cycle", "sb_missing_child", "sb_empty", "sb_bad", "sb_large"}) {
        const std::array invalid{good[0], BlueprintResourceRoot{2, {Resref{name}, ResourceType::uti}}};
        EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, invalid, output, error)) << name;
        EXPECT_NE(error.find(name), error.npos) << error;
        EXPECT_EQ(snapshot(), saved);
    }
    container->unfreeze_during_read = true;
    EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, good, output, error));
    EXPECT_NE(error.find("generations changed"), error.npos) << error;
    EXPECT_EQ(snapshot(), saved);
    container->unfreeze_during_read = false;
    kernel::resman().build_registry();
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogBlueprintReading, ResourceRootByteBudgetIsSharedAcrossAllRows)
{
    auto value = item();
    value["object"]["comment"] = std::string(5 * 1024 * 1024, 'x');
    dependency("sb_large.uti.json", value.dump());
    mount();
    const std::array roots{BlueprintResourceRoot{1, {Resref{"sb_large"}, ResourceType::uti}},
        BlueprintResourceRoot{2, {Resref{"sb_large"}, ResourceType::uti}},
        BlueprintResourceRoot{3, {Resref{"sb_large"}, ResourceType::uti}},
        BlueprintResourceRoot{4, {Resref{"sb_large"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, std::span{roots}.first(3), output, error)) << error;
    const auto saved = snapshot();
    EXPECT_FALSE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error));
    EXPECT_NE(error.find("sb_large"), error.npos) << error;
    EXPECT_EQ(snapshot(), saved);
}

class CatalogBlueprintLoading : public CatalogBlueprintReading {
protected:
    CatalogBlueprints owner;
    void TearDown() override
    {
        if (owner.world) {
            std::vector<uint32_t> ids;
            for (const auto& root : owner.roots) {
                if (root.document) { ids.push_back(root.document); }
            }
            EXPECT_TRUE(release_catalog_blueprints(owner, ids, error)) << error;
        }
        CatalogBlueprintReading::TearDown();
    }
    void initialize()
    {
        if (!owner.world) {
            owner.world = output.data().world;
            owner.generation = output.data().generation;
            owner.service_generation = output.data().service_generation;
            owner.resource_generation = output.data().resource_generation;
        }
    }
    Json full_item(std::initializer_list<const char*> references = {})
    {
        const auto path = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/cloth028.uti";
        auto* value = kernel::objects().load_file<Item>(path);
        Json result;
        EXPECT_NE(value, nullptr);
        EXPECT_TRUE(serialize(value, result, SerializationProfile::blueprint));
        kernel::objects().destroy(value->handle());
        result["components"]["inventory"] = item(references)["components"]["inventory"];
        return result;
    }
    Json native_snapshot(ObjectHandle handle)
    {
        Json value;
        const auto result = object_to_component_propset_json(kernel::objects().get_object_base(handle), value,
            &kernel::runtime(), SerializationProfile::instance);
        EXPECT_TRUE(result) << result.error;
        return value;
    }
    bool load(std::span<const uint32_t> ids, std::span<ObjectHandle> handles)
    {
        if (!read_catalog_blueprints(catalog, ids, output, error)) { return false; }
        initialize();
        return load_catalog_blueprints(owner, output, handles, error);
    }
};

TEST_F(CatalogBlueprintLoading, WinningCatalogDocumentsUseExactEntriesAndIgnoreExternalWinners)
{
    const auto module = directory / "module";
    for (const auto* path : {"module/a", "module/b", "hak/fixture", "base"}) {
        fs::create_directories(directory / path);
    }
    const auto bytes = full_item().dump();
    std::ofstream{module / "module.ifo.json"} << "{}";
    // Identical contents deliberately cannot identify the winning physical file.
    for (const auto* path : {"module/a/sb_same.uti.json", "module/b/sb_same.uti.json",
             "module/sb_hak.uti.json", "module/sb_override.uti.json", "hak/fixture/sb_hak.uti.json",
             "dependencies/sb_override.uti.json", "base/sb_base.uti.json"}) {
        std::ofstream{directory / path} << bytes;
    }
    auto& resources = kernel::resman();
    resources.unfreeze();
    ASSERT_TRUE(resources.load_module(module));
    ASSERT_EQ(resources.load_module_haks({"fixture"}, {directory / "hak"}), 1u);
    ASSERT_TRUE(resources.add_override_container(directory, "dependencies"));
    ASSERT_TRUE(resources.add_base_container(directory, "base"));
    resources.build_registry();
    ASSERT_TRUE(build_browser_catalog(catalog, catalog.world, error)) << error;
    const std::array roots{
        BlueprintResourceRoot{1, {Resref{"sb_same"}, ResourceType::uti}},
        BlueprintResourceRoot{2, {Resref{"sb_hak"}, ResourceType::uti}},
        BlueprintResourceRoot{3, {Resref{"sb_override"}, ResourceType::uti}},
        BlueprintResourceRoot{4, {Resref{"sb_base"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    const auto winning = std::ranges::find(catalog.resources, "a/sb_same.uti.json", &CatalogResource::path);
    const auto losing = std::ranges::find(catalog.resources, "b/sb_same.uti.json", &CatalogResource::path);
    ASSERT_NE(winning, catalog.resources.end());
    ASSERT_NE(losing, catalog.resources.end());
    const std::array<uint32_t, 4> expected{winning->id, 0, 0, 0};
    std::array<uint32_t, 4> documents{99, 99, 99, 99};
    ASSERT_TRUE(resolve_catalog_blueprint_documents(catalog, output, documents, error)) << error;
    EXPECT_EQ(documents, expected);
    EXPECT_NE(documents[0], losing->id);
    fs::remove_all(module); // Provenance uses the pinned snapshot, not filesystem reads.
    ASSERT_TRUE(resolve_catalog_blueprint_documents(catalog, output, documents, error)) << error;
    EXPECT_EQ(documents, expected);
    const auto saved_path = catalog.sources[winning->id - 1].path;
    catalog.sources[winning->id - 1].path = directory / "other.uti.json";
    EXPECT_FALSE(resolve_catalog_blueprint_documents(catalog, output, documents, error));
    EXPECT_EQ(documents, expected);
    catalog.sources[winning->id - 1].path = saved_path;
    EXPECT_FALSE(resolve_catalog_blueprint_documents(catalog, output, std::span{documents}.first(1), error));
    EXPECT_EQ(documents, expected);
    ++catalog.generation;
    EXPECT_FALSE(resolve_catalog_blueprint_documents(catalog, output, documents, error));
    EXPECT_EQ(documents, expected);
    --catalog.generation;
    resources.unfreeze();
    EXPECT_FALSE(resolve_catalog_blueprint_documents(catalog, output, documents, error));
    EXPECT_EQ(documents, expected);
    resources.build_registry();
    EXPECT_FALSE(resolve_catalog_blueprint_documents(catalog, output, documents, error));
    EXPECT_EQ(documents, expected);
}

TEST_F(CatalogBlueprintLoading, PreparedImagesSurviveMovesAndFailedReplacement)
{
    const auto json = full_item();
    const std::array ids{add("json.uti.json", json.dump()), add("other.uti.json", json.dump())};
    ASSERT_TRUE(read_catalog_blueprints(catalog, ids, output, error)) << error;
    initialize();
    CatalogBlueprintSources moved{std::move(output)};
    output = {};
    const auto bad = add("bad.uti.json", "!");
    EXPECT_FALSE(read_catalog_blueprints(catalog, {&bad, 1}, moved, error));
    ASSERT_EQ(moved.data().documents, (std::vector<uint32_t>{ids.begin(), ids.end()}));
    output = std::move(moved);
    fs::remove_all(directory);
    std::array<ObjectHandle, 2> handles;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
    const auto first = handles;
    ASSERT_TRUE(release_catalog_blueprints(owner, ids, error)) << error;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
    for (size_t i = 0; i < handles.size(); ++i) {
        EXPECT_NE(first[i], handles[i]);
        EXPECT_FALSE(kernel::objects().valid(first[i]));
        EXPECT_TRUE(kernel::objects().valid(handles[i]));
    }
}

TEST_F(CatalogBlueprintLoading, InstalledLegacyImagesSurviveMovesSourceRemovalAndRetry)
{
    const auto bytes = ByteArray::from_file(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/cloth028.uti");
    dependency("sb_move.uti", std::string{bytes.string_view()});
    mount_base();
    const std::array roots{BlueprintResourceRoot{1, {Resref{"sb_move"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    initialize();
    CatalogBlueprintSources moved{std::move(output)};
    output = {};
    const auto invalid = add("invalid.uti.json", "!");
    EXPECT_FALSE(read_catalog_blueprints(catalog, {&invalid, 1}, moved, error));
    output = std::move(moved);
    fs::remove_all(directory);
    ObjectHandle handle;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, {&handle, 1}, error)) << error;
    const auto first = handle;
    const auto snapshot = native_snapshot(handle);
    ASSERT_TRUE(release_catalog_blueprints(owner, {&roots[0].id, 1}, error)) << error;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, {&handle, 1}, error)) << error;
    EXPECT_NE(first, handle);
    EXPECT_FALSE(kernel::objects().valid(first));
    EXPECT_EQ(native_snapshot(handle), snapshot);
}

TEST_F(CatalogBlueprintLoading, FrozenNestedSourcesBindDistinctHandlesWithoutRereadingFiles)
{
    const auto leaf = full_item();
    const auto bag = full_item({"sb_leaf"});
    const auto root = full_item({"sb_bag", "sb_bag"});
    const std::array ids{add("left/same.uti.json", root.dump()), add("right/same.uti.json", leaf.dump())};
    dependency("sb_leaf.uti.json", leaf.dump());
    dependency("sb_bag.uti.json", bag.dump());
    auto* container = mount();
    ASSERT_TRUE(read_catalog_blueprints(catalog, ids, output, error)) << error;
    initialize();
    const auto reads = container->reads;
    fs::remove_all(directory); // Only acquired bytes remain available.
    std::array<ObjectHandle, 2> handles, again;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
    EXPECT_NE(handles[0], handles[1]);
    EXPECT_EQ(kernel::objects().object_count(), before + 6);
    EXPECT_EQ(container->reads, reads);
    const std::array roots{WorkspaceGraphRoot{handles[0], ids[0], SerializationProfile::blueprint},
        WorkspaceGraphRoot{handles[1], ids[1], SerializationProfile::blueprint}};
    std::vector<WorkspaceGraph> graphs;
    ASSERT_TRUE(collect_workspace_graphs(kernel::objects(), owner.world, roots, graphs, error)) << error;
    ASSERT_EQ(graphs[0].nodes.size(), 5u);
    EXPECT_NE(graphs[0].nodes[1].object, graphs[0].nodes[2].object);
    EXPECT_EQ(graphs[0].nodes[3].parent, 1u);
    EXPECT_EQ(graphs[0].nodes[4].parent, 2u);
    for (size_t i = 1; i < graphs[0].nodes.size(); ++i) {
        EXPECT_EQ(kernel::objects().get_object_base(graphs[0].nodes[i].object)->uuid, uuids::uuid{});
    }
    ASSERT_TRUE(load_catalog_blueprints(owner, output, again, error)) << error;
    EXPECT_EQ(handles, again);
    EXPECT_EQ(kernel::objects().object_count(), before + 6);
    EXPECT_EQ(container->reads, reads);
    ASSERT_TRUE(release_catalog_blueprints(owner, std::span{ids}.first(1), error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before + 1);
    for (const auto& node : graphs[0].nodes) {
        EXPECT_FALSE(kernel::objects().valid(node.object));
    }
    EXPECT_TRUE(kernel::objects().valid(handles[1]));
}

TEST_F(CatalogBlueprintLoading, BlueprintInstanceSerializationEmbedsIndependentNestedReferences)
{
    auto leaf = full_item();
    auto bag = full_item({"sb_leaf"});
    auto root = full_item({"sb_bag", "sb_bag"});
    // Source-only extensions are deliberately observed here: a placement path
    // must preserve them separately rather than assume native serialization does.
    leaf["object"]["future_leaf"] = {{"value", 17}};
    bag["object"]["future_bag"] = {{"value", 23}};
    root["object"]["future_root"] = {{"value", 31}};
    root["components"]["inventory"][0]["future_row"] = "retain row metadata";
    dependency("sb_leaf.uti.json", leaf.dump());
    dependency("sb_bag.uti.json", bag.dump());
    dependency("sb_root.uti.json", root.dump());
    auto* container = mount();
    const std::array roots{BlueprintResourceRoot{1, {Resref{"sb_root"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    initialize();
    const auto reads = container->reads;
    fs::remove_all(directory);
    std::array<ObjectHandle, 1> handles;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
    const auto instance = native_snapshot(handles[0]);
    const auto& inventory = instance.at("components").at("inventory");
    ASSERT_EQ(inventory.size(), 2u);
    for (const auto& row : inventory) {
        const auto& embedded = row.at("item");
        ASSERT_TRUE(embedded.is_object());
        const auto& children = embedded.at("components").at("inventory");
        ASSERT_EQ(children.size(), 1u);
        ASSERT_TRUE(children[0].at("item").is_object());
        EXPECT_FALSE(embedded.at("object").contains("future_bag"));
        EXPECT_FALSE(children[0].at("item").at("object").contains("future_leaf"));
    }
    EXPECT_FALSE(instance.at("object").contains("future_root"));

    auto* copy = kernel::objects().load_instance<Item>(instance);
    ASSERT_NE(copy, nullptr);
    auto cleanup = scope_exit([&] { kernel::objects().destroy(copy->handle()); });
    EXPECT_EQ(native_snapshot(copy->handle()), instance);
    const std::array graph_roots{
        WorkspaceGraphRoot{handles[0], 1, SerializationProfile::blueprint},
        WorkspaceGraphRoot{copy->handle(), 2, SerializationProfile::instance}};
    std::vector<WorkspaceGraph> graphs;
    ASSERT_TRUE(collect_workspace_graphs(kernel::objects(), owner.world, graph_roots, graphs, error)) << error;
    ASSERT_EQ(graphs.size(), 2u);
    ASSERT_EQ(graphs[0].nodes.size(), 5u);
    ASSERT_EQ(graphs[1].nodes.size(), 5u);
    for (const auto& source : graphs[0].nodes) {
        for (const auto& placed : graphs[1].nodes) {
            EXPECT_NE(source.object, placed.object);
        }
    }
    EXPECT_EQ(container->reads, reads);
    EXPECT_EQ(kernel::objects().object_count(), before + 10);

    const std::array source_nodes{
        WorkspaceBlueprintSource{&root, ObjectType::item, "sb_root.uti.json"},
        WorkspaceBlueprintSource{&bag, ObjectType::item, "sb_bag.uti.json"},
        WorkspaceBlueprintSource{&bag, ObjectType::item, "sb_bag.uti.json"},
        WorkspaceBlueprintSource{&leaf, ObjectType::item, "sb_leaf.uti.json"},
        WorkspaceBlueprintSource{&leaf, ObjectType::item, "sb_leaf.uti.json"}};
    const std::array compose{
        WorkspaceBlueprintInstanceSource{&graphs[0], &instance, source_nodes},
        WorkspaceBlueprintInstanceSource{&graphs[0], &instance, source_nodes}};
    std::array<Json, 2> archives;
    ASSERT_TRUE(compose_workspace_blueprint_instances(owner.world, compose, archives, error)) << error;
    std::vector<uuids::uuid> all_ids;
    for (const auto& archive : archives) {
        EXPECT_EQ(archive.at("object").at("future_root"), root.at("object").at("future_root"));
        const auto& items = archive.at("components").at("inventory");
        EXPECT_EQ(items[0].at("future_row"), "retain row metadata");
        for (const auto& row : items) {
            const auto& embedded = row.at("item");
            EXPECT_EQ(embedded.at("object").at("future_bag"), bag.at("object").at("future_bag"));
            const auto& nested = embedded.at("components").at("inventory")[0].at("item");
            EXPECT_EQ(nested.at("object").at("future_leaf"), leaf.at("object").at("future_leaf"));
        }
        const WorkspaceInstanceSource identity_source{&archive, ObjectType::item};
        std::vector<uuids::uuid> ids;
        ASSERT_TRUE(read_workspace_instance_identities({&identity_source, 1}, {&ids, 1}, error)) << error;
        ASSERT_EQ(ids.size(), 5u);
        all_ids.insert(all_ids.end(), ids.begin(), ids.end());
        auto* placed = kernel::objects().load_instance<Item>(archive);
        ASSERT_NE(placed, nullptr);
        kernel::objects().destroy(placed->handle());
    }
    std::sort(all_ids.begin(), all_ids.end());
    EXPECT_EQ(std::adjacent_find(all_ids.begin(), all_ids.end()), all_ids.end());
    EXPECT_EQ(native_snapshot(handles[0]), instance);
    EXPECT_EQ(container->reads, reads);
    const auto saved = archives;
    auto wrong_sources = source_nodes;
    wrong_sources[1].path = "wrong.uti.json";
    auto invalid = compose;
    invalid[1].sources = wrong_sources;
    EXPECT_FALSE(compose_workspace_blueprint_instances(owner.world, invalid, archives, error));
    EXPECT_EQ(archives, saved);
    invalid = compose;
    invalid[1].instance = nullptr;
    EXPECT_FALSE(compose_workspace_blueprint_instances(owner.world, invalid, archives, error));
    EXPECT_EQ(archives, saved);

    // The catalog owns the real source-index mapping; callers only supply
    // accepted overlays for the sources they have changed, without file IO.
    root["nwn1.propsets.ItemStats"]["charges"] = 9;
    leaf["nwn1.propsets.ItemStats"]["charges"] = 21;
    const auto leaf_source = std::ranges::find_if(output.data().sources, [](const auto& source) {
        return source.name.resref == Resref{"sb_leaf"};
    });
    ASSERT_NE(leaf_source, output.data().sources.end());
    const std::array overlays{CatalogBlueprintSourceOverlay{0, &root},
        CatalogBlueprintSourceOverlay{static_cast<uint32_t>(leaf_source - output.data().sources.begin()), &leaf}};
    Json composed;
    ASSERT_TRUE(compose_catalog_blueprint_instances(owner, output, overlays, {&composed, 1}, error)) << error;
    EXPECT_EQ(composed.at("nwn1.propsets.ItemStats").at("charges"), 9);
    for (const auto& row : composed.at("components").at("inventory")) {
        const auto& child = row.at("item").at("components").at("inventory")[0].at("item");
        EXPECT_EQ(child.at("nwn1.propsets.ItemStats").at("charges"), 21);
        EXPECT_EQ(child.at("object").at("future_leaf"), leaf.at("object").at("future_leaf"));
    }
    EXPECT_EQ(native_snapshot(handles[0]), instance);
    EXPECT_EQ(container->reads, reads);
    const auto saved_composed = composed;
    const std::array repeated_overlays{overlays[0], overlays[0]};
    EXPECT_FALSE(compose_catalog_blueprint_instances(owner, output, repeated_overlays, {&composed, 1}, error));
    EXPECT_EQ(composed, saved_composed);
    ++owner.generation;
    EXPECT_FALSE(compose_catalog_blueprint_instances(owner, output, overlays, {&composed, 1}, error));
    EXPECT_EQ(composed, saved_composed);
    --owner.generation;
    root["components"]["inventory"][0]["position"][0] = 7;
    EXPECT_FALSE(compose_catalog_blueprint_instances(owner, output, overlays, {&composed, 1}, error));
    EXPECT_EQ(composed, saved_composed);
    EXPECT_FALSE(compose_workspace_blueprint_instances(owner.world, compose, archives, error));
    EXPECT_EQ(archives, saved);
}

TEST_F(CatalogBlueprintLoading, NineInstalledLegacyTypesAndNativeCreatureMatchOrdinaryLoading)
{
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    std::vector<BlueprintResourceRoot> roots;
    std::vector<Json> expected;
    const auto append = [&]<typename T>(const char* name) {
        const auto bytes = ByteArray::from_file(base / name);
        const auto filename = "sb_" + std::string{name};
        dependency(filename.c_str(), std::string{bytes.string_view()});
        roots.push_back({static_cast<uint32_t>(roots.size() + 1), Resource::from_path(path_from_string(filename))});
        auto* object = kernel::objects().load_file<T>(base / name);
        ASSERT_NE(object, nullptr);
        expected.push_back(native_snapshot(object->handle()));
        kernel::objects().destroy(object->handle());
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
    append.operator()<Creature>("drorry.utc.json");
    ASSERT_EQ(expected.size(), roots.size());
    mount_base();
    for (size_t first = 0; first < roots.size(); first += browser_request_limit) {
        const auto count = std::min(size_t{browser_request_limit}, roots.size() - first);
        std::array<ObjectHandle, browser_request_limit> handles;
        ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, std::span{roots}.subspan(first, count), output, error)) << error;
        initialize();
        ASSERT_TRUE(load_catalog_blueprints(owner, output, std::span{handles}.first(count), error)) << error;
        const auto objects_before_composition = kernel::objects().object_count();
        std::array<Json, browser_request_limit> archives;
        ASSERT_TRUE(compose_catalog_blueprint_instances(owner, output, {}, std::span{archives}.first(count), error)) << error;
        EXPECT_EQ(kernel::objects().object_count(), objects_before_composition);
        for (size_t n = 0; n < count; ++n) {
            EXPECT_EQ(native_snapshot(handles[n]), expected[first + n]) << roots[first + n].id;
            const WorkspaceInstanceSource source{&archives[n], static_cast<ObjectType>(handles[n].type)};
            std::vector<uuids::uuid> identities;
            ASSERT_TRUE(read_workspace_instance_identities({&source, 1}, {&identities, 1}, error)) << error;
            EXPECT_EQ(identities.size(), output.data().counts[n].objects);
        }
    }
}

TEST_F(CatalogBlueprintLoading, ResourceRootsMaterializeRepeatedEncounterSourcesWithoutNativeSharing)
{
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/renderer/equipped_bow";
    const auto encounter = Json::parse(ByteArray::from_file(base / "pause_test_enc.ute.json").string_view());
    const auto& spawns = encounter.at("nwn1.propsets.EncounterState").at("creatures");
    ASSERT_EQ(spawns.size(), 2u);
    ASSERT_EQ(spawns[0].at("resref"), spawns[1].at("resref"));
    const auto bytes = ByteArray::from_file(base / "pause_test_arch.utc.json");
    dependency("pause_test_arch.utc.json", std::string{bytes.string_view()});
    auto* container = mount();
    auto* native = kernel::objects().load<Creature>(Resref{"pause_test_arch"});
    ASSERT_NE(native, nullptr);
    const auto expected = native_snapshot(native->handle());
    kernel::objects().destroy(native->handle());
    std::array<BlueprintResourceRoot, 2> roots;
    for (size_t i = 0; i < roots.size(); ++i) {
        roots[i] = {static_cast<uint32_t>(i + 1), {Resref{spawns[i].at("resref").get<std::string>()}, ResourceType::utc}};
    }
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    initialize();
    const auto reads = container->reads;
    fs::remove_all(directory); // Materialize from captured bytes, not source rereads.
    std::array<ObjectHandle, 2> handles, again;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
    EXPECT_NE(handles[0], handles[1]);
    EXPECT_EQ(native_snapshot(handles[0]), expected);
    EXPECT_EQ(native_snapshot(handles[1]), expected);
    EXPECT_EQ(container->reads, reads);
    ASSERT_TRUE(load_catalog_blueprints(owner, output, again, error)) << error;
    EXPECT_EQ(handles, again);
    ASSERT_TRUE(release_catalog_blueprints(owner, std::span{&roots[0].id, 1}, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(handles[0]));
    EXPECT_TRUE(kernel::objects().valid(handles[1]));
    RecordProperty("encounter_source_rows", 2);
    RecordProperty("root_receipt_bytes", int(sizeof(CatalogBlueprintRoot)));
}

TEST_F(CatalogBlueprintLoading, InstalledCreatureResourceRetainsInventoryAndEquipmentGraph)
{
    const auto bytes = ByteArray::from_file(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/drorry.utc");
    dependency("sb_drorry.utc", std::string{bytes.string_view()});
    mount_base();
    const Resource key{Resref{"sb_drorry"}, ResourceType::utc};
    ResourceLayer layer{};
    ASSERT_TRUE(kernel::resman().resource_layers({&key, 1}, {&layer, 1}));
    ASSERT_EQ(layer, ResourceLayer::base);
    const std::array roots{BlueprintResourceRoot{11, key}};
    auto* native = kernel::objects().load<Creature>(roots[0].resource.resref);
    ASSERT_NE(native, nullptr);
    const auto expected = native_snapshot(native->handle());
    kernel::objects().destroy(native->handle());
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    ASSERT_EQ(output.data().counts.size(), 1u);
    EXPECT_EQ(output.data().counts[0].objects, 9u);
    initialize();
    std::array<ObjectHandle, 1> handles;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
    EXPECT_EQ(native_snapshot(handles[0]), expected);
    EXPECT_EQ(kernel::objects().object_count(), before + 9);
    fs::remove_all(directory);
    Json archive;
    ASSERT_TRUE(compose_catalog_blueprint_instances(owner, output, {}, {&archive, 1}, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before + 9);
    auto* instance = kernel::objects().load_instance<Creature>(archive);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(kernel::objects().object_count(), before + 18);
    kernel::objects().destroy(instance->handle());
    ASSERT_TRUE(release_catalog_blueprints(owner, std::span{&roots[0].id, 1}, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before);
    RecordProperty("resource_creature_native_objects", 9);
}

TEST_F(CatalogBlueprintLoading, ResidentResourceIdentityCannotAliasAnotherKeyWithEqualCosts)
{
    const auto bytes = full_item().dump();
    dependency("sb_first.uti.json", bytes);
    dependency("sb_other.uti.json", bytes);
    mount();
    std::array roots{BlueprintResourceRoot{11, {Resref{"sb_first"}, ResourceType::uti}}};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    initialize();
    std::array<ObjectHandle, 1> handles;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
    const auto previous = owner.roots;
    const auto saved = handles;
    const auto counts = output.data().counts;
    roots[0].resource.resref = Resref{"sb_other"};
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, roots, output, error)) << error;
    ASSERT_EQ(output.data().counts, counts);
    EXPECT_FALSE(load_catalog_blueprints(owner, output, handles, error));
    EXPECT_NE(error.find("resource key changed"), error.npos) << error;
    EXPECT_NE(error.find("sb_first"), error.npos) << error;
    EXPECT_NE(error.find("sb_other"), error.npos) << error;
    EXPECT_EQ(owner.roots, previous);
    EXPECT_EQ(handles, saved);
    EXPECT_EQ(kernel::objects().object_count(), before + 1);
}

std::vector<ObjectHandle>* destroyed_blueprints = nullptr;
void record_destroyed_blueprints(ObjectBase* object)
{
    destroyed_blueprints->push_back(object->handle());
}

TEST_F(CatalogBlueprintLoading, PartialDeserializationRollsBackObjectsComponentsTagsAndPropsets)
{
    const auto good = full_item({"sb_leaf"});
    dependency("sb_leaf.uti.json", full_item().dump());
    mount();
    const std::array initial{add("resident.uti.json", good.dump())};
    std::array<ObjectHandle, 1> resident;
    ASSERT_TRUE(load(initial, resident)) << error;
    auto bad = good;
    bad["propsets"] = "invalid";
    const std::array ids{add("first.uti.json", good.dump()), add("bad.uti.json", bad.dump())};
    std::array<ObjectHandle, 2> handles{resident[0], resident[0]};
    const auto published = owner.roots;
    const auto stats = kernel::objects().stats();
    std::vector<ObjectHandle> destroyed;
    const auto previous = kernel::objects().destroy_callback_;
    destroyed_blueprints = &destroyed;
    kernel::objects().set_destroy_callback(record_destroyed_blueprints);
    SCOPE_EXIT([&] { kernel::objects().set_destroy_callback(previous); destroyed_blueprints = nullptr; });
    EXPECT_FALSE(load(ids, handles));
    EXPECT_NE(error.find("deserialization failed"), error.npos) << error;
    EXPECT_EQ(owner.roots, published);
    EXPECT_EQ(handles[0], resident[0]);
    EXPECT_EQ(handles[1], resident[0]);
    EXPECT_EQ(kernel::objects().stats(), stats);
    ASSERT_FALSE(destroyed.empty());
    const auto schema = kernel::runtime().type_id("nwn1.propsets.ItemStats", false);
    for (const auto handle : destroyed) {
        EXPECT_FALSE(kernel::objects().valid(handle));
        EXPECT_NE(kernel::runtime().find_propset_ref(schema, handle).storage, smalls::ValueStorage::propset);
    }
    ASSERT_TRUE(load(initial, resident)) << error;
}

TEST_F(CatalogBlueprintLoading, InvalidOwnersLayoutsAndReleaseBatchesPreservePublishedRoots)
{
    const std::array ids{add("one.uti.json", full_item().dump())};
    std::array<ObjectHandle, 1> handles;
    ASSERT_TRUE(load(ids, handles)) << error;
    const auto roots = owner.roots;
    const auto saved = handles;
    const auto stats = kernel::objects().stats();
    ASSERT_TRUE(read_catalog_blueprints(catalog, ids, output, error)) << error;
    for (size_t variation = 0; variation < 4; ++variation) {
        SCOPED_TRACE(variation);
        auto invalid = owner;
        if (variation == 0) { ++invalid.world; }
        if (variation == 1) { ++invalid.generation; }
        if (variation == 2) { ++invalid.service_generation; }
        if (variation == 3) { ++invalid.resource_generation; }
        EXPECT_FALSE(load_catalog_blueprints(invalid, output, handles, error));
        EXPECT_EQ(invalid.roots, roots);
        EXPECT_EQ(handles, saved);
        EXPECT_EQ(kernel::objects().stats(), stats);
    }
    const std::array<uint32_t, 2> repeated{ids[0], ids[0]}, unknown{ids[0], 999};
    EXPECT_FALSE(release_catalog_blueprints(owner, repeated, error));
    EXPECT_FALSE(release_catalog_blueprints(owner, unknown, error));
    ++owner.service_generation;
    EXPECT_FALSE(release_catalog_blueprints(owner, ids, error));
    --owner.service_generation;
    EXPECT_EQ(owner.roots, roots);
    EXPECT_EQ(kernel::objects().stats(), stats);
    ASSERT_TRUE(read_catalog_blueprints(catalog, ids, output, error)) << error;
    auto& runtime = kernel::runtime();
    auto* script = runtime.load_module_from_source("test.loaded_blueprint_layout", "[[transient, propset(Item)]] type Extra { x: int; };");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(runtime.get_or_compile_module(script), nullptr);
    runtime.prime_propset_pools();
    EXPECT_FALSE(load_catalog_blueprints(owner, output, handles, error));
    EXPECT_NE(error.find("profile layout costs changed"), error.npos) << error;
    EXPECT_EQ(owner.roots, roots);
    EXPECT_EQ(kernel::objects().stats(), stats);
    ASSERT_TRUE(read_catalog_blueprints(catalog, ids, output, error)) << error;
    EXPECT_FALSE(load_catalog_blueprints(owner, output, handles, error)); // Fresh inputs cannot bypass resident layout accounting.
    EXPECT_NE(error.find("release resident roots first"), error.npos) << error;
    ASSERT_TRUE(release_catalog_blueprints(owner, ids, error)) << error;
    ASSERT_TRUE(load_catalog_blueprints(owner, output, handles, error)) << error;
}

TEST_F(CatalogBlueprintLoading, RootCapacityAndResidentByteBudgetsRejectBeforeAllocation)
{
    const auto text = full_item().dump();
    for (size_t i = 0; i < workspace_graph_limit; i += browser_request_limit) {
        std::array<uint32_t, browser_request_limit> ids;
        std::array<ObjectHandle, browser_request_limit> handles;
        for (size_t n = 0; n < ids.size(); ++n) {
            ids[n] = add(fmt::format("root{}.uti.json", i + n), text);
        }
        ASSERT_TRUE(load(ids, handles)) << error;
    }
    const auto saved = owner.roots;
    std::array<ObjectHandle, 1> handle;
    const std::array extra{add("extra.uti.json", text)};
    EXPECT_FALSE(load(extra, handle));
    EXPECT_NE(error.find("root limit"), error.npos) << error;
    EXPECT_EQ(owner.roots, saved);
    EXPECT_EQ(kernel::objects().object_count(), before + workspace_graph_limit);
    std::vector<uint32_t> all;
    for (const auto& root : owner.roots) {
        all.push_back(root.document);
    }
    ASSERT_TRUE(release_catalog_blueprints(owner, all, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before);
    auto large = Json::parse(text);
    large["object"]["comment"] = std::string(13 * 1024 * 1024, 'x');
    const auto bytes = large.dump();
    for (size_t i = 0; i < 4; ++i) {
        const std::array id{add(fmt::format("large{}.uti.json", i), bytes)};
        ASSERT_TRUE(load(id, handle)) << error;
    }
    const std::array second{add("overflow.uti.json", bytes)};
    const auto published = owner.roots;
    uint32_t admitted_bytes = 0;
    for (const auto& root : owner.roots) {
        admitted_bytes += root.count.cost.source_bytes;
    }
    RecordProperty("admitted_source_bytes", admitted_bytes);
    RecordProperty("rejected_source_bytes", static_cast<uint32_t>(bytes.size()));
    EXPECT_FALSE(load(second, handle));
    EXPECT_NE(error.find("Resident blueprint budget"), error.npos) << error;
    EXPECT_NE(error.find("byte_limit=67108864"), error.npos) << error;
    EXPECT_EQ(owner.roots, published);
    EXPECT_EQ(kernel::objects().object_count(), before + 4);
}

} // namespace
