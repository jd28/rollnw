#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/tile_bindings.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <array>

namespace {
using namespace nw;
using namespace nw::server;
using nw::smalls::TileFieldDefinition;
using nw::smalls::TileIntegerDomain;
class TileBindingsTest : public ::testing::Test {
protected:
    void SetUp() override { kernel::services().start(); }
    void TearDown() override { kernel::services().shutdown(); }
    bool compile(std::span<const TileFieldDefinition> input)
    {
        return declare_tile_fields(kernel::runtime(), 17, 3, input, bindings, error);
    }
    std::array<TileFieldDefinition, 2> definitions{{{"alternate.Grid", "height", AreaTileField::height, {}},
        {"alternate.Grid", "brightness", AreaTileField::mainlight1, {}}}};
    TileBindings bindings;
    std::string error;
};

TEST_F(TileBindingsTest, CompilesProfileNamesWithNativeDefaultsAndResolvesInInputOrder)
{
    ASSERT_TRUE(compile(definitions)) << error;
    ASSERT_EQ(bindings.fields().size(), 2u);
    EXPECT_EQ(bindings.world(), 17u);
    EXPECT_EQ(bindings.generation(), 3u);
    EXPECT_EQ(bindings.fields()[0].field, "brightness");
    EXPECT_EQ(bindings.fields()[0].domain, (TileIntegerDomain{0, 255}));
    EXPECT_EQ(bindings.fields()[1].domain, (TileIntegerDomain{INT32_MIN, INT32_MAX}));
    const auto before = std::vector<TileFieldDescription>{bindings.fields().begin(), bindings.fields().end()};
    std::swap(definitions[0], definitions[1]);
    ASSERT_TRUE(compile(definitions));
    EXPECT_EQ(std::vector<TileFieldDescription>(bindings.fields().begin(), bindings.fields().end()), before);
    auto* area = kernel::objects().make<Area>();
    area->width = area->height = 1;
    area->tiles.resize(1);
    const std::array targets{TileFieldTarget{area->handle(), 0, 2}, TileFieldTarget{area->handle(), 0, 1}};
    std::array<AreaTileFieldTarget, 2> native;
    ASSERT_TRUE(resolve_tile_fields(kernel::runtime(), bindings, targets, native, error)) << error;
    EXPECT_EQ(native[0].field, AreaTileField::height);
    EXPECT_EQ(native[1].field, AreaTileField::mainlight1);
    std::array<AreaTileFieldAssignment, 2> rows;
    ASSERT_TRUE(capture_area_tile_fields(native, rows, error)) << error;
    EXPECT_EQ(rows[0].target.owner, area->handle());
}

TEST_F(TileBindingsTest, InvalidDeclarationsPreserveExistingBindings)
{
    ASSERT_TRUE(compile(definitions));
    const auto original = definitions;
    for (int invalid = 0; invalid < 9; ++invalid) {
        SCOPED_TRACE(invalid);
        definitions = original;
        switch (invalid) {
        case 0:
            definitions[1].storage = definitions[0].storage;
            break;
        case 1:
            definitions[1].field = definitions[0].field;
            break;
        case 2:
            definitions[1].storage = static_cast<AreaTileField>(255);
            break;
        case 3:
            definitions[1].domain = TileIntegerDomain{-1, 255};
            break;
        case 4:
            definitions[1].domain = TileIntegerDomain{0, 256};
            break;
        case 5:
            definitions[1].domain = TileIntegerDomain{5, 4};
            break;
        case 6:
            definitions[1].field = std::string(257, 'x');
            break;
        case 7:
            definitions[1].field = std::string{"a\0b", 3};
            break;
        case 8:
            definitions[1].field = "\xc0\xaf";
            break;
        }
        EXPECT_FALSE(compile(definitions));
        ASSERT_EQ(bindings.fields().size(), 2u);
        EXPECT_EQ(bindings.fields()[0].field, "brightness");
        EXPECT_EQ(bindings.fields()[0].domain.maximum, 255);
    }
    definitions = original;
    definitions[1].domain = TileIntegerDomain{7, 19};
    ASSERT_TRUE(compile(definitions));
    EXPECT_EQ(bindings.fields()[0].domain, (TileIntegerDomain{7, 19}));
    EXPECT_FALSE(declare_tile_fields(kernel::runtime(), 0, 3, {}, bindings, error));
    EXPECT_EQ(bindings.world(), 17u);
}

TEST_F(TileBindingsTest, ResolutionIsAtomicAndDoesNotGrantLiveObjectAccess)
{
    ASSERT_TRUE(compile(definitions));
    const ObjectHandle missing{ObjectID{12345}, ObjectType::area};
    std::array targets{TileFieldTarget{missing, 0, 1}, TileFieldTarget{missing, 0, 3}};
    std::array native{AreaTileFieldTarget{{}, 77, AreaTileField::id}, AreaTileFieldTarget{}};
    const auto before = native;
    EXPECT_FALSE(resolve_tile_fields(kernel::runtime(), bindings, targets, native, error));
    EXPECT_EQ(native, before);
    EXPECT_NE(error.find("row=1"), std::string::npos);
    targets[1].field = 1;
    ASSERT_TRUE(resolve_tile_fields(kernel::runtime(), bindings, targets, native, error));
    EXPECT_EQ(native[0], native[1]); // Repeated metadata requests are permitted.
    std::array<AreaTileFieldAssignment, 1> rows;
    EXPECT_FALSE(capture_area_tile_fields(std::span{native}.first(1), rows, error));
    EXPECT_FALSE(resolve_tile_fields(kernel::runtime(), bindings, targets, std::span{native}.first(1), error));
    ASSERT_TRUE(compile({}));
    EXPECT_TRUE(bindings.fields().empty());
    EXPECT_FALSE(resolve_tile_fields(kernel::runtime(), bindings, targets, native, error));
}

TEST_F(TileBindingsTest, NativeFieldBudgetAndServiceLifetimeAreExplicit)
{
    std::vector<TileFieldDefinition> rows;
    for (uint32_t i = 0; i < uint32_t(AreaTileField::invalid); ++i) {
        rows.push_back({"other.Tiles", "f" + std::to_string(i), static_cast<AreaTileField>(i), {}});
    }
    ASSERT_TRUE(compile(rows)) << error;
    EXPECT_EQ(bindings.fields().size(), 10u);
    rows.push_back(rows.front());
    EXPECT_FALSE(compile(rows));
    std::vector<TileFieldTarget> requests(area_tile_fields_limit + 1);
    std::vector<AreaTileFieldTarget> output(requests.size());
    EXPECT_FALSE(resolve_tile_fields(kernel::runtime(), bindings, requests, output, error));
    ASSERT_TRUE(current_tile_bindings(kernel::runtime(), bindings, error));
    kernel::services().shutdown();
    kernel::services().start();
    EXPECT_FALSE(current_tile_bindings(kernel::runtime(), bindings, error));
    EXPECT_FALSE(resolve_tile_fields(kernel::runtime(), bindings, {}, {}, error));
}
TEST_F(TileBindingsTest, NwnProfileDeclarationsCompileAtomicallyWithAuthorityMetadata)
{
    std::vector<TileFieldDefinition> declared;
    ASSERT_TRUE(kernel::runtime().profile_tile_assignments(declared, error)) << error;
    ASSERT_EQ(declared.size(), 10u);
    ViewAuthority authority;
    authority.world = 17;
    authority.service_generation = kernel::services().generation();
    ASSERT_TRUE(register_view_information(authority, 1, {}, error, {}, {}, {}, declared)) << error;
    EXPECT_EQ(authority.tile_bindings.generation(), 1u);
    for (const auto& field : authority.tile_bindings.fields()) {
        EXPECT_EQ(field.schema, "nwn1.terrain.Tile");
        if (field.field == "orientation") { EXPECT_EQ(field.domain, (TileIntegerDomain{0, 3})); }
        if (field.field == "mainlight1") { EXPECT_EQ(field.domain, (TileIntegerDomain{0, 31})); }
        if (field.field == "srclight1") { EXPECT_EQ(field.domain, (TileIntegerDomain{0, 15})); }
        if (field.field == "height") { EXPECT_EQ(field.domain, (TileIntegerDomain{})); }
    }
    declared[1].storage = declared[0].storage;
    EXPECT_FALSE(register_view_information(authority, 2, {}, error, {}, {}, {}, declared));
    EXPECT_EQ(authority.propset_bindings.manifest().generation, 1u);
    EXPECT_EQ(authority.text_bindings.generation(), 1u);
    EXPECT_EQ(authority.tile_bindings.generation(), 1u);
    ASSERT_TRUE(register_view_propsets(authority, 2, {}, error)) << error;
    EXPECT_TRUE(authority.tile_bindings.fields().empty());
    EXPECT_EQ(authority.tile_bindings.generation(), 2u);
    EXPECT_FALSE(register_view_information(authority, 2, {}, error));
}
} // namespace
