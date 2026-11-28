#include <nw/render/nwn/model_sources.hpp>

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/model/Mdl.hpp>
#include <nw/model/mdl_particle_import.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::render::nwn;
using namespace std::literals;

ResourceData source(std::string_view text)
{
    ResourceData data;
    data.name = Resource{"source"sv, ResourceType::mdl};
    data.bytes.append(text.data(), text.size());
    return data;
}

ResourceData fixture(std::string_view name)
{
    return ResourceData::from_file(std::filesystem::path{"test_data/user/development"} / name);
}

void replace(std::string& text, std::string_view before, std::string_view after)
{
    const auto at = text.find(before);
    ASSERT_NE(at, std::string::npos);
    text.replace(at, before.size(), after);
}
} // namespace

TEST(NwnModelSources, SourceOnlyRetainsTheSupermodelNameAndDefaultLoadingStillResolvesIt)
{
    auto data = fixture("c_satyr.mdl");
    model::Mdl local{data.copy(), model::MdlLoadMode::source_only};
    ASSERT_TRUE(local.valid());
    EXPECT_EQ(local.model.supermodel_name, "a_ba");
    EXPECT_FALSE(local.model.supermodel);
    model::Mdl inherited{std::move(data)};
    ASSERT_TRUE(inherited.valid());
    ASSERT_TRUE(inherited.model.supermodel);
    EXPECT_TRUE(inherited.model.supermodel->valid());
    EXPECT_EQ(inherited.model.nodes.size(), local.model.nodes.size());
    EXPECT_EQ(inherited.model.animations.size(), local.model.animations.size());
}

TEST(NwnModelSources, SourceOnlyNeedsNoResourceServiceAndDoesNotFollowSelfReferences)
{
    ResourceData data;
    data.name.type = ResourceType::mdl; // No interned identity to outlive Strings.
    const auto text = "newmodel self\nsetsupermodel self self\nbeginmodelgeom self\n"
                      "node dummy root\nparent NULL\nendnode\nendmodelgeom self\ndonemodel self\n"sv;
    data.bytes.append(text.data(), text.size());
    kernel::services().shutdown();
    model::Mdl decoded{data.copy(), model::MdlLoadMode::source_only};
    ASSERT_TRUE(decoded.valid());
    EXPECT_EQ(decoded.model.supermodel_name, "self");
    EXPECT_FALSE(decoded.model.supermodel);
    model::Mdl invalid{std::move(data), static_cast<model::MdlLoadMode>(255)};
    EXPECT_FALSE(invalid.valid());
}

TEST(NwnModelSources, TextAndBinaryBatchesDoNotPopulateResourceOrModelCaches)
{
    std::array input{fixture("c_satyr.mdl"), fixture("c_bodak.mdl"), fixture("vfx_detonate_test.mdl")};
    ASSERT_NE(input[0].bytes[0], 0);
    ASSERT_EQ(input[1].bytes[0], 0);
    std::array<NwnModelSources, 3> output;
    const auto generation = kernel::resman().generation();
    const auto cached = kernel::models().map_.size();
    clear_model_loader_resource_caches();
    std::string error;
    ASSERT_TRUE(decode_nwn_model_sources(input, output, error)) << error;
    EXPECT_EQ(output[0].model, "c_satyr");
    EXPECT_EQ(output[0].supermodel, "a_ba");
    EXPECT_FALSE(output[0].meshes.empty());
    EXPECT_EQ(output[1].model, "c_bodak");
    EXPECT_FALSE(output[1].meshes.empty());
    EXPECT_EQ(output[2].model, "vfx_detonate_test");
    EXPECT_TRUE(output[2].supermodel.empty());
    EXPECT_FALSE(output[2].emitters.empty());
    for (const auto& data : input) {
        EXPECT_EQ(data.bytes.size(), 0u);
    }
    EXPECT_EQ(kernel::resman().generation(), generation);
    EXPECT_EQ(kernel::models().map_.size(), cached);
    EXPECT_TRUE(model_loader_resource_cache_stats().empty());
}

