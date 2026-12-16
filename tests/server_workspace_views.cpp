#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectDisplay.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/catalog_views.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/server/workspace_compression.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <gtest/gtest.h>
#include <nowide/cstdlib.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace {
using namespace nw;
using namespace nw::server;
namespace fs = std::filesystem;

class WorkspaceViews : public ::testing::Test {
protected:
    std::vector<ObjectHandle> owned;
    Tileset tileset;
    std::string error;
    static constexpr uint64_t world = 81;

    void release()
    {
        for (const auto handle : owned) {
            const auto* object = kernel::objects().get_object_base(handle);
            if (object && object->handle() == handle) { kernel::objects().destroy(handle); }
        }
        owned.clear();
    }
    void TearDown() override { release(); }
    Area* area()
    {
        auto* root = kernel::objects().make<Area>();
        owned.push_back(root->handle());
        tileset.tiles.resize(1);
        root->tileset = &tileset;
        root->tileset_resref = Resref{"test_tileset"};
        root->width = root->height = 1;
        root->flags = AreaFlags::none;
        root->tiles.resize(1);
        return root;
    }
    template <typename T>
    T* add(Area* root, Vector<T*>& members, const char* file = nullptr)
    {
        auto& objects = kernel::objects();
        T* result = file ? objects.load_file<T>(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development" / file) : objects.make<T>();
        if (!result) { throw std::runtime_error("Unable to prepare test object"); }
        members.push_back(result);
        objects.components().get_or_create_spatial(result->handle())->area = root->handle().id;
        return result;
    }
    Area* all_categories()
    {
        auto* root = area();
        add(root, root->creatures, "nw_chicken.utc");
        add(root, root->doors, "door_ttr_002.utd");
        auto* encounter = add(root, root->encounters);
        add(root, root->items, "cloth028.uti");
        add(root, root->placeables, "arrowcorpse001.utp");
        add(root, root->sounds, "blue_bell.uts");
        add(root, root->stores);
        auto* trigger = add(root, root->triggers);
        add(root, root->waypoints, "wp_behexit001.utw");
        auto& components = kernel::objects().components();
        const std::array points{glm::vec3{1, 2, 3}, glm::vec3{4, 5, 6}};
        EXPECT_TRUE(components.set_geometry(trigger->handle(), points));
        EXPECT_TRUE(components.set_geometry(encounter->handle(), points));
        const std::array spawns{ObjectSpawnPoint{{7, 8, 9}, 0.5f}};
        EXPECT_TRUE(components.set_spawn_points(encounter->handle(), spawns));
        EXPECT_TRUE(components.set_highlight_height(encounter->handle(), 2.0f));
        return root;
    }
    bool capture(Area* root, std::vector<WorkspaceAreaView>& output)
    {
        const std::array input{WorkspaceAreaSource{root->handle(), 7, 3}};
        return capture_workspace_areas(kernel::objects(), world, input, output, error);
    }
};

TEST_F(WorkspaceViews, CapturesAllPlacedCategoriesWithoutAllocatingNativeObjects)
{
    auto* root = all_categories();
    const auto count = kernel::objects().object_count();
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(root, output)) << error;
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_EQ(output.size(), 1u);
    const auto& view = output[0].view;
    EXPECT_EQ(output[0].world, world);
    EXPECT_EQ(output[0].document, 7u);
    EXPECT_EQ(output[0].revision, 3u);
    EXPECT_EQ(view.tiles.size(), 1u);
    ASSERT_EQ(view.objects.size(), 9u);
    const std::array types{ObjectType::creature, ObjectType::door, ObjectType::encounter, ObjectType::item,
        ObjectType::placeable, ObjectType::sound, ObjectType::store, ObjectType::trigger, ObjectType::waypoint};
    for (size_t i = 0; i < types.size(); ++i) {
        EXPECT_EQ(view.objects[i].object.type, types[i]);
        EXPECT_LE(view.objects[i].models.first + view.objects[i].models.count, view.models.size());
    }
    EXPECT_GT(view.objects[0].models.count, 0u);
    EXPECT_EQ(view.toolset.objects[0].points.count, 2u);
    EXPECT_EQ(view.toolset.objects[0].spawns.count, 1u);
    EXPECT_EQ(view.toolset.objects[0].highlight_height, 2.0f);
    EXPECT_EQ(view.toolset.objects[1].sound, 0u);
    EXPECT_EQ(view.toolset.sounds.size(), 1u);
    EXPECT_EQ(view.objects[6].models.count, 0u); // Store marker needs no stock.
    EXPECT_EQ(view.objects[8].models.count, 1u);
    EXPECT_EQ(view.models[view.objects[8].models.first].model, "gi_waypoint02");
    EXPECT_EQ(view.toolset.objects[3].visual_error, "");
    // Preserve the established NWN producer values across the selected-profile
    // boundary, independently of the binary encoder/decoder round trip below.
    const auto pose = kernel::runtime().execute_script("nwn1.item", "get_ground_rotation",
        {smalls::Value::make_object(root->items[0]->handle())});
    ASSERT_TRUE(pose.ok()) << pose.error_message;
    EXPECT_EQ(view.objects[3].ground_rotation, pose.value.data.ival);
    const auto sound = nw::read_sound_display(root->sounds[0]->handle());
    ASSERT_TRUE(sound.has_value());
    EXPECT_EQ(view.toolset.sounds[0].distance_min, sound->distance_min);
    EXPECT_EQ(view.toolset.sounds[0].distance_max, sound->distance_max);
    EXPECT_EQ(view.toolset.sounds[0].elevation, sound->elevation);
    EXPECT_EQ(view.toolset.sounds[0].positional, sound->positional);
    EXPECT_EQ(view.toolset.sounds[0].random_position, sound->random_position);
    EXPECT_LT(output[0].storage_bytes, view_bytes_limit);
    const AreaViewSnapshot snapshot{{world, 1, 3}, view};
    std::string bytes;
    ASSERT_TRUE(encode_area_views(std::span{&snapshot, 1}, std::span{&bytes, 1}, error)) << error;
    const std::string_view input = bytes;
    AreaViewSnapshot decoded;
    ASSERT_TRUE(decode_area_views(std::span{&input, 1}, std::span{&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.view.objects.size(), 9u);
    EXPECT_EQ(decoded.view.toolset.objects.size(), 4u);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(WorkspaceViews, SelectedVisualsMatchAreaRowsWithoutReadingTilesOrUnselectedObjects)
{
    auto* root = all_categories();
    std::vector<WorkspaceAreaView> full;
    ASSERT_TRUE(capture(root, full)) << error;
    const auto& view = full[0].view;
    std::vector<ObjectHandle> handles;
    for (const auto& row : view.objects) {
        handles.push_back(row.object);
    }
    const auto count = kernel::objects().object_count();
    ViewObjectRows selected;
    ASSERT_TRUE(capture_workspace_object_visuals(kernel::objects(), world, handles, true, selected, error)) << error;
    EXPECT_EQ(selected.objects, view.objects);
    EXPECT_EQ(selected.models, view.models);
    EXPECT_EQ(selected.lights, view.lights);
    EXPECT_EQ(selected.toolset, view.toolset);
    // Neither an invalid grid nor an unselected broken visual belongs to this capture.
    root->tiles.clear();
    root->tileset = nullptr;
    kernel::objects().components().find_spatial(root->creatures[0]->handle())->scale.x = -1;
    const std::array subset{root->sounds[0]->handle(), root->items[0]->handle()};
    kernel::objects().components().find_spatial(subset[1])->area = object_invalid;
    ASSERT_TRUE(capture_workspace_object_visuals(kernel::objects(), world, subset, true, selected, error)) << error;
    ASSERT_EQ(selected.objects.size(), 2u);
    EXPECT_EQ(selected.objects[0].object, subset[0]);
    EXPECT_EQ(selected.objects[1].object, subset[1]);
    EXPECT_EQ(selected.objects[1].models.first, 0u);
    ASSERT_EQ(selected.toolset.objects.size(), 1u);
    EXPECT_EQ(selected.toolset.objects[0].object, 0u);
    EXPECT_EQ(selected.toolset.sounds, view.toolset.sounds);
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(capture_workspace_object_visuals(kernel::objects(), world, subset, false, selected, error)) << error;
    EXPECT_TRUE(selected.toolset.objects.empty());
    EXPECT_TRUE(selected.toolset.sounds.empty());
}

TEST_F(WorkspaceViews, SelectedVisualsRejectInvalidBatchesWithoutPublishingPartialRows)
{
    auto* root = all_categories();
    const auto handle = root->items[0]->handle();
    ViewObjectRows selected;
    ASSERT_TRUE(capture_workspace_object_visuals(kernel::objects(), world, {&handle, 1}, true, selected, error)) << error;
    const auto before = selected;
    const std::array duplicate{handle, handle};
    EXPECT_FALSE(capture_workspace_object_visuals(kernel::objects(), world, duplicate, true, selected, error));
    EXPECT_EQ(selected, before);
    const std::array wrong{handle, root->handle()};
    EXPECT_FALSE(capture_workspace_object_visuals(kernel::objects(), world, wrong, true, selected, error));
    EXPECT_EQ(selected, before);
    auto stale = handle;
    ++stale.version;
    const std::array invalid{handle, stale};
    EXPECT_FALSE(capture_workspace_object_visuals(kernel::objects(), world, invalid, true, selected, error));
    EXPECT_EQ(selected, before);
    const std::vector<ObjectHandle> oversized(129, handle);
    EXPECT_FALSE(capture_workspace_object_visuals(kernel::objects(), world, oversized, true, selected, error));
    EXPECT_EQ(selected, before);
    EXPECT_FALSE(capture_workspace_object_visuals(kernel::objects(), 0, {}, true, selected, error));
    EXPECT_EQ(selected, before);
    ASSERT_TRUE(capture_workspace_object_visuals(kernel::objects(), world, {}, true, selected, error)) << error;
    EXPECT_TRUE(selected.objects.empty());
}

TEST_F(WorkspaceViews, DoorAnimationProjectionTracksEditsWithoutReinstantiation)
{
    auto* root = area();
    auto* door = add(root, root->doors, "door_ttr_002.utd");
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.area_door_pose", R"(
        from nwn1.propsets import {DoorState};
        fn set(obj: Door, value: int): bool {
            var fields = get_propset!(DoorState)(obj);
            fields.open_state = value;
            return true;
        }
    )"),
        nullptr);
    const std::array expected{"closed", "opened1", "opened2", "closed"};
    std::vector<WorkspaceAreaView> views;
    const auto count = kernel::objects().object_count();
    for (size_t i = 0; i < expected.size(); ++i) {
        const auto changed = runtime.execute_script("test.area_door_pose", "set",
            {smalls::detail::make_value(&runtime, door->handle()), smalls::Value::make_int(int32_t(i % 3))});
        ASSERT_TRUE(changed.ok()) << changed.error_message;
        ASSERT_TRUE(capture(root, views)) << error;
        ASSERT_EQ(views[0].view.objects.size(), 1u);
        EXPECT_EQ(views[0].view.objects[0].hold_animation, expected[i]);
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
}

TEST_F(WorkspaceViews, CapturesSelectedMaterializedIconsAsOwnedOrderedRows)
{
    auto* first = kernel::objects().make<Item>();
    auto* second = kernel::objects().make<Item>();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    const auto first_handle = first->handle();
    const auto second_handle = second->handle();
    owned.push_back(first_handle);
    owned.push_back(second_handle);
    auto& components = kernel::objects().components();
    ObjectItemIconLayer source{.resource = Resref{"bioRGBA"}, .fallback = Resref{"fallback_icon"}, .part = 3, .flags = ObjectItemIconFlags::allow_default};
    source.plt_colors.data[plt_layer_cloth1] = 17;
    ASSERT_TRUE(components.add_item_icon_layer(first_handle, 0, source));
    const std::array input{first_handle, second_handle};
    WorkspaceItemIcons captured;
    ASSERT_TRUE(capture_workspace_item_icons(kernel::objects(), world, input, 0, captured, error)) << error;
    ASSERT_EQ(captured.items.size(), 2);
    ASSERT_EQ(captured.layers.size(), 1);
    EXPECT_EQ(captured.world, world);
    EXPECT_EQ(captured.items[0].item, first_handle);
    EXPECT_EQ(captured.items[0].layers.first, 0);
    EXPECT_EQ(captured.items[0].layers.count, 1);
    EXPECT_EQ(captured.items[1].item, second_handle);
    EXPECT_EQ(captured.items[1].layers.first, 1);
    EXPECT_EQ(captured.items[1].layers.count, 0);
    EXPECT_EQ(captured.layers[0].resource, "biorgba");
    EXPECT_EQ(captured.layers[0].fallback, "fallback_icon");
    EXPECT_EQ(captured.layers[0].part, 3);
    EXPECT_EQ(captured.layers[0].flags, ObjectItemIconFlags::allow_default);
    EXPECT_EQ(captured.layers[0].plt_colors.data[plt_layer_cloth1], 17);
    const ItemIconViewSnapshot snapshot{{world, 3, 0},
        ObjectHandle{ObjectID{1}, ObjectType::area, 1}, captured};
    std::string encoded;
    ASSERT_TRUE(encode_item_icon_views({&snapshot, 1}, {&encoded, 1}, error)) << error;
    const std::string_view wire = encoded;
    ItemIconViewSnapshot decoded;
    ASSERT_TRUE(decode_item_icon_views({&wire, 1}, {&decoded, 1}, error)) << error;
    ASSERT_EQ(decoded.icons.items.size(), 2u);
    ASSERT_EQ(decoded.icons.layers.size(), 1u);
    EXPECT_EQ(decoded.icons.items[0].item, first_handle);
    EXPECT_EQ(decoded.icons.items[1].layers.count, 0u);
    EXPECT_EQ(decoded.icons.layers[0].resource, captured.layers[0].resource);
    EXPECT_EQ(decoded.icons.layers[0].plt_colors.data[plt_layer_cloth1], 17);
    ASSERT_TRUE(components.clear_item_icons(first_handle));
    release();
    EXPECT_EQ(captured.layers[0].resource, "biorgba");
    EXPECT_EQ(captured.layers[0].fallback, "fallback_icon");
}

TEST_F(WorkspaceViews, RejectsInvalidSelectedIconsBeforeReplacingTheBatch)
{
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    const auto handle = item->handle();
    owned.push_back(handle);
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.add_item_icon_layer(handle, 0, {.resource = Resref{"bioRGBA"}}));
    const std::array input{handle};
    WorkspaceItemIcons captured;
    ASSERT_TRUE(capture_workspace_item_icons(kernel::objects(), world, input, 0, captured, error)) << error;
    const auto previous_resource = captured.layers[0].resource;
    auto stale_handle = handle;
    ++stale_handle.version;
    const std::array stale{stale_handle};
    EXPECT_FALSE(capture_workspace_item_icons(kernel::objects(), world, stale, 0, captured, error));
    EXPECT_NE(error.find("[server/icons] item index=0"), std::string::npos);
    EXPECT_FALSE(capture_workspace_item_icons(kernel::objects(), world, input, 2, captured, error));
    std::array<ObjectHandle, object_list_page_limit + 1> over_limit{};
    over_limit.fill(handle);
    EXPECT_FALSE(capture_workspace_item_icons(kernel::objects(), world, over_limit, 0, captured, error));
    auto* state = components.find_item_icons(handle);
    ASSERT_NE(state, nullptr);
    state->layers[0].flags = 128;
    EXPECT_FALSE(capture_workspace_item_icons(kernel::objects(), world, input, 0, captured, error));
    EXPECT_NE(error.find("[server/icons] item index=0 layer=0"), std::string::npos);
    state->layers[0].flags = 0;
    ASSERT_EQ(captured.items.size(), 1);
    ASSERT_EQ(captured.layers.size(), 1);
    EXPECT_EQ(captured.layers[0].resource, previous_resource);
}

TEST_F(WorkspaceViews, CapturesVisibleCreaturePageAndEquipmentInNativeOrder)
{
    ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = kernel::objects().load<Item>("x2_it_mbelt001");
    auto* second_item = kernel::objects().load<Item>("nw_wswss001");
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_NE(second_item, nullptr);
    owned.push_back(creature->handle());
    owned.push_back(item->handle());
    owned.push_back(second_item->handle());
    ASSERT_TRUE(creature->inventory().add_item(item));
    ASSERT_TRUE(creature->inventory().add_item(second_item));
    const auto& native_inventory = creature->inventory();
    const std::array requests{WorkspaceInventorySelection{creature->handle(), 0},
        WorkspaceInventorySelection{creature->handle(), 1}};
    std::vector<WorkspaceInventoryPage> pages;
    ASSERT_TRUE(capture_workspace_inventory_pages(kernel::objects(), world, requests, pages, error)) << error;
    ASSERT_EQ(pages.size(), 2);
    EXPECT_EQ(pages[0].world, world);
    EXPECT_EQ(pages[0].selection.owner, creature->handle());
    EXPECT_EQ(pages[0].page_count, native_inventory.pages());
    EXPECT_EQ(pages[0].row_count, native_inventory.rows());
    EXPECT_EQ(pages[0].column_count, native_inventory.columns());
    ASSERT_EQ(pages[0].items.size(), 2);
    EXPECT_EQ(pages[0].items[0].item, item->handle());
    EXPECT_EQ(pages[0].items[1].item, second_item->handle());
    for (size_t index = 0; index < pages[0].items.size(); ++index) {
        const auto& entry = native_inventory.items[index];
        const auto slot = native_inventory.xy_to_slot(entry.pos_x, entry.pos_y);
        const auto* layout = kernel::objects().components().find_item_layout(pages[0].items[index].item);
        ASSERT_EQ(slot.page, 0);
        ASSERT_NE(layout, nullptr);
        EXPECT_EQ(pages[0].items[index].source_index, index);
        EXPECT_EQ(pages[0].items[index].row, slot.row);
        EXPECT_EQ(pages[0].items[index].column, slot.col);
        EXPECT_EQ(pages[0].items[index].width, layout->inventory_width);
        EXPECT_EQ(pages[0].items[index].height, layout->inventory_height);
    }
    EXPECT_TRUE(pages[1].items.empty());
    size_t equipped_count = 0;
    for (size_t slot_index = 0; slot_index < pages[0].equipment.size(); ++slot_index) {
        const auto* equipped = equip_item_ptr(creature->equipment.equips[slot_index]);
        EXPECT_EQ(pages[0].equipment[slot_index], equipped ? equipped->handle() : ObjectHandle{});
        EXPECT_EQ(pages[1].equipment[slot_index], pages[0].equipment[slot_index]);
        equipped_count += equipped != nullptr;
    }
    EXPECT_GT(equipped_count, 0);
    const InventoryPageSnapshot snapshot{{world, 3, 0}, area()->handle(), pages};
    std::string bytes;
    ASSERT_TRUE(encode_inventory_views({&snapshot, 1}, {&bytes, 1}, error)) << error;
    const std::string_view wire = bytes;
    InventoryPageSnapshot decoded;
    ASSERT_TRUE(decode_inventory_views({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, snapshot);
}

TEST_F(WorkspaceViews, CapturesItemAndPlaceablePagesWithoutEquipment)
{
    ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* item_owner = kernel::objects().load<Item>("x2_it_mbelt001");
    auto* placeable = kernel::objects().make<Placeable>();
    auto* contained = kernel::objects().load<Item>("nw_wswss001");
    ASSERT_NE(item_owner, nullptr);
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(contained, nullptr);
    owned.push_back(item_owner->handle());
    owned.push_back(placeable->handle());
    owned.push_back(contained->handle());
    placeable->inventory() = Inventory{2, 8, 9, placeable};
    ASSERT_TRUE(item_owner->inventory().add_item(contained));
    const std::array requests{WorkspaceInventorySelection{item_owner->handle(), 0},
        WorkspaceInventorySelection{placeable->handle(), 0}};
    std::vector<WorkspaceInventoryPage> pages;
    ASSERT_TRUE(capture_workspace_inventory_pages(kernel::objects(), world, requests, pages, error)) << error;
    ASSERT_EQ(pages.size(), 2);
    ASSERT_EQ(pages[0].items.size(), 1);
    EXPECT_EQ(pages[0].items[0].item, contained->handle());
    EXPECT_TRUE(pages[1].items.empty());
    EXPECT_EQ(pages[1].page_count, 2);
    EXPECT_EQ(pages[1].row_count, 8);
    EXPECT_EQ(pages[1].column_count, 9);
    for (const auto& page : pages) {
        EXPECT_TRUE(std::ranges::all_of(page.equipment, [](ObjectHandle handle) { return handle == ObjectHandle{}; }));
    }
    const InventoryPageSnapshot snapshot{{world, 4, 0}, area()->handle(), pages};
    std::string bytes;
    ASSERT_TRUE(encode_inventory_views({&snapshot, 1}, {&bytes, 1}, error)) << error;
    const std::string_view wire = bytes;
    InventoryPageSnapshot decoded;
    ASSERT_TRUE(decode_inventory_views({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, snapshot);
}

TEST_F(WorkspaceViews, MissingInventoriesCaptureAbsenceWithoutCreatingNativeState)
{
    auto& objects = kernel::objects();
    auto* prepared = objects.make<Item>();
    ASSERT_NE(prepared, nullptr);
    owned.push_back(prepared->handle());
    prepared->inventory() = Inventory{2, 8, 9, prepared};
    const std::array first{WorkspaceInventorySelection{prepared->handle(), 0}};
    std::vector<WorkspaceInventoryPage> output;
    ASSERT_TRUE(capture_workspace_inventory_pages(objects, world, first, output, error)) << error;
    const auto saved = output;
    const std::array<ObjectBase*, 3> missing{objects.make<Item>(), objects.make<Creature>(), objects.make<Placeable>()};
    for (auto* owner : missing) {
        ASSERT_NE(owner, nullptr);
        owned.push_back(owner->handle());
        ASSERT_EQ(objects.components().find_inventory(*owner), nullptr);
        const std::array requests{first[0], WorkspaceInventorySelection{owner->handle(), 0}};
        ASSERT_TRUE(capture_workspace_inventory_pages(objects, world, requests, output, error)) << error;
        ASSERT_EQ(output.size(), 2u);
        EXPECT_EQ(output[0], saved[0]);
        EXPECT_EQ(output[1].page_count, 0);
        EXPECT_EQ(output[1].row_count, 0);
        EXPECT_EQ(output[1].column_count, 0);
        EXPECT_TRUE(output[1].items.empty());
        EXPECT_EQ(objects.components().find_inventory(*owner), nullptr);
        const auto previous = output;
        auto invalid = requests;
        invalid[1].page = 1;
        EXPECT_FALSE(capture_workspace_inventory_pages(objects, world, invalid, output, error));
        EXPECT_NE(error.find("selection=1 owner=" + std::to_string(owner->handle().to_ull())), std::string::npos);
        EXPECT_NE(error.find("Absent inventory only accepts page zero"), std::string::npos);
        EXPECT_EQ(objects.components().find_inventory(*owner), nullptr);
        EXPECT_EQ(output, previous);
    }
    auto& grid = prepared->inventory();
    grid.owner = missing[0];
    const auto previous = output;
    EXPECT_FALSE(capture_workspace_inventory_pages(objects, world, first, output, error));
    EXPECT_EQ(grid.owner, missing[0]); // Capture does not repair malformed ownership either.
    EXPECT_EQ(output, previous);
    grid.owner = prepared;
}

TEST_F(WorkspaceViews, AbsentCreatureGridStillCapturesEquipmentAndRejectsStaleHandles)
{
    auto& objects = kernel::objects();
    auto* owner = objects.make<Creature>();
    auto* item = objects.make<Item>();
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(item, nullptr);
    owned.push_back(owner->handle());
    owned.push_back(item->handle());
    owner->equipment.equips[0] = item->handle();
    const std::array requests{WorkspaceInventorySelection{owner->handle(), 0}};
    std::vector<WorkspaceInventoryPage> output;
    ASSERT_TRUE(capture_workspace_inventory_pages(objects, world, requests, output, error)) << error;
    ASSERT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].page_count, 0);
    EXPECT_EQ(output[0].equipment[0], item->handle());
    EXPECT_EQ(objects.components().find_inventory(*owner), nullptr);
    const auto previous = output;
    auto stale = item->handle();
    ++stale.version;
    owner->equipment.equips[0] = stale;
    EXPECT_FALSE(capture_workspace_inventory_pages(objects, world, requests, output, error));
    EXPECT_NE(error.find("equipment slot=0"), std::string::npos);
    EXPECT_EQ(output, previous);
    EXPECT_EQ(objects.components().find_inventory(*owner), nullptr);
    owner->equipment.equips[0] = item->handle();
}

TEST_F(WorkspaceViews, RejectsStaleAndMalformedInventorySourcesAtomically)
{
    ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* owner = kernel::objects().load<Item>("x2_it_mbelt001");
    auto* contained = kernel::objects().load<Item>("nw_wswss001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(contained, nullptr);
    owned.push_back(owner->handle());
    owned.push_back(contained->handle());
    ASSERT_TRUE(owner->inventory().add_item(contained));
    const std::array input{WorkspaceInventorySelection{owner->handle(), 0}};
    std::vector<WorkspaceInventoryPage> pages;
    ASSERT_TRUE(capture_workspace_inventory_pages(kernel::objects(), world, input, pages, error)) << error;
    ASSERT_EQ(pages.size(), 1);
    ASSERT_EQ(pages[0].items.size(), 1);
    const auto saved_item = pages[0].items[0].item;
    auto stale = owner->handle();
    ++stale.version;
    const std::array stale_input{WorkspaceInventorySelection{stale, 0}};
    EXPECT_FALSE(capture_workspace_inventory_pages(kernel::objects(), world, stale_input, pages, error));
    EXPECT_NE(error.find("selection=0"), std::string::npos);
    const std::array wrong_page{WorkspaceInventorySelection{owner->handle(), 99}};
    EXPECT_FALSE(capture_workspace_inventory_pages(kernel::objects(), world, wrong_page, pages, error));
    const std::array mixed_batch{WorkspaceInventorySelection{owner->handle(), 0},
        WorkspaceInventorySelection{owner->handle(), 99}};
    EXPECT_FALSE(capture_workspace_inventory_pages(kernel::objects(), world, mixed_batch, pages, error));
    auto* layout = kernel::objects().components().find_item_layout(contained->handle());
    ASSERT_NE(layout, nullptr);
    const auto old_width = layout->inventory_width;
    layout->inventory_width = owner->inventory().columns() + 1;
    EXPECT_FALSE(capture_workspace_inventory_pages(kernel::objects(), world, input, pages, error));
    EXPECT_NE(error.find("source=0"), std::string::npos);
    layout->inventory_width = old_width;
    auto& entry = owner->inventory().items[0];
    entry.item = Resref{"uninstantiated"};
    EXPECT_FALSE(capture_workspace_inventory_pages(kernel::objects(), world, input, pages, error));
    entry.item = contained->handle();
    entry.pos_y = UINT16_MAX;
    EXPECT_FALSE(capture_workspace_inventory_pages(kernel::objects(), world, input, pages, error));
    ASSERT_EQ(pages.size(), 1);
    ASSERT_EQ(pages[0].items.size(), 1);
    EXPECT_EQ(pages[0].items[0].item, saved_item);
}

TEST_F(WorkspaceViews, BaseDisplaySkipsUnrequestedToolsetGeometryAndSoundState)
{
    auto* root = area();
    auto* trigger = add(root, root->triggers);
    auto* shape = kernel::objects().components().get_or_create_geometry(trigger->handle());
    shape->points.assign(view_points_limit + 1, glm::vec3{});
    add(root, root->sounds); // No sound propset prepared.
    add(root, root->waypoints, "wp_behexit001.utw");
    const WorkspaceAreaSource source{root->handle(), 7, 3, false};
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture_workspace_areas(kernel::objects(), world, std::span{&source, 1}, output, error)) << error;
    EXPECT_EQ(output[0].view.objects.size(), 3u);
    EXPECT_TRUE(output[0].view.toolset.objects.empty());
    EXPECT_TRUE(output[0].view.toolset.points.empty());
    EXPECT_TRUE(output[0].view.toolset.sounds.empty());
    EXPECT_EQ(output[0].view.models.size(), 1u); // Shared waypoint model remains.
    EXPECT_FALSE(capture(root, output));         // Explicit overlay request still validates it.
    EXPECT_TRUE(output[0].view.toolset.objects.empty());
}

TEST_F(WorkspaceViews, StoreStockIsNeverTraversedOrMaterialized)
{
    auto* root = area();
    auto* store = add(root, root->stores);
    std::vector<WorkspaceAreaView> before, after;
    ASSERT_TRUE(capture(root, before)) << error;
    // Deliberately unresolved stock would be rejected by the full native graph
    // collector. It is outside the input contract for display capture.
    store->inventory().miscellaneous.items.push_back({false, 0, 0, Resref{"unresolved_stock"}});
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(capture(root, after)) << error;
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(before[0].storage_bytes, after[0].storage_bytes);
    ASSERT_EQ(after[0].view.objects.size(), 1u);
    EXPECT_EQ(before[0].view.objects[0].object, after[0].view.objects[0].object);
    EXPECT_EQ(before[0].view.objects[0].position, after[0].view.objects[0].position);
    EXPECT_TRUE(after[0].view.models.empty());
}

TEST_F(WorkspaceViews, ModelRowsOwnStringsAndPreserveVisualFields)
{
    auto* root = area();
    auto* placeable = add(root, root->placeables);
    auto* visual = kernel::objects().components().get_or_create_visual(placeable->handle());
    visual->hold_animation = Resref{"owned_animation"};
    visual->appearance = 9;
    visual->body_variant = 2;
    visual->base_plt_color_mask = 3;
    visual->base_plt_colors.data[0] = 7;
    ObjectVisualModel model;
    model.model = Resref{"owned_model"};
    model.plt_texture = Resref{"owned_palette"};
    model.attach_to = Resref{"owned_socket"};
    model.attach_from = Resref{"owned_source"};
    model.flags = ObjectVisualModelFlags::hidden_in_game;
    model.plt_color_mask = 1;
    model.plt_colors.data[0] = 15;
    visual->models.push_back(model);
    visual->lights.push_back({{1, 2, 3}, 4});
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(root, output)) << error;
    release();
    kernel::services().shutdown(); // Interned resource names no longer exist.
    ASSERT_EQ(output[0].view.models.size(), 1u);
    EXPECT_EQ(output[0].view.models[0].model, "owned_model");
    EXPECT_EQ(output[0].view.models[0].plt_texture, "owned_palette");
    EXPECT_EQ(output[0].view.models[0].attach_to, "owned_socket");
    EXPECT_EQ(output[0].view.models[0].attach_from, "owned_source");
    EXPECT_EQ(output[0].view.models[0].flags, model.flags);
    EXPECT_EQ(output[0].view.models[0].plt_colors.data[0], 15);
    EXPECT_EQ(output[0].view.objects[0].hold_animation, "owned_animation");
    EXPECT_EQ(output[0].view.objects[0].base_plt_colors.data[0], 7);
    EXPECT_EQ(output[0].view.objects[0].appearance, 9);
    EXPECT_EQ(output[0].view.objects[0].body_variant, 2);
    EXPECT_EQ(output[0].view.lights[0].light_color, 4);
}

TEST_F(WorkspaceViews, InvalidBatchMetadataAndLaterAreaPreserveOldPublication)
{
    auto* first = area();
    auto* second = area();
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(first, output)) << error;
    const std::array valid{WorkspaceAreaSource{first->handle(), 7, 3}, WorkspaceAreaSource{second->handle(), 8, 5}};
    for (int variation = 0; variation < 8; ++variation) {
        auto input = valid;
        auto incarnation = world;
        if (variation == 0) { incarnation = 0; }
        if (variation == 1) { input[1].document = 0; }
        if (variation == 2) { input[1].revision = 0; }
        if (variation == 3) { input[1].revision = UINT64_MAX; }
        if (variation == 4) { input[1].document = 7; }
        if (variation == 5) { input[1].area = first->handle(); }
        if (variation == 6) { ++input[1].area.version; }
        if (variation == 7) { second->tiles[0].orientation = 4; }
        EXPECT_FALSE(capture_workspace_areas(kernel::objects(), incarnation, input, output, error)) << variation;
        ASSERT_EQ(output.size(), 1u);
        EXPECT_EQ(output[0].view.area, first->handle());
        EXPECT_FALSE(error.empty());
    }
    second->tiles[0].orientation = 0;
    ASSERT_TRUE(capture_workspace_areas(kernel::objects(), world, valid, output, error)) << error;
    EXPECT_EQ(output.size(), 2u);
    EXPECT_EQ(output[1].revision, 5u);
    std::vector<WorkspaceAreaSource> excessive(view_batch_limit + 1, valid[0]);
    EXPECT_FALSE(capture_workspace_areas(kernel::objects(), world, excessive, output, error));
    EXPECT_EQ(output.size(), 2u);
    ASSERT_TRUE(capture_workspace_areas(kernel::objects(), world, {}, output, error));
    EXPECT_TRUE(output.empty());
}

TEST_F(WorkspaceViews, RejectsMalformedAreaAndObjectRows)
{
    for (int variation = 0; variation < 19; ++variation) {
        auto* root = area();
        auto* object = add(root, root->placeables);
        auto& components = kernel::objects().components();
        auto* visual = components.get_or_create_visual(object->handle());
        visual->models.push_back(ObjectVisualModel{.model = Resref{"fixture"}});
        std::vector<WorkspaceAreaView> output;
        ASSERT_TRUE(capture(root, output)) << error;
        if (variation == 0) { root->width = 0; }
        if (variation == 1) { root->height = INT16_MAX + 1; }
        if (variation == 2) { root->tiles.clear(); }
        if (variation == 3) { root->tiles[0].id = -2; }
        if (variation == 4) { root->tiles[0].id = 1; }
        if (variation == 5) { root->tileset = nullptr; }
        if (variation == 6) { root->weather.fog_clip_distance = NAN; }
        if (variation == 7) { root->flags = static_cast<AreaFlags>(8); }
        if (variation == 8) { components.find_spatial(object->handle())->area = object_invalid; }
        if (variation == 9) { components.find_spatial(object->handle())->position.x = NAN; }
        if (variation == 10) { components.find_spatial(object->handle())->scale.y = 0; }
        if (variation == 11) { visual->models[0].flags = UINT32_MAX; }
        if (variation == 12) { visual->base_plt_color_mask = UINT32_MAX; }
        if (variation == 13) { components.remove_visual(object->handle()); }
        if (variation == 14) { root->placeables.push_back(object); }
        if (variation == 15) { root->placeables.push_back(nullptr); }
        if (variation == 16) { visual->lights.push_back({{NAN, 0, 0}, 1}); }
        if (variation == 17) { root->tiles[0].liquid = 8u; }
        if (variation == 18) { root->tiles[0] = {.id = kAreaTileVoidId, .liquid = pack_liquid(LiquidStyle::lava)}; }
        EXPECT_FALSE(capture(root, output)) << variation;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output[0].view.tiles[0].liquid, 0u);
        EXPECT_EQ(output[0].view.objects.size(), 1u);
        root->placeables.resize(1); // Restore unique ownership before destruction.
        release();
    }
}

TEST_F(WorkspaceViews, GeometryAndRowAndByteLimitsRejectAtomically)
{
    auto* root = area();
    auto* trigger = add(root, root->triggers);
    auto* shape = kernel::objects().components().get_or_create_geometry(trigger->handle());
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(root, output)) << error;
    shape->points.push_back({NAN, 0, 0});
    EXPECT_FALSE(capture(root, output));
    shape->points.assign(view_points_limit + 1, glm::vec3{});
    EXPECT_FALSE(capture(root, output));
    shape->points.clear();
    shape->spawn_points.push_back({{0, 0, 0}, INFINITY});
    EXPECT_FALSE(capture(root, output));
    shape->spawn_points.clear();
    auto* placeable = add(root, root->placeables);
    auto* visual = kernel::objects().components().get_or_create_visual(placeable->handle());
    visual->models.resize(view_models_limit + 1);
    EXPECT_FALSE(capture(root, output));
    const std::string large(Resref::maximum_size, 'a');
    visual->models.assign(4096, ObjectVisualModel{.model = Resref{large}});
    EXPECT_FALSE(capture(root, output));
    EXPECT_TRUE(error.starts_with("Workspace view storage budget exceeded\n")) << error;
    EXPECT_NE(error.find("[server/views] storage used="), error.npos);
    EXPECT_NE(error.find("limit=" + std::to_string(view_bytes_limit)), error.npos);
    ASSERT_EQ(output[0].view.objects.size(), 1u);
    EXPECT_TRUE(output[0].view.models.empty());
}

