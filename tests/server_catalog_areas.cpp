#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/profiles/nwn1/area_gff_ownership.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/resources/StaticErf.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/catalog_views.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_graphs.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>

#include "server_checkpoint_allocations.hpp"

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr nwn1::AreaGffLimits legacy_limits{workspace_binding_limit, workspace_graph_depth_limit,
    view_objects_limit, view_cells_limit, 1024 * 1024, catalog_read_bytes_limit};

std::unique_ptr<Gff> archive(GffBuilder& builder)
{
    builder.build();
    ResourceData data;
    data.bytes = builder.to_byte_array();
    return std::make_unique<Gff>(std::move(data));
}

class CatalogAreaLoading : public ::testing::Test {
protected:
    fs::path directory;
    BrowserCatalog catalog;
    CatalogViews owner;
    Json source;
    std::string error;
    size_t before = 0;

    void SetUp() override
    {
        directory = fs::temp_directory_path() / ("rollnw-catalog-areas-" + server::detail::workspace_random_token());
        fs::create_directories(directory);
        catalog.world = 456;
        owner.authority.world = catalog.world;
        owner.authority.service_generation = kernel::services().generation();
        owner.generation = catalog.generation;
        const auto path = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
        Gff are{path / "test_area.are"}, git{path / "test_area.git"}, gic{path / "test_area.gic"};
        auto* area = kernel::objects().make<Area>();
        ASSERT_TRUE(deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
        area->clear();
        area->width = area->height = 1;
        area->tiles.resize(1);
        serialize(area, source);
        ASSERT_TRUE(source.is_object());
        kernel::objects().destroy(area->handle());
        before = kernel::objects().object_count();
    }
    void TearDown() override
    {
        for (auto& allocation : owner.allocations) {
            allocation.authoring_retained = false;
        }
        EXPECT_TRUE(release_catalog_views(owner, error)) << error;
        EXPECT_EQ(kernel::objects().object_count(), before);
        fs::remove_all(directory);
    }
    uint32_t add_source(std::string logical_path, ResourceType::type type, std::string format, const std::string& bytes)
    {
        const auto id = static_cast<uint32_t>(catalog.resources.size() + 1);
        const auto path = directory / (std::to_string(id) + ".source");
        std::ofstream file{path, std::ios::binary};
        file << bytes;
        file.close();
        catalog.resources.push_back({id, static_cast<uint32_t>(bytes.size()), static_cast<uint32_t>(type), std::move(logical_path), "area", std::move(format), false});
        catalog.sources.push_back({path, fs::last_write_time(path)});
        return id;
    }
    uint32_t add_bytes(const std::string& bytes)
    {
        return add_source(std::to_string(catalog.resources.size() + 1) + ".caf.json", ResourceType::caf, "json", bytes);
    }
    std::string legacy_bytes(std::string_view extension)
    {
        const auto file = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development" / ("test_area." + std::string{extension});
        const auto data = ResourceData::from_file(file);
        return std::string{data.bytes.string_view()};
    }
    uint32_t add_legacy(const std::string& stem)
    {
        const auto id = add_source(stem + ".are", ResourceType::are, "gff", legacy_bytes("are"));
        add_source(stem + ".git", ResourceType::git, "gff", legacy_bytes("git"));
        add_source(stem + ".gic", ResourceType::gic, "gff", legacy_bytes("gic"));
        return id;
    }
    uint32_t add(const Json& value) { return add_bytes(value.dump()); }
    bool load(uint32_t id, ObjectHandle& handle)
    {
        return load_catalog_areas(owner, catalog, std::span{&id, 1}, std::span{&handle, 1}, error);
    }
    Json item()
    {
        auto* value = kernel::objects().load_file<Item>(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/cloth028.uti");
        Json result;
        EXPECT_NE(value, nullptr);
        EXPECT_TRUE(serialize(value, result, SerializationProfile::instance));
        kernel::objects().destroy(value->handle());
        return result;
    }
};

class CatalogPreviewLoading : public CatalogAreaLoading {
protected:
    std::unique_ptr<StaticDirectory> preview_assets;
    void SetUp() override
    {
        ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
        CatalogAreaLoading::SetUp();
        fs::create_directories(directory / "installed");
        fs::copy_file(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/drorry.utc.json",
            directory / "installed/sb_preview.utc.json");
        auto& resources = kernel::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.add_base_container(directory, "installed"));
        resources.build_registry();
        const Resource key{Resref{"sb_preview"}, ResourceType::utc};
        ResourceLayer layer{};
        ASSERT_TRUE(resources.resource_layers({&key, 1}, {&layer, 1}));
        ASSERT_EQ(layer, ResourceLayer::base);
    }
    void TearDown() override
    {
        for (auto& root : owner.authority.roots) {
            root.pins = 0;
        }
        CatalogAreaLoading::TearDown();
        kernel::services().shutdown(); // Isolate the module and drop registry borrows before the fixture container.
        preview_assets.reset();
    }
    uint32_t encounter(std::initializer_list<const char*> references)
    {
        auto* value = kernel::objects().load_file<Encounter>(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/boundelementallo.ute");
        EXPECT_NE(value, nullptr);
        if (!value) { return 0; }
        Json native;
        EXPECT_TRUE(serialize(value, native, SerializationProfile::blueprint));
        kernel::objects().destroy(value->handle());
        auto& rows = native["nwn1.propsets.EncounterState"]["creatures"];
        const auto prototype = rows.at(0);
        rows = Json::array();
        for (const auto* reference : references) {
            auto row = prototype;
            row["resref"] = reference;
            rows.push_back(std::move(row));
        }
        return add_source(std::to_string(catalog.resources.size() + 1) + ".ute.json", ResourceType::ute, "json", native.dump());
    }
    ObjectHandle open(uint32_t id)
    {
        ObjectHandle result;
        EXPECT_TRUE(load_catalog_objects(owner, catalog, {&id, 1}, {&result, 1}, error)) << error;
        return result;
    }
};

TEST_F(CatalogPreviewLoading, RepeatedSourcesHaveIndependentGraphsAndFollowParentReaders)
{
    const std::array ids{encounter({"sb_preview", "sb_preview"}), encounter({"sb_preview", "sb_preview"})};
    std::array<ObjectHandle, 2> parents;
    ASSERT_TRUE(load_catalog_objects(owner, catalog, ids, parents, error)) << error;
    const auto count = kernel::objects().object_count();
    Json before_value, after_value;
    ASSERT_TRUE(serialize(kernel::objects().get<Encounter>(parents[0]), before_value, SerializationProfile::blueprint));
    ASSERT_TRUE(load_catalog_previews(owner, parents, error)) << error;
    ASSERT_EQ(kernel::objects().object_count(), count + 36);
    EXPECT_FALSE(unregister_view_roots(owner.authority, std::span{parents}.first(1), error));
    EXPECT_NE(error.find("preview-retaining"), error.npos) << error;
    ASSERT_TRUE(serialize(kernel::objects().get<Encounter>(parents[0]), after_value, SerializationProfile::blueprint));
    EXPECT_EQ(before_value, after_value);
    const auto saved = owner.authority.previews;
    std::array<ObjectHandle, 4> children;
    for (size_t i = 0; i < parents.size(); ++i) {
        const auto& selection = owner.authority.previews[i];
        EXPECT_EQ(selection.parent, parents[i]);
        EXPECT_EQ(selection.total, 2u);
        ASSERT_EQ(selection.rows.size(), 2u);
        EXPECT_EQ(owner.authority.roots[i].bindings.objects.size(), 1u);
        for (size_t j = 0; j < 2; ++j) {
            children[i * 2 + j] = selection.rows[j].object;
            EXPECT_TRUE(selection.rows[j].diagnostic.empty());
            EXPECT_TRUE(kernel::objects().valid(children[i * 2 + j]));
            EXPECT_TRUE(std::ranges::none_of(owner.authority.roots, [&](const auto& root) { return root.source.object == children[i * 2 + j]; }));
        }
        fs::remove(catalog.sources[ids[i] - 1].path);
        owner.authority.roots[i].pins = 2;
    }
    auto ordered = children;
    std::ranges::sort(ordered, {}, &ObjectHandle::to_ull);
    EXPECT_EQ(std::adjacent_find(ordered.begin(), ordered.end()), ordered.end());
    ASSERT_TRUE(load_catalog_previews(owner, parents, error)) << error;
    EXPECT_EQ(owner.authority.previews, saved);
    EXPECT_EQ(kernel::objects().object_count(), count + 36);
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    owner.authority.roots[0].pins = 1;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(children[0]));
    owner.authority.roots[0].pins = 0;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(parents[0]));
    EXPECT_FALSE(kernel::objects().valid(children[0]));
    EXPECT_FALSE(kernel::objects().valid(children[1]));
    EXPECT_TRUE(kernel::objects().valid(parents[1]));
    EXPECT_TRUE(kernel::objects().valid(children[2]));
    owner.authority.roots[1].pins = 0;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_EQ(owner.preview_blueprints.world, 0u);
}