TEST(NwnModelSources, MaterialCandidateOrderAgreesWithTheExistingImporter)
{
    std::string text{fixture("test_mtr_material.mdl").bytes.string_view()};
    replace(text, "texture0 null", "texture0 Second");
    replace(text, "bitmap null", "bitmap Third");
    ASSERT_FALSE(HasFatalFailure());
    auto data = source(text);
    model::Mdl mdl{data.copy()};
    ASSERT_TRUE(mdl.valid());
    NwnModelSources output;
    std::string error;
    ASSERT_TRUE(decode_nwn_model_sources(std::span{&data, 1}, std::span{&output, 1}, error)) << error;
    ASSERT_EQ(output.meshes.size(), 1u);
    EXPECT_EQ(output.meshes[0].materials, (std::array<std::string, 3>{"test_mtr_material", "second", "third"}));
    EXPECT_EQ(output.meshes[0].bitmap, "second");
    EXPECT_FALSE(output.meshes[0].requires_bitmap);
    auto material = fixture("test_mtr_material.mtr");
    const std::array texts{material.bytes.string_view()};
    NwnMaterialSources maps;
    ASSERT_TRUE(decode_nwn_material_sources(texts, std::span{&maps, 1}, error)) << error;
    ASSERT_EQ(maps.diffuse_texture, "bones");
    clear_model_loader_resource_caches();
    auto imported = import_nwn_model_asset(mdl);
    ASSERT_TRUE(imported.asset);
    ASSERT_FALSE(imported.asset->material_texture_sources.empty());
    const auto albedo = imported.asset->material_texture_sources[0].albedo;
    ASSERT_LT(albedo, imported.asset->texture_sources.size());
    EXPECT_EQ(imported.asset->texture_sources[albedo].resource.resref.view(), *maps.diffuse_texture);
}

TEST(NwnModelSources, HiddenTileGeometryDefersAvailabilityAndHiddenOtherGeometryIsExcluded)
{
    auto tile = fixture("test_tile_render_zero_visibility.mdl");
    std::string text{tile.bytes.string_view()};
    replace(text, "classification TILE", "classification CHARACTER");
    ASSERT_FALSE(HasFatalFailure());
    std::array input{std::move(tile), source(text)};
    std::array<NwnModelSources, 2> output;
    std::string error;
    ASSERT_TRUE(decode_nwn_model_sources(input, output, error)) << error;
    ASSERT_EQ(output[0].meshes.size(), 3u);
    EXPECT_TRUE(output[0].meshes[0].requires_bitmap);
    EXPECT_TRUE(output[0].meshes[1].requires_bitmap);
    EXPECT_FALSE(output[0].meshes[2].requires_bitmap);
    EXPECT_EQ(output[0].meshes[1].bitmap, "zz_hidden_missing");
    ASSERT_EQ(output[1].meshes.size(), 1u);
    EXPECT_EQ(output[1].meshes[0].node, output[0].meshes[2].node);
    EXPECT_EQ(output[1].meshes[0].bitmap, "zz_visible_missing");
}