TEST_F(WorkspaceViews, WaypointFailureKeepsExplicitMarkerFallbackAndBatchChecksHandles)
{
    auto* root = area();
    auto* waypoint = add(root, root->waypoints);
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(root, output)) << error;
    ASSERT_EQ(output[0].view.objects.size(), 1u);
    EXPECT_TRUE(output[0].view.models.empty());
    EXPECT_FALSE(output[0].view.toolset.objects[0].visual_error.empty());
    auto stale = waypoint->handle();
    ++stale.version;
    auto forged = waypoint->handle();
    forged.type = ObjectType::store;
    const std::array handles{stale, forged};
    std::array<nw::ObjectMarkerDisplay, 2> states;
    EXPECT_FALSE(nw::read_marker_displays(handles, states));
    EXPECT_FALSE(states[0].valid());
    EXPECT_FALSE(states[1].valid());
    states[0].error = "retained";
    EXPECT_FALSE(nw::read_marker_displays(handles, std::span{states}.first(1)));
    EXPECT_EQ(states[0].error, "retained");
}

TEST_F(WorkspaceViews, AreaStorageIncludesOwnedWeatherKeys)
{
    auto* root = area();
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(root, output)) << error;
    ASSERT_EQ(output.size(), 1u);
    const auto empty_bytes = output[0].storage_bytes;

    root->weather_track.resize(max_weather_keys);
    root->weather_track.back().state.snow = 0.75f;
    ASSERT_TRUE(capture(root, output)) << error;
    const auto& track = output[0].view.weather_track;
    ASSERT_EQ(track, root->weather_track);
    EXPECT_EQ(output[0].storage_bytes, empty_bytes + track.capacity() * sizeof(WeatherKey));

    root->weather_track.emplace_back();
    EXPECT_FALSE(capture(root, output));
    ASSERT_EQ(output[0].view.weather_track.size(), max_weather_keys);
    EXPECT_FLOAT_EQ(output[0].view.weather_track.back().state.snow, 0.75f);
}

