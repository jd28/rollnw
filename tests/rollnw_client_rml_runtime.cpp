#include "client_input.hpp"
#include "client_rml_runtime.hpp"
#include "dialogue_text.hpp"
#include "live_play_hud_view.hpp"
#include "pc_input.hpp"
#include "play_preview_inventory.hpp"
#include "shell_view.hpp"
#include "toolset_backend.hpp"

#include <nw/gameplay/conversation.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/sim_world.hpp>
#include <nw/util/scope_exit.hpp>

#include <RmlUi/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/SystemInterface.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace {

class NullRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override { return ++compiled; }
    void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override { }
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override { ++released; }
    Rml::TextureHandle LoadTexture(Rml::Vector2i&, const Rml::String&) override { return 0; }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> pixels, Rml::Vector2i size) override
    {
        EXPECT_EQ(pixels.size(), size_t(size.x) * size.y * 4);
        return ++textures;
    }
    void ReleaseTexture(Rml::TextureHandle) override { }
    void EnableScissorRegion(bool) override { }
    void SetScissorRegion(Rml::Rectanglei) override { }
    size_t compiled = 0;
    size_t released = 0;
    size_t textures = 0;
};

} // namespace

class ClientRmlRuntime : public ::testing::Test {
protected:
    void SetUp() override
    {
        directory = std::filesystem::path{"tmp/client_rml_runtime"}
            / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        std::filesystem::remove_all(directory);
        std::filesystem::create_directories(directory / "fonts");
        for (const auto* filename : {"Inter-Regular.ttf", "Inter-Medium.ttf", "Inter-SemiBold.ttf", "Inter-Bold.ttf"}) {
            std::filesystem::copy_file(source / "tools/client/assets/fonts/inter" / filename, directory / "fonts" / filename);
        }
        std::filesystem::copy_file(source / "external/imgui-1.92.7/misc/fonts/Cousine-Regular.ttf",
            directory / "fonts/Cousine-Regular.ttf");
    }

    void TearDown() override { std::filesystem::remove_all(directory); }

    const std::filesystem::path source{ROLLNW_TEST_SOURCE_DIR};
    std::filesystem::path directory;
    NullRenderInterface renderer;
    Rml::SystemInterface system;
};

TEST_F(ClientRmlRuntime, AbilityShortcutTargetsOneLivingEnemyAndCanBeCancelled)
{
    using namespace nw::toolset;
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {960, 660}));
    ASSERT_TRUE(runtime.create_overlay_contexts({960, 660}));
    auto* context = runtime.contexts().palette;
    PlayPreviewState panel;
    auto* doc = runtime.load_document(*context, {nw::Resref{"ui/preview_inventory"}, nw::ResourceType::rml});
    ASSERT_TRUE(doc);
    panel.inventory_document = doc;
    PlayPreviewInventoryListener listener{panel};
    context->AddEventListener("click", &listener);
    const auto detach = create_scope_exit([&] { context->RemoveEventListener("click", &listener); });
    auto& bar = panel.quickbar;
    load_quickbar_settings(bar.settings, source / "tools/client/ui/quickbar.json", {});
    LivePlaySession session;
    session.phase = LiveSessionPhase::ready;
    session.world = 9;
    const nw::ObjectHandle hero{nw::ObjectID{91}, nw::ObjectType::creature, 2};
    const nw::ObjectHandle wolf{nw::ObjectID{92}, nw::ObjectType::creature, 2};
    session.controlled_actor = hero;
    session.actor_index_by_handle[wolf.to_ull()] = 0;
    session.actors.push_back({.actor = wolf, .current = {.actor = wolf, .pose_flags = nw::server::sim_pose_flag_hostile}, .has_pose_sample = true});
    session.actor_index_by_handle[hero.to_ull()] = 1;
    session.actors.push_back({.actor = hero, .current = {.actor = hero}, .has_pose_sample = true});
    const auto sync = [&] {
        sync_play_quickbar(panel, &session, {0, 0}, 0, 1, false);
        context->Update();
    };
    sync();
    sync();
    ASSERT_EQ(session.pending_commands.size(), 1u);
    EXPECT_EQ(session.pending_commands.front().kind, nw::server::SimCommandKind::inventory_page);
    session.pending_commands.clear();
    auto& inventory = session.inventory.emplace();
    inventory.grid.scope = hero;
    inventory.grid.context = {9, 1, 1};
    inventory.quick_abilities.push_back({0, 107, 10, 3, true, "Magic Missile"});
    sync();
    auto* spell = doc->QuerySelector(".quickslot.ability");
    ASSERT_TRUE(spell);
    EXPECT_EQ(spell->GetAttribute<Rml::String>("title", ""), "Magic Missile · 3 remaining");
    // This renderer has no textures. The fallback must still be clickable.
    ASSERT_TRUE(spell->QuerySelector(".quickslot_spell"));
    EXPECT_EQ(spell->QuerySelector(".quickslot_spell")->GetInnerRML(), "Magic Missile");
    EXPECT_EQ(spell->QuerySelector(".quickslot_count")->GetInnerRML(), "3");
    spell->Click();
    sync();
    ASSERT_TRUE(doc->QuerySelector(".targeting"));
    EXPECT_STREQ(ability_target_cursor(bar), "game_magic");
    EXPECT_TRUE(target_quickbar_ability(panel, nw::ObjectHandle{}));
    EXPECT_TRUE(target_quickbar_ability(panel, hero));
    EXPECT_TRUE(cancel_ability_targeting(bar));
    EXPECT_EQ(ability_target_cursor(bar), nullptr);
    EXPECT_TRUE(session.pending_commands.empty());
    ASSERT_TRUE(play_quickbar_key(panel, SDLK_F1, 0));
    EXPECT_TRUE(target_quickbar_ability(panel, wolf));
    EXPECT_FALSE(bar.targeting);
    ASSERT_EQ(session.pending_commands.size(), 1u);
    const auto& cmd = session.pending_commands.front();
    EXPECT_EQ(cmd.kind, nw::server::SimCommandKind::use_ability);
    EXPECT_EQ(cmd.target, wolf);
    EXPECT_EQ(cmd.param0, 0);
    EXPECT_EQ(cmd.param1, 107);
    EXPECT_EQ(cmd.param2, 10);
    EXPECT_EQ(cmd.flags, nw::server::sim_command_flag_hostile);

    const nw::ObjectHandle potion{nw::ObjectID{93}, nw::ObjectType::item, 2};
    bar.bindings[0] = {potion, "Potion"};
    inventory.quick_items[0] = {potion, nw::server::item_action_use, 1, -1};
    ++inventory.grid.context.sequence;
    sync();
    EXPECT_TRUE(doc->QuerySelector(".bound[data-quickslot='0']"));
    EXPECT_TRUE(doc->QuerySelector(".ability[data-quickslot='1']"));
    ASSERT_TRUE(play_quickbar_key(panel, SDLK_F2, 0));
    ASSERT_EQ(bar.targeting, 1u);
    inventory.quick_abilities.front().uses = 0;
    ++inventory.grid.context.sequence;
    sync();
    ASSERT_TRUE(doc->QuerySelector(".spent"));
    EXPECT_EQ(doc->QuerySelector(".spent")->GetAttribute<Rml::String>("title", ""), "Magic Missile · 0 remaining");
    EXPECT_FALSE(bar.targeting);
    EXPECT_TRUE(play_quickbar_key(panel, SDLK_F2, 0));
    EXPECT_FALSE(target_quickbar_ability(panel, wolf));
    EXPECT_EQ(session.pending_commands.size(), 1u);

    inventory.quick_abilities.front() = {0, 32, 2, 2, false, "Cure Light Wounds"};
    ++inventory.grid.context.sequence;
    sync();
    ASSERT_TRUE(play_quickbar_key(panel, SDLK_F2, 0));
    EXPECT_TRUE(target_quickbar_ability(panel, wolf));
    ASSERT_TRUE(bar.targeting);
    EXPECT_TRUE(target_quickbar_ability(panel, hero));
    EXPECT_FALSE(bar.targeting);
    ASSERT_EQ(session.pending_commands.size(), 2u);
    EXPECT_EQ(session.pending_commands.back().target, hero);
    EXPECT_EQ(session.pending_commands.back().param1, 32);
    EXPECT_EQ(session.pending_commands.back().flags, 0);

    inventory.quick_abilities.push_back({0, 58, 10, 6, true, "Fireball", 5.f});
    ++inventory.grid.context.sequence;
    sync();
    ASSERT_TRUE(play_quickbar_key(panel, SDLK_F3, 0));
    EXPECT_FLOAT_EQ(targeted_ground_radius(bar), 5.f);
    EXPECT_TRUE(target_quickbar_ability(panel, wolf));
    EXPECT_TRUE(target_quickbar_ability(panel, nw::ObjectHandle{}));
    EXPECT_EQ(session.pending_commands.size(), 2u);
    EXPECT_TRUE(cancel_ability_targeting(bar));
    EXPECT_FLOAT_EQ(targeted_ground_radius(bar), 0.f);
    ASSERT_TRUE(play_quickbar_key(panel, SDLK_F3, 0));
    const glm::vec3 point{3, 4, 0};
    ASSERT_TRUE(target_quickbar_ability(panel, nw::ObjectHandle{}, point));
    ASSERT_EQ(session.pending_commands.size(), 3u);
    const auto& ground = session.pending_commands.back();
    EXPECT_EQ(ground.param1, 58);
    EXPECT_EQ(ground.target, nw::ObjectHandle{});
    EXPECT_EQ(ground.point, point);
    EXPECT_EQ(ground.flags, nw::server::sim_command_flag_hostile | nw::server::sim_command_flag_has_point);
    EXPECT_FALSE(bar.targeting);
}