TEST_F(CatalogPreviewLoading, UnavailableRowsPreserveOrderAndDoNotSuppressValidResources)
{
    const auto parent = open(encounter({"sb_preview", "", "missing_preview", "sb_preview", "sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    const auto& selected = owner.authority.previews[0];
    ASSERT_EQ(selected.rows.size(), 5u);
    EXPECT_EQ(selected.total, 5u);
    for (size_t i = 0; i < selected.rows.size(); ++i) {
        const auto& row = selected.rows[i];
        if (i == 1 || i == 2) {
            EXPECT_EQ(row.object, ObjectHandle{});
            EXPECT_NE(row.diagnostic.find("[server/catalog-previews] parent="), row.diagnostic.npos) << row.diagnostic;
            EXPECT_NE(row.diagnostic.find(fmt::format("row={}", i)), row.diagnostic.npos) << row.diagnostic;
        } else {
            EXPECT_TRUE(row.diagnostic.empty());
            EXPECT_TRUE(kernel::objects().valid(row.object));
        }
    }
    EXPECT_EQ(kernel::objects().object_count(), before + 1 + 27);
    const auto saved = selected;
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    EXPECT_EQ(selected, saved);
}

TEST_F(CatalogPreviewLoading, MalformedSourceDoesNotRollBackOtherRowsOrChangeItsFile)
{
    const auto assets = directory / "assets";
    fs::create_directory(assets);
    const auto path = assets / "broken_preview.utc";
    const std::string malformed = "malformed blueprint";
    std::ofstream{path, std::ios::binary} << malformed;
    preview_assets = std::make_unique<StaticDirectory>(assets);
    kernel::resman().unfreeze();
    ASSERT_TRUE(kernel::resman().add_custom_container(preview_assets.get(), false));
    kernel::resman().build_registry();
    const auto parent = open(encounter({"sb_preview", "broken_preview", "sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    ASSERT_EQ(owner.authority.previews[0].rows.size(), 3u);
    EXPECT_TRUE(kernel::objects().valid(owner.authority.previews[0].rows[0].object));
    EXPECT_EQ(owner.authority.previews[0].rows[1].object, ObjectHandle{});
    EXPECT_NE(owner.authority.previews[0].rows[1].diagnostic.find("broken_preview"), std::string::npos);
    EXPECT_TRUE(kernel::objects().valid(owner.authority.previews[0].rows[2].object));
    EXPECT_EQ(kernel::objects().object_count(), before + 19);
    EXPECT_EQ(ResourceData::from_file(path).bytes.string_view(), malformed);
}

TEST_F(CatalogPreviewLoading, GalleryKeepsOnlyTheFirstSixteenSources)
{
    const auto parent = open(encounter({"sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview",
        "sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview", "sb_preview", "missing_preview", "", "sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    EXPECT_EQ(owner.authority.previews[0].total, 19u);
    ASSERT_EQ(owner.authority.previews[0].rows.size(), 16u);
    for (const auto& row : owner.authority.previews[0].rows) {
        EXPECT_TRUE(kernel::objects().valid(row.object));
        EXPECT_TRUE(row.diagnostic.empty());
    }
    EXPECT_EQ(kernel::objects().object_count(), before + 145);
}

TEST_F(CatalogPreviewLoading, InvalidParentBatchesPreserveResidentSelections)
{
    ASSERT_TRUE(load_catalog_previews(owner, {}, error)) << error;
    const auto parent = open(encounter({"sb_preview"}));
    const auto other = open(encounter({"sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    const auto saved = owner.authority.previews;
    const auto count = kernel::objects().object_count();
    auto stale = other;
    ++stale.version;
    for (const auto invalid : {stale, parent, ObjectHandle{}}) {
        const std::array batch{parent, invalid};
        EXPECT_FALSE(load_catalog_previews(owner, batch, error));
        EXPECT_EQ(owner.authority.previews, saved);
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
    std::array<ObjectHandle, 5> oversized;
    oversized.fill(parent);
    EXPECT_FALSE(load_catalog_previews(owner, oversized, error));
    EXPECT_EQ(owner.authority.previews, saved);
    // A live object with no catalog registration is not an admitted parent.
    auto* foreign = kernel::objects().make<Encounter>();
    ASSERT_NE(foreign, nullptr);
    const auto handle = foreign->handle();
    EXPECT_FALSE(load_catalog_previews(owner, {&handle, 1}, error));
    kernel::objects().destroy(handle);
}

TEST_F(CatalogPreviewLoading, SequenceAndResourceChangesReleasePinnedPreviewGraphs)
{
    const auto parent = open(encounter({"sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    const auto child = owner.authority.previews[0].rows[0].object;
    owner.authority.roots[0].pins = 1;
    ++owner.authority.sequence;
    owner.authority.roots[0].sequence = owner.authority.sequence;
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(child));
    owner.authority.roots[0].changed_sequence = owner.authority.sequence;
    EXPECT_FALSE(load_catalog_previews(owner, {&parent, 1}, error));
    EXPECT_TRUE(kernel::objects().valid(child));
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(child));
    EXPECT_TRUE(kernel::objects().valid(parent));
    EXPECT_EQ(owner.authority.previews[0], ViewPreviewObjects{});
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    const auto replacement = owner.authority.previews[0].rows[0].object;
    EXPECT_NE(replacement, child);
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_FALSE(load_catalog_previews(owner, {&parent, 1}, error));
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(replacement));
    EXPECT_TRUE(kernel::objects().valid(parent));
    owner.authority.roots[0].pins = 0;
}

TEST_F(CatalogPreviewLoading, MetadataFailureRollsBackNewChildrenAndPreservesOtherParents)
{
    const auto parent = open(encounter({"sb_preview"}));
    const auto other = open(encounter({"sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    owner.authority.previews[0].diagnostic.assign(1024 * 1024, 'x');
    const auto saved = owner.authority.previews;
    const auto count = kernel::objects().object_count();
    EXPECT_FALSE(load_catalog_previews(owner, {&other, 1}, error));
    EXPECT_NE(error.find("metadata exceeds 1 MiB"), error.npos) << error;
    EXPECT_EQ(owner.authority.previews, saved);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(std::ranges::count_if(owner.preview_blueprints.roots, [](const auto& row) { return row.document != 0; }), 1);
    owner.authority.previews[0].diagnostic.clear();
}

TEST_F(CatalogPreviewLoading, PreviewAdmissionSharesSourceAndNodeBudgetsWithParents)
{
    for (int mode = 0; mode < 2; ++mode) {
        const auto parent = open(encounter({"sb_preview"}));
        const auto saved = owner.allocations[0];
        if (mode == 0) {
            owner.allocations[0].bytes = catalog_area_bytes_limit;
        } else {
            owner.allocations[0].objects = workspace_binding_limit;
        }
        const auto count = kernel::objects().object_count();
        ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
        ASSERT_EQ(owner.authority.previews[0].rows.size(), 1u);
        EXPECT_EQ(owner.authority.previews[0].rows[0].object, ObjectHandle{});
        EXPECT_NE(owner.authority.previews[0].rows[0].diagnostic.find("Shared catalog resident limit"), error.npos);
        EXPECT_EQ(kernel::objects().object_count(), count);
        owner.allocations[0] = saved;
        ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    }
}

TEST_F(CatalogPreviewLoading, ResidentPreviewsChargeLaterAreaAndBlueprintAdmission)
{
    const auto parent = open(encounter({"sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    const auto child = owner.authority.previews[0].rows[0].object;
    const auto area_id = add(source);
    const auto item_id = add_source("next.uti.json", ResourceType::uti, "json", item().dump());
    const auto original = owner.allocations[0];
    const auto receipt = owner.preview_blueprints.roots[0];
    const auto count = kernel::objects().object_count();
    for (int mode = 0; mode < 2; ++mode) {
        owner.allocations[0] = original;
        if (mode == 0) {
            owner.allocations[0].bytes = catalog_area_bytes_limit - receipt.count.cost.source_bytes;
        } else {
            owner.allocations[0].objects = workspace_binding_limit - receipt.count.objects;
        }
        ObjectHandle result = parent;
        EXPECT_FALSE(load(area_id, result));
        EXPECT_FALSE(load_catalog_objects(owner, catalog, {&item_id, 1}, {&result, 1}, error));
        EXPECT_EQ(result, parent);
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
    owner.allocations[0] = original;
    for (int mode = 0; mode < 3; ++mode) {
        auto& cost = owner.preview_blueprints.roots[0].count.cost;
        const auto& parent_cost = owner.blueprints.roots[0].count.cost;
        if (mode == 0) { cost.payload_bytes = workspace_blueprint_bytes_limit - parent_cost.payload_bytes; }
        if (mode == 1) { cost.fixed_bytes = workspace_blueprint_bytes_limit - parent_cost.fixed_bytes; }
        if (mode == 2) { cost.entries = workspace_blueprint_entries_limit - parent_cost.entries; }
        ObjectHandle result = parent;
        EXPECT_FALSE(load_catalog_objects(owner, catalog, {&item_id, 1}, {&result, 1}, error));
        EXPECT_EQ(result, parent);
        EXPECT_EQ(kernel::objects().object_count(), count);
        owner.preview_blueprints.roots[0] = receipt;
    }
    EXPECT_TRUE(kernel::objects().valid(child));
}

TEST_F(CatalogPreviewLoading, PreviewRootsShareCapacityAndWrongServiceCannotReleaseThem)
{
    const auto parent = open(encounter({"sb_preview", "sb_preview"}));
    ASSERT_TRUE(load_catalog_previews(owner, {&parent, 1}, error)) << error;
    const auto child = owner.authority.previews[0].rows[0].object;
    // Trusted foreign registrations consume the same root slots, but are never owned here.
    for (size_t i = 1; i < view_root_limit - 2; ++i) {
        owner.authority.roots[i].source.document = static_cast<uint32_t>(1000 + i);
    }
    const auto id = add_source("next.uti.json", ResourceType::uti, "json", item().dump());
    ObjectHandle output = parent;
    EXPECT_FALSE(load_catalog_objects(owner, catalog, {&id, 1}, {&output, 1}, error));
    EXPECT_EQ(output, parent);
    EXPECT_TRUE(kernel::objects().valid(child));
    for (size_t i = 1; i < view_root_limit - 2; ++i) {
        owner.authority.roots[i] = {};
    }
    const auto generation = owner.authority.service_generation;
    ++owner.authority.service_generation;
    EXPECT_FALSE(load_catalog_previews(owner, {&parent, 1}, error));
    EXPECT_FALSE(release_catalog_views(owner, error));
    EXPECT_TRUE(kernel::objects().valid(child));
    owner.authority.service_generation = generation;
}

TEST_F(CatalogAreaLoading, ModuleSourceIsChargedAndRetainedWithoutOwningKernelLifetime)
{
    auto* module = kernel::objects().make<Module>();
    ASSERT_NE(module, nullptr);
    module->areas = Vector<Resref>{Resref{"start"}};
    const auto handle = module->handle();
    const auto cleanup = create_scope_exit([&] {
        owner.authority.roots = {};
        owner.allocations = {};
        owner.area_source_digests = {};
        owner.authority.module = {};
        kernel::objects().destroy(handle);
    });
    Json document;
    ASSERT_TRUE(Module::serialize(module, document));
    const auto bytes = document.dump();
    const auto id = add_source("shared/module.ifo.json", ResourceType::ifo, "json", bytes);
    EXPECT_FALSE(register_catalog_module(owner, catalog, id, error));
    ASSERT_TRUE(register_view_module(owner.authority, handle, error)) << error;
    ASSERT_TRUE(register_catalog_module(owner, catalog, id, error)) << error;
    EXPECT_EQ(owner.allocations[0].bytes, bytes.size());
    EXPECT_EQ(owner.allocations[0].objects, 1u);
    EXPECT_FALSE(owner.allocations[0].owns_root);
    EXPECT_EQ(owner.area_source_digests[0], server::detail::workspace_digest(bytes));
    EXPECT_FALSE(register_catalog_module(owner, catalog, id, error));
    CatalogAreaRetention retention{handle, static_cast<uint32_t>(bytes.size()), true};
    PreparedCatalogAreaRetentions prepared;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {&retention, 1}, prepared, error)) << error;
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    EXPECT_TRUE(owner.allocations[0].authoring_retained);
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handle));
    retention.retained = false;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {&retention, 1}, prepared, error)) << error;
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handle));
    EXPECT_EQ(owner.authority.roots[0].source.object, handle);
    EXPECT_EQ(owner.area_source_digests[0], server::detail::workspace_digest(bytes));
}

TEST_F(CatalogAreaLoading, StandaloneCatalogTypesReuseRegisteredRootsWithoutSourceReads)
{
    std::vector<uint32_t> ids;
    std::vector<Json> expected;
    const auto append = [&]<typename T>(const char* name) {
        const auto file = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development" / name;
        auto* object = kernel::objects().load_file<T>(file);
        ASSERT_NE(object, nullptr) << name;
        SCOPE_EXIT([&] { kernel::objects().destroy(object->handle()); });
        Json blueprint, instance;
        ASSERT_TRUE(serialize(object, blueprint, SerializationProfile::blueprint));
        ASSERT_TRUE(serialize(object, instance, SerializationProfile::instance));
        ids.push_back(add_source(std::string{name} + ".json", Resource::from_path(file).type, "json", blueprint.dump()));
        expected.push_back(std::move(instance));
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
    ASSERT_EQ(ids.size(), 9u);
    std::vector<ObjectHandle> handles(ids.size());
    for (size_t first = 0; first < ids.size(); first += browser_request_limit) {
        const auto size = std::min<size_t>(browser_request_limit, ids.size() - first);
        ASSERT_TRUE(load_catalog_objects(owner, catalog, std::span{ids}.subspan(first, size), std::span{handles}.subspan(first, size), error)) << error;
    }
    const auto count = kernel::objects().object_count();
    for (size_t i = 0; i < ids.size(); ++i) {
        Json actual;
        ASSERT_TRUE(object_to_component_propset_json(kernel::objects().get_object_base(handles[i]), actual,
            &kernel::runtime(), SerializationProfile::instance));
        EXPECT_EQ(actual, expected[i]);
        const auto slot = std::ranges::find(owner.authority.roots, ids[i], [](const auto& row) { return row.source.document; });
        ASSERT_NE(slot, owner.authority.roots.end());
        EXPECT_EQ(slot->source.object, handles[i]);
        EXPECT_EQ(slot->bindings.objects.size(), 1u);
        fs::remove(catalog.sources[ids[i] - 1].path);
        ObjectHandle reused;
        ASSERT_TRUE(load_catalog_objects(owner, catalog, {&ids[i], 1}, {&reused, 1}, error)) << error;
        EXPECT_EQ(reused, handles[i]);
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    owner.authority.roots[0].pins = 2;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handles[0]));
    for (size_t i = 1; i < handles.size(); ++i) {
        EXPECT_FALSE(kernel::objects().valid(handles[i]));
    }
    owner.authority.roots[0].pins = 0;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogAreaLoading, StandaloneProofAndAuthoringRetentionSurviveSourceChangesAndReaderRelease)
{
    const auto bytes = item().dump();
    const auto id = add_source("cloth028.uti.json", ResourceType::uti, "json", bytes);
    ObjectHandle root;
    ASSERT_TRUE(load_catalog_objects(owner, catalog, {&id, 1}, {&root, 1}, error)) << error;
    const auto found = std::ranges::find(owner.authority.roots, root, [](const auto& row) { return row.source.object; });
    ASSERT_NE(found, owner.authority.roots.end());
    const auto slot = size_t(found - owner.authority.roots.begin());
    EXPECT_EQ(owner.area_source_digests[slot], nw::server::detail::workspace_digest(bytes));
    CatalogAreaRetention retain{root, uint32_t(bytes.size() + 100), true};
    PreparedCatalogAreaRetentions prepared;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {&retain, 1}, prepared, error)) << error;
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    fs::remove(catalog.sources[id - 1].path);
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(root));
    ObjectHandle reused;
    ASSERT_TRUE(load_catalog_objects(owner, catalog, {&id, 1}, {&reused, 1}, error)) << error;
    EXPECT_EQ(reused, root);
    EXPECT_EQ(owner.area_source_digests[slot], nw::server::detail::workspace_digest(bytes));
    retain.retained = false;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {&retain, 1}, prepared, error)) << error;
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(root));
    EXPECT_TRUE(owner.area_source_digests[slot].empty());
}

TEST_F(CatalogAreaLoading, AreaAndStandaloneLoadsShareSourceAndNodeAdmissionInBothOrders)
{
    const auto area_id = add(source);
    const auto item_id = add_source("selected.uti.json", ResourceType::uti, "json", item().dump());
    for (const bool area_first : {false, true}) {
        const auto first = area_first ? area_id : item_id;
        const auto next = area_first ? item_id : area_id;
        ObjectHandle handle;
        ASSERT_TRUE(area_first ? load(first, handle) : load_catalog_objects(owner, catalog, {&first, 1}, {&handle, 1}, error)) << error;
        auto& allocation = owner.allocations[0];
        const auto saved = allocation;
        const auto count = kernel::objects().object_count();
        for (int mode = 0; mode < 2; ++mode) {
            allocation = saved;
            if (mode == 0) {
                allocation.bytes = catalog_area_bytes_limit;
            } else {
                allocation.objects = workspace_binding_limit;
            }
            ObjectHandle output = handle;
            EXPECT_FALSE(area_first ? load_catalog_objects(owner, catalog, {&next, 1}, {&output, 1}, error) : load(next, output)) << error;
            EXPECT_EQ(output, handle);
            EXPECT_EQ(kernel::objects().object_count(), count);
            EXPECT_TRUE(kernel::objects().valid(handle));
        }
        allocation = saved;
        ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    }
}

TEST_F(CatalogAreaLoading, StandalonePublicationRollsBackIfAuthorityRegistrationFails)
{
    ObjectHandle area;
    ASSERT_TRUE(load(add(source), area)) << error;
    const auto id = add_source("selected.uti.json", ResourceType::uti, "json", item().dump());
    const auto count = kernel::objects().object_count();
    // Inject a full direct-binding budget after the real Area registration.
    auto& bindings = owner.authority.roots[0].bindings.objects;
    bindings.resize(workspace_binding_limit);
    ObjectHandle output = area;
    EXPECT_FALSE(load_catalog_objects(owner, catalog, {&id, 1}, {&output, 1}, error));
    EXPECT_NE(error.find("View binding limit"), std::string::npos) << error;
    EXPECT_EQ(output, area);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(owner.blueprints.world, 0u);
    EXPECT_TRUE(std::ranges::all_of(owner.blueprints.roots, [](const auto& row) { return !row.document; }));
    EXPECT_TRUE(std::ranges::all_of(std::span{owner.authority.roots}.subspan(1), [](const auto& row) { return !row.source.document; }));
    bindings.resize(1);
    ASSERT_TRUE(load_catalog_objects(owner, catalog, {&id, 1}, {&output, 1}, error)) << error;
}

TEST_F(CatalogAreaLoading, AreaAndStandaloneRootsShareAllSixtyFourSlots)
{
    const auto area_id = add(source);
    const auto bytes = item().dump();
    std::vector<uint32_t> ids;
    for (size_t i = 0; i < view_root_limit; ++i) {
        ids.push_back(add_source(std::to_string(i) + ".uti.json", ResourceType::uti, "json", bytes));
    }
    for (const bool area_first : {false, true}) {
        ObjectHandle area;
        if (area_first) { ASSERT_TRUE(load(area_id, area)) << error; }
        for (size_t first = 0; first < ids.size() - 1; first += browser_request_limit) {
            const auto count = std::min<size_t>(browser_request_limit, ids.size() - 1 - first);
            std::array<ObjectHandle, browser_request_limit> output;
            ASSERT_TRUE(load_catalog_objects(owner, catalog, std::span{ids}.subspan(first, count), std::span{output}.first(count), error)) << error;
        }
        if (!area_first) { ASSERT_TRUE(load(area_id, area)) << error; }
        EXPECT_EQ(std::ranges::count_if(owner.authority.roots, [](const auto& row) { return row.source.document != 0; }), view_root_limit);
        const auto count = kernel::objects().object_count();
        ObjectHandle output = area;
        EXPECT_FALSE(load_catalog_objects(owner, catalog, {&ids.back(), 1}, {&output, 1}, error));
        EXPECT_NE(error.find("Shared catalog root limit"), std::string::npos) << error;
        EXPECT_EQ(output, area);
        EXPECT_EQ(kernel::objects().object_count(), count);
        ASSERT_TRUE(release_catalog_views(owner, error)) << error;
        EXPECT_EQ(kernel::objects().object_count(), before);
    }
}

TEST_F(CatalogAreaLoading, StandaloneLoadsAndReleasePreserveForeignRegistrations)
{
    const auto bytes = item().dump();
    const std::array ids{add_source("owned.uti.json", ResourceType::uti, "json", bytes),
        add_source("foreign.uti.json", ResourceType::uti, "json", bytes),
        add_source("fresh.uti.json", ResourceType::uti, "json", bytes)};
    ObjectHandle owned;
    ASSERT_TRUE(load_catalog_objects(owner, catalog, {ids.data(), 1}, {&owned, 1}, error)) << error;
    const auto foreign = kernel::objects().make<Item>()->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(foreign); });
    const ViewRootSource source_root{foreign, ids[1], 1};
    ASSERT_TRUE(register_view_roots(owner.authority, {&source_root, 1}, error)) << error;
    const std::array requested{ids[2], ids[1]};
    std::array output{owned, owned};
    const auto count = kernel::objects().object_count();
    EXPECT_FALSE(load_catalog_objects(owner, catalog, requested, output, error));
    EXPECT_EQ(output, (std::array{owned, owned}));
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(owned));
    EXPECT_TRUE(kernel::objects().valid(foreign));
    ASSERT_TRUE(unregister_view_roots(owner.authority, {&foreign, 1}, error)) << error;
}

TEST_F(CatalogAreaLoading, StandaloneCachedOpensRejectStaleIdentityAndPreserveOtherRoots)
{
    const auto id = add_source("selected.uti.json", ResourceType::uti, "json", item().dump());
    ObjectHandle root;
    ASSERT_TRUE(load_catalog_objects(owner, catalog, {&id, 1}, {&root, 1}, error)) << error;
    const auto count = kernel::objects().object_count();
    for (int mode = 0; mode < 5; ++mode) {
        auto changed = catalog;
        if (mode == 0) { ++changed.world; }
        if (mode == 1) { ++changed.generation; }
        if (mode == 2) { ++owner.authority.sequence; }
        if (mode == 3) { ++owner.blueprints.resource_generation; }
        if (mode == 4) { ++owner.authority.service_generation; }
        ObjectHandle output = root;
        EXPECT_FALSE(load_catalog_objects(owner, changed, {&id, 1}, {&output, 1}, error)) << mode;
        EXPECT_EQ(output, root);
        EXPECT_EQ(kernel::objects().object_count(), count);
        if (mode == 4) {
            EXPECT_FALSE(release_catalog_views(owner, error));
            EXPECT_TRUE(kernel::objects().valid(root));
            --owner.authority.service_generation;
        }
        if (mode == 2) { --owner.authority.sequence; }
        if (mode == 3) { --owner.blueprints.resource_generation; }
    }
    const auto bad = add_source("unsupported.dlg.json", ResourceType::dlg, "json", "{}");
    const std::array ids{id, bad};
    std::array output{root, root};
    EXPECT_FALSE(load_catalog_objects(owner, catalog, ids, output, error));
    EXPECT_EQ(output, (std::array{root, root}));
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(CatalogAreaLoading, ExactCatalogSourcesShareHandlesAndReleaseOnlyUnpinnedRoots)
{
    auto second = source;
    second["name"] = {{"strref", UINT32_MAX}, {"strings", Json::array({{{"lang", 0}, {"string", "Other exact source"}}})}};
    const std::array ids{add(source), add(second)}; // Same authored ResRef.
    std::array<ObjectHandle, 2> handles, again;
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, handles, error)) << error;
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, again, error)) << error;
    EXPECT_EQ(handles, again);
    EXPECT_NE(handles[0], handles[1]);
    EXPECT_EQ(kernel::objects().get<Area>(handles[1])->name.get(LanguageID::english), "Other exact source");
    EXPECT_EQ(kernel::objects().object_count(), before + 2);
    owner.authority.roots[0].pins = 2;
    ASSERT_TRUE(release_catalog_views(owner, error));
    EXPECT_TRUE(kernel::objects().valid(handles[0]));
    EXPECT_FALSE(kernel::objects().valid(handles[1]));
    owner.authority.roots[0].pins = 1;
    ASSERT_TRUE(release_catalog_views(owner, error));
    EXPECT_TRUE(kernel::objects().valid(handles[0]));
    owner.authority.roots[0].pins = 0;
    ASSERT_TRUE(release_catalog_views(owner, error));
    EXPECT_EQ(kernel::objects().object_count(), before);
    ASSERT_TRUE(load(ids[0], again[0])) << error;
    EXPECT_NE(again[0], handles[0]);
}

