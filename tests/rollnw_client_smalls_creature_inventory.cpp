#include <gtest/gtest.h>

#include "../tools/ui/rml_generated_texture.hpp"
#include "../tools/ui/smalls_creature_inventory.hpp"
#include "../tools/ui/smalls_item_icons.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/server/view_data.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>

namespace nwk = nw::kernel;

namespace {

bool use_repository_icon_fixture(nw::ObjectHandle item)
{
    auto& components = nwk::objects().components();
    if (!components.clear_item_icons(item)) {
        return false;
    }
    for (uint8_t variant = 0; variant < nw::ObjectItemIconState::variant_count; ++variant) {
        if (!components.add_item_icon_layer(item, variant, nw::ObjectItemIconLayer{
                                                               .resource = nw::Resref{"bioRGBA"},
                                                           })) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST(ClientSmallsCreatureInventory, BuildsFixedEquipmentAndVariableInventoryRows)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(use_repository_icon_fixture(item->handle()));
    ASSERT_TRUE(creature->inventory().add_item(item));

    nw::toolset::CreatureInventoryViewSnapshot snapshot;
    nw::toolset::ItemIconTextureCache icon_cache;
    nw::toolset::build_creature_inventory_rows(
        nwk::runtime(), creature->handle(), icon_cache, snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::CreatureInventoryViewStatus::ready)
        << snapshot.diagnostic;
    EXPECT_EQ(snapshot.object, creature->handle());
    EXPECT_EQ(snapshot.page_count, creature->inventory().pages());
    EXPECT_EQ(snapshot.row_count, creature->inventory().rows());
    EXPECT_EQ(snapshot.column_count, creature->inventory().columns());
    EXPECT_EQ(snapshot.equipment.size(), 18);
    EXPECT_EQ(snapshot.inventory.size(), creature->inventory().items.size());

    size_t assigned = 0;
    for (size_t index = 0; index < snapshot.equipment.size(); ++index) {
        const auto& row = snapshot.equipment[index];
        EXPECT_EQ(static_cast<size_t>(row.slot), index);
        if (!row.assigned()) {
            continue;
        }
        ++assigned;
        EXPECT_FALSE(snapshot.text_view(row.name).empty());
        EXPECT_FALSE(snapshot.text_view(row.resref).empty());
        EXPECT_GE(row.stack_size, 0);
    }
    EXPECT_GT(assigned, 0);

    const auto& inventory_row = snapshot.inventory.back();
    const auto& inventory_entry = creature->inventory().items.back();
    const auto inventory_slot = creature->inventory().xy_to_slot(
        inventory_entry.pos_x, inventory_entry.pos_y);
    const auto* layout = nwk::objects().components().find_item_layout(item->handle());
    ASSERT_NE(layout, nullptr);
    EXPECT_EQ(inventory_row.item, item->handle());
    EXPECT_EQ(inventory_row.source_index, snapshot.inventory.size() - 1);
    EXPECT_EQ(inventory_row.page, inventory_slot.page);
    EXPECT_EQ(inventory_row.row, inventory_slot.row);
    EXPECT_EQ(inventory_row.column, inventory_slot.col);
    EXPECT_EQ(inventory_row.width, layout->inventory_width);
    EXPECT_EQ(inventory_row.height, layout->inventory_height);
    EXPECT_FALSE(snapshot.text_view(inventory_row.name).empty());
    EXPECT_EQ(snapshot.text_view(inventory_row.resref), item->resref.view());
    const auto icon_source = snapshot.text_view(inventory_row.icon_source);
    ASSERT_FALSE(icon_source.empty());
    EXPECT_NE(nw::toolset::find_generated_texture(icon_cache.textures, icon_source), nullptr);
    EXPECT_GE(inventory_row.stack_size, 0);
    ASSERT_FALSE(icon_cache.textures.empty());
    for (const auto& texture : icon_cache.textures) {
        EXPECT_FALSE(texture.source.empty());
        EXPECT_GT(texture.width, 0);
        EXPECT_GT(texture.height, 0);
        EXPECT_GT(texture.visible_width, 0);
        EXPECT_GT(texture.visible_height, 0);
        EXPECT_LE(static_cast<uint64_t>(texture.visible_x) + texture.visible_width,
            texture.width);
        EXPECT_LE(static_cast<uint64_t>(texture.visible_y) + texture.visible_height,
            texture.height);
        EXPECT_EQ(texture.rgba.size(),
            static_cast<size_t>(texture.width) * texture.height * 4);
    }
}

TEST(ClientSmallsCreatureInventory, ResolvedIconLayersMatchNativePixelsWithoutItemObjects)
{
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* item = nwk::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    const nw::ObjectItemIconLayer layer{.resource = nw::Resref{"bioRGBA"}};
    ASSERT_TRUE(nwk::objects().components().add_item_icon_layer(item->handle(), 0, layer));
    const nw::ObjectHandle remote{nw::ObjectID{500}, nw::ObjectType::item, 17};
    ASSERT_FALSE(nwk::objects().valid(remote));

    nw::toolset::ItemIconTextureCache native_cache, resolved_cache;
    nw::toolset::ItemIconBatch native, resolved;
    const std::array handles{item->handle()};
    nw::toolset::build_item_icon_images(0, handles, native_cache, native);
    const std::array<uint8_t, 1> counts{1};
    const std::array layers{layer};
    std::string error;
    ASSERT_TRUE(nw::toolset::build_item_icon_images(counts, layers, resolved_cache, resolved, error)) << error;
    ASSERT_EQ(native.sources.size(), 1);
    ASSERT_EQ(resolved.sources.size(), 1);
    ASSERT_FALSE(native.sources[0].empty());
    EXPECT_EQ(resolved.sources, native.sources);
    ASSERT_EQ(native_cache.textures.size(), 1);
    ASSERT_EQ(resolved_cache.textures.size(), 1);
    EXPECT_EQ(resolved_cache.textures[0].rgba, native_cache.textures[0].rgba);
    EXPECT_EQ(resolved_cache.textures[0].visible_width, native_cache.textures[0].visible_width);
    EXPECT_EQ(resolved_cache.textures[0].visible_height, native_cache.textures[0].visible_height);
    const auto* original_pixels = resolved_cache.textures[0].rgba.data();
    ASSERT_TRUE(nw::toolset::build_item_icon_images(counts, layers, resolved_cache, resolved, error)) << error;
    EXPECT_EQ(resolved_cache.textures[0].rgba.data(), original_pixels); // Cached image reused.
    EXPECT_FALSE(nwk::objects().valid(remote));
}

TEST(ClientSmallsCreatureInventory, RetainedIconSourcesKeepPixelsUntilTheirPresentationsReleaseThem)
{
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    nw::toolset::ItemIconTextureCache cache;
    nw::toolset::ItemIconBatch images;
    const std::array<uint8_t, 1> counts{1};
    const std::array layers{nw::ObjectItemIconLayer{.resource = nw::Resref{"bioRGBA"}}};
    std::string error;
    ASSERT_TRUE(nw::toolset::build_item_icon_images(counts, layers, cache, images, error)) << error;
    ASSERT_EQ(cache.textures.size(), 1u);
    const auto source = images.sources[0];
    const auto* pixels = cache.textures[0].rgba.data();
    cache.retained_sources = {source};
    const std::array<uint8_t, 1> absent{0};
    ASSERT_TRUE(nw::toolset::build_item_icon_images(absent, {}, cache, images, error)) << error;
    ASSERT_EQ(cache.textures.size(), 1u);
    EXPECT_EQ(cache.textures[0].rgba.data(), pixels);
    nwk::resman().unfreeze();
    nwk::resman().build_registry();
    EXPECT_FALSE(nw::toolset::build_item_icon_images(counts, {}, cache, images, error));
    ASSERT_TRUE(nw::toolset::build_item_icon_images(absent, {}, cache, images, error)) << error;
    ASSERT_EQ(cache.textures.size(), 1u);
    EXPECT_EQ(cache.textures[0].rgba.data(), pixels);
    EXPECT_EQ(cache.textures[0].source, source);
    cache.retained_sources.clear();
    ASSERT_TRUE(nw::toolset::build_item_icon_images(absent, {}, cache, images, error)) << error;
    EXPECT_TRUE(cache.textures.empty());
}

TEST(ClientSmallsCreatureInventory, ServerSelectedIconLayersMatchLocalPixelsAndRejectMalformedRanges)
{
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* item = nwk::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(nwk::objects().components().add_item_icon_layer(item->handle(), 0,
        nw::ObjectItemIconLayer{.resource = nw::Resref{"bioRGBA"}}));
    nw::toolset::ItemIconTextureCache native_cache, selected_cache;
    nw::toolset::ItemIconBatch native, selected;
    const std::array handles{item->handle()};
    nw::toolset::build_item_icon_images(0, handles, native_cache, native);

    const nw::ObjectHandle remote{nw::ObjectID{500}, nw::ObjectType::item, 17};
    ASSERT_FALSE(nwk::objects().valid(remote));
    nw::server::WorkspaceItemIcons icons;
    icons.world = 1;
    icons.items = {{remote, {0, 1}}};
    icons.layers = {{"bioRGBA", "", {}, 0, 0}};
    std::string error;
    ASSERT_TRUE(nw::toolset::build_item_icon_images(icons, selected_cache, selected, error)) << error;
    ASSERT_EQ(selected.sources, native.sources);
    ASSERT_EQ(selected_cache.textures.size(), 1u);
    EXPECT_EQ(selected_cache.textures[0].rgba, native_cache.textures[0].rgba);
    EXPECT_FALSE(nwk::objects().valid(remote));

    const auto source = selected.sources[0];
    const auto pixels = selected_cache.textures[0].rgba;
    icons.items[0].layers.first = 1;
    EXPECT_FALSE(nw::toolset::build_item_icon_images(icons, selected_cache, selected, error));
    EXPECT_NE(error.find("index 0"), std::string::npos);
    EXPECT_EQ(selected.sources[0], source);
    EXPECT_EQ(selected_cache.textures[0].rgba, pixels);
    icons.items[0].layers.first = 0;
    icons.layers[0].resource = std::string{"bio\0RGBA", 8};
    EXPECT_FALSE(nw::toolset::build_item_icon_images(icons, selected_cache, selected, error));
    EXPECT_NE(error.find("item 0 layer 0"), std::string::npos);
    EXPECT_EQ(selected.sources[0], source);
    EXPECT_EQ(selected_cache.textures[0].rgba, pixels);

    icons.layers.clear();
    icons.items[0].layers = {0, 0};
    nw::toolset::ItemIconTextureCache empty_cache;
    nw::toolset::ItemIconBatch empty;
    ASSERT_TRUE(nw::toolset::build_item_icon_images(icons, empty_cache, empty, error)) << error;
    ASSERT_EQ(empty.sources.size(), 1u);
    EXPECT_TRUE(empty.sources[0].empty());
    EXPECT_FALSE(empty.protocol_valid);
}

TEST(ClientSmallsCreatureInventory, SelectedPageAssemblyPreservesNativeLayoutAndUsesServerDisplayValues)
{
    using namespace nw;
    using namespace nw::server;
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* creature = nwk::objects().load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = nwk::objects().load<Item>("x2_it_mbelt001");
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(use_repository_icon_fixture(item->handle()));
    ASSERT_TRUE(creature->inventory().add_item(item));
    InventoryViewSnapshot local;
    ItemIconTextureCache local_cache, remote_cache;
    build_object_inventory_rows(nwk::runtime(), creature->handle(), local_cache, local);
    ASSERT_EQ(local.status, InventoryViewStatus::ready) << local.diagnostic;
    const WorkspaceInventorySelection selected{creature->handle(), local.inventory.back().page};
    const ObjectHandle area{ObjectID{900000}, ObjectType::area, 1};
    InventoryPageSnapshot pages{{1, 1, 0}, area, {}};
    std::string error;
    ASSERT_TRUE(capture_workspace_inventory_pages(nwk::objects(), 1, {&selected, 1}, pages.pages, error)) << error;
    std::vector<ObjectHandle> items;
    for (auto equipped : pages.pages[0].equipment) {
        if (equipped != ObjectHandle{}) { items.push_back(equipped); }
    }
    for (const auto& cell : pages.pages[0].items) {
        items.push_back(cell.item);
    }
    std::ranges::sort(items, {}, &ObjectHandle::to_ull);
    items.erase(std::unique(items.begin(), items.end()), items.end());
    std::vector<NamedInspection> summaries;
    for (size_t first = 0; first < items.size(); first += object_inspection_batch_limit) {
        const size_t count = std::min(object_inspection_batch_limit, items.size() - first);
        std::vector<NamedInspectionSelection> selections;
        for (size_t i = first; i < first + count; ++i) {
            selections.push_back({items[i], "inventory_item", 2, LanguageID::english});
        }
        std::vector<NamedInspection> batch(count);
        ASSERT_TRUE(nwk::runtime().profile_information(selections, batch, error)) << error;
        summaries.insert(summaries.end(), batch.begin(), batch.end());
    }
    ItemIconViewSnapshot icons{{1, 2, 0}, area, {}};
    const auto* visual = nwk::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    ASSERT_TRUE(capture_workspace_item_icons(nwk::objects(), 1, items,
        visual->body_variant == 1 ? 1 : 0, icons.icons, error))
        << error;
    std::ranges::reverse(summaries); // Full handles join independent response order.
    InventoryViewSnapshot remote;
    const auto objects = nwk::objects().object_count();
    ASSERT_TRUE(build_selected_inventory_rows(pages, summaries, icons, remote_cache, {&remote, 1}, error)) << error;
    EXPECT_EQ(nwk::objects().object_count(), objects);
    EXPECT_EQ(remote.object, local.object);
    EXPECT_EQ(remote.row_count, local.row_count);
    EXPECT_EQ(remote.column_count, local.column_count);
    for (const auto& row : remote.inventory) {
        const auto& original = local.inventory[row.source_index];
        EXPECT_EQ(row.item, original.item);
        EXPECT_EQ(row.page, original.page);
        EXPECT_EQ(row.width, original.width);
        EXPECT_EQ(row.row, original.row);
        EXPECT_EQ(remote.text_view(row.name), local.text_view(original.name));
        EXPECT_EQ(remote.text_view(row.resref), local.text_view(original.resref));
        EXPECT_EQ(remote.text_view(row.icon_source), local.text_view(original.icon_source));
        EXPECT_EQ(row.stack_size, original.stack_size);
    }
    for (size_t slot = 0; slot < remote.equipment.size(); ++slot) {
        EXPECT_EQ(remote.equipment[slot].item, local.equipment[slot].item);
        if (remote.equipment[slot].assigned()) {
            const auto summary = std::ranges::find(summaries, remote.equipment[slot].item,
                [](const auto& value) { return value.selection.object; });
            ASSERT_NE(summary, summaries.end());
            EXPECT_EQ(remote.text_view(remote.equipment[slot].name), summary->rows[0].value);
        }
        EXPECT_EQ(remote.text_view(remote.equipment[slot].icon_source), local.text_view(local.equipment[slot].icon_source));
    }
    const auto retained = remote.text;
    const auto textures = remote_cache.textures.size();
    summaries[0].rows[2].value = "-1";
    EXPECT_FALSE(build_selected_inventory_rows(pages, summaries, icons, remote_cache, {&remote, 1}, error));
    EXPECT_EQ(remote.text, retained);
    EXPECT_EQ(remote_cache.textures.size(), textures);
}

TEST(ClientSmallsCreatureInventory, SelectedPageAssemblyPreservesSparseIndicesAndRejectsCrossScope)
{
    using namespace nw;
    using namespace nw::server;
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    const ObjectHandle owner{ObjectID{900001}, ObjectType::item, 2};
    const ObjectHandle item{ObjectID{900002}, ObjectType::item, 3};
    const ObjectHandle area{ObjectID{900003}, ObjectType::area, 4};
    InventoryPageSnapshot pages{{7, 1, 8}, area, {}};
    WorkspaceInventoryPage page;
    page.world = 7;
    page.selection = {owner, 3};
    page.page_count = 5;
    page.row_count = page.column_count = 10;
    page.items = {{item, 97, 4, 2, 1, 1, true}};
    pages.pages.push_back(page);
    ItemIconViewSnapshot icons{{7, 2, 8}, area, {7, 0, {{item, {0, 1}}}, {{"biorgba", "", {}, 0, 0}}}};
    std::vector<NamedInspection> summaries{{{item, "alternate_profile_view", 2},
        {{"Pack", "any label", "Visible name"}, {"Pack", "another", "asset"}, {"Pack", "third", "42"}}}};
    ItemIconTextureCache cache;
    InventoryViewSnapshot output;
    std::string error;
    ASSERT_TRUE(build_selected_inventory_rows(pages, summaries, icons, cache, {&output, 1}, error)) << error;
    EXPECT_EQ(output.inventory[0].source_index, 97u);
    EXPECT_EQ(output.inventory[0].page, 3u);
    EXPECT_EQ(output.inventory[0].stack_size, 42);
    EXPECT_TRUE(output.inventory[0].infinite);
    EXPECT_EQ(output.text_view(output.inventory[0].name), "Visible name");
    const auto text = output.text;
    ++icons.context.sequence;
    EXPECT_FALSE(build_selected_inventory_rows(pages, summaries, icons, cache, {&output, 1}, error));
    EXPECT_EQ(output.text, text);
    --icons.context.sequence;
    ++summaries[0].selection.object.version;
    EXPECT_FALSE(build_selected_inventory_rows(pages, summaries, icons, cache, {&output, 1}, error));
    EXPECT_EQ(output.text, text);
    --summaries[0].selection.object.version;
    summaries[0].rows[0].group.clear();
    EXPECT_FALSE(build_selected_inventory_rows(pages, summaries, icons, cache, {&output, 1}, error));
    EXPECT_NE(error.find("Empty inspection group"), std::string::npos);
    summaries[0].rows[0].group = "Pack";
    EXPECT_FALSE(build_selected_inventory_rows(pages, {}, icons, cache, {&output, 1}, error));
    EXPECT_EQ(output.text, text);
    ++icons.icons.items[0].item.version;
    EXPECT_FALSE(build_selected_inventory_rows(pages, summaries, icons, cache, {&output, 1}, error));
    --icons.icons.items[0].item.version;
    page.items.clear();
    page.selection.page = 4;
    pages.pages.push_back(page);
    std::array<InventoryViewSnapshot, 2> batch;
    ASSERT_TRUE(build_selected_inventory_rows(pages, summaries, icons, cache, batch, error)) << error;
    EXPECT_EQ(batch[0].inventory[0].source_index, 97u);
    EXPECT_TRUE(batch[1].inventory.empty());
    pages.pages = {page};
    ASSERT_TRUE(build_selected_inventory_rows(pages, {}, {}, cache, {&output, 1}, error)) << error;
    EXPECT_TRUE(output.inventory.empty());
    EXPECT_EQ(output.status, InventoryViewStatus::ready);
}

TEST(ClientSmallsCreatureInventory, InvalidResolvedIconBatchPreservesCompletedImages)
{
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    nw::toolset::ItemIconTextureCache cache;
    nw::toolset::ItemIconBatch output;
    const std::array<uint8_t, 1> counts{1};
    const std::array layers{nw::ObjectItemIconLayer{.resource = nw::Resref{"bioRGBA"}}};
    std::string error;
    ASSERT_TRUE(nw::toolset::build_item_icon_images(counts, layers, cache, output, error)) << error;
    ASSERT_EQ(output.sources.size(), 1);
    ASSERT_EQ(cache.textures.size(), 1);
    const auto source = output.sources[0];
    const auto pixels = cache.textures[0].rgba;

    const std::array<uint8_t, 1> too_many{7};
    EXPECT_FALSE(nw::toolset::build_item_icon_images(too_many, layers, cache, output, error));
    EXPECT_NE(error.find("icon 0"), std::string::npos);
    EXPECT_NE(error.find("7 layers"), std::string::npos);
    const std::array invalid_flags{nw::ObjectItemIconLayer{.resource = nw::Resref{"bioRGBA"}, .flags = 128}};
    EXPECT_FALSE(nw::toolset::build_item_icon_images(counts, invalid_flags, cache, output, error));
    EXPECT_NE(error.find("icon 0 layer 0"), std::string::npos);
    const std::array empty_resource{nw::ObjectItemIconLayer{}};
    EXPECT_FALSE(nw::toolset::build_item_icon_images(counts, empty_resource, cache, output, error));
    EXPECT_EQ(output.sources[0], source);
    ASSERT_EQ(cache.textures.size(), 1);
    EXPECT_EQ(cache.textures[0].rgba, pixels);

    const std::array<uint8_t, 2> mixed{1, 1};
    const std::array mixed_layers{nw::ObjectItemIconLayer{.resource = nw::Resref{"not_an_icon"}}, layers[0]};
    ASSERT_TRUE(nw::toolset::build_item_icon_images(mixed, mixed_layers, cache, output, error)) << error;
    ASSERT_EQ(output.sources.size(), 2);
    EXPECT_TRUE(output.sources[0].empty());
    EXPECT_EQ(output.sources[1], source);
    EXPECT_EQ(output.missing_count, 1);
    EXPECT_TRUE(output.protocol_valid); // Missing local image is a row failure, not malformed structure.
}

TEST(ClientSmallsCreatureInventory, NonBinaryCreatureBodyVariantUsesDefaultItemIcons)
{
    auto* module = nwk::load_module("test_data/user/modules/transforms.mod");
    ASSERT_NE(module, nullptr);
    auto* area = module->get_area(0);
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->creatures.size(), 1u);
    auto* creature = area->creatures.front();
    const auto* visual = nwk::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    ASSERT_EQ(visual->body_variant, 2);
    size_t equipped = 0;
    for (const auto& slot : creature->equipment.equips) {
        if (auto* item = nw::equip_item_ptr(slot)) {
            ASSERT_TRUE(use_repository_icon_fixture(item->handle()));
            ++equipped;
        }
    }
    ASSERT_EQ(equipped, 3u);
    nw::toolset::CreatureInventoryViewSnapshot snapshot;
    nw::toolset::ItemIconTextureCache icon_cache;
    nw::toolset::build_creature_inventory_rows(nwk::runtime(), creature->handle(), icon_cache, snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::CreatureInventoryViewStatus::ready) << snapshot.diagnostic;
    EXPECT_TRUE(snapshot.inventory.empty());
    for (const auto& row : snapshot.equipment) {
        if (row.assigned()) { EXPECT_FALSE(snapshot.text_view(row.icon_source).empty()); }
    }
}

TEST(ClientSmallsCreatureInventory, RejectsFootprintsOutsideTheFixedPageGrid)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(creature->inventory().add_item(item));