TEST_F(ClientRmlRuntime, LiveInventoryUsesServerRowsAndQueuesEquipmentCommands)
{
    using namespace nw::toolset;
    using Kind = nw::server::SimCommandKind;
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {960, 660}));
    ASSERT_TRUE(runtime.create_overlay_contexts({960, 660}));
    auto* context = runtime.contexts().palette;
    PlayPreviewState panel;
    ItemIconTextureCache cache;
    panel.inventory_icons = &cache;
    auto* doc = runtime.load_document(*context, {nw::Resref{"ui/preview_inventory"}, nw::ResourceType::rml});
    ASSERT_NE(doc, nullptr);
    panel.inventory_document = doc;
    PlayPreviewInventoryListener listener{panel};
    for (const auto* event : play_inventory_events) {
        context->AddEventListener(event, &listener);
    }
    const auto detach = create_scope_exit([&] {
        for (const auto* event : play_inventory_events) {
            context->RemoveEventListener(event, &listener);
        }
    });
    LivePlaySession session;
    session.phase = LiveSessionPhase::ready;
    session.world = 9;
    const nw::ObjectHandle hero{nw::ObjectID{91}, nw::ObjectType::creature, 2};
    const nw::ObjectHandle item{nw::ObjectID{92}, nw::ObjectType::item, 3};
    session.controlled_actor = hero;
    toggle_live_inventory(panel, session);
    ASSERT_TRUE(doc->IsVisible());
    EXPECT_FALSE(doc->IsModal());
    ASSERT_EQ(session.pending_commands.size(), 1u);
    EXPECT_EQ(session.pending_commands.back().kind, Kind::inventory_page);
    EXPECT_EQ(session.pending_commands.back().param0, 0);
    nw::server::SimInventorySnapshot update;
    update.grid.context = {9, 1, 5};
    update.grid.scope = hero;
    auto& page = update.grid.pages.emplace_back();
    page.world = 9;
    page.selection.owner = hero;
    page.page_count = 6;
    page.row_count = 6;
    page.column_count = 10;
    page.items.push_back({item, 0, 1, 0, 1, 2, false});
    update.icons.context = update.grid.context;
    update.icons.scope = hero;
    update.icons.icons.world = 9;
    update.icons.icons.items.push_back({item, {0, 0}});
    update.summaries.push_back({{item, "inventory_item", 1, nw::LanguageID::english},
        {{"Inventory", "Name", "Watch dagger"}, {"Inventory", "Resref", "dagger"}, {"Inventory", "Stack", "1"}}});
    auto stale = update;
    ASSERT_EQ(apply_live_inventory_snapshots(session, {&update, 1}).applied, 1u);
    EXPECT_EQ(apply_live_inventory_snapshots(session, {&stale, 1}).dropped_stale, 1u);
    stale.grid.scope = item;
    EXPECT_EQ(apply_live_inventory_snapshots(session, {&stale, 1}).dropped_invalid, 1u);
    sync_play_preview_inventory(panel);
    context->Update();
    ASSERT_EQ(panel.inventory_rows.status, InventoryViewStatus::ready) << panel.inventory_rows.diagnostic;
    auto* carried = doc->QuerySelector(".preview_inventory_item");
    ASSERT_NE(carried, nullptr);
    EXPECT_EQ(carried->GetAttribute<Rml::String>("title", ""), "Watch dagger");
    carried->Click();
    sync_play_preview_inventory(panel);
    auto* hand = doc->GetElementById("preview_equipment_slots")->GetChild(4);
    ASSERT_NE(hand, nullptr);
    hand->Click();
    sync_play_preview_inventory(panel);
    ASSERT_EQ(session.pending_commands.size(), 2u);
    EXPECT_EQ(session.pending_commands.back().kind, Kind::equip_item);
    EXPECT_EQ(session.pending_commands.back().param0, 4);
    EXPECT_EQ(session.pending_commands.back().target, item);
    EXPECT_FALSE(panel.inventory_rows.equipment[4].assigned());
    auto equipped = *session.inventory;
    equipped.grid.context.sequence = equipped.icons.context.sequence = 6;
    equipped.grid.pages[0].items.clear();
    equipped.grid.pages[0].equipment[4] = item;
    equipped.equipment_sizes[4] = {1, 2};
    ASSERT_EQ(apply_live_inventory_snapshots(session, {&equipped, 1}).applied, 1u);
    sync_play_preview_inventory(panel);
    ASSERT_TRUE(panel.inventory_rows.equipment[4].assigned());
    doc->GetElementById("preview_equipment_slots")->GetChild(4)->Click();
    sync_play_preview_inventory(panel);
    EXPECT_EQ(session.pending_commands.back().kind, Kind::unequip_item);
    EXPECT_EQ(session.pending_commands.back().target, item);

    // Use native mouse gestures with a server-only item. Keep the same panel
    // open across each response, including a move within the backpack.
    const auto receive = [&](bool held, uint8_t row, uint8_t col) {
        auto next = *session.inventory;
        next.icons.context.sequence = ++next.grid.context.sequence;
        auto& grid = next.grid.pages.front();
        grid.items.clear();
        grid.equipment[4] = held ? item : nw::ObjectHandle{};
        next.equipment_sizes[4] = {};
        if (held) {
            next.equipment_sizes[4] = {1, 2};
        } else {
            grid.items.push_back({item, 0, row, col, 1, 2, false});
        }
        ASSERT_EQ(apply_live_inventory_snapshots(session, {&next, 1}).applied, 1u);
        sync_play_preview_inventory(panel);
        context->Update();
        ASSERT_TRUE(doc->IsVisible());
        ASSERT_EQ(panel.inventory_rows.equipment[4].assigned(), held);
        ASSERT_EQ(panel.inventory_rows.inventory.size(), held ? 0u : 1u);
        if (!held) {
            EXPECT_EQ(panel.inventory_rows.inventory[0].row, row);
            EXPECT_EQ(panel.inventory_rows.inventory[0].column, col);
        }
    };
    const auto drag = [&](Kind kind) {
        auto* slot = doc->GetElementById("preview_equipment_slots")->GetChild(4);
        auto* board = doc->GetElementById("preview_inventory_board");
        auto* origin = kind == Kind::unequip_item ? slot : doc->QuerySelector(".preview_inventory_item");
        ASSERT_NE(origin, nullptr);
        const auto center = [](Rml::Element* element) {
            return Rml::Vector2i{static_cast<int>(element->GetAbsoluteLeft() + element->GetOffsetWidth() / 2),
                static_cast<int>(element->GetAbsoluteTop() + element->GetOffsetHeight() / 2)};
        };
        const auto from = center(origin);
        const auto to = kind == Kind::equip_item ? center(slot) : Rml::Vector2i{static_cast<int>(board->GetAbsoluteLeft() + board->GetClientLeft()) + 4 * 32 + 16, static_cast<int>(board->GetAbsoluteTop() + board->GetClientTop()) + 2 * 32 + 16};
        context->ProcessMouseMove(from.x, from.y, 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseMove(from.x + 4, from.y + 4, 0);
        ASSERT_TRUE(panel.inventory_dragging);
        EXPECT_EQ(panel.inventory_drag.width, 1);
        EXPECT_EQ(panel.inventory_drag.height, 2);
        if (kind != Kind::equip_item) {
            // A two-row item grabbed in its lower cell cannot end at row zero.
            context->ProcessMouseMove(to.x, to.y - 2 * 32, 0);
            context->Update();
            EXPECT_TRUE(board->IsClassSet("inventory_drop_invalid"));
        }
        context->ProcessMouseMove(to.x, to.y, 0);
        context->Update();
        if (kind != Kind::equip_item) {
            EXPECT_TRUE(board->IsClassSet("inventory_drop_target"));
            auto* outline = board->QuerySelector(".inventory_drop_outline");
            EXPECT_EQ(outline->GetOffsetWidth(), 32);
            EXPECT_EQ(outline->GetOffsetHeight(), 64);
        }
        release_play_inventory_on_map(panel, Rml::Vector2f{to}, glm::vec3{1, 2, 0});
        EXPECT_FALSE(panel.pending_item);
        context->ProcessMouseButtonUp(0, 0);
        EXPECT_FALSE(panel.inventory_dragging);
        ASSERT_TRUE(panel.pending_item);
        const auto count = session.pending_commands.size();
        sync_play_preview_inventory(panel);
        ASSERT_EQ(session.pending_commands.size(), count + 1);
        const auto& command = session.pending_commands.back();
        EXPECT_EQ(command.kind, kind);
        EXPECT_EQ(command.target, item);
        if (kind != Kind::equip_item) {
            EXPECT_EQ(command.param1, nw::server::pack_sim_inventory_cell(0, 2, 4));
        }
    };
    ASSERT_NO_FATAL_FAILURE(receive(false, 1, 0));
    ASSERT_NO_FATAL_FAILURE(drag(Kind::move_inventory));
    ASSERT_NO_FATAL_FAILURE(receive(false, 2, 4));
    ASSERT_NO_FATAL_FAILURE(drag(Kind::equip_item));
    ASSERT_NO_FATAL_FAILURE(receive(true, 0, 0));
    session.area_handle = nw::ObjectHandle{nw::ObjectID{95}, nw::ObjectType::area, 2};
    auto* popup = doc->GetElementById("preview_item_popup");
    ASSERT_TRUE(popup);
    const auto show_menu = [&](Rml::Element* origin, nw::ObjectHandle expected, int source_slot, uint32_t actions = 1u << 4) {
        ASSERT_TRUE(origin);
        const auto count = session.pending_commands.size();
        context->ProcessMouseMove(int(origin->GetAbsoluteLeft() + 12), int(origin->GetAbsoluteTop() + 12), 0);
        context->ProcessMouseButtonDown(1, 0);
        context->ProcessMouseButtonUp(1, 0);
        ASSERT_EQ(session.pending_commands.size(), count + 1);
        const auto& request = session.pending_commands.back();
        EXPECT_EQ(request.kind, Kind::inspect_item);
        EXPECT_EQ(request.target, expected);
        EXPECT_EQ(request.param0, source_slot);
        EXPECT_GT(request.param1, 0);
        nw::server::SimInventorySnapshot reply;
        reply.viewer = hero;
        reply.area = session.area_handle;
        reply.grid.context.world = session.world;
        reply.inspection.request = request.param1;
        reply.inspection.actions = source_slot == -1 ? actions : 0;
        reply.inspection.details = {{expected, "item_examine", 1, nw::LanguageID::english},
            {{"Item", "Name", "Watch dagger"}, {"Item", "Description", "Steel <br/> & silver"}, {"Item", "Value", "4 gp"}}};
        ASSERT_EQ(apply_live_inventory_snapshots(session, {&reply, 1}).applied, 1u);
        sync_play_preview_inventory(panel);
        context->Update();
        ASSERT_TRUE(popup->IsVisible());
        EXPECT_FALSE(doc->IsModal());
        EXPECT_TRUE(play_inventory_owns_pointer(panel, {popup->GetAbsoluteLeft() + 20, popup->GetAbsoluteTop() + 10}));
    };
    const auto click_action = [&](const char* selector) {
        auto* action = doc->QuerySelector(selector);
        ASSERT_TRUE(action && action->IsVisible()) << selector;
        context->ProcessMouseMove(int(action->GetAbsoluteLeft() + 10), int(action->GetAbsoluteTop() + 10), 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseButtonUp(0, 0);
        sync_play_preview_inventory(panel);
        context->Update();
    };
    for (const bool hide : {true, false}) {
        auto* slot = doc->GetElementById("preview_equipment_slots")->GetChild(4);
        ASSERT_NO_FATAL_FAILURE(show_menu(slot, item, 4));
        EXPECT_EQ(doc->GetElementById("preview_item_visibility")->GetInnerRML(), hide ? "Hide" : "Show");
        ASSERT_NO_FATAL_FAILURE(click_action("#preview_item_visibility"));
        EXPECT_FALSE(popup->IsVisible());
        const auto& command = session.pending_commands.back();
        EXPECT_EQ(command.kind, Kind::equipment_visibility);
        EXPECT_EQ(command.param0, 4);
        EXPECT_EQ(command.param1, int(hide));
        EXPECT_EQ(command.target, item);
        EXPECT_FALSE(panel.pending_item || panel.inventory_dragging);
        EXPECT_EQ(slot->IsClassSet("concealed"), !hide);
        auto next = *session.inventory;
        next.icons.context.sequence = ++next.grid.context.sequence;
        next.hidden_slots = hide ? 1u << 4 : 0u;
        ASSERT_EQ(apply_live_inventory_snapshots(session, {&next, 1}).applied, 1u);
        sync_play_preview_inventory(panel);
        context->Update();
        EXPECT_EQ(doc->GetElementById("preview_equipment_slots")->GetChild(4)->IsClassSet("concealed"), hide);
        EXPECT_EQ(panel.inventory_rows.equipment[4].item, item);
    }
    ASSERT_NO_FATAL_FAILURE(show_menu(doc->GetElementById("preview_equipment_slots")->GetChild(4), item, 4));
    ASSERT_NO_FATAL_FAILURE(click_action("#preview_item_unequip"));
    EXPECT_EQ(session.pending_commands.back().kind, Kind::unequip_item);
    EXPECT_EQ(session.pending_commands.back().param0, 4);
    ASSERT_NO_FATAL_FAILURE(receive(false, 2, 4));
    session.actor_index_by_handle[hero.to_ull()] = 0;
    auto& self = session.actors.emplace_back();
    self.actor = self.current.actor = hero;
    self.current.hp_current = self.current.hp_max = 20;
    ASSERT_NO_FATAL_FAILURE(show_menu(doc->QuerySelector(".preview_inventory_item"), item, -1, nw::server::item_action_use));
    EXPECT_FALSE(popup->QuerySelector("[data-equip]"));
    auto* use = doc->GetElementById("preview_item_use");
    // The profile offers Use even at full health. Only the action decides its effect.
    ASSERT_TRUE(use && !use->HasAttribute("disabled"));
    const auto queued = session.pending_commands.size();
    ASSERT_NO_FATAL_FAILURE(click_action("#preview_item_use"));
    ASSERT_EQ(session.pending_commands.size(), queued + 1);
    EXPECT_EQ(session.pending_commands.back().kind, Kind::use_item);
    EXPECT_EQ(session.pending_commands.back().target, item);
    EXPECT_FALSE(popup->IsVisible());
    // A reply for an older page must not open or act on a new selection.
    ASSERT_NO_FATAL_FAILURE(show_menu(doc->QuerySelector(".preview_inventory_item"), item, -1));
    EXPECT_FALSE(popup->QuerySelector("#preview_item_use"));
    ASSERT_NO_FATAL_FAILURE(receive(false, 2, 4));
    EXPECT_FALSE(popup->IsVisible());
    ASSERT_NO_FATAL_FAILURE(show_menu(doc->QuerySelector(".preview_inventory_item"), item, -1));
    ASSERT_NO_FATAL_FAILURE(click_action("#preview_item_examine"));
    ASSERT_TRUE(popup->IsClassSet("examining"));
    EXPECT_EQ(doc->GetElementById("preview_item_fields")->QuerySelector("br"), nullptr);
    EXPECT_NE(doc->GetElementById("preview_item_fields")->GetInnerRML().find("4 gp"), std::string::npos);
    EXPECT_TRUE(dismiss_play_item_menu(panel));
    context->Update();
    ASSERT_NO_FATAL_FAILURE(show_menu(doc->QuerySelector(".preview_inventory_item"), item, -1));
    ASSERT_NO_FATAL_FAILURE(click_action("#preview_item_drop"));
    EXPECT_EQ(session.pending_commands.back().kind, Kind::drop_item);
    EXPECT_EQ(session.pending_commands.back().param0, -1);
    ASSERT_NO_FATAL_FAILURE(show_menu(doc->QuerySelector(".preview_inventory_item"), item, -1));
    ASSERT_NO_FATAL_FAILURE(click_action("[data-equip='4']"));
    EXPECT_EQ(session.pending_commands.back().kind, Kind::equip_item);
    EXPECT_EQ(session.pending_commands.back().param0, 4);
    ASSERT_NO_FATAL_FAILURE(receive(true, 0, 0));
    // Start at opposite corners of the tall hand slot. Even a single large
    // motion outside the window must carry the icon and keep the release.
    const Rml::Vector2f outside{210, 190};
    for (float scale : {1.0f, 1.25f}) {
        context->SetDensityIndependentPixelRatio(scale);
        context->Update();
        auto* slot = doc->GetElementById("preview_equipment_slots")->GetChild(4);
        auto* icon = doc->GetElementById("preview_inventory_drag");
        ASSERT_TRUE(slot && icon);
        EXPECT_FALSE(play_inventory_owns_pointer(panel, outside));
        EXPECT_NE(context->GetElementAtPoint(outside)->GetOwnerDocument(), doc);
        const int x = static_cast<int>(slot->GetAbsoluteLeft() + (scale == 1.f ? 3.f : slot->GetOffsetWidth() - 3));
        const int y = static_cast<int>(slot->GetAbsoluteTop() + (scale == 1.f ? 3.f : slot->GetOffsetHeight() - 3));
        EXPECT_STREQ(play_inventory_cursor(panel, {float(x), float(y)}), "game_default");
        context->ProcessMouseMove(x, y, 0);
        context->ProcessMouseButtonDown(0, 0);
        EXPECT_TRUE(play_inventory_owns_pointer(panel, outside));
        for (int dx : {0, 51}) {
            context->ProcessMouseMove(210 + dx, 190, 0);
            context->Update();
            ASSERT_TRUE(panel.inventory_dragging);
            EXPECT_STREQ(play_inventory_cursor(panel, {float(210 + dx), 190}), "game_default");
            ASSERT_TRUE(icon->IsVisible());
            EXPECT_NEAR(icon->GetOffsetWidth(), 32 * scale, 1);
            EXPECT_NEAR(icon->GetOffsetHeight(), 64 * scale, 1);
            EXPECT_NEAR(icon->GetAbsoluteLeft() + icon->GetOffsetWidth() / 2, 210 + dx, 1);
            EXPECT_NEAR(icon->GetAbsoluteTop() + icon->GetOffsetHeight() / 2, 190, 1);
        }
        const glm::vec3 destination{2, 5, 0};
        const auto count = session.pending_commands.size();
        release_play_inventory_on_map(panel, {261, 190}, destination);
        context->ProcessMouseButtonUp(0, 0);
        sync_play_preview_inventory(panel);
        context->Update();
        EXPECT_EQ(play_inventory_cursor(panel, outside), nullptr);
        EXPECT_FALSE(icon->IsVisible());
        EXPECT_FALSE(panel.pending_item);
        ASSERT_EQ(session.pending_commands.size(), count + 1);
        const auto& cmd = session.pending_commands.back();
        EXPECT_EQ(cmd.kind, Kind::drop_item);
        EXPECT_EQ(cmd.target, item);
        EXPECT_EQ(cmd.param0, 4);
        EXPECT_EQ(cmd.point, destination);
        EXPECT_EQ(cmd.flags, nw::server::sim_command_flag_has_point);
    }
    context->SetDensityIndependentPixelRatio(1.0f);
    context->Update();
    ASSERT_NO_FATAL_FAILURE(drag(Kind::unequip_item));
    ASSERT_NO_FATAL_FAILURE(receive(false, 2, 4));

    // Drive both grids using ordinary RmlUi gestures. No map drop should
    // escape a transfer, even when the source is in the other panel.
    const nw::ObjectHandle chest{nw::ObjectID{93}, nw::ObjectType::placeable, 2};
    const nw::ObjectHandle spare{nw::ObjectID{94}, nw::ObjectType::item, 2};
    session.area_handle = nw::ObjectHandle{nw::ObjectID{95}, nw::ObjectType::area, 2};
    auto stackable = *session.inventory;
    stackable.stack_limits = {10};
    stackable.icons.context.sequence = ++stackable.grid.context.sequence;
    ASSERT_EQ(apply_live_inventory_snapshots(session, {&stackable, 1}).applied, 1u);
    auto loot = *session.inventory;
    loot.viewer = hero;
    loot.area = session.area_handle;
    loot.grid.scope = loot.icons.scope = loot.grid.pages.front().selection.owner = chest;
    loot.grid.pages.front().items.front().item = spare;
    loot.icons.icons.items.front().item = spare;
    loot.summaries.front().selection.object = spare;
    loot.summaries.front().rows.back().value = "3";
    auto close = loot;
    ASSERT_EQ(apply_live_inventory_snapshots(session, {&loot, 1}).applied, 1u);
    sync_play_preview_inventory(panel);
    context->Update();
    ASSERT_EQ(panel.loot_rows.status, InventoryViewStatus::ready) << panel.loot_rows.diagnostic;
    ASSERT_FALSE(doc->IsModal());
    using Op = nw::server::LootOperation;
    ASSERT_NO_FATAL_FAILURE(show_menu(doc->GetElementById("preview_loot_items")->GetChild(0), spare, nw::server::inspect_loot));
    EXPECT_EQ(doc->GetElementById("preview_item_drop"), nullptr);
    ASSERT_NO_FATAL_FAILURE(click_action("#preview_item_take"));
    EXPECT_EQ(session.pending_commands.back().flags, uint8_t(Op::take));
    EXPECT_EQ(session.pending_commands.back().target, chest);
    const auto split_menu = [&] {
        ASSERT_NO_FATAL_FAILURE(show_menu(doc->GetElementById("preview_loot_items")->GetChild(0), spare, nw::server::inspect_loot));
        ASSERT_NO_FATAL_FAILURE(click_action("#preview_item_split"));
        ASSERT_EQ(panel.item_menu.quantity, 1);
    };
    ASSERT_NO_FATAL_FAILURE(split_menu());
    const auto before_cancel_split = session.pending_commands.size();
    auto* slider = doc->GetElementById("stack_quantity");
    ASSERT_TRUE(slider && slider->GetClientWidth() > 10);
    context->ProcessMouseMove(int(slider->GetAbsoluteLeft() + slider->GetClientWidth() - 3),
        int(slider->GetAbsoluteTop() + slider->GetClientHeight() / 2), 0);
    context->ProcessMouseButtonDown(0, 0);
    context->ProcessMouseButtonUp(0, 0);
    context->Update();
    EXPECT_EQ(panel.item_menu.quantity, 2);
    ASSERT_NO_FATAL_FAILURE(click_action("#stack_cancel"));
    EXPECT_FALSE(panel.item_menu.quantity);
    EXPECT_EQ(session.pending_commands.size(), before_cancel_split);
    ASSERT_NO_FATAL_FAILURE(split_menu());
    ASSERT_NO_FATAL_FAILURE(click_action("#stack_move"));
    ASSERT_TRUE(panel.inventory_dragging);
    ASSERT_EQ(panel.inventory_dragging->quantity, 1);
    release_play_inventory_on_map(panel, outside, glm::vec3{1, 2, 0});
    EXPECT_FALSE(panel.pending_item);
    // A split cannot occupy its own source cells. Keep holding it for retry.
    ASSERT_NO_FATAL_FAILURE(click_action(".loot_item"));
    ASSERT_TRUE(panel.inventory_dragging);
    EXPECT_TRUE(doc->GetElementById("preview_loot_board")->IsClassSet("inventory_drop_invalid"));
    ASSERT_TRUE(cancel_play_inventory_drag(panel));
    EXPECT_FALSE(panel.inventory_dragging);
    EXPECT_EQ(session.pending_commands.size(), before_cancel_split + 1);
    sync_play_preview_inventory(panel);
    context->Update();
    ASSERT_NO_FATAL_FAILURE(split_menu());
    const auto before_split = session.pending_commands.size();
    ASSERT_NO_FATAL_FAILURE(click_action("#stack_more"));
    ASSERT_EQ(panel.item_menu.quantity, 2);
    ASSERT_NO_FATAL_FAILURE(click_action("#stack_move"));
    ASSERT_TRUE(panel.inventory_dragging);
    EXPECT_EQ(panel.inventory_dragging->quantity, 2);
    EXPECT_EQ(session.pending_commands.size(), before_split);
    {
        auto* board = doc->GetElementById("preview_inventory_board");
        ASSERT_TRUE(board);
        const int tx = int(board->GetAbsoluteLeft() + board->GetClientLeft() + 96) + 8;
        const int ty = int(board->GetAbsoluteTop() + board->GetClientTop() + 32) + 8;
        context->ProcessMouseMove(tx, ty, 0);
        context->Update();
        EXPECT_TRUE(board->IsClassSet("inventory_drop_target"));
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseButtonUp(0, 0);
        sync_play_preview_inventory(panel);
        context->Update();
        EXPECT_FALSE(panel.inventory_dragging);
    }
    ASSERT_EQ(session.pending_commands.size(), before_split + 1);
    const auto split = session.pending_commands.back();
    EXPECT_EQ(split.kind, Kind::stack_item);
    EXPECT_EQ(split.flags, uint8_t(Op::take));
    EXPECT_EQ(split.target, chest);
    EXPECT_EQ(split.stack, (nw::server::StackTransfer{nw::ObjectHandle{}, 3, 2}));
    EXPECT_EQ(split.param2, nw::server::pack_loot_drag_cell(0, nw::server::pack_sim_inventory_cell(0, 2, 3)));
    // A normal drag onto a compatible single item fills the target stack.
    {
        auto* origin = doc->GetElementById("preview_loot_items")->GetChild(0);
        auto* held = doc->GetElementById("preview_inventory_items")->GetChild(0);
        ASSERT_TRUE(origin && held);
        const int x = int(origin->GetAbsoluteLeft()) + 8;
        const int y = int(origin->GetAbsoluteTop()) + 8;
        context->ProcessMouseMove(x, y, 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseMove(x + 4, y + 4, 0);
        context->ProcessMouseMove(int(held->GetAbsoluteLeft()) + 8, int(held->GetAbsoluteTop()) + 8, 0);
        context->Update();
        context->ProcessMouseButtonUp(0, 0);
        sync_play_preview_inventory(panel);
        context->Update();
    }
    ASSERT_EQ(session.pending_commands.size(), before_split + 2);
    EXPECT_EQ(session.pending_commands.back().stack, (nw::server::StackTransfer{item, 3, 0}));
    for (const auto op : {Op::take, Op::store}) {
        auto* origin = doc->GetElementById(op == Op::take ? "preview_loot_items" : "preview_inventory_items")->GetChild(0);
        auto* board = doc->GetElementById(op == Op::take ? "preview_inventory_board" : "preview_loot_board");
        ASSERT_NE(origin, nullptr);
        ASSERT_NE(board, nullptr);
        const auto x = int(origin->GetAbsoluteLeft()) + 12;
        const auto y = int(origin->GetAbsoluteTop()) + 12;
        const auto tx = int(board->GetAbsoluteLeft() + board->GetClientLeft()) + 32 + 12;
        const auto ty = int(board->GetAbsoluteTop() + board->GetClientTop()) + 32 + 12;
        EXPECT_STREQ(play_inventory_cursor(panel, {float(x), float(y)}), "game_default");
        context->ProcessMouseMove(x, y, 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseMove(x + 4, y + 4, 0);
        ASSERT_TRUE(panel.inventory_dragging);
        EXPECT_EQ(panel.inventory_dragging->from_loot(), op == Op::take);
        context->ProcessMouseMove(tx, ty, 0);
        context->Update();
        EXPECT_TRUE(board->IsClassSet("inventory_drop_target"));
        release_play_inventory_on_map(panel, {float(tx), float(ty)}, glm::vec3{1, 2, 0});
        EXPECT_FALSE(panel.pending_item);
        context->ProcessMouseButtonUp(0, 0);
        const auto& cmd = session.pending_commands.back();
        EXPECT_EQ(cmd.kind, Kind::loot);
        EXPECT_EQ(cmd.target, chest);
        EXPECT_EQ(cmd.flags, uint8_t(op));
        EXPECT_EQ(cmd.param2, nw::server::pack_sim_inventory_cell(0, 2, 1));
    }
    doc->GetElementById("preview_loot_take_all")->Click();
    EXPECT_EQ(session.pending_commands.back().flags, uint8_t(Op::take_all));
    // Keep the native drag alive across a live chest page reply. The
    // new page supplies hit testing, while the old page owns the item.
    {
        const auto count = session.pending_commands.size();
        auto* origin = doc->GetElementById("preview_loot_items")->GetChild(0);
        auto* dot = doc->QuerySelector(".loot_page.preview_inventory_page_mark[data-page='1']");
        ASSERT_TRUE(origin && dot);
        context->ProcessMouseMove(int(origin->GetAbsoluteLeft()) + 8, int(origin->GetAbsoluteTop()) + 8, 0);
        context->ProcessMouseButtonDown(0, 0);
        auto* previous = doc->GetElementById("preview_loot_previous");
        ASSERT_TRUE(previous);
        context->ProcessMouseMove(int(previous->GetAbsoluteLeft()) + 12, int(previous->GetAbsoluteTop()) + 12, 0);
        context->Update();
        EXPECT_EQ(session.pending_commands.size(), count);
        context->ProcessMouseMove(int(dot->GetAbsoluteLeft()) + 12, int(dot->GetAbsoluteTop()) + 12, 0);
        context->Update();
        ASSERT_TRUE(panel.inventory_dragging);
        ASSERT_EQ(session.pending_commands.size(), count + 1);
        EXPECT_EQ(session.pending_commands.back().flags, uint8_t(Op::page));
        EXPECT_EQ(session.pending_commands.back().param2, 1);

        const nw::ObjectHandle other{nw::ObjectID{98}, nw::ObjectType::item, 2};
        auto destination = *session.loot;
        destination.stack_limits.clear();
        destination.icons.context.sequence = ++destination.grid.context.sequence;
        auto& chest_page = destination.grid.pages.front();
        chest_page.selection.page = 1;
        chest_page.items.front() = {other, 1, 2, 4, 1, 2, false};
        destination.summaries.front().selection.object = other;
        destination.icons.icons.items.front().item = other;
        ASSERT_EQ(apply_live_inventory_snapshots(session, {&destination, 1}).applied, 1u);
        sync_play_preview_inventory(panel);
        context->Update();
        ASSERT_EQ(panel.loot_page, 1);
        ASSERT_TRUE(panel.inventory_dragging);
        EXPECT_EQ(panel.inventory_dragging->loot_source_page, 0);
        auto* board = doc->GetElementById("preview_loot_board");
        ASSERT_NE(board, nullptr);
        const auto point_at = [&](int col) {
            context->ProcessMouseMove(int(board->GetAbsoluteLeft()) + col * 32 + 8, int(board->GetAbsoluteTop()) + 32 + 8, 0);
            context->Update();
        };
        point_at(4);
        EXPECT_TRUE(board->IsClassSet("inventory_drop_invalid"));
        point_at(5);
        EXPECT_TRUE(board->IsClassSet("inventory_drop_target"));
        EXPECT_EQ(session.pending_commands.size(), count + 1);
        context->ProcessMouseButtonUp(0, 0);
        ASSERT_EQ(session.pending_commands.size(), count + 2);
        const auto& cmd = session.pending_commands.back();
        EXPECT_EQ(cmd.kind, Kind::loot);
        EXPECT_EQ(cmd.target, chest);
        EXPECT_EQ(cmd.flags, uint8_t(Op::move));
        EXPECT_EQ(cmd.param0, int32_t(spare.to_ull()));
        EXPECT_EQ(cmd.param2, nw::server::pack_loot_drag_cell(0, nw::server::pack_sim_inventory_cell(1, 2, 5)));
        sync_play_preview_inventory(panel);
        context->Update();
        EXPECT_FALSE(panel.inventory_dragging);
        EXPECT_TRUE(doc->GetElementById("preview_loot_items")->IsVisible());
    }
    // Each rejection goes straight to Output, even if another update
    // arrives before the panel syncs. The grid must stay in place.
    {
        LoguruOutputCapture capture;
        auto* board = doc->GetElementById("preview_inventory_board");
        ASSERT_NE(board, nullptr);
        const auto top = board->GetAbsoluteTop();
        nw::server::SimEventBatch batch{.world = session.world, .area = session.area_handle};
        for (auto kind : {Kind::loot, Kind::drop_item}) {
            batch.events.push_back({.source = hero, .value0 = static_cast<int32_t>(kind), .kind = nw::server::SimEventKind::command_rejected});
        }
        ASSERT_EQ(apply_live_event_batches(session, {&batch, 1}).applied, 1u);
        sync_play_preview_inventory(panel);
        sync_play_preview_inventory(panel);
        context->Update();
        EXPECT_EQ(doc->GetElementById("preview_inventory_message"), nullptr);
        EXPECT_EQ(doc->GetElementById("preview_inventory_board")->GetAbsoluteTop(), top);
        const auto lines = capture.drain();
        EXPECT_EQ(std::ranges::count_if(lines, [](const auto& line) { return line.message.find("Cannot transfer") != std::string::npos; }), 1);
        EXPECT_EQ(std::ranges::count_if(lines, [](const auto& line) { return line.message.find("Cannot drop") != std::string::npos; }), 1);
    }
    // NPCs use the same private grid, with only outbound transfers.
    const nw::ObjectHandle body{nw::ObjectID{99}, nw::ObjectType::creature, 2};
    auto remains = close;
    remains.icons.context.sequence = remains.grid.context.sequence = session.loot_sequence + 1;
    remains.grid.scope = remains.icons.scope = remains.grid.pages.front().selection.owner = body;
    ASSERT_EQ(apply_live_inventory_snapshots(session, {&remains, 1}).applied, 1u);
    sync_play_preview_inventory(panel);
    context->Update();
    ASSERT_EQ(panel.loot_rows.status, InventoryViewStatus::ready) << panel.loot_rows.diagnostic;
    EXPECT_EQ(doc->GetElementById("preview_loot_move")->GetInnerRML(), "Remains");
    ASSERT_TRUE(doc->GetElementById("preview_loot_items")->GetChild(0));
    doc->GetElementById("preview_loot_items")->GetChild(0)->Click();
    EXPECT_EQ(session.pending_commands.back().target, body);
    EXPECT_EQ(session.pending_commands.back().flags, uint8_t(Op::take));
    doc->GetElementById("preview_loot_take_all")->Click();
    EXPECT_EQ(session.pending_commands.back().target, body);
    EXPECT_EQ(session.pending_commands.back().flags, uint8_t(Op::take_all));

    close.grid.pages.clear();
    close.grid.context.sequence = session.loot_sequence + 1;
    ASSERT_EQ(apply_live_inventory_snapshots(session, {&close, 1}).applied, 1u);
    sync_play_preview_inventory(panel);
    context->Update();
    EXPECT_FALSE(doc->GetElementById("preview_loot")->IsVisible());
    EXPECT_TRUE(doc->IsVisible());
    session.pending_commands.clear();

    // Keyboard movement and ground clicks still go to the controlled actor
    // with the inventory document open and focused.
    const ClientInputOwnership ownership{.map = ClientInputMap::pc, .world_available = true};
    const std::array held{capture_client_held_input_facts(runtime.contexts().toolset, context, nullptr, nullptr, ownership)};
    std::array<ClientInputRoute, 1> routes;
    ASSERT_TRUE(resolve_client_input_routes(held, routes));
    EXPECT_TRUE(routes[0].sources.keyboard);
    EXPECT_TRUE(routes[0].sources.controller);
    EXPECT_TRUE(routes[0].sources.pointer);
    PcDeviceSample keys{};
    keys.eligibility = routes[0].sources;
    keys.keys[static_cast<size_t>(PcKey::w)] = true;
    PreviewInputSample walk{};
    ASSERT_EQ(translate_pc_input_samples({&keys, 1}, {&walk, 1}), PreviewStatus::ok);
    ASSERT_EQ(enqueue_live_preview_inputs(session, {&walk, 1}).enqueued, 1u);
    ASSERT_TRUE(session.pending_move_axis);
    EXPECT_EQ(session.pending_move_axis->point.y, 1);
    SDL_Event click{};
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    click.button.button = SDL_BUTTON_LEFT;
    click.button.x = outside.x;
    click.button.y = outside.y;
    EXPECT_FALSE(play_inventory_owns_pointer(panel, outside));
    EXPECT_EQ(resolve_client_event_input_route(click, nullptr, runtime.contexts().toolset, context,
                  nullptr, nullptr, ownership)
                  .native,
        ClientNativeRecipient::pc);
    EXPECT_TRUE(doc->IsVisible());

    // A native drag outside the inventory resolves the dragged row, even
    // with no item selected. Only a release with a map hit submits a command.
    const glm::vec3 ground{13.3f, 12.0f, 0.2f};
    const auto drag_to_map = [&](std::optional<glm::vec3> hit, bool changed) {
        auto* origin = doc->QuerySelector(".preview_inventory_item");
        ASSERT_NE(origin, nullptr);
        const auto x = int(origin->GetAbsoluteLeft()) + 12;
        const auto y = int(origin->GetAbsoluteTop()) + 9;
        context->ProcessMouseMove(x, y, 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseMove(int(outside.x), int(outside.y), 0);
        context->Update();
        ASSERT_TRUE(panel.inventory_dragging);
        ASSERT_TRUE(play_inventory_owns_pointer(panel, outside));
        const auto count = session.pending_commands.size();
        if (changed) { receive(false, 2, 4); }
        release_play_inventory_on_map(panel, outside, hit);
        context->ProcessMouseButtonUp(0, 0);
        EXPECT_FALSE(panel.inventory_dragging);
        sync_play_preview_inventory(panel);
        context->Update();
        EXPECT_TRUE(doc->IsVisible());
        EXPECT_EQ(panel.inventory_rows.inventory.size(), 1u);
        if (changed || !hit) {
            EXPECT_EQ(session.pending_commands.size(), count);
            return;
        }
        ASSERT_EQ(session.pending_commands.size(), count + 1);
        const auto& cmd = session.pending_commands.back();
        EXPECT_EQ(cmd.kind, Kind::drop_item);
        EXPECT_EQ(cmd.target, item);
        EXPECT_EQ(cmd.flags, nw::server::sim_command_flag_has_point);
        EXPECT_EQ(cmd.param0, -1);
        EXPECT_EQ(cmd.point, *hit);
    };
    ASSERT_NO_FATAL_FAILURE(drag_to_map(std::nullopt, false));
    ASSERT_NO_FATAL_FAILURE(drag_to_map(ground, true));
    ASSERT_NO_FATAL_FAILURE(drag_to_map(ground, false));

    // Delete must leave the selected backpack item alone.
    carried = doc->QuerySelector(".preview_inventory_item");
    ASSERT_NE(carried, nullptr);
    carried->Click();
    ASSERT_EQ(panel.inventory_selection, item);
    const auto before_delete = session.pending_commands.size();
    Rml::Dictionary key;
    key["key_identifier"] = static_cast<int>(Rml::Input::KI_DELETE);
    carried->DispatchEvent("keydown", key);
    sync_play_preview_inventory(panel);
    EXPECT_FALSE(panel.pending_item);
    EXPECT_EQ(session.pending_commands.size(), before_delete);
    EXPECT_EQ(panel.inventory_selection, item);
    EXPECT_EQ(panel.inventory_rows.inventory.size(), 1u);
    // A page read can replace every displayed row while RmlUi still owns
    // the original drag element. No transfer is queued until release.
    const auto drag_to_second_page = [&] {
        context->Update();
        auto* origin = doc->QuerySelector(".preview_inventory_item");
        auto* dot = doc->QuerySelector(".preview_inventory_page_mark[data-page='1']");
        ASSERT_TRUE(origin && dot);
        const auto count = session.pending_commands.size();
        context->ProcessMouseMove(int(origin->GetAbsoluteLeft()) + 8, int(origin->GetAbsoluteTop()) + 8, 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseMove(int(dot->GetAbsoluteLeft()) + 12, int(dot->GetAbsoluteTop()) + 12, 0);
        context->Update();
        ASSERT_TRUE(panel.inventory_dragging);
        auto* icon = doc->GetElementById("preview_inventory_drag");
        ASSERT_TRUE(icon && icon->IsVisible());
        EXPECT_NEAR(icon->GetAbsoluteLeft() + 8, dot->GetAbsoluteLeft() + 12, 1);
        EXPECT_NEAR(icon->GetAbsoluteTop() + 8, dot->GetAbsoluteTop() + 12, 1);
        ASSERT_EQ(session.pending_commands.size(), count + 1);
        EXPECT_EQ(session.pending_commands.back().kind, Kind::inventory_page);
        EXPECT_EQ(session.pending_commands.back().param0, 1);
        EXPECT_FALSE(panel.pending_item);
    };
    ASSERT_NO_FATAL_FAILURE(drag_to_second_page());
    const auto before_cancel = session.pending_commands.size();
    ASSERT_TRUE(cancel_play_inventory_drag(panel));
    EXPECT_TRUE(doc->IsVisible());
    EXPECT_FALSE(panel.inventory_dragging);
    release_play_inventory_on_map(panel, outside, ground);
    context->ProcessMouseButtonUp(0, 0);
    EXPECT_FALSE(panel.pending_item);

    EXPECT_EQ(session.pending_commands.size(), before_cancel);
    ASSERT_NO_FATAL_FAILURE(drag_to_second_page());
    const auto before_move = session.pending_commands.size();
    const nw::ObjectHandle blocker{nw::ObjectID{93}, nw::ObjectType::item, 1};
    auto destination = *session.inventory;
    destination.stack_limits.clear();
    destination.icons.context.sequence = ++destination.grid.context.sequence;
    auto& second = destination.grid.pages.front();
    second.selection.page = 1;
    second.items.front() = {blocker, 1, 2, 4, 1, 2, false};
    destination.summaries.front().selection.object = blocker;
    destination.icons.icons.items.front().item = blocker;
    ASSERT_EQ(apply_live_inventory_snapshots(session, {&destination, 1}).applied, 1u);
    sync_play_preview_inventory(panel);
    context->Update();
    ASSERT_EQ(panel.inventory_page, 1);
    ASSERT_TRUE(panel.inventory_dragging);
    ASSERT_TRUE(doc->QuerySelector(".preview_inventory_page_mark[data-page='1']")->IsClassSet("active"));
    auto* board = doc->GetElementById("preview_inventory_board");
    ASSERT_NE(board, nullptr);
    const auto point_at = [&](int col) {
        context->ProcessMouseMove(int(board->GetAbsoluteLeft()) + col * 32 + 8, int(board->GetAbsoluteTop()) + 32 + 8, 0);
        context->Update();
    };
    point_at(4);
    EXPECT_TRUE(board->IsClassSet("inventory_drop_invalid"));
    point_at(5);
    EXPECT_TRUE(board->IsClassSet("inventory_drop_target"));
    ASSERT_EQ(session.pending_commands.size(), before_move);
    context->ProcessMouseButtonUp(0, 0);
    ASSERT_TRUE(panel.pending_item);
    sync_play_preview_inventory(panel);
    ASSERT_EQ(session.pending_commands.size(), before_move + 1);
    EXPECT_EQ(session.pending_commands.back().kind, Kind::move_inventory);
    EXPECT_EQ(session.pending_commands.back().target, item);
    EXPECT_EQ(session.pending_commands.back().param1, nw::server::pack_sim_inventory_cell(1, 2, 5));
    context->Update();

    // Escape over valid cells must suppress the native drop event as well.
    board = doc->GetElementById("preview_inventory_board");
    auto* occupied = doc->QuerySelector(".preview_inventory_item");
    ASSERT_TRUE(occupied && board);
    context->ProcessMouseMove(int(occupied->GetAbsoluteLeft()) + 8, int(occupied->GetAbsoluteTop()) + 8, 0);
    context->ProcessMouseButtonDown(0, 0);
    point_at(7);
    ASSERT_TRUE(board->IsClassSet("inventory_drop_target"));
    ASSERT_TRUE(cancel_play_inventory_drag(panel));
    EXPECT_FALSE(board->IsClassSet("inventory_drop_target"));
    context->ProcessMouseButtonUp(0, 0);
    EXPECT_FALSE(panel.pending_item);
    EXPECT_TRUE(doc->IsVisible());
    EXPECT_EQ(session.pending_commands.size(), before_move + 1);

    // Drag the server-only item onto a shortcut. Even a walkable hit below
    // the bar must never turn the gesture into a world drop.
    auto& bar = panel.quickbar;
    const auto defaults = source / "tools/client/ui/quickbar.json";
    load_quickbar_settings(bar.settings, defaults, {});
    ASSERT_EQ(bar.settings.keys.size(), 12u);
    ASSERT_EQ(bar.settings.modifiers.size(), 3u);
    EXPECT_EQ(bar.settings.preview_debug_key, SDLK_F8);
    EXPECT_EQ(bar.settings.preview_exit_key, SDLK_F9);
    EXPECT_TRUE(preview_shortcut_modifier(bar.settings, SDL_KMOD_LALT));
    EXPECT_FALSE(preview_shortcut_modifier(bar.settings, 0));
    const auto sync_bar = [&](uint64_t time, uint16_t mods = 0, Rml::Vector2f point = {100, 100}) {
        sync_play_quickbar(panel, &session, point, mods, time, false);
        context->Update();
    };
    sync_bar(1);
    auto* first = doc->QuerySelector(".quickslot");
    ASSERT_TRUE(first && first->IsVisible());
    EXPECT_EQ(doc->QuerySelector(".quickbar_modifier"), nullptr);
    const Rml::Vector2f hot{first->GetAbsoluteLeft() + 18, first->GetAbsoluteTop() + 19};
    EXPECT_GT(hot.y, 600);
    auto* pack = doc->GetElementById("preview_inventory");
    EXPECT_LT(pack->GetAbsoluteTop() + pack->GetOffsetHeight(), first->GetAbsoluteTop());
    EXPECT_TRUE(quickbar_owns_pointer(panel, hot));
    // Bind the same item to F1, Shift+F2 and Ctrl+F3 before the server
    // replies. Switching rows during a drag must keep the source intact.
    nw::ObjectHandle bound{};
    const std::array<uint16_t, 3> modifiers{0, SDL_KMOD_LSHIFT, SDL_KMOD_RCTRL};
    for (size_t row = 0; row < modifiers.size(); ++row) {
        occupied = doc->QuerySelector(".preview_inventory_item");
        ASSERT_NE(occupied, nullptr);
        context->ProcessMouseMove(int(occupied->GetAbsoluteLeft()) + 8, int(occupied->GetAbsoluteTop()) + 8, 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseMove(int(outside.x), int(outside.y), 0);
        sync_bar(2, modifiers[row]);
        ASSERT_TRUE(panel.inventory_dragging);
        if (row == 0) { bound = panel.inventory_dragging->item; }
        // Crossing either arrow en route to the quickbar must leave the drag on its source page.
        const auto before_bind = session.pending_commands.size();
        auto* arrow = doc->GetElementById(row == 1 ? "preview_inventory_next" : "preview_inventory_previous");
        ASSERT_TRUE(arrow);
        context->ProcessMouseMove(int(arrow->GetAbsoluteLeft()) + 12, int(arrow->GetAbsoluteTop()) + 12, 0);
        context->Update();
        ASSERT_TRUE(panel.inventory_dragging);
        EXPECT_EQ(panel.inventory_dragging->requested_page, -1);
        EXPECT_EQ(session.pending_commands.size(), before_bind);
        Rml::ElementList slots;
        doc->QuerySelectorAll(slots, "#play_quickbar button");
        ASSERT_EQ(slots.size(), 12u);
        auto* strip = doc->GetElementById("play_quickbar");
        const float left = slots.front()->GetAbsoluteLeft() - strip->GetAbsoluteLeft();
        const float right = strip->GetAbsoluteLeft() + strip->GetOffsetWidth() - slots.back()->GetAbsoluteLeft() - slots.back()->GetOffsetWidth();
        EXPECT_NEAR(left, right, 1);
        EXPECT_NEAR(slots.front()->GetAbsoluteLeft() + 18, hot.x, 1);
        if (row) {
            auto* label = doc->QuerySelector(".quickbar_modifier");
            ASSERT_TRUE(label && label->IsVisible());
            EXPECT_EQ(label->GetInnerRML(), bar.settings.row_labels[row]);
            EXPECT_LE(label->GetAbsoluteTop() + label->GetOffsetHeight(), strip->GetAbsoluteTop() + 1);
        }
        const Rml::Vector2f point{slots[row]->GetAbsoluteLeft() + 18, slots[row]->GetAbsoluteTop() + 19};
        context->ProcessMouseMove(int(point.x), int(point.y), 0);
        context->Update();
        const auto index = row * nw::server::quickbar_columns + row;
        release_play_inventory_on_map(panel, point, ground);
        context->ProcessMouseButtonUp(0, 0);
        EXPECT_FALSE(panel.pending_item || panel.inventory_dragging);
        ASSERT_EQ(session.pending_commands.size(), before_bind + 1);
        ASSERT_EQ(session.pending_commands.back().kind, Kind::bind_quickslot);
        EXPECT_EQ(session.pending_commands.back().target, bound);
        EXPECT_EQ(session.pending_commands.back().param0, int(index));
        sync_bar(2, modifiers[row]);
        EXPECT_EQ(bar.bindings[index].item, bound);
        EXPECT_TRUE(play_quickbar_key(panel, bar.settings.keys[row], modifiers[row]));
        EXPECT_EQ(session.pending_commands.size(), before_bind + 1);
        session.inventory->quick_items[index] = {bound, nw::server::item_action_use, 3};
    }
    session.inventory->quickbar_request = bar.request;
    session.inventory->icons.context.sequence = ++session.inventory->grid.context.sequence;
    sync_play_preview_inventory(panel);
    sync_bar(3);
    ASSERT_TRUE(doc->QuerySelector(".quickslot_count"));
    EXPECT_EQ(doc->QuerySelector(".quickslot_count")->GetInnerRML(), "3");
    doc->GetElementById("preview_inventory_previous")->Click();
    EXPECT_EQ(session.pending_commands.back().kind, Kind::inventory_page);
    EXPECT_EQ(session.pending_commands.back().param0, 0);
    doc->GetElementById("preview_inventory_next")->Click();
    EXPECT_EQ(session.pending_commands.back().kind, Kind::inventory_page);
    EXPECT_EQ(session.pending_commands.back().param0, 2);
    doc->GetElementById("preview_inventory_close")->Click();
    EXPECT_TRUE(doc->IsVisible());
    EXPECT_EQ(panel.live_inventory, nullptr);
    context->Update();
    EXPECT_FALSE(doc->GetElementById("preview_inventory")->IsVisible());
    EXPECT_TRUE(play_inventory_owns_pointer(panel, hot));

    // A finished dialogue stays in the session. Attacking afterward must
    // leave the bar available for the first potion in combat.
    using Status = nw::gameplay::ConversationStatus;
    session.active_conversation.emplace().status = uint8_t(Status::active);
    sync_bar(4);
    EXPECT_FALSE(bar.visible);
    EXPECT_FALSE(play_quickbar_key(panel, SDLK_F1, 0));
    session.active_conversation->status = uint8_t(Status::ended);
    const LiveActionRequest attack{.kind = Kind::attack_target, .target = {nw::ObjectID{98}, nw::ObjectType::creature, 1}};
    ASSERT_EQ(enqueue_live_actions(session, {&attack, 1}).enqueued, 1u);
    sync_bar(4);
    ASSERT_TRUE(bar.visible && doc->IsVisible());
    for (size_t row = 0; row < modifiers.size(); ++row) {
        const auto before_use = session.pending_commands.size();
        EXPECT_TRUE(play_quickbar_key(panel, bar.settings.keys[row], modifiers[row]));
        ASSERT_EQ(session.pending_commands.size(), before_use + 1);
        EXPECT_EQ(session.pending_commands.back().kind, Kind::use_item);
        EXPECT_EQ(session.pending_commands.back().target, bound);
    }
    const auto after_use = session.pending_commands.size();
    EXPECT_TRUE(play_quickbar_key(panel, SDLK_F1, SDL_KMOD_LSHIFT));
    EXPECT_FALSE(play_quickbar_key(panel, SDLK_F9, SDL_KMOD_RALT));
    EXPECT_EQ(session.pending_commands.size(), after_use);
    sync_bar(4, SDL_KMOD_RCTRL);
    ASSERT_TRUE(doc->QuerySelector("[data-quickslot='35']"));
    sync_bar(5, SDL_KMOD_LSHIFT);
    ASSERT_TRUE(doc->QuerySelector("[data-quickslot='12']"));
    EXPECT_NEAR(doc->QuerySelector("[data-quickslot='12']")->GetAbsoluteLeft() + 18, hot.x, 1);
    session.inventory->quick_items[0] = {bound, 1u << 4, 1};
    ++session.inventory->grid.context.sequence;
    sync_bar(6);
    context->ProcessMouseMove(int(hot.x), int(hot.y), 0);
    context->ProcessMouseButtonDown(0, 0);
    context->ProcessMouseButtonUp(0, 0);
    ASSERT_EQ(session.pending_commands.back().kind, Kind::equip_item);
    EXPECT_EQ(session.pending_commands.back().param0, 4);
    session.inventory->quick_items[0] = {bound, nw::server::item_action_stow, 1, 4};
    ++session.inventory->grid.context.sequence;
    sync_bar(7);
    EXPECT_TRUE(play_quickbar_key(panel, SDLK_F1, 0));
    EXPECT_EQ(session.pending_commands.back().kind, Kind::unequip_item);
    EXPECT_EQ(session.pending_commands.back().param0, 4);
    context->ProcessMouseMove(int(hot.x), int(hot.y), 0);
    context->ProcessMouseButtonDown(1, 0);
    context->ProcessMouseButtonUp(1, 0);
    EXPECT_EQ(session.pending_commands.back().kind, Kind::bind_quickslot);
    EXPECT_EQ(session.pending_commands.back().target, nw::ObjectHandle{});
    EXPECT_EQ(bar.bindings[0].item, nw::ObjectHandle{});
    ToolsetBackend backend;
    backend.bind_quickbar(bar, directory / "quickbar.json");
    ASSERT_TRUE(backend.execute_command("quickbar.auto_hide", {}, {.source = CommandSource::palette}).ok());
    EXPECT_EQ(bar.bindings[13].item, bound);
    const auto later = 8u;
    sync_bar(later);
    EXPECT_FALSE(doc->IsVisible());
    EXPECT_FALSE(quickbar_owns_pointer(panel, hot));
    sync_bar(later + 1, 0, {10, 659}); // Same edge, well outside the bar.
    EXPECT_FALSE(doc->IsVisible());
    sync_bar(later + 2, 0, hot);
    ASSERT_TRUE(doc->IsVisible());
    auto* strip = doc->GetElementById("play_quickbar");
    const auto top = strip->GetAbsoluteTop();
    sync_bar(later + 1000, 0, {hot.x, top - 4});
    EXPECT_TRUE(doc->IsVisible()); // Within the 8dp margin.
    sync_bar(later + 1100, 0, {hot.x, top - 16});
    EXPECT_TRUE(doc->IsVisible()); // During the hide delay.
    sync_bar(later + 2000, 0, {hot.x, top - 16});
    EXPECT_FALSE(doc->IsVisible());
    // No visible palette pass between resizing and hovering the new bounds.
    context->SetDimensions({3841, 2028});
    context->SetDensityIndependentPixelRatio(1.85f);
    sync_play_quickbar(panel, &session, hot, 0, later + 2001, false);
    EXPECT_FALSE(bar.visible);
    sync_bar(later + 2002, 0, {1920, 1970});
    EXPECT_TRUE(bar.visible);
    sync_bar(later + 3000);
    ASSERT_FALSE(bar.visible);
    ASSERT_TRUE(backend.live_console_execute("quickbar.auto_hide").ok());
    sync_bar(later + 3001);
    EXPECT_TRUE(bar.visible);
    EXPECT_EQ(bar.bindings[13].item, bound);
    session.controlled_actor = nw::ObjectHandle{};
    sync_bar(later + 3002);
    EXPECT_EQ(bar.request, 0);
    EXPECT_FALSE(play_quickbar_key(panel, SDLK_F1, 0));
}

TEST_F(ClientRmlRuntime, LiveInventoryQuickbarInDetachedPreview)
{
    using namespace nw::toolset;
    auto* module = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module && module->get_area(0));
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {960, 660}));
    ASSERT_TRUE(runtime.create_overlay_contexts({960, 660}));
    auto* context = runtime.contexts().palette;
    PlayPreviewState panel;
    auto* doc = runtime.load_document(*context, {nw::Resref{"ui/preview_inventory"}, nw::ResourceType::rml});
    ASSERT_TRUE(doc);
    panel.inventory_document = doc;
    const auto start = start_toolset_preview(panel.session, {.area = module->get_area(0)->handle(), .actor = nw::Resource{nw::Resref{"pl_agent_001"}, nw::ResourceType::utc}, .spawn_position = module->entry_position});
    ASSERT_TRUE(start.ok()) << start.diagnostic;
    auto& objects = nw::kernel::objects();
    auto* hero = objects.get<nw::Creature>(start.actor);
    auto* belt = objects.load<nw::Item>("x2_it_mbelt001");
    ASSERT_TRUE(hero && belt && hero->inventory().add_item(belt));
    auto& bar = panel.quickbar;
    load_quickbar_settings(bar.settings, source / "tools/client/ui/quickbar.json", {});
    ToolsetBackend backend;
    backend.bind_quickbar(bar, directory / "quickbar.json");
    ASSERT_TRUE(backend.execute_command("quickbar.auto_hide", {}, {.play_preview_active = true}).ok());
    bar.settings.edge = "left";
    sync_play_quickbar(panel, nullptr, {100, 100}, 0, 1, false);
    EXPECT_FALSE(doc->IsVisible());
    // The vertical layout must reveal on the first hover, including when
    // there has never been a visible frame from which to save a rectangle.
    sync_play_quickbar(panel, nullptr, {30, 330}, 0, 2, false);
    EXPECT_TRUE(doc->IsVisible());
    context->Update();
    auto* first = doc->QuerySelector(".quickslot");
    ASSERT_TRUE(first);
    const auto first_top = first->GetAbsoluteTop();
    panel.inventory_actor = start.actor;
    bar.bindings[20].item = belt->handle();
    bar.revision = UINT64_MAX;
    // Shift+F9 uses the ninth slot of the second row, leaving the pack closed.
    for (const auto action : {PreviewItemAction::equip, PreviewItemAction::unequip}) {
        sync_play_preview_inventory(panel);
        sync_play_quickbar(panel, nullptr, {100, 100}, SDL_KMOD_RSHIFT, 2, false);
        context->Update();
        ASSERT_TRUE(doc->IsVisible());
        EXPECT_FALSE(doc->GetElementById("preview_inventory")->IsVisible());
        auto* slot = doc->QuerySelector("[data-quickslot='20']");
        ASSERT_TRUE(slot && slot->IsVisible());
        EXPECT_LT(slot->GetAbsoluteLeft(), 60);
        auto* label = doc->QuerySelector(".quickbar_modifier");
        ASSERT_TRUE(label && label->IsVisible());
        EXPECT_GE(label->GetAbsoluteLeft(), slot->GetAbsoluteLeft() + slot->GetOffsetWidth());
        EXPECT_NEAR(doc->QuerySelector(".quickslot")->GetAbsoluteTop(), first_top, 1);
        EXPECT_TRUE(play_quickbar_key(panel, SDLK_F9, SDL_KMOD_RSHIFT));
        ASSERT_TRUE(panel.pending_item);
        EXPECT_EQ(panel.pending_item->action, action);
        EXPECT_EQ(panel.pending_item->slot, static_cast<int>(nw::EquipIndex::belt));
        PreviewInputSample sample;
        ASSERT_TRUE(set_preview_item_action(sample, *panel.pending_item));
        panel.pending_item.reset();
        const auto result = tick_toolset_preview(panel.session, {&sample, 1}, panel.spatial_rows, panel.locomotion_rows);
        ASSERT_TRUE(result.action_result.changed);
    }
    EXPECT_TRUE(hero->inventory().has_item(belt));
    reset_play_quickbar(panel);
    EXPECT_FALSE(doc->IsVisible());
    EXPECT_EQ(bar.bindings[20].item, nw::ObjectHandle{});
    stop_toolset_preview(panel.session);
}

TEST_F(ClientRmlRuntime, LiveInventoryQuickbarOverrides)
{
    using namespace nw::toolset;
    QuickbarSettings layout;
    const auto defaults = source / "tools/client/ui/quickbar.json";
    const auto override_file = directory / "quickbar.json";
    std::ofstream{override_file} << R"({"keys":["1","2"],"rows":["None","Alt"],"preview_modifier":"Ctrl","preview_exit_key":"F11","edge":"left","auto_hide":true,"hide_ms":10})";
    load_quickbar_settings(layout, defaults, override_file);
    EXPECT_EQ(layout.keys, (std::vector<uint32_t>{SDLK_1, SDLK_2}));
    EXPECT_EQ(layout.modifiers, (std::vector<uint16_t>{0, SDL_KMOD_ALT}));
    EXPECT_TRUE(layout.auto_hide);
    EXPECT_EQ(layout.edge, "left");
    EXPECT_EQ(layout.hide_ms, 10);
    EXPECT_TRUE(preview_shortcut_modifier(layout, SDL_KMOD_RCTRL));
    EXPECT_EQ(layout.preview_exit_key, SDLK_F11);
    std::ofstream{override_file} << R"({"enabled":false,"keys":["F1","F1"]})";
    load_quickbar_settings(layout, defaults, override_file);
    EXPECT_TRUE(layout.enabled);
    EXPECT_EQ(layout.keys.size(), 12u);
}

TEST_F(ClientRmlRuntime, QuickbarAutoHideCommandPreservesOverridesAndRejectsInvalidChanges)
{
    using namespace nw::toolset;
    const auto defaults = source / "tools/client/ui/quickbar.json";
    const auto path = directory / "quickbar.json";
    PlayQuickbar bar;
    load_quickbar_settings(bar.settings, defaults, path);
    ToolsetBackend backend;
    backend.bind_quickbar(bar, path);
    const auto commands = backend.list_commands("quickbar.auto_hide");
    ASSERT_EQ(commands.size(), 1u);
    ASSERT_FALSE(bar.settings.auto_hide);
    ASSERT_TRUE(backend.execute_command(commands.front().id, {}, {.source = CommandSource::palette}).ok());
    EXPECT_TRUE(bar.settings.auto_hide);
    EXPECT_EQ(nlohmann::json::parse(std::ifstream{path}), nlohmann::json::parse(R"({"auto_hide":true})"));
    QuickbarSettings reloaded;
    load_quickbar_settings(reloaded, defaults, path);
    EXPECT_TRUE(reloaded.auto_hide);
    std::ofstream{path} << R"({"auto_hide":true,"keys":["1","2"],"mod_data":{"color":"blue"}})";
    ASSERT_TRUE(backend.live_console_execute("quickbar.auto_hide").ok());
    EXPECT_FALSE(bar.settings.auto_hide);
    load_quickbar_settings(reloaded, defaults, path);
    EXPECT_FALSE(reloaded.auto_hide);
    EXPECT_EQ(reloaded.keys, (std::vector<uint32_t>{SDLK_1, SDLK_2}));
    EXPECT_EQ(nlohmann::json::parse(std::ifstream{path})["mod_data"]["color"], "blue");
    EXPECT_EQ(backend.live_console_execute("quickbar.auto_hide true").status, CommandStatus::rejected);
    EXPECT_FALSE(bar.settings.auto_hide);
    for (auto invalid : {"{", "[]", R"({"auto_hide":"yes"})", R"({"keys":["F1","F1"]})"}) {
        std::ofstream{path} << invalid;
        EXPECT_EQ(backend.console_execute("quickbar.auto_hide", {}).status, CommandStatus::failed);
        EXPECT_FALSE(bar.settings.auto_hide);
        std::string original;
        std::getline(std::ifstream{path}, original);
        EXPECT_EQ(original, invalid);
    }
    // A regular file cannot contain the override file.
    EXPECT_FALSE(toggle_quickbar_auto_hide(bar, path / "quickbar.json"));
    EXPECT_FALSE(bar.settings.auto_hide);
}

TEST_F(ClientRmlRuntime, DeathOffersWaitAndRespawnUntilTheServerRevivesThePlayer)
{
    using namespace nw::toolset;
    using Kind = nw::server::SimCommandKind;
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {960, 660}));
    auto* context = runtime.contexts().toolset;
    auto* doc = runtime.load_document(*context, {nw::Resref{"ui/live_play_hud"}, nw::ResourceType::rml});
    ASSERT_NE(doc, nullptr);
    LivePlayHudView view{.document = doc};
    LivePlayHudState hud;
    LivePlaySession session;
    session.phase = LiveSessionPhase::ready;
    session.area_view.emplace();
    session.world = 9;
    const nw::ObjectHandle hero{nw::ObjectID{91}, nw::ObjectType::creature, 2};
    session.controlled_actor = hero;
    LivePlayHudListener listener{session, hud, view};
    context->AddEventListener("click", &listener);
    const auto detach = create_scope_exit([&] { context->RemoveEventListener("click", &listener); });
    auto refresh = [&] {
        sync_live_play_hud_state(session, hud);
        sync_live_play_hud_document(view, hud, true);
        context->Update();
    };
    auto pose = [&](uint64_t tick, int hp) {
        nw::server::SimPoseFrame frame{.world = session.world, .tick = tick};
        frame.actors.push_back({.actor = hero, .hp_current = hp, .hp_max = 20});
        if (!hp) { frame.actors.back().pose_flags = nw::server::pose_flag_dead; }
        ASSERT_EQ(apply_live_pose_frames(session, {&frame, 1}, double(tick) / 60.0).applied, 1u);
        refresh();
    };
    auto click = [&](const char* id) {
        auto* button = doc->GetElementById(id);
        ASSERT_TRUE(button && button->IsVisible());
        auto point = button->GetAbsoluteOffset(Rml::BoxArea::Border);
        point.x += button->GetOffsetWidth() * 0.5f;
        point.y += button->GetOffsetHeight() * 0.5f;
        ASSERT_TRUE(live_play_hud_contains_point(view, point));
        context->ProcessMouseMove(int(point.x), int(point.y), 0);
        context->ProcessMouseButtonDown(0, 0);
        context->ProcessMouseButtonUp(0, 0);
        refresh();
    };
    const LiveActionRequest respawn{.kind = Kind::respawn};
    const LiveActionRequest move{.kind = Kind::move_to, .point = {1, 2, 0}};
    auto* panel = doc->GetElementById("live_hud_death");
    ASSERT_NE(panel, nullptr);
    pose(1, 20);
    EXPECT_EQ(enqueue_live_actions(session, {&respawn, 1}).enqueued, 0u);
    ASSERT_EQ(enqueue_live_actions(session, {&move, 1}).enqueued, 1u);
    pose(2, 0);
    EXPECT_TRUE(hud.defeated);
    EXPECT_TRUE(session.pending_commands.empty());
    EXPECT_FALSE(panel->IsVisible());
    EXPECT_EQ(enqueue_live_actions(session, {&move, 1}).enqueued, 0u);
    pose(202, 0);
    ASSERT_TRUE(panel->IsVisible());
    EXPECT_NEAR(panel->GetAbsoluteOffset(Rml::BoxArea::Border).x + panel->GetOffsetWidth() / 2, 480, 1);
    click("live_hud_wait");
    EXPECT_EQ(session.respawn, LiveRespawnState::waiting);
    EXPECT_TRUE(session.pending_commands.empty());
    EXPECT_FALSE(doc->GetElementById("live_hud_wait")->IsVisible());
    pose(203, 5);
    EXPECT_FALSE(panel->IsVisible());
    EXPECT_EQ(session.respawn, LiveRespawnState::ready);

    pose(204, 0);
    pose(404, 0);
    click("live_hud_wait");
    click("live_hud_respawn");
    EXPECT_EQ(session.respawn, LiveRespawnState::pending);
    EXPECT_EQ(enqueue_live_actions(session, {&respawn, 1}).enqueued, 0u);
    ASSERT_EQ(session.pending_commands.size(), 1u);
    EXPECT_EQ(session.pending_commands.front().kind, Kind::respawn);
    EXPECT_EQ(session.pending_commands.front().actor, hero);
    session.pending_commands.clear();
    nw::server::SimEventBatch batch{.world = session.world, .tick = 405};
    batch.events.push_back({.source = hero, .value0 = int(Kind::respawn), .kind = nw::server::SimEventKind::command_rejected});
    ASSERT_EQ(apply_live_event_batches(session, {&batch, 1}).applied, 1u);
    refresh();
    EXPECT_TRUE(doc->GetElementById("live_hud_death_error")->IsVisible());
    click("live_hud_respawn");
    EXPECT_EQ(session.respawn, LiveRespawnState::pending);
    pose(406, 20);
    EXPECT_FALSE(panel->IsVisible());
    EXPECT_FALSE(hud.defeated);
    EXPECT_EQ(session.actors.front().history_count, 1u);
    EXPECT_EQ(enqueue_live_actions(session, {&move, 1}).enqueued, 1u);
}

TEST_F(ClientRmlRuntime, CombatReadoutShowsServerResultsAndNeverCapturesWorldClicks)
{
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {960, 660}));
    auto* context = runtime.contexts().toolset;
    auto* doc = runtime.load_document(*context, {nw::Resref{"ui/live_play_hud"}, nw::ResourceType::rml});
    ASSERT_NE(doc, nullptr);
    nw::toolset::LivePlayHudView view{.document = doc};
    nw::toolset::LivePlayHudState hud;
    hud.has_vitals = true;
    hud.hp_current = 17;
    hud.hp_max = 20;
    hud.opponent_hp = 3;
    hud.opponent_max = 7;
    hud.outcomes[0] = {.value0 = 4, .value1 = 2, .kind = nw::server::SimEventKind::attack_resolved};
    sync_live_play_hud_document(view, hud, true);
    context->Update();
    auto* panel = doc->GetElementById("live_hud_combat");
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(panel->IsVisible());
    EXPECT_NE(panel->GetInnerRML().find("17 / 20"), std::string::npos);
    EXPECT_NE(panel->GetInnerRML().find("3 / 7"), std::string::npos);
    EXPECT_NE(panel->GetInnerRML().find("You hit for 4"), std::string::npos);
    EXPECT_NE(panel->GetInnerRML().find("[I] Inventory"), std::string::npos);
    EXPECT_FALSE(live_play_hud_contains_point(view, {80, 600}));
    auto* layer = doc->GetElementById("live_hud_damage");
    ASSERT_NE(layer, nullptr);
    std::array<nw::toolset::LiveDamageNumber, 2> damage{{{{420, 300}, 0.0f, 12, false, true}, {{180, 280}, 0.8f, 3, true, false}}};
    sync_live_play_hud_document(view, hud, true, 60, 0, damage);
    context->Update();
    ASSERT_EQ(layer->GetNumChildren(), 2);
    auto* number = layer->GetChild(0);
    EXPECT_TRUE(number->IsClassSet("critical"));
    EXPECT_EQ(number->GetInnerRML(), "12");
    EXPECT_TRUE(layer->GetChild(1)->IsClassSet("incoming"));
    const auto pos = number->GetAbsoluteOffset(Rml::BoxArea::Border);
    EXPECT_NEAR(pos.x + number->GetOffsetWidth() / 2, 480.0f, 1.0f);
    EXPECT_FALSE(live_play_hud_contains_point(view, {480, 280}));
    damage[0].pixel.y -= 20;
    sync_live_play_hud_document(view, hud, true, 60, 0, damage);
    context->Update();
    EXPECT_EQ(number, layer->GetChild(0));
    EXPECT_NEAR(number->GetAbsoluteOffset(Rml::BoxArea::Border).y, pos.y - 20, 1.0f);
    sync_live_play_hud_document(view, hud, true);
    EXPECT_EQ(layer->GetNumChildren(), 0);
    hud.journal_open = true;
    ++hud.revision;
    sync_live_play_hud_document(view, hud, true);
    context->Update();
    EXPECT_FALSE(panel->IsVisible());
}

