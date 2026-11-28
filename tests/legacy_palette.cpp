

#include <gtest/gtest.h>

#include <nw/formats/Palette.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/gff_conversion.hpp>

#include <nlohmann/json.hpp>

#include <fstream>
#include <utility>
#include <vector>

using namespace std::literals;

namespace {

// The standard palettes are game content, so they come from the install rather
// than from a copy in the repo. Gff already accepts ResourceData directly, so
// no temporary file is needed.
nw::Gff install_gff(std::string_view resref)
{
    return nw::Gff{nw::kernel::resman().demand({resref, nw::ResourceType::itp})};
}

} // namespace

TEST(Palette, LoadCreature)
{
    nw::Gff g = install_gff("creaturepalstd"sv);
    nw::Palette c{g};
    EXPECT_TRUE(c.children.size() > 0);
    auto node = c.children[0];

    EXPECT_EQ(node->type, nw::PaletteNodeType::branch);
    EXPECT_TRUE(node->strref != std::numeric_limits<uint32_t>::max());
    EXPECT_TRUE(node->children.size() > 0);

    auto catnode = node->children[0];
    EXPECT_EQ(catnode->type, nw::PaletteNodeType::category);
    EXPECT_TRUE(catnode->children.size() > 0);

    auto bluenode = catnode->children[0];
    EXPECT_EQ(bluenode->type, nw::PaletteNodeType::blueprint);
    EXPECT_EQ(bluenode->resref, "nw_battdevour");
    EXPECT_TRUE(bluenode->cr >= 11.0f);
    EXPECT_EQ(bluenode->faction, "Hostile");

    nw::Gff g2 = install_gff("creaturepal"sv);
    nw::Palette p2{g2};
    EXPECT_TRUE(p2.valid());
    EXPECT_EQ(p2.resource_type, nw::ResourceType::utc);
}

TEST(Palette, LoadTileset)
{
    nw::Gff g = install_gff("tde01palstd"sv);
    nw::Palette c{g};
    EXPECT_TRUE(c.valid());
    EXPECT_TRUE(c.children.size() > 0);
}

TEST(Palette, JsonConversion)
{
    auto data = nw::kernel::resman().demand({"creaturepal"sv, nw::ResourceType::itp});
    nw::Gff g{std::move(data)};
    nw::Palette pal1{g};
    EXPECT_TRUE(pal1.valid());
    auto j1 = pal1.to_json();
    std::ofstream f{"tmp/creaturepal.itp.json", std::ios::binary};
    f << std::setw(4) << j1;

    nw::Palette pal2;
    pal2.from_json(j1);
    auto j2 = pal2.to_json();
    EXPECT_EQ(j1, j2);

    nw::Gff g2 = install_gff("creaturepalstd"sv);
    nw::Palette pal3{g2};
    auto j3 = pal3.to_json();
    std::ofstream f2{"tmp/creaturepalstd.itp.json", std::ios::binary};
    f2 << std::setw(4) << j3;
}

TEST(Palette, CustomJsonPreservesBlueprintMetadata)
{
    const nw::Gff source{"test_data/user/scratch/creaturepalcus.itp"};
    ASSERT_TRUE(source.valid());
    const nw::Palette original{source};
    ASSERT_TRUE(original.valid());
    EXPECT_EQ(original.resource_type, nw::ResourceType::invalid);
    nw::Palette restored;
    restored.from_json(original.to_json());
    ASSERT_TRUE(restored.valid());
    ASSERT_EQ(restored.children.size(), original.children.size());
    std::vector<std::pair<const nw::PaletteTreeNode*, const nw::PaletteTreeNode*>> nodes;
    for (size_t i = 0; i < original.children.size(); ++i) {
        nodes.emplace_back(original.children[i], restored.children[i]);
    }
    size_t metadata_nodes = 0;
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto [expected, actual] = nodes[i];
        EXPECT_EQ(actual->type, expected->type);
        EXPECT_EQ(actual->resref, expected->resref);
        EXPECT_FLOAT_EQ(actual->cr, expected->cr);
        EXPECT_EQ(actual->faction, expected->faction);
        metadata_nodes += expected->cr == 14.0f && expected->faction == "Hostile";
        ASSERT_EQ(actual->children.size(), expected->children.size());
        for (size_t child = 0; child < expected->children.size(); ++child) {
            nodes.emplace_back(expected->children[child], actual->children[child]);
        }
    }
    EXPECT_GT(metadata_nodes, 0);
}

