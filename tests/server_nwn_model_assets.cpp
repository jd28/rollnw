#include "server_browser_assets_fixture.hpp"

#include "../tools/client/nwn_model_assets.hpp"

#include <nw/kernel/ModelCache.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/util/scope_exit.hpp>

namespace {
class NwnModelAcquisition : public BrowserAssetAcquisition {
protected:
    NwnModelAssets graph;

    std::string fixture(std::string_view name)
    {
        return std::string{ResourceData::from_file(fs::path{"test_data/user/development"} / name).bytes.string_view()};
    }
    static void replace(std::string& text, std::string_view from, std::string_view to)
    {
        const auto pos = text.find(from);
        ASSERT_NE(pos, std::string::npos) << from;
        text.replace(pos, from.size(), to);
    }
    std::string mesh(std::string_view name, std::string_view bitmap, std::string_view parent = "NULL")
    {
        // Existing loader fixture supplies actual triangle geometry.
        auto result = fixture("test_mtr_material.mdl");
        size_t pos = 0;
        while ((pos = result.find("test_mtr_material", pos)) != std::string::npos) {
            result.replace(pos, 17, name);
            pos += name.size();
        }
        replace(result, "bitmap null", "bitmap " + std::string{bitmap});
        replace(result, "setsupermodel " + std::string{name} + " NULL", "setsupermodel " + std::string{name} + " " + std::string{parent});
        return result;
    }
    void begin(std::initializer_list<std::string_view> roots)
    {
        ASSERT_TRUE(begin_nwn_model_assets(session, *resources, std::span{roots.begin(), roots.size()}, graph, error)) << error;
    }
    void finish()
    {
        for (size_t steps = 0; steps < 10000 && graph.phase == NwnModelAssetPhase::loading; ++steps) {
            advance_nwn_model_assets(session, *resources, graph);
            if (!session.queued.empty()) { exchange(); }
            if (HasFatalFailure()) { return; }
        }
        ASSERT_EQ(graph.phase, NwnModelAssetPhase::ready) << graph.diagnostic;
    }
    void acquired(std::initializer_list<uint32_t> yes, std::initializer_list<uint32_t> no)
    {
        for (const auto id : yes) {
            EXPECT_TRUE(session.complete[id - 1]) << session.catalog[id - 1].path;
        }
        for (const auto id : no) {
            EXPECT_FALSE(session.complete[id - 1]) << session.catalog[id - 1].path;
        }
    }
};

TEST_F(NwnModelAcquisition, ResolvesModuleBytesBeforePublicationAndDoesNotExpandAnimationParentGeometry)
{
    write(root / "base/child.mdl", mesh("stale", "wrong"));
    const auto child = add("child.mdl", mesh("child", "color", "parent"));
    const auto parent = add("parent.mdl", mesh("parent", "unused"));
    const auto color = add("color.tga", "pixels");
    const auto unused = add("unused.tga", "pixels");
    const auto unrelated = add("unrelated.mdl", model("unrelated"));
    mount();
    ASSERT_FALSE(HasFatalFailure());
    const auto generation = resources->generation();
    const auto objects = kernel::objects().object_count();
    const auto models = kernel::models().map_.size();
    begin({"child", "child"});
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(publish_nwn_model_assets(session, *resources, graph, error));
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({child, parent, color}, {unused, unrelated});
    EXPECT_EQ(graph.models.size(), 2u);
    EXPECT_EQ(graph.assets.size(), 3u);
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(kernel::models().map_.size(), models);
    EXPECT_EQ(session.published[child - 1], 0);
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, graph, error)) << error;
    EXPECT_GT(resources->generation(), generation);
    EXPECT_EQ(resources->demand(Resource{"child"sv, ResourceType::mdl}).bytes.string_view(), mesh("child", "color", "parent"));
    const auto published = resources->generation();
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, graph, error));
    EXPECT_EQ(resources->generation(), published);
}