TEST_F(ClientRmlRuntime, LiveDialogueAndHistoryLeaveRoomForTheTerminal)
{
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {960, 660}));
    auto* context = runtime.contexts().toolset;
    auto* doc = runtime.load_document(*context, {nw::Resref{"ui/live_play_hud"}, nw::ResourceType::rml});
    ASSERT_NE(doc, nullptr);
    nw::toolset::LivePlayHudView view{.document = doc};
    nw::toolset::LivePlayHudState hud;
    hud.conversation_visible = true;
    hud.speaker_tag = "Gate scout";
    hud.entry_text = "Do you know the signal?";
    hud.replies = {{.reply_index = 0, .text = "Teach me."}};
    const auto layout = [&](int left, int bottom) {
        sync_live_play_hud_document(view, hud, true, left, bottom);
        context->Update();
    };

    layout(0, 0);
    EXPECT_TRUE(live_play_hud_contains_point(view, {480, 650}));
    // Opening the terminal and the DM sidebar leaves the turn unchanged.
    layout(200, 240);
    EXPECT_FALSE(live_play_hud_contains_point(view, {480, 650}));
    EXPECT_FALSE(live_play_hud_contains_point(view, {100, 410}));
    EXPECT_TRUE(live_play_hud_contains_point(view, {480, 410}));
    hud.history.push_back({"Gate scout", hud.entry_text, false});
    ++hud.revision;
    layout(0, 180);
    EXPECT_TRUE(live_play_hud_contains_point(view, {100, 470}));
    EXPECT_FALSE(live_play_hud_contains_point(view, {480, 490}));
    layout(0, 0);
    EXPECT_TRUE(live_play_hud_contains_point(view, {480, 650}));
}