TEST(Palette, JsonBlueprintMetadataDefaults)
{
    for (const bool declared_type : {false, true}) {
        for (const bool explicit_defaults : {false, true}) {
            nlohmann::json node{{"name", "Blueprint"}, {"strref", 0}, {"resref", "blueprint"}};
            if (explicit_defaults) {
                node["cr"] = 0.0f;
                node["faction"] = "";
            }
            nlohmann::json archive{{"root", nlohmann::json::array({node})}};
            if (declared_type) {
                archive["resource_type"] = "utc";
                archive["next_available_id"] = 0;
            }
            nw::Palette palette;
            palette.from_json(archive);
            ASSERT_TRUE(palette.valid());
            ASSERT_EQ(palette.children.size(), 1);
            EXPECT_FLOAT_EQ(palette.children[0]->cr, 0.0f);
            EXPECT_TRUE(palette.children[0]->faction.empty());
            if (declared_type) {
                const auto output = palette.to_json();
                EXPECT_EQ(output["root"][0]["cr"], 0.0f);
                EXPECT_EQ(output["root"][0]["faction"], "");
            }
        }
    }
}

TEST(Palette, JsonRejectsMalformedBlueprintMetadata)
{
    for (const auto& field : {"cr", "faction"}) {
        nlohmann::json node{{"name", "Blueprint"}, {"strref", 0}, {"resref", "blueprint"}};
        node[field] = nlohmann::json::array();
        nw::Palette palette;
        palette.from_json(nlohmann::json{{"root", nlohmann::json::array({node})}});
        EXPECT_FALSE(palette.valid()) << field;
    }
}

TEST(Palette, GffRoundTrip)
{
    nw::Gff g = install_gff("creaturepal"sv);
    EXPECT_TRUE(g.valid());
    nw::Palette f{g};
    nw::GffBuilder out = nw::serialize(f);
    out.write_to("tmp/creaturepal2.itp");

    nw::Gff g2{"tmp/creaturepal2.itp"};
    EXPECT_TRUE(g2.valid());

    // Due to ITPs being a hand edited thing, you can never be certain that these tests will pass,
    // uncomment and confirm via json diff / visually.

    // auto j1 = nw::gff_to_gffjson(g);
    // auto j2 = nw::gff_to_gffjson(g2);

    // EXPECT_EQ(j1, j2);

    // EXPECT_EQ(out.header.struct_offset, g.head_->struct_offset);
    // EXPECT_EQ(out.header.struct_count, g.head_->struct_count);
    // EXPECT_EQ(out.header.field_offset, g.head_->field_offset);
    // EXPECT_EQ(out.header.field_count, g.head_->field_count);
    // EXPECT_EQ(out.header.label_offset, g.head_->label_offset);
    // EXPECT_EQ(out.header.label_count, g.head_->label_count);
    // EXPECT_EQ(out.header.field_data_offset, g.head_->field_data_offset);
    // EXPECT_EQ(out.header.field_data_count, g.head_->field_data_count);
    // EXPECT_EQ(out.header.field_idx_offset, g.head_->field_idx_offset);
    // EXPECT_EQ(out.header.field_idx_count, g.head_->field_idx_count);
    // EXPECT_EQ(out.header.list_idx_offset, g.head_->list_idx_offset);
    // EXPECT_EQ(out.header.list_idx_count, g.head_->list_idx_count);
}

TEST(Palette, ClearRecursivelyFreesWholeSubtree)
{
    nw::Palette p;
    auto* branch = p.add_branch("branch"s, 0);
    auto* category = branch->add_category("category"s, 0);
    category->add_blueprint("bp1"s, nw::Resref("bp1"), 0);
    category->add_blueprint("bp2"s, nw::Resref("bp2"), 0);

    // branch + category + 2 blueprints = 4 nodes allocated from the pool.
    EXPECT_EQ(p.node_pool_.size(), 4u);

    branch->clear();

    // clear() resets `branch` itself (still allocated), but must free
    // everything below it -- category and both blueprints, not just the
    // direct child (category).
    EXPECT_EQ(p.node_pool_.size(), 1u);
    EXPECT_TRUE(branch->children.empty());
    EXPECT_TRUE(branch->name.empty());
}