    const auto* layout = nwk::objects().components().find_item_layout(item->handle());
    ASSERT_NE(layout, nullptr);
    const int32_t original_width = layout->inventory_width;
    const int32_t original_height = layout->inventory_height;
    ASSERT_TRUE(nwk::objects().components().set_item_layout(item->handle(), 11, 1));

    nw::toolset::CreatureInventoryViewSnapshot snapshot;
    nw::toolset::ItemIconTextureCache icon_cache;
    nw::toolset::build_creature_inventory_rows(
        nwk::runtime(), creature->handle(), icon_cache, snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::CreatureInventoryViewStatus::invalid_data);
    EXPECT_FALSE(snapshot.diagnostic.empty());

    EXPECT_TRUE(nwk::objects().components().set_item_layout(
        item->handle(), original_width, original_height));
}

TEST(ClientSmallsCreatureInventory, RejectsInvalidActiveObject)
{
    nw::toolset::CreatureInventoryViewSnapshot snapshot;
    nw::toolset::ItemIconTextureCache icon_cache;
    nw::toolset::build_creature_inventory_rows(
        nwk::runtime(), nw::ObjectHandle{}, icon_cache, snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::CreatureInventoryViewStatus::invalid_object);
    EXPECT_FALSE(snapshot.diagnostic.empty());
}

