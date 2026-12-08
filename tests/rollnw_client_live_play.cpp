#include <gtest/gtest.h>

#include "client_input_routes.hpp"
#include "live_play_hud.hpp"
#include "live_session.hpp"

#include <nw/gameplay/conversation.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_world.hpp>

#ifdef ROLLNW_TEST_HAS_SCENE
#include "live_play_runtime.hpp"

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
    EXPECT_TRUE(hud.dm_areas[0].is_current);
    EXPECT_EQ(hud.dm_areas[0].area_name, "Town Square");
    EXPECT_FALSE(hud.dm_areas[1].is_current);
    EXPECT_EQ(hud.dm_areas[1].area_resref, "crypt_01");
    EXPECT_EQ(hud.dm_areas[1].area_name, "Ancient Crypt");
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
    EXPECT_NEAR(camera.focus.z, 1.0f + k_live_camera_focus_height_offset, 1e-4f);

    ASSERT_EQ(updates.spatial_rows.size(), 4u);
    EXPECT_EQ(updates.spatial_rows[0].owner, hero);
    EXPECT_EQ(updates.spatial_rows[0].area, session.area_handle.id);
    EXPECT_NEAR(updates.spatial_rows[0].position.x, 2.0f, 1e-4f);
    EXPECT_NEAR(updates.spatial_rows[0].position.y, 1.0f, 1e-4f);
    EXPECT_NEAR(updates.spatial_rows[0].orientation.x, std::cos(0.5f), 1e-4f);
    EXPECT_NEAR(updates.spatial_rows[0].orientation.y, std::sin(0.5f), 1e-4f);
    EXPECT_FLOAT_EQ(updates.spatial_rows[0].scale.x, 1.0f);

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
    ASSERT_TRUE(update_live_follow_camera(camera, cam_in, 0.05));
    EXPECT_GE(camera.pitch, -1.45f);
    EXPECT_LE(camera.pitch, -0.05f);
    EXPECT_GE(camera.distance, 2.0f);
    EXPECT_LE(camera.distance, 40.0f);

    PreviewInputSample bad_cam{};
    bad_cam.zoom_delta = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(update_live_follow_camera(camera, bad_cam, 0.016));
    EXPECT_FALSE(update_live_follow_camera(camera, cam_in, -0.1));
}

TEST(LivePlayClientTest, ComputeLiveDayNightElapsedSecondsUsesModuleClockAndDawnDusk)
{
    constexpr float kCycle = render::viewer::kAreaDayNightCycleSeconds;

    // Default NWN cadence: 2 real minutes per game hour at 60 Hz => 7200 ticks/hour.
    LiveModuleTimeConfig cfg{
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
    LiveModuleTimeConfig slow_cfg{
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
    LiveModuleTimeConfig invalid_cfg{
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

#endif // ROLLNW_TEST_HAS_SCENE

} // namespace
} // namespace nw::toolset
