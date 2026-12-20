#include <gtest/gtest.h>

#include "client_input_routes.hpp"
#include "live_play_hud.hpp"
#include "live_session.hpp"

#include <nw/gameplay/conversation.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_world.hpp>
#include <nw/smalls/runtime.hpp>

#ifdef ROLLNW_TEST_HAS_SCENE
#include "gameplay_module.hpp"
#include "live_play_runtime.hpp"

#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#endif

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace nw::toolset {
namespace {

ObjectHandle make_handle(uint32_t id, ObjectType type, uint16_t version = 1) noexcept
{
    ObjectHandle h{};
    h.id = static_cast<ObjectID>(id);
    h.type = type;
    h.version = version;
    return h;
}

TEST(LivePlayClientTest, PlayerRoleInputRoutingMapsToPcWithoutEditorFallback)
{
    const ClientInputMap player_map = client_input_map(ClientControlRole::player, false);
    ASSERT_EQ(player_map, ClientInputMap::pc);
    EXPECT_EQ(client_input_map(ClientControlRole::player, true), ClientInputMap::pc);

    // 1. Live world ready: held, world pointer, and gamepad route to PC.
    const std::array<ClientInputFacts, 5> facts{
        ClientInputFacts{
            .category = ClientInputCategory::held,
            .edge = ClientInputEdge::none,
            .map = player_map,
            .target = ClientInputTarget::world,
            .world_available = true,
        },
        ClientInputFacts{
            .category = ClientInputCategory::pointer,
            .edge = ClientInputEdge::down,
            .map = player_map,
            .target = ClientInputTarget::world,
            .world_available = true,
        },
        ClientInputFacts{
            .category = ClientInputCategory::gamepad,
            .edge = ClientInputEdge::down,
            .map = player_map,
            .target = ClientInputTarget::world,
            .world_available = true,
        },
        // 2. Live world not yet installed/ready: unavailable_world, NEVER editor fallback.
        ClientInputFacts{
            .category = ClientInputCategory::pointer,
            .edge = ClientInputEdge::down,
            .map = player_map,
            .target = ClientInputTarget::world,
            .world_available = false,
        },
        // 3. Conversation panel blocking world input: pointer/held eligibility suppressed.
        ClientInputFacts{
            .category = ClientInputCategory::held,
            .edge = ClientInputEdge::none,
            .map = player_map,
            .target = ClientInputTarget::world,
            .world_available = true,
            .world_input_blocked = true,
        },
    };
    std::array<ClientInputRoute, 5> routes{};
    ASSERT_TRUE(resolve_client_input_routes(facts, routes));

    EXPECT_EQ(routes[0].native, ClientNativeRecipient::pc);
    EXPECT_EQ(routes[0].disposition, ClientInputDisposition::native);
    EXPECT_TRUE(routes[0].sources.keyboard);
    EXPECT_TRUE(routes[0].sources.controller);
    EXPECT_TRUE(routes[0].sources.pointer);

    EXPECT_EQ(routes[1].native, ClientNativeRecipient::pc);
    EXPECT_EQ(routes[1].disposition, ClientInputDisposition::native);
    EXPECT_TRUE(routes[1].sources.pointer);

    EXPECT_EQ(routes[2].native, ClientNativeRecipient::pc);
    EXPECT_TRUE(routes[2].sources.controller);

    EXPECT_EQ(routes[3].native, ClientNativeRecipient::none);
    EXPECT_EQ(routes[3].disposition, ClientInputDisposition::unavailable_world);
    EXPECT_FALSE(routes[3].sources.pointer);

    EXPECT_FALSE(routes[4].sources.keyboard);
    EXPECT_FALSE(routes[4].sources.controller);
    EXPECT_FALSE(routes[4].sources.pointer);
}

TEST(LivePlayClientTest, DmRoleInputRoutingMapsToPcWithoutEditorFallback)
{
    const ClientInputMap dm_map = client_input_map(ClientControlRole::dm, false);
    ASSERT_EQ(dm_map, ClientInputMap::pc);
    EXPECT_EQ(client_input_map(ClientControlRole::dm, true), ClientInputMap::pc);

    const std::array<ClientInputFacts, 2> facts{
        ClientInputFacts{
            .category = ClientInputCategory::pointer,
            .edge = ClientInputEdge::down,
            .map = dm_map,
            .target = ClientInputTarget::world,
            .world_available = true,
        },
        ClientInputFacts{
            .category = ClientInputCategory::pointer,
            .edge = ClientInputEdge::down,
            .map = dm_map,
            .target = ClientInputTarget::world,
            .world_available = false,
        },
    };
    std::array<ClientInputRoute, 2> routes{};
    ASSERT_TRUE(resolve_client_input_routes(facts, routes));
    EXPECT_EQ(routes[0].native, ClientNativeRecipient::pc);
    EXPECT_TRUE(routes[0].sources.pointer);
    EXPECT_EQ(routes[1].native, ClientNativeRecipient::none);
    EXPECT_EQ(routes[1].disposition, ClientInputDisposition::unavailable_world);
}

TEST(LivePlayClientTest, DmHudStateSyncAndActions)
{
    const ObjectHandle dm_avatar = make_handle(10, ObjectType::creature);
    const ObjectHandle npc = make_handle(20, ObjectType::creature);
    const ObjectHandle area0 = make_handle(1, ObjectType::area);
    const ObjectHandle area1 = make_handle(2, ObjectType::area);

    // Player session: DM bar hidden and DM HUD helpers reject cleanly.
    LivePlaySession player_session;
    player_session.world = 100;
    player_session.phase = LiveSessionPhase::ready;
    player_session.role = server::SimSessionRole::player;
    player_session.controlled_actor = dm_avatar;
    LivePlayHudState hud;
    (void)sync_live_play_hud_state(player_session, hud, npc);
    EXPECT_FALSE(hud.is_dm);
    EXPECT_TRUE(hud.dm_areas.empty());
    EXPECT_EQ(hud.selected_target, ObjectHandle{});
    EXPECT_FALSE(dm_toggle_pause_live_play_hud(player_session));
    EXPECT_FALSE(dm_jump_area_live_play_hud(player_session, 0u));
    EXPECT_FALSE(dm_possess_selected_live_play_hud(player_session, npc));
    EXPECT_FALSE(dm_unpossess_live_play_hud(player_session));
    EXPECT_FALSE(dm_set_vitals_live_play_hud(player_session, npc, -1));

    // DM session: DM bar syncs areas, pause, possessing, and selected target vitals label.
    LivePlaySession dm_session;
    dm_session.world = 200;
    dm_session.phase = LiveSessionPhase::ready;
    dm_session.role = server::SimSessionRole::dm;
    dm_session.controlled_actor = dm_avatar;
    dm_session.area_handle = area0;
    dm_session.area_resref = "town_square";
    dm_session.current_area_slot = 0u;
    dm_session.paused = false;
    dm_session.possessing = true;
    dm_session.dm_areas = {
        LiveDmAreaEntry{.area_slot = 0u, .area_handle = area0, .area_resref = "town_square", .area_name = "Town Square", .area_document_id = 10u},
        LiveDmAreaEntry{.area_slot = 1u, .area_handle = area1, .area_resref = "crypt_01", .area_name = "Ancient Crypt", .area_document_id = 11u},
    };
    server::SimPoseFrame pose{
        .world = 200,
        .tick = 1,
        .area = area0,
        .flags = server::sim_pose_frame_flag_baseline,
        .actors = {
            server::SimPoseWireRow{.actor = npc, .position = {2.0f, 3.0f, 0.0f}, .hp_current = 15, .hp_max = 40},
        },
    };
    (void)apply_live_pose_frames(dm_session, std::span{&pose, 1}, 1.0);

    ASSERT_TRUE(sync_live_play_hud_state(dm_session, hud, npc));
    EXPECT_TRUE(hud.is_dm);
    EXPECT_FALSE(hud.paused);
    EXPECT_TRUE(hud.possessing);
    EXPECT_EQ(hud.current_area_slot, 0u);
    ASSERT_EQ(hud.dm_areas.size(), 2u);
    EXPECT_GT(hud.dm_areas_revision, 0u);
    EXPECT_FALSE(hud.dm_areas[0].is_current);
    EXPECT_EQ(hud.dm_areas[0].area_resref, "crypt_01");
    EXPECT_EQ(hud.dm_areas[0].area_name, "Ancient Crypt");
    EXPECT_TRUE(hud.dm_areas[1].is_current);
    EXPECT_EQ(hud.dm_areas[1].area_name, "Town Square");
    EXPECT_EQ(hud.selected_target, npc);
    EXPECT_EQ(hud.selected_target_label, "Actor #20 (15/40 HP)");

    // Invalid area slot, non-creature possess, invalid vitals are rejected.
    EXPECT_FALSE(dm_jump_area_live_play_hud(dm_session, 99u));
    EXPECT_FALSE(dm_possess_selected_live_play_hud(dm_session, make_handle(50, ObjectType::door)));
    EXPECT_FALSE(dm_set_vitals_live_play_hud(dm_session, npc, -2));

    // Valid DM HUD actions enqueue authoritative commands.
    EXPECT_TRUE(dm_toggle_pause_live_play_hud(dm_session));
    EXPECT_TRUE(dm_jump_area_live_play_hud(dm_session, 1u));
    EXPECT_TRUE(dm_possess_selected_live_play_hud(dm_session, npc));
    EXPECT_TRUE(dm_unpossess_live_play_hud(dm_session));
    EXPECT_TRUE(dm_set_vitals_live_play_hud(dm_session, npc, -1));
    EXPECT_TRUE(dm_set_vitals_live_play_hud(dm_session, npc, 0));

    std::array<server::SimCommandPacket, 2> packets{};
    ASSERT_EQ(drain_live_command_packets(dm_session, packets), 1u);
    ASSERT_EQ(packets[0].commands.size(), 6u);
    EXPECT_EQ(packets[0].commands[0].kind, server::SimCommandKind::dm_set_paused);
    EXPECT_EQ(packets[0].commands[0].param0, 1);
    EXPECT_EQ(packets[0].commands[1].kind, server::SimCommandKind::dm_jump_area);
    EXPECT_EQ(packets[0].commands[1].param0, 1);
    EXPECT_EQ(packets[0].commands[1].flags, server::sim_command_flag_auto_position);
    EXPECT_EQ(packets[0].commands[2].kind, server::SimCommandKind::dm_possess);
    EXPECT_EQ(packets[0].commands[2].target, npc);
    EXPECT_EQ(packets[0].commands[3].kind, server::SimCommandKind::dm_possess);
    EXPECT_EQ(packets[0].commands[3].target, ObjectHandle{});
    EXPECT_EQ(packets[0].commands[4].kind, server::SimCommandKind::dm_set_vitals);
    EXPECT_EQ(packets[0].commands[4].target, npc);
    EXPECT_EQ(packets[0].commands[4].param0, -1);
    EXPECT_EQ(packets[0].commands[5].kind, server::SimCommandKind::dm_set_vitals);
    EXPECT_EQ(packets[0].commands[5].target, npc);
    EXPECT_EQ(packets[0].commands[5].param0, 0);
}

TEST(LivePlayClientTest, ShowsLocalBakeProgressUntilConnectionAndAreaAreReady)
{
    LivePlaySession session;
    LivePlayHudState hud;
    session.phase = LiveSessionPhase::connecting;
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_TRUE(hud.loading);
    EXPECT_EQ(hud.status_badge, "Connecting...");
    const auto progress = "Preparing navigation… 120 / 604 areas checked, 56 baked.";
    EXPECT_TRUE(sync_live_play_hud_state(session, hud, ObjectHandle{}, progress));
    EXPECT_EQ(hud.status_badge, progress);
    EXPECT_FALSE(sync_live_play_hud_state(session, hud, ObjectHandle{}, progress));
    session.phase = LiveSessionPhase::dependencies;
    EXPECT_TRUE(sync_live_play_hud_state(session, hud, ObjectHandle{}, progress));
    EXPECT_TRUE(hud.loading);
    EXPECT_EQ(hud.status_badge, "Loading...");
    session.phase = LiveSessionPhase::ready;
    session.area_view.emplace();
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_FALSE(hud.loading);
    EXPECT_EQ(hud.status_badge, "Connected");
}

TEST(LivePlayClientTest, SyncLivePlayHudStateCoversVitalsResyncConversationAndJournal)
{
    LivePlaySession session;
    session.world = 1001;
    session.phase = LiveSessionPhase::ready;
    session.area_resref = "tavern_01";
    session.controlled_actor = make_handle(10, ObjectType::creature);
    session.area_handle = make_handle(1, ObjectType::area);

    LivePlayHudState hud;
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.area_resref, "tavern_01");
    EXPECT_FALSE(hud.has_vitals);
    EXPECT_EQ(hud.status_badge, "Loading Area...");
    const uint64_t rev_loading = hud.revision;
    EXPECT_GT(rev_loading, 0u);

    // Repeating sync with no changes must not bump revision.
    EXPECT_FALSE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.revision, rev_loading);

    // Populate area_view + controlled actor pose + NPC pose -> Connected + vitals.
    session.area_view.emplace();
    server::SimPoseFrame pose_frame{
        .world = 1001,
        .tick = 10,
        .area = session.area_handle,
        .flags = server::sim_pose_frame_flag_baseline,
        .actors = {
            server::SimPoseWireRow{
                .actor = session.controlled_actor,
                .position = {1.0f, 2.0f, 0.0f},
                .hp_current = 38,
                .hp_max = 50,
            },
            server::SimPoseWireRow{
                .actor = make_handle(11, ObjectType::creature),
                .position = {4.0f, 5.0f, 0.0f},
                .hp_current = 20,
                .hp_max = 20,
            },
        },
    };
    (void)apply_live_pose_frames(session, std::span{&pose_frame, 1}, 1.0);

    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_TRUE(hud.has_vitals);
    EXPECT_EQ(hud.hp_current, 38);
    EXPECT_EQ(hud.hp_max, 50);
    EXPECT_EQ(hud.actor_count, 2u);
    EXPECT_EQ(hud.status_badge, "Connected");

    // Resync badge overrides Connected when resync_in_progress is set.
    session.resync_in_progress = true;
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_TRUE(hud.resync_in_progress);
    EXPECT_EQ(hud.status_badge, "Resyncing...");
    session.resync_in_progress = false;

    // Active conversation as Controller: replies enabled and queue RNSC actions.
    const ObjectHandle speaker = make_handle(20, ObjectType::creature);
    server::SimConversationSnapshot ctrl_conv{
        .world = 1001,
        .tick = 15,
        .conversation_id = 7,
        .listener = session.controlled_actor,
        .speaker = speaker,
        .status = static_cast<uint8_t>(gameplay::ConversationStatus::active),
        .role = static_cast<uint8_t>(server::SimConversationRole::controller),
        .entry_text = "Welcome, adventurer.",
        .speaker_tag = "innkeeper",
        .replies = {
            server::SimConversationReplyRow{.reply_index = 0, .text = "Tell me rumors."},
            server::SimConversationReplyRow{.reply_index = 2, .text = "Farewell."},
        },
    };
    (void)apply_live_conversation_snapshots(session, std::span{&ctrl_conv, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_TRUE(hud.conversation_visible);
    EXPECT_EQ(hud.speaker_tag, "innkeeper");
    EXPECT_EQ(hud.conversation_role_badge, "Controller");
    EXPECT_TRUE(hud.can_select_reply);
    EXPECT_EQ(hud.entry_text, "Welcome, adventurer.");
    ASSERT_EQ(hud.replies.size(), 2u);
    EXPECT_EQ(hud.replies[1].reply_index, 2u);

    // Invalid reply index is rejected cleanly.
    EXPECT_FALSE(select_live_play_hud_reply(session, hud, 99u));
    // Valid reply index + abort enqueue commands.
    EXPECT_TRUE(select_live_play_hud_reply(session, hud, 2u));
    EXPECT_TRUE(abort_live_play_hud_conversation(session, hud));

    std::array<server::SimCommandPacket, 2> packets{};
    ASSERT_EQ(drain_live_command_packets(session, packets), 1u);
    ASSERT_EQ(packets[0].commands.size(), 2u);
    EXPECT_EQ(packets[0].commands[0].kind, server::SimCommandKind::select_conversation_reply);
    EXPECT_EQ(packets[0].commands[0].param0, 2);
    EXPECT_EQ(packets[0].commands[1].kind, server::SimCommandKind::abort_conversation);

    // Observer conversation: visible read-only; reply selection & abort rejected.
    server::SimConversationSnapshot obs_conv = ctrl_conv;
    obs_conv.tick = 16;
    obs_conv.role = static_cast<uint8_t>(server::SimConversationRole::observer);
    (void)apply_live_conversation_snapshots(session, std::span{&obs_conv, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_TRUE(hud.conversation_visible);
    EXPECT_EQ(hud.conversation_role_badge, "Observing");
    EXPECT_FALSE(hud.can_select_reply);
    EXPECT_FALSE(select_live_play_hud_reply(session, hud, 0u));
    EXPECT_FALSE(abort_live_play_hud_conversation(session, hud));
    EXPECT_EQ(drain_live_command_packets(session, packets), 0u);

    // Ended conversation hides panel.
    server::SimConversationSnapshot ended_conv = obs_conv;
    ended_conv.tick = 17;
    ended_conv.status = static_cast<uint8_t>(gameplay::ConversationStatus::ended);
    (void)apply_live_conversation_snapshots(session, std::span{&ended_conv, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_FALSE(hud.conversation_visible);
    EXPECT_TRUE(hud.replies.empty());

    // Journal snapshot & toggle.
    server::SimJournalSnapshot journal{
        .world = 1001,
        .tick = 20,
        .actor = session.controlled_actor,
        .flags = server::sim_journal_flag_baseline,
        .entries = {
            server::SimJournalEntryRow{
                .quest_tag = "q_goblins",
                .entry_id = 10,
                .xp_awarded = 250,
                .completed = false,
            },
            server::SimJournalEntryRow{
                .quest_tag = "q_intro",
                .entry_id = 50,
                .xp_awarded = 500,
                .completed = true,
            },
        },
    };
    (void)apply_live_journal_snapshots(session, std::span{&journal, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    ASSERT_EQ(hud.journal_entries.size(), 2u);
    EXPECT_EQ(hud.journal_entries[0].quest_tag, "q_goblins");
    EXPECT_EQ(hud.journal_entries[0].entry_id, 10u);
    EXPECT_FALSE(hud.journal_entries[0].completed);
    EXPECT_EQ(hud.journal_entries[1].quest_tag, "q_intro");
    EXPECT_TRUE(hud.journal_entries[1].completed);
    EXPECT_EQ(hud.journal_entries[1].xp_awarded, 500u);

    EXPECT_FALSE(hud.journal_open);
    const uint64_t rev_before_toggle = hud.revision;
    EXPECT_TRUE(toggle_live_play_hud_journal(hud));
    EXPECT_TRUE(hud.journal_open);
    EXPECT_EQ(hud.revision, rev_before_toggle + 1u);
    EXPECT_FALSE(toggle_live_play_hud_journal(hud));
    EXPECT_FALSE(hud.journal_open);
}

#ifdef ROLLNW_TEST_HAS_SCENE

TEST(LivePlayClientTest, ClassifyLivePlayTargetDistinguishesEndpointsModulesAndInvalid)
{
    EXPECT_EQ(classify_live_play_target("127.0.0.1:5121"), LivePlayTargetKind::endpoint);
    EXPECT_EQ(classify_live_play_target("localhost:7777"), LivePlayTargetKind::endpoint);
    EXPECT_EQ(classify_live_play_target("/tmp/my_module"), LivePlayTargetKind::module_path);
    EXPECT_EQ(classify_live_play_target("test_data/user/modules/DockerDemo.mod"), LivePlayTargetKind::module_path);
    EXPECT_EQ(classify_live_play_target(""), LivePlayTargetKind::invalid);
    EXPECT_EQ(classify_live_play_target("127.0.0.1:0"), LivePlayTargetKind::invalid);
    EXPECT_EQ(classify_live_play_target("localhost:99999"), LivePlayTargetKind::invalid);
}

TEST(LivePlayClientTest, BuildLiveWorldClickCommandsMapsAllTargetsAndRejectsInvalid)
{
    const ObjectHandle door_h = make_handle(100, ObjectType::door);
    const ObjectHandle plc_h = make_handle(200, ObjectType::placeable);
    const ObjectHandle item_h = make_handle(300, ObjectType::item);
    const ObjectHandle npc_h = make_handle(400, ObjectType::creature);

    const std::array<LiveWorldClickInput, 11> inputs{
        // Valid cases
        LiveWorldClickInput{.kind = LiveWorldClickKind::ground, .point = {12.5f, 8.25f, 0.5f}},
        LiveWorldClickInput{.kind = LiveWorldClickKind::door, .target = door_h, .door_index = 3, .door_side = 1},
        LiveWorldClickInput{.kind = LiveWorldClickKind::placeable, .target = plc_h},
        LiveWorldClickInput{.kind = LiveWorldClickKind::item, .target = item_h},
        LiveWorldClickInput{.kind = LiveWorldClickKind::creature, .target = npc_h, .hostile_modifier = false},
        LiveWorldClickInput{.kind = LiveWorldClickKind::creature, .target = npc_h, .hostile_modifier = true},
        // Invalid / out-of-range cases
        LiveWorldClickInput{.kind = LiveWorldClickKind::ground, .point = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}},
        LiveWorldClickInput{.kind = LiveWorldClickKind::door, .target = door_h, .door_index = UINT32_MAX},
        LiveWorldClickInput{.kind = LiveWorldClickKind::door, .target = door_h, .door_index = 1, .door_side = 2},
        LiveWorldClickInput{.kind = LiveWorldClickKind::placeable, .target = item_h}, // wrong object type
        LiveWorldClickInput{.kind = LiveWorldClickKind::none},
    };
    std::array<std::optional<LiveActionRequest>, 11> outputs{};
    ASSERT_TRUE(build_live_world_click_commands(inputs, outputs));

    ASSERT_TRUE(outputs[0].has_value());
    EXPECT_EQ(outputs[0]->kind, server::SimCommandKind::move_to);
    EXPECT_FLOAT_EQ(outputs[0]->point.x, 12.5f);
    EXPECT_FLOAT_EQ(outputs[0]->point.y, 8.25f);
    EXPECT_EQ(outputs[0]->flags, server::sim_command_flag_has_point);

    ASSERT_TRUE(outputs[1].has_value());
    EXPECT_EQ(outputs[1]->kind, server::SimCommandKind::interact_door);
    EXPECT_EQ(outputs[1]->target, door_h);
    EXPECT_EQ(outputs[1]->param0, 3);
    EXPECT_EQ(outputs[1]->param1, -1);
    EXPECT_EQ(outputs[1]->param2, 1);

    ASSERT_TRUE(outputs[2].has_value());
    EXPECT_EQ(outputs[2]->kind, server::SimCommandKind::interact_placeable);
    EXPECT_EQ(outputs[2]->target, plc_h);

    ASSERT_TRUE(outputs[3].has_value());
    EXPECT_EQ(outputs[3]->kind, server::SimCommandKind::pickup_item);
    EXPECT_EQ(outputs[3]->target, item_h);

    ASSERT_TRUE(outputs[4].has_value());
    EXPECT_EQ(outputs[4]->kind, server::SimCommandKind::start_conversation);
    EXPECT_EQ(outputs[4]->target, npc_h);

    ASSERT_TRUE(outputs[5].has_value());
    EXPECT_EQ(outputs[5]->kind, server::SimCommandKind::attack_target);
    EXPECT_EQ(outputs[5]->target, npc_h);

    for (size_t i = 6; i < outputs.size(); ++i) {
        EXPECT_FALSE(outputs[i].has_value()) << "Expected invalid input at index " << i;
    }

    // Mismatched batch spans reject atomically and clear outputs.
    std::array<std::optional<LiveActionRequest>, 2> small_out{outputs[0], outputs[1]};
    EXPECT_FALSE(build_live_world_click_commands(inputs, small_out));
    EXPECT_FALSE(small_out[0].has_value());
    EXPECT_FALSE(small_out[1].has_value());

    // Singular wrapper matches batch result.
    const auto single = build_live_world_click_command(inputs[5]);
    ASSERT_TRUE(single.has_value());
    EXPECT_EQ(single->kind, server::SimCommandKind::attack_target);

    // DM teleport ground click emits dm_jump_area with param0 = -1 and point.
    const std::array<LiveWorldClickInput, 2> dm_clicks{
        LiveWorldClickInput{
            .kind = LiveWorldClickKind::ground,
            .point = {22.5f, 14.0f, 1.0f},
            .dm_teleport_modifier = true,
        },
        LiveWorldClickInput{
            .kind = LiveWorldClickKind::ground,
            .point = {std::numeric_limits<float>::infinity(), 0.0f, 0.0f},
            .dm_teleport_modifier = true,
        },
    };
    std::array<std::optional<LiveActionRequest>, 2> dm_out{};
    ASSERT_TRUE(build_live_world_click_commands(dm_clicks, dm_out));
    ASSERT_TRUE(dm_out[0].has_value());
    EXPECT_EQ(dm_out[0]->kind, server::SimCommandKind::dm_jump_area);
    EXPECT_EQ(dm_out[0]->param0, -1);
    EXPECT_FLOAT_EQ(dm_out[0]->point.x, 22.5f);
    EXPECT_FLOAT_EQ(dm_out[0]->point.y, 14.0f);
    EXPECT_EQ(dm_out[0]->flags, server::sim_command_flag_has_point);
    EXPECT_FALSE(dm_out[1].has_value());
}

TEST(LivePlayClientTest, BuildLiveSceneFrameUpdatesProducesBatchSpatialAnimationsDoorsAndCamera)
{
    LivePlaySession session;
    session.world = 777;
    session.phase = LiveSessionPhase::ready;
    session.area_handle = make_handle(5, ObjectType::area);

    const ObjectHandle hero = make_handle(501, ObjectType::creature);
    const ObjectHandle runner = make_handle(502, ObjectType::creature);
    const ObjectHandle corpse = make_handle(503, ObjectType::creature);
    const ObjectHandle idle_npc = make_handle(504, ObjectType::creature);
    const ObjectHandle door_h = make_handle(601, ObjectType::door);
    session.controlled_actor = hero;

    server::SimPoseFrame f0{
        .world = 777,
        .tick = 10,
        .area = session.area_handle,
        .flags = server::sim_pose_frame_flag_baseline,
        .actors = {
            server::SimPoseWireRow{
                .actor = hero,
                .position = {0.0f, 0.0f, 1.0f},
                .yaw = 0.0f,
                .speed = 2.0f,
                .locomotion = server::locomotion_walking_forward,
                .pose_flags = server::pose_flag_moving,
                .hp_current = 50,
                .hp_max = 50,
            },
            server::SimPoseWireRow{
                .actor = runner,
                .position = {10.0f, 0.0f, 0.0f},
                .yaw = 0.5f,
                .speed = 5.0f,
                .locomotion = server::locomotion_walking_forward,
                .pose_flags = server::pose_flag_moving,
                .hp_current = 40,
                .hp_max = 40,
            },
            server::SimPoseWireRow{
                .actor = corpse,
                .position = {20.0f, 5.0f, 0.0f},
                .yaw = 1.0f,
                .speed = 0.0f,
                .locomotion = server::locomotion_idle,
                .pose_flags = server::pose_flag_dead,
                .hp_current = 0,
                .hp_max = 30,
            },
            server::SimPoseWireRow{
                .actor = idle_npc,
                .position = {3.0f, 4.0f, 0.0f},
                .yaw = 0.0f,
                .speed = 0.0f,
                .locomotion = server::locomotion_idle,
                .hp_current = 20,
                .hp_max = 20,
            },
        },
    };
    (void)apply_live_pose_frames(session, std::span{&f0, 1}, 10.0);

    server::SimPoseFrame f1 = f0;
    f1.tick = 13;
    f1.flags = 0;
    f1.actors[0].position = {4.0f, 2.0f, 1.0f};
    f1.actors[0].scale.z = 2.0f;
    f1.actors[1].scale = {2.0f, 0.5f, 1.5f};
    f1.actors[0].yaw = 1.0f;
    (void)apply_live_pose_frames(session, std::span{&f1, 1}, 10.1);

    // Door starts closed, then opens on next batch.
    server::SimEventBatch door_closed_ev{
        .world = 777,
        .tick = 11,
        .area = session.area_handle,
        .events = {
            server::SimEventRow{
                .source = session.area_handle,
                .target = door_h,
                .point = {8.0f, 8.0f, 0.0f},
                .value0 = 0,
                .value1 = static_cast<int32_t>(nav::NavDoorState::closed),
                .value2 = 0,
                .kind = server::SimEventKind::door_state_changed,
            },
        },
    };
    (void)apply_live_event_batches(session, std::span{&door_closed_ev, 1});

    PreviewCameraState camera;
    LiveSceneFrameUpdates updates;

    // Midpoint sample at 10.05 -> t = 0.5 for hero: pos = {2, 1, 1}, yaw = 0.5.
    ASSERT_TRUE(build_live_scene_frame_updates(session, 10.05, camera, updates));
    EXPECT_TRUE(updates.has_camera_focus);
    EXPECT_NEAR(camera.focus.x, 2.0f, 1e-4f);
    EXPECT_NEAR(camera.focus.y, 1.0f, 1e-4f);
    EXPECT_NEAR(camera.focus.z, 1.0f + 1.5f * k_live_camera_focus_height_offset, 1e-4f);

    ASSERT_EQ(updates.spatial_rows.size(), 4u);
    EXPECT_EQ(updates.spatial_rows[0].owner, hero);
    EXPECT_EQ(updates.spatial_rows[0].area, session.area_handle.id);
    EXPECT_NEAR(updates.spatial_rows[0].position.x, 2.0f, 1e-4f);
    EXPECT_NEAR(updates.spatial_rows[0].position.y, 1.0f, 1e-4f);
    EXPECT_NEAR(updates.spatial_rows[0].orientation.x, std::cos(0.5f), 1e-4f);
    EXPECT_NEAR(updates.spatial_rows[0].orientation.y, std::sin(0.5f), 1e-4f);
    EXPECT_FLOAT_EQ(updates.spatial_rows[0].scale.x, 1.0f);
    EXPECT_EQ(updates.spatial_rows[1].scale, glm::vec3(1.5f, 0.75f, 1.25f));

    ASSERT_EQ(updates.creature_animations.size(), 4u);
    EXPECT_EQ(updates.creature_animations[0].owner, hero);
    EXPECT_EQ(updates.creature_animations[0].locomotion, render::viewer::AreaCreatureLocomotion::walking_forward);
    EXPECT_EQ(updates.creature_animations[1].owner, runner);
    EXPECT_EQ(updates.creature_animations[1].locomotion, render::viewer::AreaCreatureLocomotion::running_forward);
    EXPECT_EQ(updates.creature_animations[2].owner, corpse);
    EXPECT_EQ(updates.creature_animations[2].locomotion, render::viewer::AreaCreatureLocomotion::dead);
    EXPECT_EQ(updates.creature_animations[3].owner, idle_npc);
    EXPECT_EQ(updates.creature_animations[3].locomotion, render::viewer::AreaCreatureLocomotion::idle);

    // First observation of closed door holds its state.
    ASSERT_EQ(updates.door_animations.size(), 1u);
    EXPECT_EQ(updates.door_animations[0].owner, door_h);
    EXPECT_EQ(updates.door_animations[0].state, render::viewer::AreaDoorAnimationState::closed);
    EXPECT_EQ(updates.door_animations[0].phase, render::viewer::AreaDoorAnimationPhase::hold);

    // Door changes to open1 -> emits transition on change frame, hold on next frame.
    server::SimEventBatch door_open_ev{
        .world = 777,
        .tick = 14,
        .area = session.area_handle,
        .events = {
            server::SimEventRow{
                .source = session.area_handle,
                .target = door_h,
                .point = {8.0f, 8.0f, 0.0f},
                .value0 = 0,
                .value1 = static_cast<int32_t>(nav::NavDoorState::open1),
                .value2 = 1,
                .kind = server::SimEventKind::door_state_changed,
            },
        },
    };
    (void)apply_live_event_batches(session, std::span{&door_open_ev, 1});

    ASSERT_TRUE(build_live_scene_frame_updates(session, 10.1, camera, updates));
    ASSERT_EQ(updates.door_animations.size(), 1u);
    EXPECT_EQ(updates.door_animations[0].state, render::viewer::AreaDoorAnimationState::open1);
    EXPECT_EQ(updates.door_animations[0].phase, render::viewer::AreaDoorAnimationPhase::transition);
    EXPECT_EQ(updates.door_animations[0].side, 1u);

    ASSERT_TRUE(build_live_scene_frame_updates(session, 10.15, camera, updates));
    ASSERT_EQ(updates.door_animations.size(), 1u);
    EXPECT_EQ(updates.door_animations[0].phase, render::viewer::AreaDoorAnimationPhase::hold);

    camera.yaw = 1.83f;
    session.controlled_actor = runner;
    ASSERT_TRUE(build_live_scene_frame_updates(session, 10.15, camera, updates));
    EXPECT_FLOAT_EQ(camera.yaw, 1.83f);
    EXPECT_NEAR(camera.focus.x, 10.0f, 0.001f);

    // Non-finite render time rejects cleanly without corrupting camera.
    const glm::vec3 saved_focus = camera.focus;
    EXPECT_FALSE(build_live_scene_frame_updates(
        session, std::numeric_limits<double>::quiet_NaN(), camera, updates));
    EXPECT_TRUE(updates.spatial_rows.empty());
    EXPECT_TRUE(updates.creature_animations.empty());
    EXPECT_TRUE(updates.door_animations.empty());
    EXPECT_FLOAT_EQ(camera.focus.x, saved_focus.x);

    // Follow camera look/zoom clamping & invalid-input rejection.
    PreviewInputSample cam_in{};
    cam_in.look_axis = {1.0f, -10.0f};
    cam_in.zoom_delta = 100.0f;
    ASSERT_EQ(step_pc_follow_camera(camera, cam_in, 0.05), PreviewStatus::ok);
    EXPECT_GE(camera.view_pitch(), -1.45f);
    EXPECT_LE(camera.view_pitch(), -0.05f);
    EXPECT_GE(camera.distance, 2.0f);
    EXPECT_LE(camera.distance, 40.0f);

    PreviewInputSample bad_cam{};
    bad_cam.zoom_delta = std::numeric_limits<float>::infinity();
    EXPECT_EQ(step_pc_follow_camera(camera, bad_cam, 0.016), PreviewStatus::invalid_input);
    EXPECT_EQ(step_pc_follow_camera(camera, cam_in, -0.1), PreviewStatus::invalid_input);
}

TEST(LivePlayClientTest, ComputeLiveDayNightElapsedSecondsUsesModuleClockAndDawnDusk)
{
    constexpr float kCycle = render::viewer::kAreaDayNightCycleSeconds;

    // Default NWN cadence: 2 real minutes per game hour at 60 Hz => 7200 ticks/hour.
    ModuleTimeConfig cfg{
        .start_hour = 6,
        .dawn_hour = 6,
        .dusk_hour = 18,
        .minutes_per_hour = 2,
        .ticks_per_second = 60,
    };

    const std::array<uint64_t, 5> ticks{
        0ULL,            // 06:00 (dawn) -> cycle_t = 0.00
        6ULL * 7200ULL,  // 12:00 (noon) -> cycle_t = 0.25
        12ULL * 7200ULL, // 18:00 (dusk) -> cycle_t = 0.50
        18ULL * 7200ULL, // 00:00 (midnight) -> cycle_t = 0.75
        24ULL * 7200ULL, // 06:00 next day -> wraps to 0.00
    };
    std::array<float, 5> elapsed{};
    ASSERT_TRUE(compute_live_day_night_elapsed_seconds_batch(cfg, ticks, elapsed));
    EXPECT_NEAR(elapsed[0], 0.0f, 1e-4f);
    EXPECT_NEAR(elapsed[1], 0.25f * kCycle, 1e-4f);
    EXPECT_NEAR(elapsed[2], 0.50f * kCycle, 1e-4f);
    EXPECT_NEAR(elapsed[3], 0.75f * kCycle, 1e-4f);
    EXPECT_NEAR(elapsed[4], 0.0f, 1e-4f);

    // Singular wrapper matches batch path and respects slower minutes_per_hour.
    ModuleTimeConfig slow_cfg{
        .start_hour = 13,
        .dawn_hour = 6,
        .dusk_hour = 18,
        .minutes_per_hour = 4, // 14400 ticks per game hour
        .ticks_per_second = 60,
    };
    // 1 real minute (3600 ticks) advances 0.25 game hours -> 13.25h => (7.25/12)*0.5 of cycle.
    const float expected = static_cast<float>((7.25 / 12.0) * 0.5) * kCycle;
    EXPECT_NEAR(compute_live_day_night_elapsed_seconds(slow_cfg, 3600ULL), expected, 1e-4f);

    // Invalid/zero config fields safely fall back to defaults (13h start, 6..18, 2 min/h, 60 Hz).
    ModuleTimeConfig invalid_cfg{
        .start_hour = 99,
        .dawn_hour = 10,
        .dusk_hour = 10,
        .minutes_per_hour = 0,
        .ticks_per_second = 0,
    };
    const float expected_default_13h = static_cast<float>((7.0 / 12.0) * 0.5) * kCycle;
    EXPECT_NEAR(compute_live_day_night_elapsed_seconds(invalid_cfg, 0ULL), expected_default_13h, 1e-4f);

    // Mismatched batch spans reject cleanly and zero outputs.
    std::array<float, 2> short_out{9.0f, 9.0f};
    EXPECT_FALSE(compute_live_day_night_elapsed_seconds_batch(cfg, ticks, short_out));
    EXPECT_FLOAT_EQ(short_out[0], 0.0f);
    EXPECT_FLOAT_EQ(short_out[1], 0.0f);
}

TEST(LivePlayClientTest, CollectLiveDoorPickCandidatesKeepsUntouchedDoorsAndSkipsOpenPortals)
{
    LivePlaySession session;
    server::AreaViewSnapshot area_view{};
    const ObjectHandle door0 = make_handle(100, ObjectType::door);
    const ObjectHandle door1 = make_handle(101, ObjectType::door);
    const ObjectHandle door2 = make_handle(102, ObjectType::door);
    area_view.view.objects.emplace_back().object = door0;
    area_view.view.objects.emplace_back().object = door1;
    area_view.view.objects.emplace_back().object = door2;
    session.area_view = area_view;

    // Simulate opening only door0 (authoritative door_index = 7, state = open1).
    session.doors.push_back(LiveDoorState{
        .door = door0,
        .door_index = 7u,
        .state = nav::NavDoorState::open1,
    });

    std::vector<ObjectHandle> handles;
    std::vector<uint32_t> indices;

    // closed_only = true omits open door0 so clicks pass through its open doorway,
    // while keeping untouched closed doors door1 and door2 pickable!
    collect_live_door_pick_candidates(session, handles, indices, true);
    ASSERT_EQ(handles.size(), 2u);
    ASSERT_EQ(indices.size(), 2u);
    EXPECT_EQ(handles[0], door1);
    EXPECT_EQ(handles[1], door2);

    // closed_only = false includes all 3 doors and preserves door0's authoritative index (7).
    collect_live_door_pick_candidates(session, handles, indices, false);
    ASSERT_EQ(handles.size(), 3u);
    ASSERT_EQ(indices.size(), 3u);
    EXPECT_EQ(handles[0], door0);
    EXPECT_EQ(indices[0], 7u);
    EXPECT_EQ(handles[1], door1);
    EXPECT_EQ(handles[2], door2);

    // Auto door side maps cleanly to param2 = -1.
    const auto cmd = build_live_world_click_command(LiveWorldClickInput{
        .kind = LiveWorldClickKind::door,
        .target = door0,
        .door_index = 7u,
        .door_side = k_live_door_side_auto,
    });
    ASSERT_TRUE(cmd.has_value());
    EXPECT_EQ(cmd->kind, server::SimCommandKind::interact_door);
    EXPECT_EQ(cmd->target, door0);
    EXPECT_EQ(cmd->param0, 7);
    EXPECT_EQ(cmd->param2, -1);
}

TEST(LivePlayClientTest, ComputeLiveHoldSteerAxisNormalizesAndAppliesDeadzone)
{
    glm::vec2 axis{9.0f, 9.0f};
    EXPECT_FALSE(compute_live_hold_steer_axis({10.0f, 10.0f, 0.0f}, {10.2f, 10.1f, 0.0f}, axis));
    EXPECT_FLOAT_EQ(axis.x, 0.0f);
    EXPECT_FLOAT_EQ(axis.y, 0.0f);

    EXPECT_TRUE(compute_live_hold_steer_axis({10.0f, 10.0f, 0.0f}, {13.0f, 14.0f, 2.0f}, axis));
    EXPECT_NEAR(axis.x, 0.6f, 1e-4f);
    EXPECT_NEAR(axis.y, 0.8f, 1e-4f);

    EXPECT_FALSE(compute_live_hold_steer_axis(
        {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}, {5.0f, 0.0f, 0.0f}, axis));
}

TEST(LivePlayClientTest, ResolveLiveHoverCursorInteractionFlagsAndHoldArrows)
{
    LivePlaySession session;
    session.controlled_actor = make_handle(50, ObjectType::creature);

    const ObjectHandle door_open = make_handle(100, ObjectType::door);
    const ObjectHandle door_locked = make_handle(101, ObjectType::door);
    const ObjectHandle door_trans = make_handle(102, ObjectType::door);
    const ObjectHandle plc_carpet = make_handle(200, ObjectType::placeable);
    const ObjectHandle plc_chest = make_handle(201, ObjectType::placeable);
    const ObjectHandle door_trapped = make_handle(103, ObjectType::door);
    const ObjectHandle door_locked_trans = make_handle(104, ObjectType::door);
    const ObjectHandle plc_locked = make_handle(202, ObjectType::placeable);
    const ObjectHandle plc_trapped = make_handle(203, ObjectType::placeable);
    const ObjectHandle ground_item = make_handle(300, ObjectType::item);
    const ObjectHandle npc = make_handle(400, ObjectType::creature);

    server::AreaViewSnapshot snap{};
    snap.context = {1, 1, 1};
    snap.view.area = make_handle(1, ObjectType::area);
    snap.view.width = 2;
    snap.view.height = 2;
    snap.view.tileset = "tic01";
    snap.view.tiles.resize(4);
    auto push_obj = [&](ObjectHandle h, uint8_t flags) {
        auto& row = snap.view.objects.emplace_back();
        row.object = h;
        if (h.type == ObjectType::creature) {
            row.appearance = 0;
        }
        snap.view.interaction_flags.push_back(flags);
    };
    push_obj(door_open, nw::object_interact_usable);
    push_obj(door_locked, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_locked));
    push_obj(door_trans, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_transition));
    push_obj(door_trapped, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_trapped));
    push_obj(door_locked_trans,
        static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_locked | nw::object_interact_transition));
    push_obj(plc_carpet, 0u);
    push_obj(plc_chest, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_inventory));
    push_obj(plc_locked, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_locked));
    push_obj(plc_trapped, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_trapped));
    push_obj(ground_item, nw::object_interact_usable);
    push_obj(npc, nw::object_interact_usable);

    // Wire round-trip preserves interaction_flags (including trapped bit) under header bit 4.
    std::string wire, err;
    const std::array<server::AreaViewSnapshot, 1> in_snaps{snap};
    std::array<std::string, 1> out_wires;
    ASSERT_TRUE(server::encode_area_views(in_snaps, out_wires, err)) << err;
    std::array<std::string_view, 1> wire_views{out_wires[0]};
    std::array<server::AreaViewSnapshot, 1> decoded;
    ASSERT_TRUE(server::decode_area_views(wire_views, decoded, err)) << err;
    EXPECT_EQ(decoded[0].view.interaction_flags, snap.view.interaction_flags);

    session.area_view = decoded[0];
    EXPECT_FALSE(is_live_placeable_usable(session, plc_carpet));
    EXPECT_TRUE(is_live_placeable_usable(session, plc_chest));

    const ObjectHandle none{};
    // Closed doors always show door/lock/trap consistently — never open-doorway transition icon while closed.
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, door_open, none, true), "game_door");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, door_locked, none, true), "game_lock");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, door_trans, none, true), "game_door");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, door_locked_trans, none, true), "game_lock");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, door_trapped, none, true), "game_trap");

    // Once opened, a transition door shows game_transition and stays in closed_only portal picks;
    // an open non-transition door is omitted from closed_only portal picks so clicks walk through.
    session.doors.push_back(LiveDoorState{.door = door_open, .door_index = 0u, .state = nav::NavDoorState::open1});
    session.doors.push_back(LiveDoorState{.door = door_trans, .door_index = 2u, .state = nav::NavDoorState::open1});
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, door_trans, none, true), "game_transition");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, door_open, none, true), "game_door");
    std::vector<ObjectHandle> pick_handles;
    std::vector<uint32_t> pick_indices;
    collect_live_door_pick_candidates(session, pick_handles, pick_indices, true);
    EXPECT_EQ(std::ranges::find(pick_handles, door_open), pick_handles.end());
    EXPECT_NE(std::ranges::find(pick_handles, door_trans), pick_handles.end());

    // Decorative carpet falls through to ground walk cursor!
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_carpet, true), "game_walk");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_chest, true), "game_use");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_locked, true), "game_lock");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_trapped, true), "game_trap");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, ground_item, true), "game_pickup");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, npc, true, false), "game_talk");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, npc, true, true), "game_attack");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, none, true), "game_walk");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, none, false), "game_default");

    // 16-direction click-and-hold navigation arrows + center deadzone.
    const glm::vec2 center{500.0f, 400.0f};
    EXPECT_STREQ(select_live_hold_cursor_name(center, {501.0f, 401.0f}), "game_walk");
    EXPECT_STREQ(select_live_hold_cursor_name(center, {500.0f, 300.0f}), "game_hold_00");
    EXPECT_STREQ(select_live_hold_cursor_name(center, {600.0f, 400.0f}), "game_hold_04");
    EXPECT_STREQ(select_live_hold_cursor_name(center, {500.0f, 500.0f}), "game_hold_08");
    EXPECT_STREQ(select_live_hold_cursor_name(center, {400.0f, 400.0f}), "game_hold_12");

    // Active profile supplies optional cursor overrides without hardcoding in C++.
    const std::array<std::string_view, 5> roles{"game_door", "game_trap", "game_use", "game_hold_00", "unknown_role"};
    std::array<std::string, 5> resolved{};
    ASSERT_TRUE(nw::kernel::runtime().profile_cursor_resources(roles, resolved));
    EXPECT_EQ(resolved[0], "gui_mp_dooru");
    EXPECT_EQ(resolved[1], "gui_mp_disarmu");
    EXPECT_EQ(resolved[2], "gui_mp_useu");
    EXPECT_EQ(resolved[3], "gui_mp_arrun00");
    EXPECT_TRUE(resolved[4].empty());

    // World-space interactive overlays paint door transitions, locked, and trapped markers.
    const std::array<LiveInteractiveOverlayAnchor, 3> anchors{{
        {
            .handle = door_trans,
            .origin = {10.0f, 10.0f, 0.0f},
            .tangent = {1.0f, 0.0f, 0.0f},
            .normal = {0.0f, 1.0f, 0.0f},
            .half_width = 0.9f,
            .height = 2.4f,
            .flags = static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_transition),
        },
        {
            .handle = door_trapped,
            .origin = {15.0f, 10.0f, 0.0f},
            .tangent = {1.0f, 0.0f, 0.0f},
            .normal = {0.0f, 1.0f, 0.0f},
            .half_width = 0.9f,
            .height = 2.4f,
            .flags = static_cast<uint8_t>(
                nw::object_interact_usable | nw::object_interact_locked | nw::object_interact_trapped),
        },
        {
            .handle = plc_trapped,
            .origin = {20.0f, 10.0f, 0.0f},
            .bounds_min = {19.5f, 9.5f, 0.0f},
            .bounds_max = {20.5f, 10.5f, 1.0f},
            .flags = static_cast<uint8_t>(
                nw::object_interact_usable | nw::object_interact_locked | nw::object_interact_trapped),
        },
    }};
    const std::array<uint8_t, 3> open_flags{1u, 0u, 0u};
    const ObjectHandle trig_trans = make_handle(500, ObjectType::trigger);
    snap.view.objects.emplace_back().object = trig_trans;
    snap.view.interaction_flags.push_back(
        static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_transition));
    session.area_view = snap;
    const std::array<LiveTriggerOverlayAnchor, 1> trig_anchors{{{
        .handle = trig_trans,
        .world_points = {{0.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 0.0f}, {4.0f, 4.0f, 0.0f}, {0.0f, 4.0f, 0.0f}},
        .highlight_height = 0.8f,
        .flags = static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_transition),
    }}};
    EXPECT_EQ(find_live_hovered_trigger(trig_anchors, {2.0f, 2.0f, 0.0f}), trig_trans);
    EXPECT_EQ(find_live_hovered_trigger(trig_anchors, {6.0f, 2.0f, 0.0f}), none);
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, none, true, false, trig_trans), "game_transition");

    std::vector<render::viewer::DebugShapeVertex> verts;
    std::vector<uint32_t> idxs;
    EXPECT_FALSE(build_live_interactive_overlays(
        anchors, std::span{open_flags}.first(2), trig_anchors, none, verts, idxs));
    EXPECT_TRUE(verts.empty());
    EXPECT_TRUE(idxs.empty());

    // Door transition paints ONLY when open AND hovered (0 verts closed or unhovered, non-zero open+hovered).
    const std::array<uint8_t, 1> closed_flag{0u};
    ASSERT_TRUE(build_live_interactive_overlays(
        std::span{anchors}.first(1), closed_flag, {}, door_trans, verts, idxs));
    EXPECT_TRUE(verts.empty());
    ASSERT_TRUE(build_live_interactive_overlays(
        std::span{anchors}.first(1), std::span{open_flags}.first(1), {}, none, verts, idxs));
    EXPECT_TRUE(verts.empty());
    ASSERT_TRUE(build_live_interactive_overlays(
        std::span{anchors}.first(1), std::span{open_flags}.first(1), {}, door_trans, verts, idxs));
    EXPECT_GT(verts.size(), 0u);
    EXPECT_EQ(idxs.size() % 3u, 0u);

    // Ray through the open transition doorway plane picks the open transition door even past the swung leaf.
    EXPECT_EQ(find_live_hovered_open_transition_door(
                  session, anchors, {10.0f, 8.0f, 1.2f}, {0.0f, 10.0f, 0.0f}),
        door_trans);
    EXPECT_EQ(find_live_hovered_open_transition_door(
                  session, anchors, {10.0f, 8.0f, 4.0f}, {0.0f, 10.0f, 0.0f}),
        none);

    // Transition trigger paints ONLY when hovered (0 verts unhovered, non-zero hovered).
    ASSERT_TRUE(build_live_interactive_overlays({}, {}, trig_anchors, none, verts, idxs));
    EXPECT_TRUE(verts.empty());
    ASSERT_TRUE(build_live_interactive_overlays({}, {}, trig_anchors, trig_trans, verts, idxs));
    EXPECT_GT(verts.size(), 0u);
    EXPECT_EQ(idxs.size() % 3u, 0u);

    ASSERT_TRUE(build_live_interactive_overlays(anchors, open_flags, trig_anchors, door_trans, verts, idxs));
    EXPECT_GT(verts.size(), 0u);
    EXPECT_EQ(idxs.size() % 3u, 0u);
    for (const uint32_t idx : idxs) {
        EXPECT_LT(idx, verts.size());
    }
}