TEST(ClientSmallsCreatureInventory, BuildsOnePageItemInventoryWithSharedRows)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* owner = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    auto* item = nwk::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(use_repository_icon_fixture(item->handle()));
    ASSERT_TRUE(owner->inventory().add_item(item));

    nw::toolset::ItemInventoryViewSnapshot snapshot;
    nw::toolset::ItemIconTextureCache icon_cache;
    nw::toolset::build_item_inventory_rows(
        nwk::runtime(), owner->handle(), icon_cache, snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::InventoryViewStatus::ready)
        << snapshot.diagnostic;
    EXPECT_EQ(snapshot.object, owner->handle());
    EXPECT_EQ(snapshot.page_count, 1);
    EXPECT_EQ(snapshot.row_count, 6);
    EXPECT_EQ(snapshot.column_count, 10);
    EXPECT_EQ(snapshot.inventory.size(), 1);
    EXPECT_TRUE(std::none_of(snapshot.equipment.begin(), snapshot.equipment.end(),
        [](const auto& row) { return row.assigned(); }));
    EXPECT_EQ(snapshot.inventory.front().item, item->handle());
    EXPECT_FALSE(snapshot.text_view(snapshot.inventory.front().icon_source).empty());
}

TEST(ClientSmallsCreatureInventory, BuildsPlaceableInventoryWithoutOwnerVisualState)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* owner = nwk::objects().make<nw::Placeable>();
    auto* item = nwk::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_EQ(nwk::objects().components().find_visual(owner->handle()), nullptr);
    ASSERT_TRUE(use_repository_icon_fixture(item->handle()));
    ASSERT_TRUE(owner->inventory().add_item(item));

    nw::toolset::InventoryViewSnapshot snapshot;
    nw::toolset::ItemIconTextureCache icon_cache;
    nw::toolset::build_object_inventory_rows(
        nwk::runtime(), owner->handle(), icon_cache, snapshot);

    ASSERT_EQ(snapshot.status, nw::toolset::InventoryViewStatus::ready)
        << snapshot.diagnostic;
    ASSERT_EQ(snapshot.inventory.size(), 1u);
    EXPECT_EQ(snapshot.inventory.front().item, item->handle());
    EXPECT_FALSE(snapshot.text_view(snapshot.inventory.front().icon_source).empty());
}