TEST_F(ClientRmlRuntime, LiveDialogueWrapsMixedScriptsAndReusesTextures)
{
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {960, 660}));
    auto* context = runtime.contexts().toolset;
    auto* doc = runtime.load_document(*context, {nw::Resref{"ui/live_play_hud"}, nw::ResourceType::rml});
    ASSERT_NE(doc, nullptr);
    nw::toolset::LivePlayHudView view{.document = doc};
    nw::toolset::LivePlayHudState hud;
    hud.conversation_visible = true;
    hud.can_select_reply = true;
    hud.speaker_tag = "城门守卫";
    hud.entry_text = "还没听见巡逻队的哨声。你知道今晚的暗号吗？";
    hud.replies = {{.reply_index = 0, .text = "متى تعود الدورية رقم 12؟", .tag = "الحرس", .locked_reason = "تعلّم الإشارة أولاً"},
        {.reply_index = 2, .text = "学习暗号 <button id=\"injected\">"}};
    auto render = [&] {
        ++hud.conversation_revision;
        ++hud.revision;
        sync_live_play_hud_document(view, hud, true);
        for (int i = 0; i < 3; ++i) {
            context->Update();
            context->Render();
        }
    };
    render();
    EXPECT_EQ(doc->GetElementById("injected"), nullptr);
    auto* speaker = doc->GetElementById("live_hud_speaker");
    auto* entry = doc->GetElementById("live_hud_entry_text");
    auto* replies = doc->GetElementById("live_hud_replies");
    ASSERT_NE(speaker, nullptr);
    ASSERT_NE(entry, nullptr);
    ASSERT_NE(replies, nullptr);

    ASSERT_EQ(replies->GetNumChildren(), 2);
    if (nw::toolset::needs_dialogue_layout(hud.speaker_tag)) {
        EXPECT_GT(speaker->GetOffsetWidth(), 40.0f);
        Rml::ElementList paragraphs;
        doc->GetElementsByTagName(paragraphs, "dialogue-text");
        EXPECT_EQ(paragraphs.size(), 6u);
        for (auto* paragraph : paragraphs) {
            EXPECT_GT(paragraph->GetOffsetWidth(), 0.0f);
        }
        EXPECT_TRUE(replies->GetChild(0)->IsClassSet("rtl"));
        EXPECT_FALSE(replies->GetChild(1)->IsClassSet("rtl"));
    }
    EXPECT_TRUE(replies->GetChild(0)->IsPseudoClassSet("disabled"));
    EXPECT_FALSE(replies->GetChild(1)->IsPseudoClassSet("disabled"));
    EXPECT_EQ(replies->GetChild(1)->GetAttribute<int>("data-reply", -1), 2);
    const auto short_height = entry->GetOffsetHeight();
    EXPECT_GT(short_height, 0);
    const size_t textures = renderer.textures;
    EXPECT_GT(textures, 0u);
    ++hud.revision; // Unrelated HUD update
    sync_live_play_hud_document(view, hud, true);
    context->Update();
    context->Render();
    EXPECT_EQ(renderer.textures, textures);
    for (int i = 0; i < 5; ++i) {
        hud.entry_text += hud.entry_text;
    }
    render();
    EXPECT_GT(entry->GetOffsetHeight(), short_height);
    auto* turn = doc->GetElementById("live_hud_turn");
    ASSERT_NE(turn, nullptr);
    ASSERT_GT(turn->GetScrollHeight(), turn->GetClientHeight());
    turn->SetScrollTop(turn->GetScrollHeight());
    ++hud.revision;
    sync_live_play_hud_document(view, hud, true);
    context->Update();
    context->Render();
    EXPECT_GT(turn->GetScrollTop(), 0.0f);
    hud.entry_text += "再见。";
    render();
    EXPECT_EQ(turn->GetScrollTop(), 0.0f);

    nw::toolset::LivePlaySession session;
    for (int i = 0; i < 10; ++i) {
        session.dialogue_history.push_back({hud.speaker_tag, "请等一下。", false});
        session.dialogue_history.push_back({"You", "أنتظر <button id=\"injected\">", true});
    }
    session.dialogue_history.push_back({"Gate scout", "Hail, traveler.", false});
    session.dialogue_history.push_back({"You", "Greetings.", true});
    ASSERT_TRUE(toggle_live_play_hud_history(session, hud));
    sync_live_play_hud_document(view, hud, true);
    context->Update();
    context->Render();
    sync_live_play_hud_document(view, hud, true);
    context->Update();
    context->Render();
    auto* history = doc->GetElementById("live_hud_history");
    ASSERT_NE(history, nullptr);
    ASSERT_EQ(history->GetNumChildren(), 22);
    auto* first = history->GetChild(20);
    auto* second = history->GetChild(21);
    EXPECT_GE(second->GetOffsetTop(), first->GetOffsetTop() + first->GetOffsetHeight());
    EXPECT_EQ(doc->GetElementById("injected"), nullptr);
    EXPECT_GT(history->GetScrollTop(), 0);
    EXPECT_NEAR(history->GetScrollTop() + history->GetClientHeight(), history->GetScrollHeight(), 2.0f);
    EXPECT_FALSE(turn->IsVisible());
    EXPECT_FALSE(toggle_live_play_hud_history(session, hud));
    sync_live_play_hud_document(view, hud, true);
    context->Update();
    EXPECT_TRUE(turn->IsVisible());
    EXPECT_EQ(history->GetNumChildren(), 0);
}