TEST_F(CatalogAreaLoading, AuthoringRetentionSurvivesReaderReleaseAndKeepsConservativeCharge)
{
    const auto id = add(source);
    ObjectHandle handle;
    ASSERT_TRUE(load(id, handle)) << error;
    const auto bytes = owner.allocations[0].bytes;
    const CatalogAreaRetention retain{handle, bytes + 1024, true};
    PreparedCatalogAreaRetentions prepared;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {&retain, 1}, prepared, error)) << error;
    EXPECT_FALSE(owner.allocations[0].authoring_retained);
    EXPECT_EQ(owner.allocations[0].bytes, bytes);
#ifdef ROLLNW_CHECKPOINT_ALLOCATIONS
    nw::test::CheckpointAllocationScope allocations;
#endif
    const auto published = publish_catalog_area_retentions(owner, std::move(prepared));
#ifdef ROLLNW_CHECKPOINT_ALLOCATIONS
    const auto count = allocations.stop();
    EXPECT_EQ(count, 0u);
#endif
    ASSERT_TRUE(published);
    EXPECT_FALSE(prepared.ready());
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    EXPECT_EQ(owner.authority.roots[0].pins, 0u);
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handle));
    EXPECT_EQ(owner.allocations[0].bytes, retain.bytes);
    EXPECT_FALSE(owner.area_source_digests[0].empty());
    owner.authority.roots[0].pins = 1;
    const CatalogAreaRetention release{handle, retain.bytes, false};
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {&release, 1}, prepared, error)) << error;
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handle));
    EXPECT_EQ(owner.allocations[0].bytes, retain.bytes);
    owner.authority.roots[0].pins = 0;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(handle));
    EXPECT_EQ(owner.allocations[0], CatalogViewAllocation{});
    EXPECT_TRUE(owner.area_source_digests[0].empty());
}