TEST(LivePlayClientTest, ComputeLiveContinuousTickInterpolatesSmoothlyAndFreezesOnPause)
{
    LivePlaySession session;
    session.module_time.ticks_per_second = 60;
    session.has_pose_tick = true;
    session.last_pose_tick = 120;
    session.has_pose_clock_origin = true;
    session.pose_clock_origin_s = 10.0; // tick 120 corresponds to t = 12.0s.

    // Sub-tick render times advance continuously without snapping to discrete packet ticks.
    const double t0 = compute_live_continuous_tick(session, 11.95);
    const double t1 = compute_live_continuous_tick(session, 11.975);
    const double t2 = compute_live_continuous_tick(session, 12.0);
    EXPECT_NEAR(t0, 117.0, 1e-6);
    EXPECT_NEAR(t1, 118.5, 1e-6);
    EXPECT_NEAR(t2, 120.0, 1e-6);

    // Clamps runaway render_time_s within +-6 ticks of last_pose_tick.
    EXPECT_NEAR(compute_live_continuous_tick(session, 15.0), 126.0, 1e-6);
    EXPECT_NEAR(compute_live_continuous_tick(session, 5.0), 114.0, 1e-6);

    // Paused session freezes strictly at last_pose_tick.
    session.paused = true;
    EXPECT_DOUBLE_EQ(compute_live_continuous_tick(session, 11.95), 120.0);
}