TEST_F(ClientRmlRuntime, OwnsActualPackageFontsAndThreeContextRolesUntilExplicitShutdown)
{
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {1200, 700}));
    const auto& contexts = runtime.contexts();
    ASSERT_NE(contexts.toolset, nullptr);
    EXPECT_EQ(Rml::GetNumContexts(), 1);
    contexts.toolset->SetDensityIndependentPixelRatio(1.25f);
    ASSERT_TRUE(runtime.create_overlay_contexts({1200, 700}));
    ASSERT_NE(contexts.fps, nullptr);
    ASSERT_NE(contexts.palette, nullptr);
    EXPECT_EQ(Rml::GetNumContexts(), 3);
    EXPECT_EQ(contexts.toolset, Rml::GetContext("toolset"));
    EXPECT_EQ(contexts.fps, Rml::GetContext("viewer_fps"));
    EXPECT_EQ(contexts.palette, Rml::GetContext("command_palette"));
    EXPECT_FLOAT_EQ(contexts.fps->GetDensityIndependentPixelRatio(), 1.25f);
    EXPECT_FLOAT_EQ(contexts.palette->GetDensityIndependentPixelRatio(), 1.25f);
    auto* panel = runtime.load_document(*contexts.toolset, {nw::Resref{"ui/panel"}, nw::ResourceType::rml});
    ASSERT_NE(panel, nullptr);
    auto button = panel->CreateElement("button");
    auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(button.get());
    ASSERT_NE(control, nullptr);
    control->SetDisabled(true);
    EXPECT_TRUE(control->IsDisabled());
    EXPECT_TRUE(control->IsPseudoClassSet("disabled"));
    button.reset();
    panel->Show();
    contexts.toolset->Update();
    contexts.toolset->Render();
    auto* modals = runtime.load_document(*contexts.palette, {nw::Resref{"ui/command_modals"}, nw::ResourceType::rml});
    ASSERT_NE(modals, nullptr);
    EXPECT_EQ(runtime.load_document(*contexts.toolset, {nw::Resref{"ui/missing"}, nw::ResourceType::rml}), nullptr);
    runtime.release_render_resources();
    runtime.shutdown();
    EXPECT_EQ(contexts.toolset, nullptr);
    EXPECT_EQ(contexts.fps, nullptr);
    EXPECT_EQ(contexts.palette, nullptr);
    EXPECT_EQ(Rml::GetRenderInterface(), nullptr);
    EXPECT_EQ(Rml::GetFileInterface(), nullptr);
    EXPECT_EQ(Rml::GetSystemInterface(), nullptr);
    runtime.shutdown();
}