TEST_F(WorkspaceViews, StorageBudgetAppliesAcrossTheWholeAreaBatch)
{
    auto* first = area();
    auto* second = area();
    const ObjectVisualModel model{.model = Resref{std::string(2048, 'a')}};
    for (auto* root : {first, second}) {
        auto* object = add(root, root->placeables);
        kernel::objects().components().get_or_create_visual(object->handle())->models.assign(4096, model);
    }
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(first, output)) << error;
    ASSERT_GT(output[0].storage_bytes, view_bytes_limit / 2);
    ASSERT_LT(output[0].storage_bytes, view_bytes_limit);
    const std::array request{WorkspaceAreaSource{first->handle(), 7, 3}, WorkspaceAreaSource{second->handle(), 8, 4}};
    EXPECT_FALSE(capture_workspace_areas(kernel::objects(), world, request, output, error));
    EXPECT_TRUE(error.starts_with("Workspace view storage budget exceeded\n")) << error;
    EXPECT_NE(error.find("[server/views] storage used="), error.npos);
    EXPECT_NE(error.find("limit=" + std::to_string(view_bytes_limit)), error.npos);
    ASSERT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].view.area, first->handle());
    EXPECT_EQ(output[0].view.models.size(), 4096u);
}

TEST_F(WorkspaceViews, FullUnsignedHostIncarnationsCaptureAreas)
{
    auto* root = area();
    const std::array input{WorkspaceAreaSource{root->handle(), 7, 3}};
    std::vector<WorkspaceAreaView> areas;
    ASSERT_TRUE(capture_workspace_areas(kernel::objects(), UINT64_MAX, input, areas, error)) << error;
    EXPECT_EQ(areas[0].world, UINT64_MAX);
}