TEST(LivePlayClientTest, CollectLiveInteractivePickCandidatesFiltersNonUsablePlaceablesOpenDoorsAndSelf)
{
    LivePlaySession session;
    session.role = server::SimSessionRole::player;
    const ObjectHandle self_cre = make_handle(10, ObjectType::creature);
    const ObjectHandle npc_cre = make_handle(11, ObjectType::creature);
    const ObjectHandle dynamic_cre = make_handle(12, ObjectType::creature);
    const ObjectHandle door_closed = make_handle(20, ObjectType::door);
    const ObjectHandle door_open_plain = make_handle(21, ObjectType::door);
    const ObjectHandle door_open_trans = make_handle(22, ObjectType::door);
    const ObjectHandle plc_usable = make_handle(30, ObjectType::placeable);
    const ObjectHandle plc_locked = make_handle(31, ObjectType::placeable);
    const ObjectHandle plc_trapped = make_handle(32, ObjectType::placeable);
    const ObjectHandle plc_decorative = make_handle(33, ObjectType::placeable);
    const ObjectHandle ground_item = make_handle(40, ObjectType::item);
    session.controlled_actor = self_cre;

    server::AreaViewSnapshot snap;
    auto add_obj = [&](ObjectHandle h, uint8_t flags) {
        snap.view.objects.emplace_back().object = h;
        snap.view.interaction_flags.push_back(flags);
    };
    add_obj(self_cre, nw::object_interact_usable);
    add_obj(npc_cre, nw::object_interact_usable);
    add_obj(door_closed, nw::object_interact_usable);
    add_obj(door_open_plain, nw::object_interact_usable);
    add_obj(door_open_trans, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_transition));
    add_obj(plc_usable, nw::object_interact_usable);
    add_obj(plc_locked, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_locked));
    add_obj(plc_trapped, static_cast<uint8_t>(nw::object_interact_usable | nw::object_interact_trapped));
    add_obj(plc_decorative, 0u);
    add_obj(ground_item, nw::object_interact_usable);
    session.area_view = snap;

    session.doors = {
        LiveDoorState{.door = door_closed, .door_index = 0u, .state = nav::NavDoorState::closed},
        LiveDoorState{.door = door_open_plain, .door_index = 1u, .state = nav::NavDoorState::open1},
        LiveDoorState{.door = door_open_trans, .door_index = 2u, .state = nav::NavDoorState::open1},
    };
    session.actors.push_back(LiveActorState{.actor = self_cre});
    session.actors.push_back(LiveActorState{.actor = npc_cre});
    session.actors.push_back(LiveActorState{.actor = dynamic_cre});

    std::vector<ObjectHandle> door_handles;
    std::vector<uint32_t> door_indices;
    std::vector<ObjectHandle> interactive;
    collect_live_interactive_pick_candidates(session, door_handles, door_indices, interactive);

    auto has = [&](ObjectHandle h) {
        return std::ranges::find(interactive, h) != interactive.end();
    };
    EXPECT_TRUE(has(door_closed));
    EXPECT_FALSE(has(door_open_plain));
    EXPECT_TRUE(has(door_open_trans));
    EXPECT_TRUE(has(plc_usable));
    EXPECT_TRUE(has(plc_locked));
    EXPECT_TRUE(has(plc_trapped));
    EXPECT_FALSE(has(plc_decorative));
    EXPECT_TRUE(has(ground_item));
    EXPECT_FALSE(has(self_cre));
    EXPECT_TRUE(has(npc_cre));
    EXPECT_TRUE(has(dynamic_cre));
    EXPECT_EQ(std::ranges::count(interactive, npc_cre), 1);

    // Cursor mapping for usable placeable states.
    const ObjectHandle none{};
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_usable, true), "game_use");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_locked, true), "game_lock");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_trapped, true), "game_trap");
    EXPECT_STREQ(resolve_live_hover_cursor_name(session, none, plc_decorative, true), "game_walk");

    // DM role includes own controlled actor for DM selection while still excluding decorative placeables.
    session.role = server::SimSessionRole::dm;
    collect_live_interactive_pick_candidates(session, door_handles, door_indices, interactive);
    EXPECT_TRUE(has(self_cre));
    EXPECT_FALSE(has(plc_decorative));
}