TEST_F(CatalogAreaLoading, AuthoringRetentionPreparationRejectsInvalidBatchesAndPreservesReadyToken)
{
    const std::array ids{add(source), add(source)};
    std::array<ObjectHandle, 2> handles;
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, handles, error)) << error;
    const std::array valid{CatalogAreaRetention{handles[0], owner.allocations[0].bytes, true},
        CatalogAreaRetention{handles[1], owner.allocations[1].bytes, true}};
    PreparedCatalogAreaRetentions prepared;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, valid, prepared, error)) << error;
    for (const auto invalid : {CatalogAreaRetention{handles[0], valid[0].bytes, true}, // Duplicate second row.
             CatalogAreaRetention{handles[1], 0, true},
             CatalogAreaRetention{handles[1], valid[1].bytes - 1, true},
             CatalogAreaRetention{handles[1], static_cast<uint32_t>(catalog_read_bytes_limit + 1), true},
             CatalogAreaRetention{ObjectHandle{}, valid[1].bytes, true}}) {
        const std::array request{valid[0], invalid};
        EXPECT_FALSE(prepare_catalog_area_retentions(owner, request, prepared, error));
        EXPECT_TRUE(prepared.ready());
        EXPECT_FALSE(owner.allocations[0].authoring_retained);
        EXPECT_FALSE(owner.allocations[1].authoring_retained);
    }
    auto* foreign = kernel::objects().make<Area>();
    const CatalogAreaRetention unowned{foreign->handle(), 1, true};
    EXPECT_FALSE(prepare_catalog_area_retentions(owner, {&unowned, 1}, prepared, error));
    kernel::objects().destroy(foreign->handle());
    const std::array<CatalogAreaRetention, catalog_area_retention_limit + 1> oversized{};
    EXPECT_FALSE(prepare_catalog_area_retentions(owner, oversized, prepared, error));
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    EXPECT_TRUE(owner.allocations[0].authoring_retained);
    EXPECT_TRUE(owner.allocations[1].authoring_retained);
}