TEST(NwnModelSources, EmitterSourcesMatchParticleImportWithoutGeometryOrNativeObjects)
{
    std::string text{fixture("vfx_detonate_test.mdl").bytes.string_view()};
    replace(text, "texture spark", "texture spark\n  chunkname debris");
    ASSERT_FALSE(HasFatalFailure());
    auto data = source(text);
    model::Mdl mdl{data.copy(), model::MdlLoadMode::source_only};
    ASSERT_TRUE(mdl.valid());
    const auto particles = model::import_particle_effect(mdl, {}, false);
    ASSERT_FALSE(particles.effect.materials.empty());
    NwnModelSources output;
    std::string error;
    ASSERT_TRUE(decode_nwn_model_sources(std::span{&data, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_TRUE(output.meshes.empty());
    ASSERT_EQ(output.emitters.size(), 1u);
    EXPECT_EQ(output.emitters[0].texture, particles.effect.materials[0].texture);
    EXPECT_EQ(output.emitters[0].model, particles.effect.materials[0].mesh);
    EXPECT_EQ(output.emitters[0].mesh, particles.effect.emitters[0].render.mode == render::ParticleRenderMode::mesh);
}

TEST(NwnModelSources, InvalidBatchesPreserveOutputsAndStructuralRejectionPreservesInputs)
{
    std::array input{fixture("test_mtr_material.mdl"), source("not a model")};
    const auto initial_bytes = input[0].bytes.size();
    std::array<NwnModelSources, 2> output;
    for (auto& row : output) {
        row.model = "previous";
    }
    std::string error;
    EXPECT_FALSE(decode_nwn_model_sources(input, std::span{output}.first(1), error));
    EXPECT_EQ(input[0].bytes.size(), initial_bytes);
    input[1].name.type = ResourceType::mtr;
    EXPECT_FALSE(decode_nwn_model_sources(input, output, error));
    EXPECT_EQ(input[0].bytes.size(), initial_bytes);
    input[1].name.type = ResourceType::mdl;
    EXPECT_FALSE(decode_nwn_model_sources(input, output, error));
    EXPECT_FALSE(error.empty());
    for (const auto& row : output) {
        EXPECT_EQ(row.model, "previous");
    }
    EXPECT_EQ(input[0].bytes.size(), 0u);
    ResourceData empty;
    empty.name = Resource{"empty"sv, ResourceType::mdl};
    EXPECT_FALSE(decode_nwn_model_sources(std::span{&empty, 1}, std::span{output}.first(1), error));
    EXPECT_TRUE(decode_nwn_model_sources({}, {}, error));
    EXPECT_TRUE(error.empty());
}

TEST(NwnModelSources, MaterialRolesRetainTheImportersTolerantNullAndMalformedDirectiveBehavior)
{
    const std::array texts{
        "texture0 Albedo.DDS\ntexture1 Normal.TGA\ntexture2 Specular\ntexture3 Rough\ntexture5 Glow\ntexture4 unused"sv,
        "texture0 first\ntexture0 NULL\nroughness invalid\ntexture1 null\ntexture5 None"sv,
        "texture0 null\ntexture1"sv,
        ""sv};
    std::array<NwnMaterialSources, 4> output;
    std::string error;
    ASSERT_TRUE(decode_nwn_material_sources(texts, output, error)) << error;
    EXPECT_EQ(output[0].diffuse_texture, "albedo");
    EXPECT_EQ(output[0].normal_texture, "normal");
    EXPECT_EQ(output[0].specular_texture, "specular");
    EXPECT_EQ(output[0].roughness_texture, "rough");
    EXPECT_EQ(output[0].emissive_texture, "glow");
    EXPECT_EQ(output[1].diffuse_texture, "first");
    EXPECT_FALSE(output[1].normal_texture);
    EXPECT_FALSE(output[1].emissive_texture);
    EXPECT_FALSE(output[2].diffuse_texture);
    EXPECT_FALSE(output[2].normal_texture);
    EXPECT_FALSE(output[3].diffuse_texture);
    EXPECT_FALSE(decode_nwn_material_sources(texts, std::span{output}.first(1), error));
    EXPECT_EQ(output[0].diffuse_texture, "albedo");
    EXPECT_TRUE(decode_nwn_material_sources({}, {}, error));
    EXPECT_TRUE(error.empty());
}

TEST(NwnModelSources, OutputsOwnNamesAfterResourceBytesAndServicesAreReleased)
{
    NwnModelSources model;
    NwnMaterialSources material;
    std::string error;
    {
        auto data = fixture("test_mtr_material.mdl");
        ASSERT_TRUE(decode_nwn_model_sources(std::span{&data, 1}, std::span{&model, 1}, error)) << error;
        const std::string text = "texture0 owned\ntexture1 normal";
        const std::array texts{std::string_view{text}};
        ASSERT_TRUE(decode_nwn_material_sources(texts, std::span{&material, 1}, error)) << error;
    }
    kernel::services().shutdown();
    EXPECT_EQ(model.model, "test_mtr_material");
    ASSERT_EQ(model.meshes.size(), 1u);
    EXPECT_EQ(model.meshes[0].materials[0], "test_mtr_material");
    EXPECT_EQ(material.diffuse_texture, "owned");
    EXPECT_EQ(material.normal_texture, "normal");
}