TEST(LivePlayClientTest, LiveCameraOcclusionPreservesPlayerControlsAndEnablesGameplayOcclusion)
{
    render::viewer::PreviewRenderResources resources{nullptr};
    render::viewer::ViewerSession session{resources};

    // Default (editor/toolset) ViewerSession has camera occlusion disabled.
    EXPECT_FALSE(session.camera_occlusion_config().enabled);

    PreviewCameraState player_camera{};
    player_camera.focus = {12.0f, 18.0f, 1.25f};
    player_camera.yaw = 0.75f;
    player_camera.pitch = -0.62f;
    player_camera.distance = 11.5f;
    player_camera.pan_offset = {3.0f, -4.0f};
    const PreviewCameraState saved = player_camera;

    const ObjectHandle actor = make_handle(42, ObjectType::creature);
    apply_live_preview_camera_with_occlusion(session, player_camera, actor, 0.016f);

    // Player camera controls are NEVER overwritten.
    EXPECT_FLOAT_EQ(player_camera.yaw, saved.yaw);
    EXPECT_FLOAT_EQ(player_camera.pitch, saved.pitch);
    EXPECT_FLOAT_EQ(player_camera.distance, saved.distance);
    EXPECT_FLOAT_EQ(player_camera.focus.x, saved.focus.x);
    EXPECT_FLOAT_EQ(player_camera.focus.y, saved.focus.y);
    EXPECT_FLOAT_EQ(player_camera.focus.z, saved.focus.z);

    // Gameplay occlusion is enabled with floor protection strictly above ground (feet.z + 0.5m).
    EXPECT_TRUE(session.camera_occlusion_config().enabled);
    EXPECT_TRUE(session.camera_occlusion_config().character_silhouette);
    EXPECT_EQ(session.camera_occlusion_config().actor_focus, player_camera.focus);
    EXPECT_EQ(session.camera_occlusion_config().focus_position, player_camera.orbit_focus());
    EXPECT_EQ(session.camera().get_target(), player_camera.orbit_focus());
    EXPECT_NEAR(glm::distance(session.camera().get_position(), session.camera().get_target()), 11.5f, 0.001f);
    EXPECT_EQ(session.camera_occlusion_config().ignored_object, actor);
    EXPECT_NEAR(session.camera_occlusion_config().floor_cutoff_z, 0.5f, 1e-4f);

    // Clearing the session resets occlusion back to disabled (editor safe).
    session.clear();
    EXPECT_FALSE(session.camera_occlusion_config().enabled);
}