TEST_F(CatalogAreaLoading, AuthoringReservationsShareExistingLoadBudget)
{
    const std::array ids{add(source), add(source), add(source), add(source)};
    const auto extra = add(source);
    std::array<ObjectHandle, 4> handles;
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, handles, error)) << error;
    std::array<CatalogAreaRetention, 4> reservations;
    for (size_t i = 0; i < handles.size(); ++i) {
        reservations[i] = {handles[i], static_cast<uint32_t>(catalog_read_bytes_limit), true};
    }
    PreparedCatalogAreaRetentions prepared;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, reservations, prepared, error)) << error;
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    ObjectHandle rejected;
    EXPECT_FALSE(load(extra, rejected));
    EXPECT_EQ(rejected, ObjectHandle{});
    for (const auto handle : handles) {
        EXPECT_TRUE(kernel::objects().valid(handle));
    }
    reservations[0].retained = false;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, std::span{reservations}.first(1), prepared, error)) << error;
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(prepared)));
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(handles[0]));
    EXPECT_TRUE(load(extra, rejected)) << error;
}

TEST_F(CatalogAreaLoading, AuthoringRetentionPublicationChecksWholeBatchBeforeWrites)
{
    const std::array ids{add(source), add(source)};
    std::array<ObjectHandle, 2> handles;
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, handles, error)) << error;
    const std::array request{CatalogAreaRetention{handles[0], owner.allocations[0].bytes + 100, true},
        CatalogAreaRetention{handles[1], owner.allocations[1].bytes + 100, true}};
    PreparedCatalogAreaRetentions prepared;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, request, prepared, error)) << error;
    const auto original = owner.allocations[1];
    ++owner.allocations[1].bytes;
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    EXPECT_FALSE(owner.allocations[0].authoring_retained);
    EXPECT_FALSE(owner.allocations[1].authoring_retained);
    owner.allocations[1] = original;
    ++owner.generation;
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    --owner.generation;
    ++owner.authority.world;
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    --owner.authority.world;
    ++owner.authority.service_generation;
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    --owner.authority.service_generation;
    ++owner.authority.sequence;
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    --owner.authority.sequence;
    const auto expected = owner.allocations[0];
    auto moved = std::move(owner);
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    EXPECT_FALSE(publish_catalog_area_retentions(moved, std::move(prepared)));
    EXPECT_EQ(moved.allocations[0], expected);
    owner = std::move(moved);
    PreparedCatalogAreaRetentions transferred = std::move(prepared);
    EXPECT_FALSE(prepared.ready());
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    ASSERT_TRUE(publish_catalog_area_retentions(owner, std::move(transferred)));
    EXPECT_TRUE(owner.allocations[0].authoring_retained);
    EXPECT_TRUE(owner.allocations[1].authoring_retained);
}

TEST_F(CatalogAreaLoading, AuthoringRetentionRejectsReleasedSlotsAndInterveningBudgetGrowth)
{
    const std::array ids{add(source), add(source)};
    std::array<ObjectHandle, 2> handles;
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, handles, error)) << error;
    const CatalogAreaRetention request{handles[0], static_cast<uint32_t>(catalog_read_bytes_limit), true};
    PreparedCatalogAreaRetentions prepared;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {&request, 1}, prepared, error)) << error;
    const auto other = owner.allocations[1];
    owner.allocations[1].bytes = catalog_area_bytes_limit;
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    EXPECT_FALSE(owner.allocations[0].authoring_retained);
    owner.allocations[1] = other;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    ObjectHandle replacement;
    ASSERT_TRUE(load(ids[0], replacement)) << error;
    ASSERT_NE(replacement, handles[0]);
    EXPECT_FALSE(publish_catalog_area_retentions(owner, std::move(prepared)));
    EXPECT_FALSE(owner.allocations[0].authoring_retained);
    PreparedCatalogAreaRetentions empty;
    ASSERT_TRUE(prepare_catalog_area_retentions(owner, {}, empty, error)) << error;
    EXPECT_TRUE(publish_catalog_area_retentions(owner, std::move(empty)));
    EXPECT_FALSE(empty.ready());
}

TEST_F(CatalogAreaLoading, RecoverySourceOutputReturnsTheExactParsedFileImages)
{
    auto second = source;
    second["comments"] = "second exact image";
    const std::array expected{std::string{"\n "} + source.dump(2) + "\n\t", second.dump()};
    const std::array ids{add_bytes(expected[0]), add_bytes(expected[1])};
    std::array<ObjectHandle, 2> handles;
    std::array<std::string, 2> images{"old first", "old second"};
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, handles, images, error)) << error;
    EXPECT_EQ(images, expected);
    EXPECT_NE(handles[0], handles[1]);
    EXPECT_EQ(kernel::objects().get<Area>(handles[1])->comments, "second exact image");
    for (size_t i = 0; i < handles.size(); ++i) {
        const auto root = std::ranges::find(owner.authority.roots, handles[i], [](const auto& row) { return row.source.object; });
        ASSERT_NE(root, owner.authority.roots.end());
        EXPECT_EQ(owner.area_source_digests[root - owner.authority.roots.begin()], server::detail::workspace_digest(expected[i]));
    }
    std::array<ObjectHandle, 2> resident;
    ASSERT_TRUE(load_catalog_areas(owner, catalog, ids, resident, error)) << error;
    EXPECT_EQ(resident, handles);
    EXPECT_EQ(kernel::objects().object_count(), before + 2);
}

TEST_F(CatalogAreaLoading, ResidentSourceProofSurvivesSameSizeAndTimestampReplacementUntilRelease)
{
    source["comments"] = "original";
    const auto original = source.dump();
    const auto id = add_bytes(original);
    ObjectHandle handle;
    ASSERT_TRUE(load(id, handle)) << error;
    const auto root = std::ranges::find(owner.authority.roots, handle, [](const auto& row) { return row.source.object; });
    ASSERT_NE(root, owner.authority.roots.end());
    const auto slot = root - owner.authority.roots.begin();
    const auto proof = server::detail::workspace_digest(original);
    ASSERT_EQ(owner.area_source_digests[slot], proof);

    source["comments"] = "replaced";
    const auto replacement = source.dump();
    ASSERT_EQ(replacement.size(), original.size());
    const auto& file = catalog.sources[id - 1];
    {
        std::ofstream output{file.path, std::ios::binary | std::ios::trunc};
        output << replacement;
        output.close();
        ASSERT_TRUE(output.good());
    }
    fs::last_write_time(file.path, file.modified);
    ASSERT_EQ(fs::file_size(file.path), original.size());
    ASSERT_EQ(fs::last_write_time(file.path), file.modified);
    std::string reread;
    ASSERT_TRUE(read_catalog_resources(catalog, {&id, 1}, {&reread, 1}, error)) << error;
    ASSERT_EQ(reread, replacement);
    ASSERT_NE(server::detail::workspace_digest(reread), proof);

    ObjectHandle resident;
    ASSERT_TRUE(load(id, resident)) << error;
    EXPECT_EQ(resident, handle);
    EXPECT_EQ(kernel::objects().get<Area>(handle)->comments, "original");
    EXPECT_EQ(owner.area_source_digests[slot], proof);
    owner.authority.roots[slot].pins = 1;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handle));
    EXPECT_EQ(owner.area_source_digests[slot], proof);
    owner.authority.roots[slot].pins = 0;
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(handle));
    EXPECT_TRUE(owner.area_source_digests[slot].empty());

    ASSERT_TRUE(load(id, resident)) << error;
    EXPECT_NE(resident, handle);
    EXPECT_EQ(kernel::objects().get<Area>(resident)->comments, "replaced");
    EXPECT_EQ(owner.area_source_digests[slot], server::detail::workspace_digest(replacement));
}

TEST_F(CatalogAreaLoading, RecoverySourceOutputRejectsResidentsAndCapacityAtomically)
{
    const auto resident = add(source);
    ObjectHandle existing;
    ASSERT_TRUE(load(resident, existing)) << error;
    const auto fresh = add(source);
    const std::array ids{fresh, resident};
    const std::array expected_handles{existing, existing};
    const std::array expected_images{std::string{"old first"}, std::string{"old second"}};
    auto handles = expected_handles;
    auto images = expected_images;
    const auto roots = owner.authority.roots;
    const auto count = kernel::objects().object_count();
    EXPECT_FALSE(load_catalog_areas(owner, catalog, ids, handles, std::span{images}.first(1), error));
    EXPECT_NE(error.find("capacity"), error.npos) << error;
    EXPECT_EQ(handles, expected_handles);
    EXPECT_EQ(images, expected_images);
    EXPECT_FALSE(load_catalog_areas(owner, catalog, ids, handles, images, error));
    EXPECT_NE(error.find("newly loaded"), error.npos) << error;
    EXPECT_EQ(handles, expected_handles);
    EXPECT_EQ(images, expected_images);
    EXPECT_TRUE(kernel::objects().valid(existing));
    EXPECT_EQ(kernel::objects().object_count(), count);
    for (size_t i = 0; i < roots.size(); ++i) {
        EXPECT_EQ(owner.authority.roots[i].source.document, roots[i].source.document);
        EXPECT_EQ(owner.authority.roots[i].source.object, roots[i].source.object);
    }
}