TEST_F(WorkspaceViews, OptionalRealCafCorpusCapturesDisplayWithoutStock)
{
    const auto* corpus = nowide::getenv("ROLLNW_WORKSPACE_CORPUS");
    if (!corpus || !*corpus) { GTEST_SKIP() << "Set ROLLNW_WORKSPACE_CORPUS for read-only real CAF checks"; }
    const auto install = kernel::config().install_path();
    kernel::services().shutdown();
    const auto* user = nowide::getenv("ROLLNW_WORKSPACE_USER");
    ASSERT_NE(user, nullptr) << "Set ROLLNW_WORKSPACE_USER to the installed HAK/TLK directory";
    kernel::config().set_paths(install, fs::path{user});
    auto options = kernel::module_load_options_for_project(fs::path{corpus});
    options.require_dependencies = true;
    ASSERT_NE(kernel::load_module(fs::path{corpus}, false, options), nullptr);
    for (const auto* name : {"pl_krooks.caf.json", "z_loot_gen.caf.json"}) {
        const auto path = fs::path{corpus} / "shared/areas" / name;
        const auto digest = server::detail::workspace_digest(server::detail::read_workspace_file(path, workspace_document_limit));
        BrowserCatalog catalog;
        catalog.world = world;
        catalog.resources.push_back({1, static_cast<uint32_t>(fs::file_size(path)), ResourceType::caf, name, name, "json", false});
        catalog.sources.push_back({path, fs::last_write_time(path)});
        CatalogViews owner;
        owner.authority.world = world;
        owner.authority.service_generation = kernel::services().generation();
        owner.generation = catalog.generation;
        const auto owned_before = kernel::objects().object_count();
        ObjectHandle loaded;
        const uint32_t id = 1;
        const auto load_start = std::chrono::steady_clock::now();
        ASSERT_TRUE(load_catalog_areas(owner, catalog, std::span{&id, 1}, std::span{&loaded, 1}, error)) << name << ": " << error;
        RecordProperty(std::string{name} + "_catalog_native_load_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - load_start).count()));
        RecordProperty(std::string{name} + "_catalog_native_objects", owner.allocations[0].objects);
        const auto loaded_count = kernel::objects().object_count();
        ObjectHandle shared;
        ASSERT_TRUE(load_catalog_areas(owner, catalog, std::span{&id, 1}, std::span{&shared, 1}, error)) << error;
        EXPECT_EQ(shared, loaded);
        EXPECT_EQ(kernel::objects().object_count(), loaded_count);
        ASSERT_TRUE(release_catalog_views(owner, error)) << error;
        EXPECT_EQ(kernel::objects().object_count(), owned_before);
        auto* root = kernel::objects().make<Area>();
        ASSERT_NE(root, nullptr);
        owned.push_back(root->handle());
        ASSERT_TRUE(deserialize(root, nlohmann::json::parse(server::detail::read_workspace_file(path, workspace_document_limit))));
        ASSERT_TRUE(root->instantiate());
        const auto count = kernel::objects().object_count();
        std::vector<WorkspaceAreaView> output;
        const auto start = std::chrono::steady_clock::now();
        ASSERT_TRUE(capture(root, output)) << name << ": " << error;
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        EXPECT_EQ(kernel::objects().object_count(), count);
        const auto& view = output[0].view;
        EXPECT_EQ(view.tiles.size(), 4u);
        EXPECT_EQ(view.objects.size(), std::string_view{name} == "pl_krooks.caf.json" ? 26u : 9u);
        RecordProperty(std::string{name} + "_placed_objects", static_cast<int>(view.objects.size()));
        RecordProperty(std::string{name} + "_models", static_cast<int>(view.models.size()));
        RecordProperty(std::string{name} + "_owned_capacity_bytes", static_cast<int>(output[0].storage_bytes));
        RecordProperty(std::string{name} + "_capture_ms", std::to_string(elapsed));
        RecordProperty(std::string{name} + "_sha256", digest);
        const std::array snapshot{AreaViewSnapshot{{world, 1, 3}, view}};
        std::array<std::string, 1> encoded;
        std::array<AreaViewSnapshot, 1> decoded;
        ASSERT_TRUE(encode_area_views(snapshot, encoded, error)) << error;
        const std::array<std::string_view, 1> input{encoded[0]};
        ASSERT_TRUE(decode_area_views(input, decoded, error)) << error;
        EXPECT_EQ(decoded[0].view.objects.size(), view.objects.size());
        EXPECT_EQ(decoded[0].view.models.size(), view.models.size());
        std::array<std::string, 1> canonical;
        ASSERT_TRUE(encode_area_views(decoded, canonical, error)) << error;
        EXPECT_EQ(canonical, encoded);
        constexpr int repetitions = 100;
        auto begin = std::chrono::steady_clock::now();
        for (int i = 0; i < repetitions; ++i) {
            ASSERT_TRUE(encode_area_views(snapshot, encoded, error)) << error;
        }
        RecordProperty(std::string{name} + "_view_encode_mean_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() / repetitions));
        // Encoding replaces output storage, so refresh borrowed byte views.
        const std::array<std::string_view, 1> stable{encoded[0]};
        begin = std::chrono::steady_clock::now();
        for (int i = 0; i < repetitions; ++i) {
            ASSERT_TRUE(decode_area_views(stable, decoded, error)) << error;
        }
        RecordProperty(std::string{name} + "_view_decode_mean_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() / repetitions));
        std::vector<std::string_view> parts;
        for (size_t offset = 0; offset < encoded[0].size(); offset += workspace_frame_decoded_limit) {
            parts.push_back(stable[0].substr(offset, workspace_frame_decoded_limit));
        }
        ASSERT_LE(parts.size(), workspace_frame_batch_limit);
        std::vector<std::string> frames(parts.size()), expanded(parts.size());
        std::vector<WorkspaceFrameStatus> statuses(parts.size());
        begin = std::chrono::steady_clock::now();
        for (int i = 0; i < repetitions; ++i) {
            ASSERT_TRUE(encode_workspace_frames(parts, frames, statuses));
        }
        RecordProperty(std::string{name} + "_zstd_encode_mean_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() / repetitions));
        std::vector<std::string_view> compressed;
        size_t compressed_bytes = 0;
        for (const auto& frame : frames) {
            compressed.push_back(frame);
            compressed_bytes += frame.size();
        }
        begin = std::chrono::steady_clock::now();
        for (int i = 0; i < repetitions; ++i) {
            ASSERT_TRUE(decode_workspace_frames(compressed, expanded, statuses));
        }
        RecordProperty(std::string{name} + "_zstd_decode_mean_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() / repetitions));
        std::string reassembled;
        for (const auto& part : expanded) {
            reassembled += part;
        }
        EXPECT_EQ(reassembled, encoded[0]);
        RecordProperty(std::string{name} + "_wire_bytes", static_cast<int>(encoded[0].size()));
        RecordProperty(std::string{name} + "_zstd_bytes", static_cast<int>(compressed_bytes));
        RecordProperty(std::string{name} + "_frames", static_cast<int>(frames.size()));
        EXPECT_EQ(kernel::objects().object_count(), count);
        ViewAuthority authority;
        authority.world = world;
        authority.service_generation = kernel::services().generation();
        authority.sequence = 3;
        const WorkspaceAreaSource registered{root->handle(), 7, 3};
        const auto registration_start = std::chrono::steady_clock::now();
        ASSERT_TRUE(register_view_roots(authority, std::span{&registered, 1}, error)) << error;
        RecordProperty(std::string{name} + "_registration_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - registration_start).count()));
        EXPECT_EQ(authority.roots[0].bindings.objects.size(), view.objects.size() + 1);
        ViewSubscriptions peer;
        peer.grant = {read_area_views | read_toolset_views, {root->handle()}};
        const ViewInterestMessage interest{ViewInterestOp::open, {ViewKind::area, {world, 0, 0}}, 1, root->handle(), true};
        ViewSnapshot admitted;
        ViewInterestMessage accepted;
        const auto admission_start = std::chrono::steady_clock::now();
        ASSERT_TRUE(open_view_subscriptions(authority, std::span{&peer, 1}, std::span{&interest, 1}, std::span{&admitted, 1}, std::span{&accepted, 1}, uint64_t{100}));
        RecordProperty(std::string{name} + "_admission_capture_ms", std::to_string(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - admission_start).count()));
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(admitted));
        EXPECT_EQ(std::get<AreaViewSnapshot>(admitted).view.objects.size(), view.objects.size());
        EXPECT_EQ(kernel::objects().object_count(), count);
        release_view_subscriptions(authority, std::span{&peer, 1});
        EXPECT_EQ(authority.roots[0].pins, 0u);
        EXPECT_EQ(server::detail::workspace_digest(server::detail::read_workspace_file(path, workspace_document_limit)), digest);
        release();
    }
}
} // namespace

TEST_F(WorkspaceViews, DiagnosticsIdentifyAreaTileAndExtentWithoutPublishingPartialData)
{
    auto* root = area();
    root->resref = Resref{"context_area"};
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(root, output)) << error;
    root->width = 2;
    EXPECT_FALSE(capture(root, output));
    EXPECT_NE(error.find("area 'context_area'"), error.npos) << error;
    EXPECT_NE(error.find("handle=" + std::to_string(root->handle().to_ull())), error.npos);
    EXPECT_NE(error.find("expected_tiles=2 actual_tiles=1"), error.npos);
    EXPECT_NE(error.find("workspace_views.cpp:"), error.npos);
    EXPECT_EQ(output[0].view.width, 1);
    root->tiles.resize(2);
    root->tiles[1].orientation = 4;
    EXPECT_FALSE(capture(root, output));
    EXPECT_NE(error.find("tile index=1 x=1 y=0"), error.npos) << error;
    EXPECT_NE(error.find("orientation=4"), error.npos);
    EXPECT_EQ(error.find("actual_tiles=1"), error.npos); // Prior failure context was released.
    root->tiles[1].orientation = 0;
    ASSERT_TRUE(capture(root, output)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(nw::error_context_stack, nullptr);
}