struct GameplayCameraTest : testing::Test {
    static constexpr float dt = 1.0f / 60.0f;
    physics::PhysicsWorldState world;
    physics::NwnAreaPhysicsHandles handles;
    physics::PhysicsCameraState state{};
    render::viewer::PreviewRenderResources resources{nullptr};
    render::viewer::ViewerSession viewer{resources};
    PreviewCameraState camera{};

    void load_city_block(const char* name, const std::array<AreaTile, 9>& tiles, glm::vec3 entry)
    {
        const auto path = std::filesystem::path{"tmp/gameplay"} / name;
        auto* block = kernel::objects().make<Area>();
        ASSERT_NE(block, nullptr);
        block->resref = Resref{name};
        block->name.add(LanguageID::english, name);
        block->tileset_resref = Resref{"tcn01"};
        block->width = block->height = 3;
        block->tiles.assign(tiles.begin(), tiles.end());
        ASSERT_NO_FATAL_FAILURE(test::write_gameplay_module(path, *block, entry));
        auto* module = kernel::load_module(path);
        ASSERT_NE(module, nullptr);
        auto* area = module->get_area(0);
        ASSERT_NE(area, nullptr);

        server::AreaViewSnapshot snapshot{};
        auto& view = snapshot.view;
        view.tileset = area->tileset_resref.view();
        view.width = area->width;
        view.height = area->height;
        view.tiles.assign(area->tiles.begin(), area->tiles.end());
        physics::NwnPhysicsHullStats stats{};
        ASSERT_TRUE(build_live_area_physics_world(snapshot, world, handles, stats));
        ASSERT_GT(stats.obscuring_triangle_count, 0u);
        camera.focus = module->entry_position + glm::vec3{0, 0, k_live_camera_focus_height_offset};
    }