TEST_F(ClientRmlRuntime, FailedFontAcquisitionCannotLeaveSdkInterfacesBorrowingADeadOwner)
{
    // Before the fix the missing-font path initializes Rml but leaves no font
    // buffers or contexts. This fallback keeps that failing characterization
    // isolated from later suites without using the expired file interface.
    const auto fallback = create_scope_exit([] {
        if (Rml::GetFileInterface()) { Rml::Shutdown(); }
    });
    {
        nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
        EXPECT_FALSE(runtime.initialize(system, renderer, directory / "missing-fonts", {1200, 700}));
    }
    EXPECT_EQ(Rml::GetFileInterface(), nullptr);
    EXPECT_EQ(Rml::GetRenderInterface(), nullptr);
    EXPECT_EQ(Rml::GetSystemInterface(), nullptr);
}

TEST_F(ClientRmlRuntime, EveryMissingFontAndAnEmptyFileUnwindOtherLiveFontBuffers)
{
    for (const auto* filename : {"Inter-Regular.ttf", "Inter-Medium.ttf", "Inter-SemiBold.ttf", "Inter-Bold.ttf", "Cousine-Regular.ttf"}) {
        SCOPED_TRACE(filename);
        const auto path = directory / "fonts" / filename;
        const auto backup = directory / filename;
        std::filesystem::rename(path, backup);
        const auto restore = create_scope_exit([&] { std::filesystem::rename(backup, path); });
        {
            nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
            EXPECT_FALSE(runtime.initialize(system, renderer, directory / "fonts", {1200, 700}));
            EXPECT_NE(Rml::GetFileInterface(), nullptr);
        }
        EXPECT_EQ(Rml::GetFileInterface(), nullptr);
        EXPECT_EQ(Rml::GetFontEngineInterface(), nullptr);
    }
    {
        std::ofstream empty{directory / "fonts/Inter-Regular.ttf", std::ios::binary | std::ios::trunc};
    }
    {
        nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
        EXPECT_FALSE(runtime.initialize(system, renderer, directory / "fonts", {1200, 700}));
    }
    EXPECT_EQ(Rml::GetFileInterface(), nullptr);
}