TEST_F(NwnModelAcquisition, SharedRootAlsoAcquiresItsGeometryOnce)
{
    add("child.mdl", mesh("child", "shared", "parent"));
    add("parent.mdl", mesh("parent", "shared"));
    const auto image = add("shared.tga", "pixels");
    mount();
    begin({"child", "parent", "parent"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({image}, {});
    EXPECT_EQ(graph.models.size(), 2u);
    EXPECT_EQ(graph.assets.size(), 3u);
}

TEST_F(NwnModelAcquisition, OrderedMaterialsAndTexturesSkipEmptyCandidatesAndPreserveSidecars)
{
    auto source = mesh("first", "third");
    replace(source, "texture0 null", "texture0 second");
    add("first.mdl", source);
    const auto first = add("first.mtr", "");
    const auto second = add("second.mtr", "texture0 selected\ntexture1 normal\ntexture2 specular\ntexture3 rough\ntexture5 glow\n");
    const auto third = add("third.mtr", "texture0 unused\n");
    const auto dds = add("selected.dds", "");
    const auto tga = add("selected.tga", "pixels");
    const auto plt = add("selected.plt", "unused");
    const auto txi = add("selected.txi", "blending additive");
    const auto normal = add("normal.plt", "pixels");
    const auto specular = add("specular.dds", "");
    const auto unused_specular = add("specular.tga", "pixels");
    const auto rough = add("rough.tga", "pixels");
    const auto glow = add("glow.dds", "pixels");
    mount();
    begin({"first"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({first, second, dds, tga, txi, normal, specular, rough, glow}, {third, plt, unused_specular});
}

TEST_F(NwnModelAcquisition, PaletteUploadAlsoAcquiresRasterAnalysis)
{
    add("pmh0_head001.mdl", mesh("pmh0_head001", "bitmap"));
    const auto palette = add("pmh0_head001.plt", "");
    const auto analysis = add("pmh0_head001.tga", "pixels");
    const auto bitmap = add("bitmap.tga", "unused");
    mount();
    begin({"pmh0_head001"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({palette, analysis}, {bitmap});
}

TEST_F(NwnModelAcquisition, InstalledOverridesAndHaksPreventModuleDownload)
{
    const auto overridden = add("root.mdl", "bad model");
    write(root / "override/root.mdl", mesh("root", "color"));
    const auto image = add("color.tga", "module");
    write(root / "hak/test_hak/color.tga", "hak");
    mount();
    begin({"root"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({}, {overridden, image});
    EXPECT_EQ(graph.assets.size(), 2u);
}

TEST_F(NwnModelAcquisition, SuppliedStaleIndexRejectsBeforeAdmissionAndPreservesOutput)
{
    add("root.mdl", model("root"));
    mount();
    BrowserAssetIndex index;
    ASSERT_TRUE(index_browser_assets(session, *resources, index, error)) << error;
    ++index.scope.catalog_generation;
    graph.diagnostic = "retained";
    const std::array roots{"root"sv};
    EXPECT_FALSE(begin_nwn_model_assets(session, *resources, std::move(index), roots, graph, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(graph.diagnostic, "retained");
    EXPECT_TRUE(session.queued.empty());
}

TEST_F(NwnModelAcquisition, MeshParticlesDoNotActivateChunkEmitters)
{
    auto emitter = fixture("vfx_detonate_test.mdl");
    replace(emitter, "texture spark", "texture spark\n  chunkname chunk");
    add("emitter.mdl", emitter);
    auto chunk = fixture("vfx_detonate_test.mdl");
    replace(chunk, "texture spark", "texture unused\n  chunkname emitter");
    const auto chunk_id = add("chunk.mdl", chunk);
    const auto spark = add("spark.tga", "pixels");
    const auto unused = add("unused.tga", "pixels");
    mount();
    begin({"emitter"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({chunk_id}, {spark, unused});
    EXPECT_EQ(graph.models.size(), 2u);
}

TEST_F(NwnModelAcquisition, MissingRootsRejectAtomicallyAndMissingOptionalEdgesUseFallback)
{
    add("root.mdl", mesh("root", "missing", "absent"));
    mount();
    graph.diagnostic = "previous";
    const std::array roots{"root"sv, "absent"sv};
    EXPECT_FALSE(begin_nwn_model_assets(session, *resources, roots, graph, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(graph.diagnostic, "previous");
    EXPECT_TRUE(session.queued.empty());
    begin({"root"});
    finish();
    EXPECT_EQ(graph.models.size(), 1u);
}

TEST_F(NwnModelAcquisition, CyclesMalformedSourcesAndStaleGenerationsNeverPublish)
{
    add("cycle.mdl", mesh("cycle", "", "cycle"));
    add("bad.mdl", "not a model");
    add("valid.mdl", model("valid"));
    mount();
    const auto generation = resources->generation();
    for (const auto name : {"cycle"sv, "bad"sv}) {
        begin({name});
        for (size_t i = 0; i < 100 && graph.phase == NwnModelAssetPhase::loading; ++i) {
            advance_nwn_model_assets(session, *resources, graph);
            if (!session.queued.empty()) { exchange(); }
        }
        EXPECT_EQ(graph.phase, NwnModelAssetPhase::failed);
        EXPECT_FALSE(graph.diagnostic.empty());
        EXPECT_FALSE(publish_nwn_model_assets(session, *resources, graph, error));
        EXPECT_EQ(resources->generation(), generation);
    }
    for (const auto field : {0, 1, 2, 3}) {
        begin({"valid"});
        switch (field) {
        case 0:
            ++graph.index.scope.world;
            break;
        case 1:
            ++graph.index.scope.catalog_generation;
            break;
        case 2:
            ++graph.index.scope.service_generation;
            break;
        case 3:
            ++graph.index.scope.resource_generation;
            break;
        }
        EXPECT_EQ(advance_nwn_model_assets(session, *resources, graph), NwnModelAssetPhase::failed);
        EXPECT_FALSE(graph.diagnostic.empty());
        EXPECT_EQ(resources->generation(), generation);
    }
}
TEST_F(NwnModelAcquisition, BeamParticlesUseSpritesEvenWithAChunkName)
{
    auto emitter = fixture("vfx_detonate_test.mdl");
    replace(emitter, "texture spark", "texture spark\n  chunkname unused");
    replace(emitter, "update Explosion", "update Lightning");
    add("beam.mdl", emitter);
    const auto chunk = add("unused.mdl", model("unused"));
    const auto sprite = add("spark.tga", "pixels");
    mount();
    begin({"beam"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({sprite}, {chunk});
    ASSERT_EQ(graph.models.size(), 1u);
    ASSERT_EQ(graph.models[0].emitters.size(), 1u);
    EXPECT_FALSE(graph.models[0].emitters[0].mesh);
}

TEST_F(NwnModelAcquisition, MaterialOverridesPaletteAndHiddenGeometryKeepsOriginalPresence)
{
    auto source = mesh("pmd0_head001", "dir/original.tga");
    replace(source, "render 1", "render 0");
    replace(source, "setanimationscale 1", "setanimationscale 1\nclassification TILE");
    add("pmd0_head001.mdl", source);
    add("pmd0_head001.mtr", "texture0 selected\n");
    const auto original = add("original.tga", "");
    const auto selected = add("selected.tga", "pixels");
    const auto exact = add("pmd0_head001.plt", "palette");
    const auto canonical = add("pmh0_head001.plt", "palette");
    mount();
    begin({"pmd0_head001"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({original, selected}, {exact, canonical});
}

TEST_F(NwnModelAcquisition, ExactPaletteBeatsCanonicalAndCanonicalSuppliesMissingExact)
{
    add("pmd0_head001.mdl", mesh("pmd0_head001", "unused"));
    add("pme0_head001.mdl", mesh("pme0_head001", "unused"));
    const auto exact = add("pmd0_head001.plt", "palette");
    const auto canonical = add("pmh0_head001.plt", "palette");
    const auto unused = add("unused.tga", "pixels");
    mount();
    begin({"pmd0_head001"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({exact}, {canonical, unused});
    begin({"pme0_head001"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    acquired({canonical}, {unused});
}

TEST_F(NwnModelAcquisition, InterruptedTransfersAndCacheFailuresLeavePriorResourcesPublished)
{
    const auto id = add("root.mdl", model("root"));
    mount();
    const auto generation = resources->generation();
    begin({"root"});
    advance_nwn_model_assets(session, *resources, graph);
    fs::create_directory(session.directory / "incomplete" / std::to_string(id));
    const auto request = next_browser_request(session);
    ASSERT_TRUE(request);
    BrowserMessage reply;
    ASSERT_TRUE(serve_browser_requests(catalog, std::span{&*request, 1}, std::span{&reply, 1}, error));
    EXPECT_FALSE(accept_browser_messages(session, std::span{&reply, 1}));
    EXPECT_EQ(advance_nwn_model_assets(session, *resources, graph), NwnModelAssetPhase::failed);
    EXPECT_FALSE(graph.diagnostic.empty());
    EXPECT_FALSE(publish_nwn_model_assets(session, *resources, graph, error));
    EXPECT_EQ(resources->generation(), generation);
    EXPECT_TRUE(session.published[0]);
    EXPECT_FALSE(session.published[id - 1]);
}

TEST_F(NwnModelAcquisition, AcquiredSourcesMatchFullLocalImporterTexturesAndVisibility)
{
    auto source = mesh("zz_browser_model", "dir/zz_original.tga");
    replace(source, "render 1", "render 0");
    replace(source, "setanimationscale 1", "setanimationscale 1\nclassification TILE");
    add("zz_browser_model.mdl", source);
    add("zz_browser_model.mtr", "texture0 zz_selected\ntexture1 zz_normal\n");
    add("zz_original.tga", "");
    add("zz_selected.dds", "");
    add("zz_selected.tga", fixture("qfpp_001_L.tga"));
    add("zz_normal.plt", fixture("pmh0_head001.plt"));
    mount();
    begin({"zz_browser_model"});
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(publish_nwn_model_assets(session, *resources, graph, error)) << error;
    auto& global = kernel::resman();
    const auto imported = [&](const fs::path& path) {
        global.unfreeze();
        EXPECT_TRUE(global.load_module(path));
        global.build_registry();
        render::nwn::clear_model_loader_resource_caches();
        model::Mdl mdl{global.demand(Resource{"zz_browser_model"sv, ResourceType::mdl}), model::MdlLoadMode::source_only};
        return render::nwn::import_nwn_model_asset(mdl);
    };
    auto full = imported(root / "source");
    auto partial = imported(session.resources_path);
    // Release global container borrows before fixture removes its cache.
    global.unload_module();
    render::nwn::clear_model_loader_resource_caches();
    ASSERT_TRUE(full.asset);
    ASSERT_TRUE(partial.asset);
    ASSERT_EQ(full.asset->primitives.size(), 1u);
    EXPECT_EQ(partial.asset->primitives.size(), full.asset->primitives.size());
    ASSERT_EQ(partial.asset->texture_sources.size(), full.asset->texture_sources.size());
    ASSERT_EQ(full.asset->texture_sources.size(), 2u);
    for (size_t i = 0; i < full.asset->texture_sources.size(); ++i) {
        EXPECT_EQ(partial.asset->texture_sources[i].resource, full.asset->texture_sources[i].resource);
        EXPECT_EQ(partial.asset->texture_sources[i].encoded_bytes, full.asset->texture_sources[i].encoded_bytes);
    }
}
TEST_F(NwnModelAcquisition, AnimationParentCanLaterBecomeRenderedWithoutParsingAgain)
{
    add("first.mdl", mesh("first", "", "parent"));
    add("parent.mdl", mesh("parent", "parent_image"));
    auto late = fixture("vfx_detonate_test.mdl");
    replace(late, "texture spark", "texture spark\n  chunkname parent");
    const auto late_id = add("late.mdl", "#" + std::string(256 * 1024, 'x') + "\n" + late);
    const auto image = add("parent_image.tga", "pixels");
    mount();
    begin({"first", "late"});
    bool inherited_before_rendered = false;
    for (size_t i = 0; i < 1000 && graph.phase == NwnModelAssetPhase::loading; ++i) {
        advance_nwn_model_assets(session, *resources, graph);
        if (std::ranges::any_of(graph.models, [](const auto& m) { return m.model == "parent"; })
            && !session.complete[late_id - 1]) {
            inherited_before_rendered = true;
            EXPECT_FALSE(session.complete[image - 1]);
        }
        if (!session.queued.empty()) { exchange(); }
    }
    ASSERT_EQ(graph.phase, NwnModelAssetPhase::ready) << graph.diagnostic;
    EXPECT_TRUE(inherited_before_rendered);
    acquired({image}, {});
    EXPECT_EQ(std::ranges::count_if(graph.models, [](const auto& m) { return m.model == "parent"; }), 1);
}

TEST_F(NwnModelAcquisition, MoreThanOneAdmissionBatchDoesNotAddAnAggregateRootLimit)
{
    std::vector<std::string> names;
    for (size_t i = 0; i < browser_asset_batch_limit + 1; ++i) {
        names.push_back("model_" + std::to_string(i));
        add(names.back() + ".mdl", model(names.back()));
    }
    mount();
    std::vector<std::string_view> roots(names.begin(), names.end());
    ASSERT_TRUE(begin_nwn_model_assets(session, *resources, roots, graph, error)) << error;
    advance_nwn_model_assets(session, *resources, graph);
    EXPECT_EQ(session.queued.size(), browser_asset_batch_limit);
    EXPECT_EQ(graph.unqueued.size(), 1u);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(graph.models.size(), names.size());
}

TEST_F(NwnModelAcquisition, LocalDependencyEdgesAreBatchedWithABoundedWorkCount)
{
    mount();
    begin({});
    ASSERT_FALSE(HasFatalFailure());
    // Missing optional textures are real importer fallback work. Large queues
    // must yield, but must not consume a frame for every inexpensive edge.
    for (size_t i = 0; i < 1024; ++i) {
        graph.work.push_back({.kind = NwnModelAssets::WorkKind::texture, .texture = "absent_image", .formats = {ResourceType::dds}, .count = 1});
    }
    size_t largest_batch = 0;
    for (size_t call = 0; call < 1024 && graph.phase == NwnModelAssetPhase::loading; ++call) {
        const auto before = graph.work.size();
        ASSERT_NE(advance_nwn_model_assets(session, *resources, graph), NwnModelAssetPhase::failed) << graph.diagnostic;
        const auto completed = before - graph.work.size();
        EXPECT_LE(completed, 128u);
        largest_batch = std::max(largest_batch, completed);
    }
    EXPECT_EQ(graph.phase, NwnModelAssetPhase::ready);
    EXPECT_GT(largest_batch, 1u);
    EXPECT_TRUE(session.queued.empty());
}

TEST_F(NwnModelAcquisition, PendingTransfersYieldWithoutBlockingInstalledSources)
{
    add("remote.mdl", model("remote"));
    write(root / "base/local.mdl", mesh("local", ""));
    mount();
    begin({"remote", "local"});
    for (int call = 0; call < 10 && graph.models.empty(); ++call) {
        ASSERT_EQ(advance_nwn_model_assets(session, *resources, graph), NwnModelAssetPhase::loading) << graph.diagnostic;
    }
    ASSERT_EQ(graph.models.size(), 1u);
    EXPECT_EQ(graph.models[0].model, "local");
    EXPECT_EQ(session.queued.size(), 1u);
    for (int call = 0; call < 10; ++call) {
        ASSERT_EQ(advance_nwn_model_assets(session, *resources, graph), NwnModelAssetPhase::loading);
    }
    EXPECT_EQ(graph.unread.size(), 1u);
    EXPECT_EQ(graph.work.size(), 1u);
    EXPECT_EQ(session.queued.size(), 1u);
    finish();
    EXPECT_EQ(graph.models.size(), 2u);
}
TEST_F(NwnModelAcquisition, PublicationRebindsAnAlreadyCachedModelWithoutInvalidatingItsPreviousBorrow)
{
    write(root / "base/zz_source_scope.mdl", model("base_source"));
    const auto id = add("zz_source_scope.mdl", model("module_source"));
    mount();
    ASSERT_FALSE(HasFatalFailure());
    // Use the actual global manager/cache combination used by synchronous
    // renderer loading, while the fixture drives ordinary catalog/chunk IO.
    const auto restore = create_scope_exit([&] {
        resources.reset();
        kernel::services().shutdown();
        kernel::services().start();
    });
    auto& global = kernel::resman();
    global.unfreeze();
    ASSERT_TRUE(global.add_base_container(root, "base"));
    ASSERT_TRUE(global.load_module(session.resources_path));
    global.build_registry();
    auto& models = kernel::models();
    auto* previous = models.load("zz_source_scope");
    ASSERT_TRUE(previous);
    ASSERT_EQ(previous->model.name, "base_source");
    const std::array roots{"zz_source_scope"sv};
    ASSERT_TRUE(begin_nwn_model_assets(session, global, roots, graph, error)) << error;
    for (size_t i = 0; i < 100 && graph.phase == NwnModelAssetPhase::loading; ++i) {
        advance_nwn_model_assets(session, global, graph);
        if (!session.queued.empty()) { exchange(); }
    }
    ASSERT_EQ(graph.phase, NwnModelAssetPhase::ready) << graph.diagnostic;
    EXPECT_TRUE(session.complete[id - 1]);
    EXPECT_FALSE(session.published[id - 1]);
    auto* before_publication = models.load("zz_source_scope");
    EXPECT_EQ(before_publication, previous);
    models.release("zz_source_scope");
    ASSERT_TRUE(publish_nwn_model_assets(session, global, graph, error)) << error;
    auto* replacement = models.load("zz_source_scope");
    ASSERT_TRUE(replacement);
    EXPECT_NE(replacement, previous);
    EXPECT_EQ(replacement->model.name, "module_source");
    EXPECT_EQ(previous->model.name, "base_source");
    models.release("zz_source_scope");
    EXPECT_EQ(previous->model.name, "base_source");
    EXPECT_EQ(replacement->model.name, "module_source");
    models.release("zz_source_scope");
    EXPECT_FALSE(models.map_.contains("zz_source_scope"));
}
TEST_F(NwnModelAcquisition, CpuRootsAcquireInheritanceWithoutTexturesAndMergeRenderUses)
{
    add("spawn.mdl", mesh("spawn", "unused_texture", "parent"));
    add("parent.mdl", model("parent"));
    const auto texture = add("unused_texture.tga", "texture payload");
    mount();
    for (const bool render : {false, true}) {
        BrowserAssetIndex index;
        ASSERT_TRUE(index_browser_assets(session, *resources, index, error)) << error;
        const std::array roots{NwnModelRoot{"spawn", false}, NwnModelRoot{"spawn", render}};
        ASSERT_TRUE(begin_nwn_model_assets(session, *resources, std::move(index), roots, graph, error)) << error;
        finish();
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(graph.models.size(), 2u);
        EXPECT_EQ(session.complete[texture - 1], render);
        EXPECT_EQ(graph.lookup.contains({"unused_texture", ResourceType::tga}), render);
    }
}

TEST_F(NwnModelAcquisition, CpuRootsPreserveBitmapDependentTileGeometry)
{
    auto source = mesh("marker", "topology", "null");
    replace(source, "setanimationscale 1", "setanimationscale 1\nclassification TILE");
    replace(source, "render 1", "render 0");
    add("marker.mdl", source);
    add("topology.tga", "presence controls geometry");
    mount();
    BrowserAssetIndex index;
    ASSERT_TRUE(index_browser_assets(session, *resources, index, error)) << error;
    const NwnModelRoot source_root{"marker", false};
    ASSERT_TRUE(begin_nwn_model_assets(session, *resources, std::move(index), std::span{&source_root, 1}, graph, error)) << error;
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(graph.lookup.contains({"topology", ResourceType::tga}));
}

} // namespace