    glm::vec3 tick(PreviewInputSample input = {})
    {
        EXPECT_EQ(step_pc_follow_camera(camera, input, dt), PreviewStatus::ok);
        apply_live_preview_camera_with_occlusion(viewer, camera, ObjectHandle{}, dt, &world, &state);
        return viewer.camera().get_position();
    }
};

TEST_F(GameplayCameraTest, OneAuthoredWallStopsCameraCastsFromBothSides)
{
    using namespace nw::physics;
    const auto* table = kernel::twodas().get("surfacemat");
    ASSERT_NE(table, nullptr);
    Vector<uint8_t> obscuring;
    ASSERT_GT(nav::build_nav_surface_obscuring(*table, obscuring).obscuring_count, 0u);
    const auto wall = std::ranges::find(obscuring, 1u);
    ASSERT_NE(wall, obscuring.end());
    nav::NavGeometry geometry;
    geometry.vertices = {{0, -4, 0}, {0, 4, 0}, {0, 0, 4}};
    geometry.indices = {0, 1, 2};
    geometry.surface = {static_cast<uint32_t>(wall - obscuring.begin())};
    geometry.kind = {nav::NavGeometryKind::tile_wok};
    geometry.owner = {0};
    NwnPhysicsHullStats stats{};
    ASSERT_TRUE(build_gameplay_camera_world(geometry, world, handles, stats));
    EXPECT_TRUE(geometry.adjacency.empty());
    EXPECT_EQ(stats.structural_wall_triangle_count, 1u);

    constexpr PhysicsCameraConfig camera_config{};
    std::array<PhysicsSphereCastInput, 2> casts{};
    for (size_t i = 0; i < casts.size(); ++i) {
        const float side = i == 0 ? -1.0f : 1.0f;
        casts[i].origin = {2.0f * side, 0, 1};
        casts[i].displacement = {-4.0f * side, 0, 0};
        casts[i].layer_mask = PhysicsLayer::camera_structural;
        casts[i].back_face_mode = camera_config.back_face_mode;
    }
    std::array<PhysicsSphereCastHit, 2> hits{};
    ASSERT_EQ(cast_spheres(world, casts, hits).output_count, 2u);
    for (size_t i = 0; i < hits.size(); ++i) {
        EXPECT_TRUE(hits[i].hit);
        EXPECT_NEAR(std::abs(hits[i].center_at_hit.x), casts[i].radius, 0.001f);
        EXPECT_LT(glm::dot(hits[i].normal, casts[i].displacement), 0.0f);
    }
}