TEST_F(ClientRmlRuntime, InvalidPackagesAndDimensionsDoNotAcquireTheSdkSingleton)
{
    std::filesystem::create_directories(directory / "incomplete-ui");
    std::filesystem::copy_file(source / "tools/client/ui/panel.rml", directory / "incomplete-ui/panel.rml");
    for (const auto& path : {directory / "incomplete-ui", directory / "missing-ui"}) {
        SCOPED_TRACE(path.string());
        nw::toolset::ClientRmlRuntime runtime{path, nw::kernel::resman()};
        EXPECT_FALSE(runtime.initialize(system, renderer, directory / "fonts", {1200, 700}));
        EXPECT_EQ(Rml::GetFileInterface(), nullptr);
        EXPECT_EQ(Rml::GetRenderInterface(), nullptr);
    }
    nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
    EXPECT_FALSE(runtime.create_overlay_contexts({1200, 700}));
    EXPECT_FALSE(runtime.initialize(system, renderer, directory / "fonts", {0, 700}));
    EXPECT_FALSE(runtime.initialize(system, renderer, directory / "fonts", {1200, -1}));
    EXPECT_EQ(Rml::GetFileInterface(), nullptr);
}

TEST_F(ClientRmlRuntime, PrimaryAndPartiallyCreatedOverlaysUnwindAutomatically)
{
    for (const auto* conflicting_name : {"", "viewer_fps", "command_palette"}) {
        SCOPED_TRACE(conflicting_name);
        {
            nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
            ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {1200, 700}));
            if (conflicting_name[0]) {
                ASSERT_NE(Rml::CreateContext(conflicting_name, {1200, 700}), nullptr);
                EXPECT_FALSE(runtime.create_overlay_contexts({1200, 700}));
                EXPECT_EQ(Rml::GetNumContexts(), conflicting_name == std::string_view{"viewer_fps"} ? 2 : 3);
            }
        }
        EXPECT_EQ(Rml::GetFileInterface(), nullptr);
        EXPECT_EQ(Rml::GetRenderInterface(), nullptr);
        EXPECT_EQ(Rml::GetSystemInterface(), nullptr);
        // A fresh owner must be able to acquire the same SDK/context identities.
        nw::toolset::ClientRmlRuntime fresh{source / "tools/client/ui", nw::kernel::resman()};
        ASSERT_TRUE(fresh.initialize(system, renderer, directory / "fonts", {1200, 700}));
        EXPECT_TRUE(fresh.create_overlay_contexts({1200, 700}));
    }
}