TEST_F(CatalogAreaLoading, RecoverySourceOutputPreservesResidentsOnLaterParseAndNativeFailures)
{
    ObjectHandle existing;
    ASSERT_TRUE(load(add(source), existing)) << error;
    const auto fresh = add(source);
    auto bad = source;
    bad["tileset"] = "missing_tileset";
    const std::array invalid{add_bytes("{invalid"), add(bad)};
    const auto roots = owner.authority.roots;
    const auto proofs = owner.area_source_digests;
    const auto count = kernel::objects().object_count();
    for (const auto id : invalid) {
        const std::array ids{fresh, id};
        const std::array expected_handles{existing, existing};
        const std::array expected_images{std::string{"old first"}, std::string{"old second"}};
        auto handles = expected_handles;
        auto images = expected_images;
        EXPECT_FALSE(load_catalog_areas(owner, catalog, ids, handles, images, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(handles, expected_handles);
        EXPECT_EQ(images, expected_images);
        EXPECT_TRUE(kernel::objects().valid(existing));
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(owner.area_source_digests, proofs);
        for (size_t i = 0; i < roots.size(); ++i) {
            EXPECT_EQ(owner.authority.roots[i].source.document, roots[i].source.document);
            EXPECT_EQ(owner.authority.roots[i].source.object, roots[i].source.object);
        }
    }
}

TEST_F(CatalogAreaLoading, SharedAuthorityPreservesForeignRootsAndRejectsForeignCachedDocuments)
{
    auto& objects = kernel::objects();
    const std::array ids{add(source), add(source), add(source), add(source)};
    ObjectHandle owned;
    ASSERT_TRUE(load(ids[0], owned)) << error;
    const auto* original = objects.get<Area>(owned);
    ASSERT_NE(original, nullptr);
    auto* borrowed = objects.make<Area>();
    auto* standalone = objects.make<Item>();
    const std::array foreign{standalone->handle(), borrowed->handle()};
    auto cleanup = scope_exit([&] {
        for (const auto handle : foreign) {
            objects.destroy(handle);
        }
    });
    borrowed->width = original->width;
    borrowed->height = original->height;
    borrowed->tiles = original->tiles;
    borrowed->tileset = original->tileset;
    borrowed->tileset_resref = original->tileset_resref;
    const std::array<ViewRootSource, 2> sources{{{foreign[0], ids[1], 1}, {foreign[1], ids[2], 1}}};
    ASSERT_TRUE(register_view_roots(owner.authority, sources, error)) << error;
    const auto count = objects.object_count();
    for (const auto id : {ids[1], ids[2]}) {
        const std::array selected{ids[3], id};
        std::array<ObjectHandle, 2> output{owned, owned};
        const auto unchanged = output;
        EXPECT_FALSE(load_catalog_areas(owner, catalog, selected, output, error));
        EXPECT_NE(error.find("different native owner"), std::string::npos) << error;
        EXPECT_EQ(output, unchanged);
        EXPECT_EQ(objects.object_count(), count);
        EXPECT_EQ(owner.authority.roots[3].source.document, 0u);
    }
    ASSERT_TRUE(release_catalog_views(owner, error)) << error;
    EXPECT_FALSE(objects.valid(owned));
    for (size_t i = 0; i < foreign.size(); ++i) {
        EXPECT_TRUE(objects.valid(foreign[i]));
        EXPECT_EQ(owner.authority.roots[i + 1].source.object, foreign[i]);
        EXPECT_EQ(owner.authority.roots[i + 1].bindings.objects.size(), 1u);
        EXPECT_EQ(owner.allocations[i + 1].objects, 0u);
    }
    ASSERT_TRUE(unregister_view_roots(owner.authority, foreign, error)) << error;
}

TEST_F(CatalogAreaLoading, RejectsSilentlyDroppedChildrenAndRollsBackEarlierBatchLoads)
{
    auto bad = source;
    auto child = item();
    child["propsets"] = "invalid";
    bad["items"].push_back(child);
    const std::array ids{add(source), add(bad)};
    std::array<ObjectHandle, 2> handles;
    const auto original = handles;
    EXPECT_FALSE(load_catalog_areas(owner, catalog, ids, handles, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(handles, original);
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_TRUE(std::ranges::all_of(owner.authority.roots, [](const auto& row) { return !row.source.document; }));
    bad = source;
    bad["tileset"] = "missing_tileset";
    ObjectHandle unused;
    EXPECT_FALSE(load(add(bad), unused));
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogAreaLoading, KeepsExistingRootsWhenLaterSourcesFailAndRejectsStaleSources)
{
    const auto id = add(source);
    ObjectHandle handle;
    ASSERT_TRUE(load(id, handle)) << error;
    auto bad = source;
    bad["tileset"] = "missing_tileset";
    const std::array ids{id, add(bad)};
    std::array<ObjectHandle, 2> handles;
    EXPECT_FALSE(load_catalog_areas(owner, catalog, ids, handles, error));
    EXPECT_TRUE(kernel::objects().valid(handle));
    EXPECT_EQ(kernel::objects().object_count(), before + 1);
    ASSERT_TRUE(release_catalog_views(owner, error));
    std::ofstream{catalog.sources[0].path, std::ios::app} << ' ';
    EXPECT_FALSE(load(id, handle));
    EXPECT_NE(error.find("changed"), error.npos);
    EXPECT_FALSE(kernel::objects().valid(handle));
}

TEST_F(CatalogAreaLoading, RejectsInvalidBoundsTypesGenerationsAndMalformedJsonBeforeAllocation)
{
    ObjectHandle handle;
    const auto id = add(source);
    ++owner.generation;
    EXPECT_FALSE(load(id, handle));
    --owner.generation;
    ++owner.authority.service_generation;
    EXPECT_FALSE(load(id, handle));
    EXPECT_FALSE(release_catalog_views(owner, error));
    --owner.authority.service_generation;
    EXPECT_FALSE(load(0, handle));
    EXPECT_FALSE(load(id + 100, handle));
    catalog.resources[0].format = "tiles";
    EXPECT_FALSE(load(id, handle));
    catalog.resources[0].format = "json";
    catalog.resources[0].size = 16 * 1024 * 1024 + 1;
    EXPECT_FALSE(load(id, handle));
    EXPECT_FALSE(load(add_bytes("{invalid"), handle));
    for (const auto key : {"width", "height"}) {
        auto bad = source;
        bad[key] = -1;
        EXPECT_FALSE(load(add(bad), handle));
        bad[key] = view_cells_limit + 1;
        EXPECT_FALSE(load(add(bad), handle));
    }
    auto bad = source;
    bad["tiles"] = Json::array();
    EXPECT_FALSE(load(add(bad), handle));
    bad = source;
    bad["items"] = std::vector<Json>(view_objects_limit + 1, Json::object());
    EXPECT_FALSE(load(add(bad), handle));
    const std::array duplicate{id, id};
    std::array<ObjectHandle, 2> output;
    EXPECT_FALSE(load_catalog_areas(owner, catalog, duplicate, output, error));
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogAreaLoading, PreflightsInventoryDepthReferencesAndCoordinatesWithoutObjects)
{
    auto child = item();
    Json bag = child;
    for (size_t i = 0; i < workspace_graph_depth_limit; ++i) {
        auto next = child;
        next["components"]["inventory"] = Json::array({{{"item", std::move(bag)}, {"position", {0, 0}}}});
        bag = std::move(next);
    }
    auto bad = source;
    bad["items"].push_back(bag);
    uint32_t count = 17;
    EXPECT_FALSE(count_workspace_area_objects(std::span{&bad, 1}, std::span{&count, 1}, error));
    EXPECT_EQ(count, 17u);
    child["components"]["inventory"] = Json::array({{{"item", "blueprint_reference"}, {"position", {0, 0}}}});
    bad["items"] = Json::array({child});
    EXPECT_FALSE(count_workspace_area_objects(std::span{&bad, 1}, std::span{&count, 1}, error));
    child["components"]["inventory"][0]["item"] = item();
    child["components"]["inventory"][0]["position"][0] = 65536;
    bad["items"] = Json::array({child});
    EXPECT_FALSE(count_workspace_area_objects(std::span{&bad, 1}, std::span{&count, 1}, error));
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogAreaLoading, BoundsJsonParsingAndFreesInventoryDescendants)
{
    auto bad = source;
    bad["ignored"] = std::vector<int>(catalog_area_json_events_limit, 0);
    ObjectHandle handle;
    EXPECT_FALSE(load(add(bad), handle));
    EXPECT_NE(error.find("complexity"), error.npos);
    auto child = item();
    child["components"]["inventory"] = Json::array({{{"item", item()}, {"position", {0, 0}}}});
    source["items"].push_back(child);
    ASSERT_TRUE(load(add(source), handle)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before + 3);
    ASSERT_TRUE(release_catalog_views(owner, error));
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogAreaLoading, LegacyPreflightMatchesNativeOwnershipAndRejectsLaterChanges)
{
    const auto path = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    Gff are{path / "test_area.are"}, git{path / "test_area.git"}, gic{path / "test_area.gic"};
    const std::array input{nwn1::AreaGffSources{&are, &git, &gic, "test_area.are"}};
    std::array<nwn1::AreaGffLayout, 1> layouts;
    ASSERT_TRUE(nwn1::preflight_area_gff_objects(input, legacy_limits, layouts, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before);
    RecordProperty("owned_objects", layouts[0].objects.size());
    RecordProperty("layout_row_bytes", sizeof(nwn1::AreaGffObject));
    auto destroy = [](Area* area) { area->clear(); kernel::objects().destroy(area->handle()); };
    std::unique_ptr<Area, decltype(destroy)> area{kernel::objects().make<Area>(), destroy};
    ASSERT_TRUE(deserialize(area.get(), are.toplevel(), git.toplevel(), gic.toplevel()));
    ASSERT_TRUE(area->instantiate());
    const Area* loaded = area.get();
    const auto checks = [&] { return nwn1::check_area_gff_objects(layouts, std::span{&loaded, 1}, error); };
    ASSERT_TRUE(checks()) << error;
    EXPECT_EQ(layouts[0].objects.size(), kernel::objects().object_count() - before);
    ++area->width;
    EXPECT_FALSE(checks());
    --area->width;
    ASSERT_FALSE(area->items.empty());
    const auto resref = area->items[0]->resref;
    area->items[0]->resref = "changed";
    EXPECT_FALSE(checks());
    area->items[0]->resref = resref;
    auto* removed = area->items.back();
    area->items.pop_back();
    EXPECT_FALSE(checks());
    area->items.push_back(removed);
    area->items.push_back(removed);
    EXPECT_FALSE(checks());
    area->items.pop_back();
    EXPECT_TRUE(checks()) << error;
    ASSERT_FALSE(area->stores.empty());
    auto* store = kernel::objects().components().find_store_inventory(*area->stores[0]);
    ASSERT_NE(store, nullptr);
    bool checked_handle = false;
    for (auto* inventory : {&store->armor, &store->miscellaneous, &store->potions, &store->rings, &store->weapons}) {
        if (inventory->items.empty()) { continue; }
        auto& entry = inventory->items[0];
        const auto saved = entry.item.as<ObjectHandle>();
        auto wrong = saved;
        wrong.type = ObjectType::creature;
        entry.item = wrong;
        EXPECT_FALSE(checks());
        EXPECT_NE(error.find("mismatched legacy ownership handle"), error.npos) << error;
        entry.item = saved;
        const auto x = entry.pos_x;
        ++entry.pos_x;
        EXPECT_FALSE(checks());
        entry.pos_x = x;
        entry.infinite = !entry.infinite;
        EXPECT_FALSE(checks());
        entry.infinite = !entry.infinite;
        checked_handle = true;
        break;
    }
    EXPECT_TRUE(checked_handle);
    EXPECT_TRUE(checks()) << error;
}

TEST_F(CatalogAreaLoading, LegacyOwnershipRejectsCyclesSharingDepthReferencesAndBadCoordinates)
{
    Gff are{fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/test_area.are"};
    std::array<nwn1::AreaGffLayout, 1> output;
    output[0].width = -99;
    const auto rejects = [&](const Gff& git, std::string_view diagnostic, nwn1::AreaGffLimits limits = legacy_limits) {
        const std::array input{nwn1::AreaGffSources{&are, &git, nullptr, "malformed/test_area.are"}};
        EXPECT_FALSE(nwn1::preflight_area_gff_objects(input, limits, output, error));
        EXPECT_NE(error.find(diagnostic), error.npos) << error;
        EXPECT_NE(error.find("malformed/test_area.are"), error.npos) << error;
        EXPECT_EQ(output[0].width, -99);
        EXPECT_TRUE(output[0].objects.empty());
        EXPECT_EQ(kernel::objects().object_count(), before);
    };
    GffBuilder builder{"GIT"};
    auto& items = builder.top.add_list("List");
    auto& bag = items.push_back(0).add_field("TemplateResRef", Resref{"bag"}).add_field("Repos_PosX", uint16_t{0}).add_field("Repos_Posy", uint16_t{0});
    bag.add_list("ItemList").push_back(0).add_field("TemplateResRef", Resref{"child"}).add_field("Repos_PosX", uint16_t{1}).add_field("Repos_Posy", uint16_t{2});
    items.push_back(1).add_field("TemplateResRef", Resref{"other"});
    auto git = archive(builder);
    auto small = legacy_limits;
    small.objects = 2;
    rejects(*git, "count/depth", small);
    small = legacy_limits;
    small.placed = 1;
    rejects(*git, "placed-object", small);
    const auto root_items = git->toplevel()["List"];
    const auto bag_index = root_items[0].index();
    ASSERT_NE(bag_index, UINT32_MAX);
    for (size_t i = 0; i < git->head_->field_count; ++i) {
        auto& field = git->fields_[i];
        if (git->labels_[field.label_idx].view() == "ItemList") {
            const auto slot = field.data_or_offset / 4 + 1;
            const auto saved = git->list_indices_[slot];
            git->list_indices_[slot] = bag_index;
            rejects(*git, "Shared or cyclic");
            git->list_indices_[slot] = saved;
        } else if (git->labels_[field.label_idx].view() == "Repos_PosX" && field.data_or_offset == 1) {
            // Only the nested child's coordinates describe an inventory edge.
            const auto saved = field;
            field.type = SerializationType::int32;
            field.data_or_offset = UINT32_MAX;
            rejects(*git, "coordinates");
            field = saved;
        } else if (git->labels_[field.label_idx].view() == "List") {
            const auto slot = field.data_or_offset / 4 + 2;
            const auto saved = git->list_indices_[slot];
            git->list_indices_[slot] = bag_index;
            rejects(*git, "Shared or cyclic");
            git->list_indices_[slot] = saved;
        }
    }
    GffBuilder reference{"GIT"};
    reference.top.add_list("List").push_back(0).add_field("TemplateResRef", Resref{"item"}).add_field("InventoryRes", Resref{"blueprint"});
    rejects(*archive(reference), "inline instances");
    GffBuilder deep{"GIT"};
    auto* node = &deep.top.add_list("List").push_back(0).add_field("TemplateResRef", Resref{"bag"});
    for (size_t i = 0; i < workspace_graph_depth_limit; ++i) {
        node = &node->add_list("ItemList").push_back(0).add_field("TemplateResRef", Resref{"bag"}).add_field("Repos_PosX", uint16_t{0}).add_field("Repos_Posy", uint16_t{0});
    }
    rejects(*archive(deep), "count/depth");
}

TEST_F(CatalogAreaLoading, LegacyOwnershipRejectsDuplicateEquipmentAndStoreBuckets)
{
    Gff are{fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/test_area.are"};
    const auto rejects = [&](GffBuilder& builder, std::string_view diagnostic) {
        const auto git = archive(builder);
        const std::array input{nwn1::AreaGffSources{&are, git.get()}};
        std::array<nwn1::AreaGffLayout, 1> output;
        EXPECT_FALSE(nwn1::preflight_area_gff_objects(input, legacy_limits, output, error));
        EXPECT_NE(error.find(diagnostic), error.npos) << error;
        EXPECT_EQ(kernel::objects().object_count(), before);
    };
    for (const uint32_t slot : {2u, 3u}) {
        GffBuilder builder{"GIT"};
        auto& equipped = builder.top.add_list("Creature List").push_back(0).add_field("TemplateResRef", Resref{"creature"}).add_list("Equip_ItemList");
        equipped.push_back(2).add_field("TemplateResRef", Resref{"armor"});
        equipped.push_back(slot).add_field("TemplateResRef", Resref{"other"});
        rejects(builder, "equipment slot");
    }
    for (const uint32_t bucket : {3u, 5u}) {
        GffBuilder builder{"GIT"};
        auto& buckets = builder.top.add_list("StoreList").push_back(0).add_field("ResRef", Resref{"store"}).add_list("StoreList");
        for (uint32_t i = 0; i < 4; ++i) {
            buckets.push_back(i);
        }
        buckets.push_back(bucket);
        rejects(builder, "store bucket");
    }
}

TEST_F(CatalogAreaLoading, LegacyPreflightRejectsMalformedTablesTilesAndPresentComments)
{
    const auto path = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    Gff are{path / "test_area.are"}, git{path / "test_area.git"}, gic{path / "test_area.gic"};
    std::array input{nwn1::AreaGffSources{&are, &git, &gic}};
    std::array<nwn1::AreaGffLayout, 1> output;
    const auto rejects = [&](std::string_view diagnostic, nwn1::AreaGffLimits limits = legacy_limits) {
        EXPECT_FALSE(nwn1::preflight_area_gff_objects(input, limits, output, error));
        EXPECT_NE(error.find(diagnostic), error.npos) << error;
        EXPECT_TRUE(output[0].objects.empty());
        EXPECT_EQ(kernel::objects().object_count(), before);
    };
    auto small = legacy_limits;
    small.entries = 1;
    rejects("table/edge work", small);
    const auto saved_root = git.structs_[0];
    git.structs_[0].field_index = UINT32_MAX;
    rejects("field span");
    git.structs_[0] = saved_root;
    const auto saved_field = git.fields_[0];
    git.fields_[0].label_idx = UINT32_MAX;
    rejects("type/label");
    git.fields_[0] = saved_field;
    for (size_t i = 0; i < git.head_->field_count; ++i) {
        auto& field = git.fields_[i];
        if (field.type != SerializationType::list) { continue; }
        const auto saved = field.data_or_offset;
        field.data_or_offset = UINT32_MAX;
        rejects("list offset");
        field.data_or_offset = saved;
        auto& count = git.list_indices_[saved / 4];
        const auto original = count;
        count = UINT32_MAX;
        rejects("list span");
        count = original;
        if (original) {
            auto& child = git.list_indices_[saved / 4 + 1];
            const auto saved_child = child;
            child = UINT32_MAX;
            rejects("list child");
            child = saved_child;
        }
        break;
    }
    for (size_t i = 0; i < are.head_->field_count; ++i) {
        auto& field = are.fields_[i];
        const auto name = are.labels_[field.label_idx].view();
        if (name == "Width" || name == "Tile_Orientation") {
            const auto saved = field.data_or_offset;
            field.data_or_offset = name == "Width" ? 0 : 4;
            rejects(name == "Width" ? "extents" : "tile");
            field.data_or_offset = saved;
            if (name == "Tile_Orientation") { break; }
        }
    }
    gic.head_->type[0] = 'X';
    rejects("type/version");
    const Gff truncated{ResourceData{}};
    input[0].comments = &truncated;
    rejects("header out of bounds");
    input[0].comments = nullptr;
    ASSERT_TRUE(nwn1::preflight_area_gff_objects(input, legacy_limits, output, error)) << error;
}

TEST_F(CatalogAreaLoading, LegacyLayoutsNormalizeSlotsBucketsAndEnforceAggregateBatchLimits)
{
    Gff are{fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/test_area.are"};
    GffBuilder builder{"GIT"};
    auto& equipment = builder.top.add_list("Creature List").push_back(0).add_field("TemplateResRef", Resref{"creature"}).add_list("Equip_ItemList");
    equipment.push_back(2).add_field("TemplateResRef", Resref{"chest"});
    equipment.push_back(1).add_field("TemplateResRef", Resref{"head"});
    auto& store = builder.top.add_list("StoreList").push_back(0).add_field("ResRef", Resref{"store"}).add_list("StoreList");
    for (const uint32_t bucket : {4u, 1u, 3u, 0u, 2u}) {
        store.push_back(bucket).add_list("ItemList").push_back(0).add_field("TemplateResRef", Resref{"stock"}).add_field("Repos_PosX", static_cast<uint16_t>(bucket)).add_field("Repos_Posy", uint16_t{2}).add_field("Infinite", true);
    }
    const auto git = archive(builder);
    const std::array input{nwn1::AreaGffSources{&are, git.get()}, nwn1::AreaGffSources{&are, git.get()}};
    std::array<nwn1::AreaGffLayout, 2> layouts;
    ASSERT_TRUE(nwn1::preflight_area_gff_objects(input, legacy_limits, layouts, error)) << error;
    ASSERT_EQ(layouts[0].objects.size(), 10u);
    EXPECT_EQ(layouts[0].objects[3].resref, "head");
    EXPECT_EQ(layouts[0].objects[4].resref, "chest");
    for (size_t i = 5; i < 10; ++i) {
        EXPECT_EQ(layouts[0].objects[i].x, i - 5);
        EXPECT_TRUE(layouts[0].objects[i].infinite);
    }
    auto limited = legacy_limits;
    limited.objects = 19; // Each Area fits; the two-Area batch does not.
    EXPECT_FALSE(nwn1::preflight_area_gff_objects(input, limited, layouts, error));
    EXPECT_EQ(layouts[0].objects.size(), 10u);
    EXPECT_EQ(layouts[1].objects.size(), 10u);
    EXPECT_TRUE(nwn1::preflight_area_gff_objects({}, legacy_limits, {}, error));
    EXPECT_FALSE(nwn1::preflight_area_gff_objects(input, legacy_limits, std::span{layouts}.first(1), error));
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogAreaLoading, LegacyMetadataAliasesAndPayloadSpansCannotAmplifyNativeLoading)
{
    Gff are{fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/test_area.are"};
    std::array<nwn1::AreaGffLayout, 1> output;
    const auto rejects = [&](const Gff& git, std::string_view diagnostic, nwn1::AreaGffLimits limits = legacy_limits) {
        const std::array input{nwn1::AreaGffSources{&are, &git}};
        EXPECT_FALSE(nwn1::preflight_area_gff_objects(input, limits, output, error));
        EXPECT_NE(error.find(diagnostic), error.npos) << error;
        EXPECT_TRUE(output[0].objects.empty());
        EXPECT_EQ(kernel::objects().object_count(), before);
    };
    GffBuilder metadata{"GIT"};
    auto& list = metadata.top.add_list("Metadata");
    list.push_back(0).add_field("Label", String{"first"});
    list.push_back(1).add_field("Label", String{"second"});
    auto data = archive(metadata);
    const auto children = data->toplevel()["Metadata"];
    auto& second = data->structs_[children[1].index()];
    const auto saved_index = second.field_index;
    second.field_index = data->structs_[children[0].index()].field_index;
    rejects(*data, "field ownership");
    second.field_index = saved_index;
    const auto saved_child = data->list_indices_[2];
    data->list_indices_[2] = data->list_indices_[1];
    rejects(*data, "Shared or cyclic");
    data->list_indices_[2] = saved_child;
    const auto first_field = data->structs_[children[0].index()].field_index;
    const auto saved_offset = data->fields_[first_field].data_or_offset;
    data->fields_[first_field].data_or_offset = static_cast<uint32_t>(data->field_data().size() - 1);
    rejects(*data, "payload span");
    data->fields_[first_field].data_or_offset = saved_offset;

    GffBuilder payload{"GIT"};
    payload.top.add_field("PayloadA", String(512 * 1024, 'a')).add_field("PayloadB", String{"other"});
    data = archive(payload);
    ASSERT_EQ(data->head_->field_count, 2u);
    data->fields_[1].data_or_offset = data->fields_[0].data_or_offset;
    auto limited = legacy_limits;
    limited.payload_bytes = 750 * 1024;
    rejects(*data, "encoded payload budget", limited);

    GffBuilder localized{"GIT"};
    LocString text;
    text.add(LanguageID::english, "text");
    localized.top.add_field("Localized", text);
    localized.build();
    // The physical file still contains the text; the declared locstring payload
    // deliberately does not. Native readers must never reach this malformed span.
    const uint32_t short_payload = 8;
    std::memcpy(localized.data.data(), &short_payload, sizeof(short_payload));
    ResourceData truncated;
    truncated.bytes = localized.to_byte_array();
    const Gff invalid{std::move(truncated)};
    ASSERT_TRUE(invalid.valid());
    rejects(invalid, "localized-string entry span");
}

TEST_F(CatalogAreaLoading, LegacyPreflightAcceptsOtherRepositoryModuleFixtures)
{
    const auto root = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/modules";
    for (const auto name : {"transforms.mod", "DockerDemo.mod"}) {
        SCOPED_TRACE(name);
        StaticErf container{root / name};
        ASSERT_TRUE(container.valid());
        std::array<std::unique_ptr<Gff>, 3> files;
        container.visit([&](Resource resource, const ContainerKey* key) {
            if (resource.type != ResourceType::are && resource.type != ResourceType::git && resource.type != ResourceType::gic) { return; }
            const size_t slot = resource.type == ResourceType::are ? 0 : resource.type == ResourceType::git ? 1
                                                                                                            : 2;
            ASSERT_FALSE(files[slot]); // These measured fixtures each have one Area.
            files[slot] = std::make_unique<Gff>(container.demand(key));
        });
        ASSERT_TRUE(files[0] && files[1]);
        const std::array input{nwn1::AreaGffSources{files[0].get(), files[1].get(), files[2].get(), name}};
        std::array<nwn1::AreaGffLayout, 1> output;
        ASSERT_TRUE(nwn1::preflight_area_gff_objects(input, legacy_limits, output, error)) << error;
        EXPECT_FALSE(output[0].objects.empty());
        RecordProperty(name, output[0].objects.size());
        EXPECT_EQ(kernel::objects().object_count(), before);
    }
}

TEST_F(CatalogAreaLoading, UnsupportedAreaFormatsRejectBeforeAllocationAndPreserveResidents)
{
    const auto good = add(source);
    ObjectHandle existing;
    ASSERT_TRUE(load(good, existing)) << error;
    const auto count = kernel::objects().object_count();
    const auto legacy = add_legacy("area/test_area");
    const auto another = add(source);
    const std::array ids{another, legacy};
    std::array<ObjectHandle, 2> handles{existing, existing};
    const auto roots = owner.authority.roots;
    EXPECT_FALSE(load_catalog_areas(owner, catalog, ids, handles, error));
    EXPECT_NE(error.find("Unsupported catalog area format"), error.npos) << error;
    EXPECT_NE(error.find("area/test_area.are"), error.npos) << error;
    EXPECT_EQ(handles, (std::array{existing, existing}));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_TRUE(kernel::objects().valid(existing));
    for (size_t i = 0; i < roots.size(); ++i) {
        EXPECT_EQ(owner.authority.roots[i].source.object, roots[i].source.object);
    }
    // Relabelling bytes does not enable the legacy decoder.
    auto& row = catalog.resources[legacy - 1];
    row.type = ResourceType::caf;
    row.format = "json";
    row.path = "area/test_area.caf.json";
    EXPECT_FALSE(load(legacy, handles[0]));
    EXPECT_EQ(handles[0], existing);
    EXPECT_EQ(kernel::objects().object_count(), count);
    row.format = "future-binary";
    EXPECT_FALSE(load(legacy, handles[0]));
    EXPECT_NE(error.find("Unsupported catalog area format"), error.npos) << error;
}

} // namespace