TEST_F(GameplayCameraTest, OrbitsAboveCityWallsInBothDirections)
{
    // Stock city tiles around Archer's Mart in ms_4city, local origin (80, 70).
    const std::array<AreaTile, 9> tiles{{
        {281, 0, 0},
        {207, 0, 2},
        {207, 0, 1},
        {280, 0, 0},
        {204, 0, 3},
        {207, 0, 0},
        {208, 0, 3},
        {17, 0, 1},
        {202, 0, 1},
    }};
    ASSERT_NO_FATAL_FAILURE(load_city_block("camera_street", tiles, {13.277f, 17.20f, 0.2f}));
    const auto start = tick();
    for (float direction : {-1.0f, 1.0f}) {
        PreviewInputSample turn{};
        turn.look_axis.x = direction * glm::radians(360.0f) / (3.0f * pc_camera_look_radians_per_second);
        for (int frame = 0; frame < 180; ++frame) {
            ASSERT_NEAR(glm::distance(tick(turn), camera.focus), camera.distance, 0.05f) << frame;
        }
        EXPECT_LT(glm::distance(tick(), start), 0.05f);
    }
}

TEST_F(GameplayCameraTest, LowOrbitRecoversAtCityGate)
{
    // Northern gate in ms_4city, local origin (60, 130).
    const std::array<AreaTile, 9> tiles{{
        {316, 0, 1},
        {44, 0, 2},
        {316, 0, 3},
        {0, 0, 1},
        {262, 0, 2},
        {237, 0, 2},
        {219, 0, 3},
        {240, 0, 2},
        {239, 0, 2},
    }};
    ASSERT_NO_FATAL_FAILURE(load_city_block("camera_gate", tiles, {13.626f, 12.343f, 0.0f}));
    camera.distance = 5.0f;
    const auto start = tick();
    PreviewInputSample pan{};
    pan.pan_axis.x = -1.0f;
    for (int frame = 0; frame < 60; ++frame) {
        tick(pan);
    }
    ASSERT_GT(glm::length(state.wall_offset), 0.5f);
    PreviewInputSample home{};
    home.recenter_camera = true;
    EXPECT_LT(glm::distance(tick(home), start), 0.05f);
    EXPECT_LT(glm::distance(tick(), start), 0.05f);

    const auto check_turn = [&]() {
        SCOPED_TRACE(camera.distance);
        const auto initial = tick();
        PreviewInputSample turn{};
        turn.look_axis.x = glm::radians(360.0f) / (2.5f * pc_camera_look_radians_per_second);
        for (int frame = 0; frame < 270; ++frame) {
            if (frame == 150) { turn = {}; }
            tick(turn);
            const auto& view = viewer.camera();
            const auto clip = view.get_projection_matrix() * view.get_view_matrix() * glm::vec4{camera.focus, 1.0f};
            ASSERT_LT(std::max(std::abs(clip.x), std::abs(clip.y)), clip.w) << frame;
        }
        EXPECT_LT(glm::distance(viewer.camera().get_position(), initial), 0.05f);
    };
    check_turn();

    // Beside the eastern tower a wall can hold the eye on the opposite
    // side of the actor during a turn at the default zoom.
    state = {};
    camera = {};
    camera.focus = {26.397f, 12.474f, k_live_camera_focus_height_offset};
    camera.yaw = glm::radians(67.5f);
    check_turn();
}