TEST_F(ClientRmlRuntime, AutomaticShutdownReleasesRenderedGeometryAndRejectsRepeatedAcquisition)
{
    {
        nw::toolset::ClientRmlRuntime runtime{source / "tools/client/ui", nw::kernel::resman()};
        ASSERT_TRUE(runtime.initialize(system, renderer, directory / "fonts", {1200, 700}));
        auto* primary = runtime.contexts().toolset;
        EXPECT_FALSE(runtime.initialize(system, renderer, directory / "fonts", {1200, 700}));
        EXPECT_EQ(runtime.contexts().toolset, primary);
        EXPECT_FALSE(runtime.create_overlay_contexts({0, 700}));
        ASSERT_TRUE(runtime.create_overlay_contexts({1200, 700}));
        EXPECT_FALSE(runtime.create_overlay_contexts({1200, 700}));
        EXPECT_EQ(Rml::GetNumContexts(), 3);
        auto* document = runtime.load_document(*primary, {nw::Resref{"ui/panel"}, nw::ResourceType::rml});
        ASSERT_NE(document, nullptr);
        document->GetElementById("workspace_content")->SetInnerRML("<p>Automatic font and geometry lifetime</p>");
        document->Show();
        primary->Update();
        primary->Render();
        EXPECT_GT(renderer.compiled, 0);
    }
    EXPECT_EQ(renderer.released, renderer.compiled);
    EXPECT_EQ(Rml::GetFontEngineInterface(), nullptr);
    EXPECT_EQ(Rml::GetFileInterface(), nullptr);
}