TEST(LivePlayClientTest, LowFollowCameraKeepsItsHeadingAsTheActorApproachesAWall)
{
    using namespace nw::physics;
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);
    const PhysicsPrimitiveShapeInput wall{.kind = PhysicsShapeKind::box, .half_extents = {0.01f, 6.0f, 3.0f}};
    PhysicsShapeResult shape{};
    ASSERT_EQ(create_primitive_shapes(world, std::span{&wall, 1}, std::span{&shape, 1}).output_count, 1u);
    const PhysicsBodyCreateInput solid{.shape = shape.id, .position = {0.0f, 0.0f, 3.0f}, .layer = PhysicsLayer::camera_structural};
    PhysicsBodyCreateResult body{};
    ASSERT_EQ(create_bodies(world, std::span{&solid, 1}, std::span{&body, 1}).output_count, 1u);

    render::viewer::PreviewRenderResources resources{nullptr};
    render::viewer::ViewerSession viewer{resources};
    for (int hz : {30, 60, 120}) {
        for (float heading : {0.0f, glm::radians(30.0f)}) {
            PhysicsCameraState state{};
            PreviewCameraState camera{};
            camera.distance = 3.0f;
            camera.pitch += -0.1f - camera.view_pitch();
            camera.yaw = heading;
            for (int frame = 0; frame <= 2 * hz; ++frame) {
                // The actor walks to within 15 cm of the face. The camera sphere
                // stops first, and the actor passes its center on the final steps.
                camera.focus = {4.15f - 2.0f * static_cast<float>(frame) / static_cast<float>(hz), 0.0f, 1.25f};
                apply_live_preview_camera_with_occlusion(viewer, camera, ObjectHandle{}, 1.0f / static_cast<float>(hz), &world, &state, frame == 0);
                const auto forward = viewer.camera().get_forward();
                ASSERT_NEAR(std::atan2(forward.y, forward.x), heading, 0.01f);
                ASSERT_NEAR(forward.z, -std::sin(0.1f), 0.01f);
                ASSERT_GE(viewer.camera().get_position().x, 0.3f);
                EXPECT_EQ(viewer.camera_occlusion_config().focus_position, camera.focus);
            }
            EXPECT_GT(glm::length(state.wall_offset), 2.0f);
            // Walk back into open space and stop before the offset has eased
            // away. A turn can finish settling, but follow stops with the actor.
            camera.focus.x = 4.15f;
            const float dt = 1.0f / static_cast<float>(hz);
            apply_live_preview_camera_with_occlusion(viewer, camera, ObjectHandle{}, dt, &world, &state);
            const auto stopped = viewer.camera().get_position();
            ASSERT_GT(glm::length(state.wall_offset), 0.5f);
            for (int frame = 0; frame < hz; ++frame) {
                apply_live_preview_camera_with_occlusion(viewer, camera, ObjectHandle{}, dt, &world, &state);
                ASSERT_LT(glm::distance(viewer.camera().get_position(), stopped), 1.0e-5f);
            }
        }
    }
}

#endif // ROLLNW_TEST_HAS_SCENE

} // namespace
} // namespace nw::toolset
