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
#include "preview_session.hpp"
#include "render_test_gfx.hpp"
#include "test_nwn_root.hpp"
#include <nw/formats/Image.hpp>
#include <nw/render/viewer/device.hpp>

#include <nw/kernel/Strings.hpp>
#include <nw/nav/NavObstacleInputs.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/visual_playback.hpp>
#include <nw/rules/combat.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/workspace_views.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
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
            server::SimConversationReplyRow{.reply_index = 0, .text = "Tell me rumors.", .tag = "Lore", .check = "Insight 10", .locked_reason = "Missing seal"},
            server::SimConversationReplyRow{.reply_index = 2, .text = "Farewell."},
        },
    };
    (void)apply_live_conversation_snapshots(session, std::span{&ctrl_conv, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_TRUE(hud.conversation_visible);
    const auto conversation_revision = hud.conversation_revision;
    EXPECT_GT(conversation_revision, 0u);
    session.resync_in_progress = true;
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.conversation_revision, conversation_revision);
    session.resync_in_progress = false;
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.speaker_tag, "innkeeper");
    EXPECT_EQ(hud.conversation_role_badge, "Controller");
    EXPECT_TRUE(hud.can_select_reply);
    EXPECT_EQ(hud.entry_text, "Welcome, adventurer.");
    ASSERT_EQ(hud.replies.size(), 2u);
    EXPECT_EQ(hud.replies[1].reply_index, 2u);

    EXPECT_EQ(hud.replies[0].tag, "Lore");
    EXPECT_EQ(hud.replies[0].check, "Insight 10");
    EXPECT_EQ(hud.replies[0].locked_reason, "Missing seal");
    EXPECT_FALSE(select_live_play_hud_reply(session, hud, 0u));
    // Invalid reply index is rejected cleanly.
    EXPECT_FALSE(select_live_play_hud_reply(session, hud, 99u));
    EXPECT_TRUE(toggle_live_play_hud_history(session, hud));
    ASSERT_EQ(hud.history.size(), 1u);
    EXPECT_FALSE(select_live_play_hud_reply(session, hud, 2u));
    EXPECT_FALSE(leave_live_play_hud_conversation(session, hud));
    EXPECT_FALSE(toggle_live_play_hud_history(session, hud));
    // Valid reply index + abort enqueue commands.
    EXPECT_TRUE(select_live_play_hud_reply(session, hud, 2u));
    EXPECT_TRUE(leave_live_play_hud_conversation(session, hud));

    std::array<server::SimCommandPacket, 2> packets{};
    ASSERT_EQ(drain_live_command_packets(session, packets), 1u);
    ASSERT_EQ(packets[0].commands.size(), 2u);
    EXPECT_EQ(packets[0].commands[0].kind, server::SimCommandKind::select_conversation_reply);
    EXPECT_EQ(packets[0].commands[0].param0, 2);
    EXPECT_EQ(packets[0].commands[1].kind, server::SimCommandKind::abort_conversation);

    // An observer may leave without aborting the controller.
    server::SimConversationSnapshot obs_conv = ctrl_conv;
    obs_conv.tick = 16;
    obs_conv.role = static_cast<uint8_t>(server::SimConversationRole::observer);
    (void)apply_live_conversation_snapshots(session, std::span{&obs_conv, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_TRUE(hud.conversation_visible);
    EXPECT_EQ(hud.conversation_role_badge, "Observing");
    EXPECT_FALSE(hud.can_select_reply);
    EXPECT_FALSE(select_live_play_hud_reply(session, hud, 0u));
    auto next_turn = obs_conv;
    next_turn.selected_reply = 2;
    next_turn.entry_text = "Good travels.";
    next_turn.replies.clear();
    (void)apply_live_conversation_snapshots(session, {&next_turn, 1});
    ASSERT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.observed_reply, "Farewell.");
    EXPECT_FALSE(select_live_play_hud_reply(session, hud, 2u));
    EXPECT_TRUE(leave_live_play_hud_conversation(session, hud));
    ASSERT_EQ(drain_live_command_packets(session, packets), 1u);
    ASSERT_EQ(packets[0].commands.size(), 1u);
    EXPECT_EQ(packets[0].commands[0].param0, 1);

    // Ended conversation hides panel.
    server::SimConversationSnapshot ended_conv = obs_conv;
    ended_conv.tick = 17;
    ended_conv.status = static_cast<uint8_t>(gameplay::ConversationStatus::ended);
    (void)apply_live_conversation_snapshots(session, std::span{&ended_conv, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_FALSE(hud.conversation_visible);
    EXPECT_TRUE(hud.replies.empty());

    EXPECT_TRUE(toggle_live_play_hud_history(session, hud));
    ASSERT_GE(hud.history.size(), 3u);
    EXPECT_EQ(hud.history[hud.history.size() - 3].text, "Farewell.");
    EXPECT_FALSE(toggle_live_play_hud_history(session, hud));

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

TEST(LivePlayClientTest, SpellGesturesAndSocketsFollowTheActiveTable)
{
    using namespace render::viewer;
    if (!test::has_full_game_assets()) { GTEST_SKIP() << "Desktop spell models unavailable"; }
    PreviewScene scene;
    AreaCreatureAnimationInput input;
    struct Example {
        int id;
        const char* conjure;
        const char* cast;
    };
    for (const auto& spell : {Example{107, "conjure1", "castout"}, {58, "conjure1", "castarea"},
             {32, "conjure1", "castpoint"}, {102, "conjure1", "castself"}, {100, "conjure2", "castup"},
             {0, "conjure2", "castarea"}, {25, "conjure1", "castout"}}) {
        SCOPED_TRACE(spell.id);
        apply_cast_animation(input, 0.f, 0, spell.id, 150, &scene);
        ASSERT_TRUE(scene.cast_recipes.contains(input.cast_key));
        const auto& recipe = scene.cast_recipes.at(input.cast_key);
        EXPECT_EQ(recipe.conjure_clip, spell.conjure);
        EXPECT_EQ(recipe.cast_clip, spell.cast);
        EXPECT_FLOAT_EQ(recipe.follow_through, spell.id == 102 ? 1.f : 0.f);
        if (spell.id == 102) {
            EXPECT_FLOAT_EQ(recipe.conjure_fraction, 0.75f);
            EXPECT_EQ(recipe.conjure.particles, recipe.cast.particles);
            ASSERT_EQ(recipe.cast.lights.size(), 1u);
            const auto& colors = recipe.cast.lights.front().colors;
            ASSERT_EQ(colors.size(), 7u);
            EXPECT_LT(colors[1].value.r, 0.25f);
            EXPECT_GT(colors[2].value.r, 0.95f);
        }
        EXPECT_EQ(recipe.conjure.target_socket, std::string_view{spell.conjure} == "conjure2" ? "headconjure" : "handconjure");
    }
    apply_cast_animation(input, 1.f, 0, 690, 150, &scene);
    ASSERT_TRUE(scene.cast_recipes.contains(input.cast_key));
    EXPECT_EQ(scene.cast_recipes.at(input.cast_key).cast.target_socket, "headconjure");
}

TEST(LivePlayClientTest, FollowThroughRequiresImpactAndYieldsToMovementAndNewActions)
{
    using namespace render::viewer;
    using Action = AreaCreatureActionAnimation;
    const auto caster = make_handle(1, ObjectType::creature);
    PreviewScene scene;
    scene.cast_recipes[1].follow_through = 1.f;
    PlaySounds sounds;
    const auto sync = [&](AreaCreatureAnimationInput input) {
        sync_cast_visuals(scene, {&input, 1}, sounds);
    };
    const auto cast = AreaCreatureAnimationInput{.owner = caster, .action_time = 0.49f, .action = Action::cast, .action_duration = 0.5f, .cast_key = 1};
    sync(cast);
    sync({.owner = caster});
    EXPECT_TRUE(scene.casts.empty());
    sync(cast);
    sync({.owner = caster, .cast_applied = true});
    ASSERT_EQ(scene.casts.size(), 1u);
    EXPECT_FLOAT_EQ(scene.casts.front().recovery, 0.f);
    sync({.owner = caster, .locomotion = AreaCreatureLocomotion::walking_forward, .cast_applied = true});
    EXPECT_TRUE(scene.casts.empty());
    sync(cast);
    sync({.owner = caster, .cast_applied = true});
    sync({.owner = caster, .action = Action::drink, .cast_applied = true});
    EXPECT_TRUE(scene.casts.empty());
}

TEST(LivePlayClientTest, SoundOnlyCastPlaysEachPhaseOnceAndStopsOnInterruption)
{
    using namespace render::viewer;
    const auto caster = make_handle(1, ObjectType::creature);
    PreviewScene scene;
    auto& recipe = scene.cast_recipes[1];
    recipe.conjure.sound = Resref{"conjuring"};
    recipe.cast.sound = Resref{"casting"};
    PlaySounds sounds;
    std::array inputs{AreaCreatureAnimationInput{.owner = caster, .action = AreaCreatureActionAnimation::conjure, .action_duration = 1.f, .cast_key = 1}};
    sync_cast_visuals(scene, inputs, sounds);
    inputs[0].action_time = 0.1f;
    sync_cast_visuals(scene, inputs, sounds);
    ASSERT_EQ(sounds.size(), 1u);
    EXPECT_EQ(sounds.front().resource.view(), "conjuring");
    inputs[0].action = AreaCreatureActionAnimation::cast;
    sync_cast_visuals(scene, inputs, sounds);
    sync_cast_visuals(scene, inputs, sounds);
    ASSERT_EQ(sounds.size(), 2u);
    EXPECT_EQ(sounds.back().resource.view(), "casting");
    EXPECT_FLOAT_EQ(sounds.back().offset_seconds, 0.1f);
    inputs[0] = {.owner = caster};
    sync_cast_visuals(scene, inputs, sounds);
    ASSERT_EQ(sounds.size(), 3u);
    EXPECT_TRUE(sounds.back().resource.empty());
    EXPECT_EQ(sounds.back().caster, caster);
    EXPECT_TRUE(scene.particles.empty());
    EXPECT_TRUE(scene.casts.empty());
}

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

TEST(LivePlayClientTest, WindupCanBeCancelledAndOnlyContactCommitsTheGuardAndDamage)
{
    using Action = render::viewer::AreaCreatureActionAnimation;
    using Event = server::SimEventKind;
    LivePlaySession session;
    session.world = 7;
    session.area_handle = make_handle(5, ObjectType::area);
    const auto hero = make_handle(42, ObjectType::creature);
    const auto wolf = make_handle(43, ObjectType::creature);
    session.controlled_actor = hero;
    server::SimPoseFrame poses{.world = 7, .area = session.area_handle, .actors = {{.actor = hero}, {.actor = wolf, .hp_current = 8, .hp_max = 8}}};
    PreviewCameraState camera{};
    LiveSceneFrameUpdates scene;
    const auto sample = [&](uint64_t tick, std::vector<server::SimEventRow> rows) {
        poses.tick = tick;
        const double now = static_cast<double>(tick) / 60.0;
        ASSERT_EQ(apply_live_pose_frames(session, {&poses, 1}, now).applied, 1u);
        if (!rows.empty()) {
            server::SimEventBatch batch{.world = 7, .tick = tick, .area = session.area_handle, .events = std::move(rows)};
            ASSERT_EQ(apply_live_event_batches(session, {&batch, 1}).applied, 1u);
        }
        ASSERT_TRUE(build_live_scene_frame_updates(session, now, camera, scene));
        ASSERT_EQ(scene.creature_animations.size(), 2u);
    };
    server::SimEventRow start{.source = hero, .target = wolf, .value0 = 30, .kind = Event::attack_windup};
    auto invalid = start;
    invalid.value0 = 256;
    ASSERT_NO_FATAL_FAILURE(sample(57, {invalid}));
    EXPECT_EQ(scene.creature_animations[0].action, Action::none);
    ASSERT_NO_FATAL_FAILURE(sample(60, {start}));
    ASSERT_NO_FATAL_FAILURE(sample(75, {}));
    EXPECT_EQ(scene.creature_animations[0].action, Action::swing);
    EXPECT_FLOAT_EQ(scene.creature_animations[0].action_time, 0.25f);
    EXPECT_FALSE(session.actors[0].alternate_guard);
    EXPECT_EQ(session.outcomes.front().event.kind, Event::none);
    EXPECT_TRUE(scene.damage.empty());
    ASSERT_NO_FATAL_FAILURE(sample(78, {{.source = hero, .kind = Event::attack_windup}}));
    EXPECT_EQ(scene.creature_animations[0].action, Action::none);
    EXPECT_FALSE(session.actors[0].alternate_guard);

    ASSERT_NO_FATAL_FAILURE(sample(90, {start}));
    server::SimEventRow hit{.source = hero, .target = wolf, .value0 = 4, .value1 = int(AttackResult::hit_by_roll), .kind = Event::attack_resolved, .flags = 30u << 8};
    poses.actors[1].hp_current = 4;
    ASSERT_NO_FATAL_FAILURE(sample(120, {hit}));
    EXPECT_TRUE(session.actors[0].alternate_guard);
    EXPECT_FALSE(scene.creature_animations[0].alternate_guard);
    EXPECT_FLOAT_EQ(scene.creature_animations[0].action_time, 0.5f);
    EXPECT_EQ(scene.creature_animations[1].action, Action::flinch);
    EXPECT_FLOAT_EQ(scene.creature_animations[1].action_time, 0.0f);
    ASSERT_EQ(scene.damage.size(), 1u);
    EXPECT_FLOAT_EQ(scene.damage.front().progress, 0.0f);
    LivePlayHudState hud;
    ASSERT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.opponent_hp, 4);
    EXPECT_EQ(hud.outcomes.front().value0, 4);

    auto miss = hit;
    miss.value0 = 0;
    miss.value1 = int(AttackResult::miss_by_roll);
    ASSERT_NO_FATAL_FAILURE(sample(180, {start}));
    ASSERT_NO_FATAL_FAILURE(sample(210, {miss}));
    EXPECT_TRUE(scene.creature_animations[0].alternate_guard);
    EXPECT_FALSE(session.actors[0].alternate_guard);
    EXPECT_EQ(scene.creature_animations[1].action, Action::dodge);
    EXPECT_TRUE(scene.damage.empty());

    // A mid-swing baseline discards the start. Recover from the reliable
    // resolution even when the dead pose was received first.
    poses.flags = server::sim_pose_frame_flag_baseline;
    ASSERT_NO_FATAL_FAILURE(sample(288, {}));
    poses.flags = 0;
    poses.actors[1].hp_current = 0;
    poses.actors[1].pose_flags = server::pose_flag_dead;
    hit.value2 = 1;
    hit.flags |= 1u;
    ASSERT_NO_FATAL_FAILURE(sample(300, {hit}));
    EXPECT_FLOAT_EQ(scene.creature_animations[0].action_time, 0.5f);
    EXPECT_EQ(scene.creature_animations[1].action, Action::fall);
    EXPECT_FLOAT_EQ(scene.creature_animations[1].action_time, 0.0f);
    ASSERT_EQ(scene.damage.size(), 1u);
    EXPECT_FLOAT_EQ(scene.damage.front().progress, 0.0f);
}

TEST(LivePlayClientTest, LethalContactFallsOnceAndBaselinesStartAtRest)
{
    using Loc = render::viewer::AreaCreatureLocomotion;
    using Action = render::viewer::AreaCreatureActionAnimation;
    LivePlaySession session;
    session.world = 7;
    session.area_handle = make_handle(5, ObjectType::area);
    const auto hero = make_handle(42, ObjectType::creature);
    const auto wolf = make_handle(43, ObjectType::creature);
    server::SimPoseFrame frame{.world = 7, .tick = 54, .area = session.area_handle, .actors = {{.actor = hero, .hp_current = 20, .hp_max = 20}, {.actor = wolf, .hp_current = 4, .hp_max = 8}}};
    ASSERT_EQ(apply_live_pose_frames(session, {&frame, 1}, 0.9).applied, 1u);
    server::SimEventBatch events{.world = 7, .tick = 60, .area = session.area_handle, .events = {{.source = hero, .target = wolf, .value0 = 4, .value1 = int(AttackResult::hit_by_roll), .value2 = 1, .kind = server::SimEventKind::attack_resolved}}};
    ASSERT_EQ(apply_live_event_batches(session, {&events, 1}).applied, 1u);
    PreviewCameraState camera{};
    LiveSceneFrameUpdates scene;
    auto sample = [&](uint64_t tick) {
        frame.tick = tick;
        const double now = static_cast<double>(tick) / 60.0;
        ASSERT_EQ(apply_live_pose_frames(session, {&frame, 1}, now).applied, 1u);
        ASSERT_TRUE(build_live_scene_frame_updates(session, now, camera, scene));
        ASSERT_EQ(scene.creature_animations.size(), 2u);
    };
    frame.actors[1].hp_current = 0;
    frame.actors[1].pose_flags = server::pose_flag_dead;
    ASSERT_NO_FATAL_FAILURE(sample(60));
    EXPECT_EQ(scene.poses[1].hp_current, 0);
    EXPECT_EQ(scene.creature_animations[0].action, Action::swing);
    EXPECT_TRUE(scene.creature_animations[1].combat_ready);
    EXPECT_TRUE(scene.damage.empty());
    ASSERT_NO_FATAL_FAILURE(sample(90));
    ASSERT_EQ(scene.damage.size(), 1u);
    EXPECT_EQ(scene.damage.front().amount, 4);
    EXPECT_FLOAT_EQ(scene.damage.front().progress, 0.0f);
    EXPECT_EQ(scene.creature_animations[1].action, Action::fall);
    EXPECT_FLOAT_EQ(scene.creature_animations[1].action_time, 0.0f);
    ASSERT_NO_FATAL_FAILURE(sample(120));
    EXPECT_FLOAT_EQ(scene.creature_animations[1].action_time, 0.5f);
    ASSERT_EQ(scene.damage.size(), 1u);
    EXPECT_FLOAT_EQ(scene.damage.front().progress, 0.5f);
    ASSERT_NO_FATAL_FAILURE(sample(150));
    EXPECT_TRUE(scene.damage.empty());
    EXPECT_EQ(scene.creature_animations[1].action, Action::none);
    EXPECT_EQ(scene.creature_animations[1].locomotion, Loc::dead);
    frame.actors[1].hp_current = 4;
    frame.actors[1].pose_flags = 0;
    ASSERT_NO_FATAL_FAILURE(sample(153));
    EXPECT_EQ(scene.creature_animations[1].locomotion, Loc::idle);
    EXPECT_EQ(session.actors[1].death_tick, UINT64_MAX);
    frame.flags = server::sim_pose_frame_flag_baseline;
    frame.actors[1].hp_current = 0;
    ASSERT_NO_FATAL_FAILURE(sample(156));
    EXPECT_EQ(scene.creature_animations[1].action, Action::none);
    EXPECT_EQ(scene.creature_animations[1].locomotion, Loc::dead);
}

TEST(LivePlayClientTest, DamageOverlapsWithoutMissesAndResetsOnBaseline)
{
    LivePlaySession client;
    const auto hero = make_handle(1, ObjectType::creature);
    const auto enemy = make_handle(2, ObjectType::creature);
    client.controlled_actor = hero;
    server::SimPoseFrame poses{.world = 1, .tick = 60, .actors = {{.actor = hero}, {.actor = enemy}}};
    poses.actors[1].pose_flags = server::sim_pose_flag_hostile;
    apply_live_pose_frames(client, {&poses, 1}, 1.0);
    EXPECT_TRUE(is_live_hostile(client, enemy));
    EXPECT_FALSE(is_live_hostile(client, hero));
    EXPECT_FALSE(is_live_hostile(client, make_handle(2, ObjectType::creature, 2)));
    server::SimEventBatch hits{.world = 1, .tick = 60};
    for (const int amount : {-1, 1, 3, 0, 8}) {
        hits.events.push_back({.source = hero, .target = enemy, .value0 = amount, .value1 = int(amount == 8 ? AttackResult::hit_by_critical : AttackResult::hit_by_roll), .kind = server::SimEventKind::attack_resolved});
    }
    hits.events.push_back({.source = hero, .target = enemy, .value1 = int(AttackResult::miss_by_roll), .kind = server::SimEventKind::attack_resolved});
    apply_live_event_batches(client, {&hits, 1});
    PreviewCameraState camera{};
    LiveSceneFrameUpdates scene;
    poses.tick = 90;
    poses.flags = server::sim_pose_frame_flag_paused;
    apply_live_pose_frames(client, {&poses, 1}, 1.5);
    ASSERT_TRUE(build_live_scene_frame_updates(client, 3.5, camera, scene));
    ASSERT_EQ(scene.damage.size(), 3u);
    EXPECT_EQ(scene.damage[0].amount, 8);
    EXPECT_TRUE(scene.damage[0].critical);
    EXPECT_EQ(scene.damage[1].amount, 0);
    EXPECT_EQ(scene.damage[2].amount, 3);
    poses.flags = server::sim_pose_frame_flag_baseline;
    poses.actors[1].pose_flags |= server::pose_flag_dead;
    apply_live_pose_frames(client, {&poses, 1}, 3.5);
    EXPECT_FALSE(is_live_hostile(client, enemy));
    ASSERT_TRUE(build_live_scene_frame_updates(client, 3.5, camera, scene));
    EXPECT_TRUE(scene.damage.empty());
}

TEST(LivePlayClientTest, CombatEventsAnimateOnceAndExpireWithoutChangingVitals)
{
    using Action = render::viewer::AreaCreatureActionAnimation;
    using Event = server::SimEventKind;
    LivePlaySession session;
    session.world = 7;
    session.area_handle = make_handle(5, ObjectType::area);
    const auto hero = make_handle(42, ObjectType::creature);
    const auto wolf = make_handle(43, ObjectType::creature);
    const auto sword = make_handle(44, ObjectType::item);
    session.controlled_actor = hero;
    session.area_view.emplace();
    session.area_view->view.objects.push_back({.object = sword});
    server::SimPoseFrame frame{.world = 7, .tick = 60, .area = session.area_handle, .actors = {{.actor = hero, .hp_current = 20, .hp_max = 20}, {.actor = wolf, .hp_current = 4, .hp_max = 8}}};
    ASSERT_EQ(apply_live_pose_frames(session, {&frame, 1}, 1.0).applied, 1u);
    server::SimEventBatch events{.world = 7, .tick = 60, .area = session.area_handle, .events = {{.source = hero, .target = wolf, .value0 = 4, .value1 = int(AttackResult::hit_by_roll), .kind = Event::attack_resolved}}};
    ASSERT_EQ(apply_live_event_batches(session, {&events, 1}).applied, 1u);
    PreviewCameraState camera{};
    LiveSceneFrameUpdates scene;
    ASSERT_TRUE(build_live_scene_frame_updates(session, 1.05, camera, scene));
    ASSERT_EQ(scene.creature_animations.size(), 2u);
    EXPECT_EQ(scene.creature_animations[0].action, Action::swing);
    EXPECT_FALSE(scene.creature_animations[0].alternate_guard);
    EXPECT_NEAR(scene.creature_animations[0].action_time, 0.05f, 1e-5f);
    EXPECT_EQ(scene.creature_animations[1].action, Action::none);
    EXPECT_TRUE(scene.damage.empty());
    frame.tick = 90;
    frame.actors[0].action_kind = uint8_t(gameplay::ActionKind::attack);
    frame.actors[0].action_phase = uint8_t(gameplay::ActionPhase::attacking);
    apply_live_pose_frames(session, {&frame, 1}, 1.5);
    ASSERT_TRUE(build_live_scene_frame_updates(session, 1.5, camera, scene));
    EXPECT_EQ(scene.creature_animations[1].action, Action::flinch);
    EXPECT_FLOAT_EQ(scene.creature_animations[1].action_time, 0);
    ASSERT_EQ(scene.damage.size(), 1u);
    EXPECT_EQ(scene.damage[0].pose_index, 1u);
    EXPECT_EQ(scene.damage[0].amount, 4);
    EXPECT_FLOAT_EQ(scene.damage[0].progress, 0.0f);
    LivePlayHudState hud;
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.opponent_hp, 4);
    EXPECT_EQ(hud.outcomes.front().value0, 4);
    EXPECT_FALSE(sync_live_play_hud_state(session, hud));

    events.tick = 59;
    events.events[0].value1 = int(AttackResult::miss_by_roll);
    events.events[0].value0 = 0;
    EXPECT_EQ(apply_live_event_batches(session, {&events, 1}).dropped_stale, 1u);
    frame.tick = 150;
    apply_live_pose_frames(session, {&frame, 1}, 2.5);
    ASSERT_TRUE(build_live_scene_frame_updates(session, 2.5, camera, scene));
    EXPECT_EQ(scene.creature_animations[0].action, Action::none);
    EXPECT_TRUE(scene.creature_animations[0].combat_ready);
    EXPECT_TRUE(scene.creature_animations[0].alternate_guard);
    EXPECT_EQ(scene.creature_animations[1].action, Action::none);
    EXPECT_FALSE(scene.creature_animations[1].combat_ready);
    events.tick = 150;
    apply_live_event_batches(session, {&events, 1});
    apply_live_event_batches(session, {&events, 1}); // Same tick, same swing.
    ASSERT_TRUE(build_live_scene_frame_updates(session, 2.5, camera, scene));
    EXPECT_EQ(scene.creature_animations[0].action, Action::swing);
    EXPECT_TRUE(scene.creature_animations[0].alternate_guard);
    EXPECT_FALSE(session.actors[0].alternate_guard);
    EXPECT_EQ(scene.creature_animations[1].action, Action::dodge);
    EXPECT_TRUE(scene.damage.empty());
    frame.tick = 153;
    frame.actors[1].pose_flags = server::pose_flag_dead;
    apply_live_pose_frames(session, {&frame, 1}, 2.55);
    ASSERT_TRUE(build_live_scene_frame_updates(session, 2.55, camera, scene));
    EXPECT_EQ(scene.creature_animations[1].action, Action::fall);
    EXPECT_EQ(scene.creature_animations[1].locomotion, render::viewer::AreaCreatureLocomotion::dead);

    events.events[0] = {.source = hero, .target = sword, .value0 = int(gameplay::ActionKind::pickup), .kind = Event::item_transferred, .status = uint8_t(gameplay::ActionStatus::applied)};
    apply_live_event_batches(session, {&events, 1});
    std::vector<ObjectHandle> doors, picks;
    std::vector<uint32_t> indices;
    collect_live_interactive_pick_candidates(session, doors, indices, picks);
    EXPECT_EQ(std::ranges::count(picks, sword), 0);
    EXPECT_EQ(std::ranges::count(picks, wolf), 0);
    events.events[0].value0 = int(gameplay::ActionKind::drop);
    apply_live_event_batches(session, {&events, 1});
    collect_live_interactive_pick_candidates(session, doors, indices, picks);
    EXPECT_EQ(std::ranges::count(picks, sword), 1);
    events.events[0] = {.kind = Event::resync_required};
    apply_live_event_batches(session, {&events, 1});
    EXPECT_TRUE(sync_live_play_hud_state(session, hud));
    EXPECT_EQ(hud.outcomes.front().kind, Event::none);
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
    // A replicated drink can overlap the end of interpolated locomotion.
    f0.actors[0].item_pose = gameplay::drink_pose_start + 30;
    (void)apply_live_pose_frames(session, std::span{&f0, 1}, 10.0);

    server::SimPoseFrame f1 = f0;
    f1.tick = 13;
    f1.flags = 0;
    f1.actors[0].position = {4.0f, 2.0f, 1.0f};
    // A change of stance starts a new cursor. Do not interpolate across the flag.
    f1.actors[0].item_pose |= gameplay::drink_pose_guard;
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
    EXPECT_EQ(updates.creature_animations[0].action, render::viewer::AreaCreatureActionAnimation::drink);
    EXPECT_TRUE(updates.creature_animations[0].combat_ready);
    EXPECT_FLOAT_EQ(updates.creature_animations[0].action_time, 0.5f);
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
    const std::array<std::string_view, 6> roles{"game_door", "game_trap", "game_use", "game_hold_00", "unknown_role", "game_magic"};
    std::array<std::string, 6> resolved{};
    ASSERT_TRUE(nw::kernel::runtime().profile_cursor_resources(roles, resolved));
    EXPECT_EQ(resolved[0], "gui_mp_dooru");
    EXPECT_EQ(resolved[1], "gui_mp_disarmu");
    EXPECT_EQ(resolved[2], "gui_mp_useu");
    EXPECT_EQ(resolved[3], "gui_mp_arrun00");
    EXPECT_TRUE(resolved[4].empty());
    EXPECT_EQ(resolved[5], "gui_mp_magicu");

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

// Leave a replayable project next to the camera fixtures. Load through the
// normal project, profile and resource paths rather than injecting a dialog.
void build_scout_block(Area* block)
{
    auto& objects = kernel::objects();
    block->resref = Resref{"scout_gate"};
    block->name.add(LanguageID::english, "Scout at the gate");
    // A short loop lets a playtester see the storm arrive and clear during
    // the two visits. Each key owns the transition to the following key.
    block->weather_track = {
        {5, {.wind_x = 0.12f}},
        {4, {.wind_x = 0.35f, .cloud_cover = 0.75f, .haze = 0.12f}},
        {4, {.rain = 1, .wind_x = 0.7f, .wind_y = 0.3f, .cloud_cover = 1, .haze = 0.55f, .lightning = 0.5f, .wetness = 0.95f}},
        {4, {.rain = 0.35f, .snow = 0.35f, .wind_x = 0.6f, .wind_y = 0.3f, .cloud_cover = 0.85f, .haze = 0.4f, .wetness = 1}},
        {4, {.snow = 1, .wind_x = 0.8f, .wind_y = 0.6f, .cloud_cover = 1, .haze = 1, .wetness = 0.8f}},
        {5, {.wind_x = 0.2f, .cloud_cover = 0.35f, .wetness = 0.75f}},
    };
    block->tileset_resref = Resref{"tcn01"};
    block->width = block->height = 3;
    block->tiles = {{281, 0, 0}, {207, 0, 2}, {207, 0, 1},
        {280, 0, 0}, {204, 0, 3}, {207, 0, 0},
        {208, 0, 3}, {17, 0, 1}, {202, 0, 1}};
    auto* guide = objects.load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(guide, nullptr);
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.scout_setup", R"(
import core.types as T;
import nwn1.propsets as Props;
fn bind_scout(c: Creature) {
    var cd = get_propset!(Props.CreatureDescriptor)(c);
    cd.conversation = T.resref("scout_talk");
    cd.on_spawn = T.resref("");
    cd.on_conversation = T.resref("");
    cd.on_heartbeat = T.resref("");
    cd.on_attacked = T.resref("");
    cd.on_damaged = T.resref("");
    cd.on_death = T.resref("");
    // The source UTC uses a custom head. This project loads no HAKs.
    var appearance = get_propset!(Props.CreatureAppearance)(c);
    appearance.body_part_head = 1;
    // The scout is allied with the player, unlike the source UTC.
    var health = get_propset!(Props.CreatureHealth)(c);
    health.faction_id = 0;
}
)"),
        nullptr);
    auto arg = smalls::Value::make_object(guide->handle());
    arg.type_id = rt.object_subtype_for_tag(ObjectType::creature);
    ASSERT_TRUE(rt.execute_script("test.scout_setup", "bind_scout", {arg}).ok());
    ASSERT_TRUE(objects.components().set_position(guide->handle(), {13.3f, 18.8f, 0.2f}));
    ASSERT_TRUE(objects.components().set_orientation(guide->handle(), {0, -1, 0}));
    block->creatures.push_back(guide);
}

} // namespace

void write_missing_patrol(const std::filesystem::path& project, bool dm)
{
    namespace fs = std::filesystem;
    auto& objects = kernel::objects();
    auto* block = objects.make<Area>();
    ASSERT_NE(block, nullptr);
    ASSERT_NO_FATAL_FAILURE(build_scout_block(block));
    block->weather_track = {
        {18, {.wind_x = 0.15f}},
        {15, {.wind_x = 0.4f, .cloud_cover = 0.8f, .haze = 0.1f}},
        {38, {.rain = 1, .wind_x = 0.65f, .wind_y = 0.3f, .cloud_cover = 1, .haze = 0.35f, .lightning = 0.65f, .wetness = 1}},
        {24, {.wind_x = 0.25f, .cloud_cover = 0.3f, .wetness = 0.8f}},
    };
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.pack_setup", R"(
import core.types as T;
import nwn1.propsets as P;
fn bind_potions(item: Item) {
    var stats = get_propset!(P.ItemStats)(item);
    stats.identified = 1;
    stats.stack_size = 3;
}
fn bind_chest(c: Placeable) {
    var state = get_propset!(P.PlaceableState)(c);
    state.appearance = 7;
    state.has_inventory = 1;
    state.useable = 1;
    state.on_open = T.resref("patrol:opened");
    state.on_closed = T.resref("patrol:closed");
    state.on_inventory_disturbed = T.resref("patrol:changed");
}
fn describe_kit(item: Item, known: int) {
    var info = get_propset!(P.ItemDescriptor)(item);
    var stats = get_propset!(P.ItemStats)(item);
    stats.identified = known;
    if (known != 0) {
        info.description_id = T.make_inline_text_ref("A scout's dagger, worn smooth where the thumb rests against the guard.", 0);
    } else {
        info.description = T.make_inline_text_ref("A battered iron helmet. Something is scratched into the rim.", 0);
        info.description_id = T.make_inline_text_ref("The initials inside belong to the captain of the Watch.", 0);
    }
}
fn bind_drop(c: Creature, item: Item, mode: int) {
    var stats = get_propset!(P.CreatureStats)(c);
    stats.lootable = mode;
    stats.bodybag = 6;
    var loot = get_propset!(P.ItemStats)(item);
    loot.droppable = 1;
    loot.identified = 1;
}
fn keep_item(item: Item) {
    var loot = get_propset!(P.ItemStats)(item);
    loot.droppable = 0;
}
fn bind_wounded_scout(c: Creature) {
    var cd = get_propset!(P.CreatureDescriptor)(c);
    cd.on_spawn = T.resref("patrol:wounded");
}
fn bind_wolf(c: Creature) {
    var cd = get_propset!(P.CreatureDescriptor)(c);
    cd.on_spawn = T.resref("");
    cd.on_conversation = T.resref("");
    cd.on_damaged = T.resref("");
    cd.on_heartbeat = T.resref("patrol:hunt");
    cd.on_attacked = T.resref("patrol:retaliate");
    cd.on_death = T.resref("patrol:fallen");
    cd.decay_time = 5000;
    var h = get_propset!(P.CreatureHealth)(c);
    h.faction_id = 1;
    h.hp = 6;
    h.hp_base_for_max = 6;
    h.hp_current = 6;
    h.hp_max = 6;
}
)"),
        nullptr);
    auto* chest = objects.make<Placeable>();
    ASSERT_NE(chest, nullptr);
    chest->resref = Resref{"watch_supplies"};
    chest->tag = kernel::strings().intern("WATCH_SUPPLIES");
    chest->name.add(LanguageID::english, "Watch supplies");
    auto chest_arg = smalls::Value::make_object(chest->handle());
    chest_arg.type_id = rt.object_subtype_for_tag(ObjectType::placeable);
    ASSERT_TRUE(rt.execute_script("test.pack_setup", "bind_chest", {chest_arg}).ok());
    ASSERT_TRUE(chest->instantiate());
    const auto supplies_pos = dm ? glm::vec3{13.6f, 3.8f, 0.0f} : glm::vec3{11.0f, 18.7f, 0.0f};
    ASSERT_TRUE(objects.components().set_position(chest->handle(), supplies_pos));
    ASSERT_TRUE(objects.components().set_orientation(chest->handle(), {0, -1, 0}));
    for (const auto resref : {"nw_wswdg001", "nw_wswss001"}) {
        auto* spare = objects.load<Item>(resref);
        ASSERT_NE(spare, nullptr);
        ASSERT_TRUE(chest->inventory().add_item(spare));
    }
    auto* potions = objects.load<Item>("nw_it_mpotion001");
    ASSERT_NE(potions, nullptr);
    auto potion_arg = smalls::Value::make_object(potions->handle());
    potion_arg.type_id = rt.object_subtype_for_tag(ObjectType::item);
    ASSERT_TRUE(rt.execute_script("test.pack_setup", "bind_potions", {potion_arg}).ok());
    ASSERT_TRUE(chest->inventory().add_item(potions));
    block->placeables.push_back(chest);
    // The nearest follow-up is deliberately last in storage order.
    const std::array pack_positions{glm::vec3{13.2f, 9.0f, 0.2f},
        glm::vec3{12.4f, 5.2f, 0.2f}, glm::vec3{15.5f, 7.0f, 0.2f}};
    for (size_t i = 0; i < pack_positions.size(); ++i) {
        const auto pos = pack_positions[i];
        auto* wolf = objects.load<Creature>("nw_wolf");
        ASSERT_NE(wolf, nullptr);
        auto arg = smalls::Value::make_object(wolf->handle());
        arg.type_id = rt.object_subtype_for_tag(ObjectType::creature);
        ASSERT_TRUE(rt.execute_script("test.pack_setup", "bind_wolf", {arg}).ok());
        ASSERT_TRUE(objects.components().set_position(wolf->handle(), pos));
        // A lootable body, a treasure bag, and an empty body.
        if (i < 2) {
            auto* drop = objects.load<Item>(i == 0 ? "nw_wswdg001" : "nw_wswss001");
            ASSERT_NE(drop, nullptr);
            auto item = smalls::Value::make_object(drop->handle());
            item.type_id = rt.object_subtype_for_tag(ObjectType::item);
            ASSERT_TRUE(rt.execute_script("test.pack_setup", "bind_drop", {arg, item, smalls::Value::make_int(i == 0 ? 1 : 0)}).ok());
            ASSERT_TRUE(wolf->inventory().add_item(drop));
            if (i == 0) {
                const ItemProperty property{.type = 16, .subtype = 3, .cost_table = 4, .cost_value = 2, .param_table = 255, .param_value = 255};
                ASSERT_TRUE(objects.components().set_item_properties(drop->handle(), {&property, 1}));
                auto* kept = objects.load<Item>("nw_wswss001");
                ASSERT_NE(kept, nullptr);
                item = smalls::Value::make_object(kept->handle());
                item.type_id = rt.object_subtype_for_tag(ObjectType::item);
                ASSERT_TRUE(rt.execute_script("test.pack_setup", "keep_item", {item}).ok());
                ASSERT_TRUE(wolf->inventory().add_item(kept));
            }
        }
        block->creatures.push_back(wolf);
    }
    block->scripts.on_enter = Resref{"patrol:enter"};
    auto* scout = block->creatures.front();
    scout->tag = kernel::strings().intern("WATCH_SCOUT");
    auto scout_arg = smalls::Value::make_object(scout->handle());
    scout_arg.type_id = rt.object_subtype_for_tag(ObjectType::creature);
    ASSERT_TRUE(rt.execute_script("test.pack_setup", "bind_wounded_scout", {scout_arg}).ok());
    auto* helmet = objects.make<Item>();
    ASSERT_NE(helmet, nullptr);
    helmet->resref = Resref{"watch_helm"};
    helmet->tag = kernel::strings().intern("WATCH_HELM");
    helmet->name.add(LanguageID::english, "Watch helmet");
    const std::array kit{smalls::ProfileBlueprintInitialization{.object = helmet->handle(), .base_item = 17}};
    String error;
    ASSERT_TRUE(rt.profile_initialize_blueprints(kit, error)) << error;
    ASSERT_TRUE(helmet->instantiate());
    ASSERT_TRUE(scout->inventory().add_item(helmet));
    auto* dagger = objects.load<Item>("nw_wswdg001");
    ASSERT_NE(dagger, nullptr);
    dagger->tag = kernel::strings().intern("WATCH_DAGGER");
    for (const auto* gear : {helmet, dagger}) {
        auto arg = smalls::Value::make_object(gear->handle());
        arg.type_id = rt.object_subtype_for_tag(ObjectType::item);
        ASSERT_TRUE(rt.execute_script("test.pack_setup", "describe_kit", {arg, smalls::Value::make_int(gear == dagger)}).ok());
    }
    ASSERT_TRUE(scout->inventory().add_item(dagger));
    auto* blade = objects.load<Item>("nw_wswss001");
    ASSERT_NE(blade, nullptr);
    blade->tag = kernel::strings().intern("PATROL_BLADE");
    // Leave the blade in the open street, clear of the approach to the pack.
    ASSERT_TRUE(objects.components().set_position(blade->handle(), {11.1f, 3.5f, 0.0f}));
    block->items.push_back(blade);
    ASSERT_NO_FATAL_FAILURE(test::write_gameplay_module(project, *block, dm ? glm::vec3{11.1f, 5.0f, 0.2f} : glm::vec3{13.3f, 17.2f, 0.2f}));
    const auto shared = project / "shared";
    fs::create_directories(shared / "scripts");
    fs::create_directories(shared / "conversations");
    fs::copy_file(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/gameplay/patrol.smalls",
        shared / "scripts/patrol.smalls", fs::copy_options::overwrite_existing);
    // F9 starts from a blueprint without running the live conversation.
    // Use the same training function for that isolated test character.
    auto* recruit = objects.make<Creature>();
    ASSERT_TRUE(recruit);
    recruit->resref = Resref{"watch_recruit"};
    const std::array recruit_init{smalls::ProfileBlueprintInitialization{
        .object = recruit->handle(), .name = "Watch recruit", .race = 6, .class_id = 4}};
    ASSERT_TRUE(rt.profile_initialize_blueprints(recruit_init, error)) << error;
    std::ifstream script{shared / "scripts/patrol.smalls"};
    const std::string training{std::istreambuf_iterator<char>{script}, {}};
    ASSERT_TRUE(rt.load_module_from_source("test.watch_training", training));
    auto who = smalls::Value::make_object(recruit->handle());
    who.type_id = rt.object_subtype_for_tag(ObjectType::creature);
    ASSERT_TRUE(rt.execute_script("test.watch_training", "prepare_spells", {who}).ok());
    nlohmann::json blueprint;
    ASSERT_TRUE(object_to_component_propset_json(recruit, blueprint, &rt, SerializationProfile::blueprint));
    ASSERT_TRUE(std::ofstream(shared / "blueprints/creatures/watch_recruit.utc.json") << blueprint << std::flush);
    objects.destroy(recruit->handle());
    Dialog dialog;
    auto* done = dialog.add_string("The watch has lit the south road again. Keep the sword.");
    done->node->speaker = "Gate scout";
    done->script_appears = Resref{"patrol:done"};
    done->add_string("Keep the lamps burning.");
    auto* offer = dialog.add_string("Three wolves ran our patrol off the south road. The captain dropped her sword in the street. Can you clear the road and bring it back?");
    offer->node->speaker = "Gate scout";
    auto* report = offer->add_string("The road is clear. Is this her sword?");
    report->script_appears = Resref{"patrol:ready"};
    report->set_condition_param("rollnw.locked", "Defeat all three wolves and recover the sword");
    report->node->script_action = Resref{"patrol:finish"};
    auto* thanks = report->add_string("That nick in the guard is hers. I'll light the signal so they know it's safe to come home. Keep the blade.");
    thanks->node->speaker = "Gate scout";
    thanks->add_string("I'll take the next watch.");
    auto* accept = offer->add_string("I'll go. Show me the way.");
    accept->node->script_action = Resref{"patrol:accept"};
    auto* instructions = accept->add_string("Take my dagger. Cast Magic Missile on the wolves. Use Cure Light Wounds on yourself or a friend. One of those wolves got my arm. Follow the street south to find the pack. Hold Tab to spot the captain's sword in blue just beyond them. Pick it up and come back to me. Press J to check your progress.");
    instructions->node->speaker = "Gate scout";
    instructions->add_string("Understood.");
    nlohmann::json json;
    nw::serialize(json, dialog);
    ASSERT_TRUE(std::ofstream(shared / "conversations/scout_talk.dlg.json") << json << std::flush);
}

namespace {

enum class WatchReplay { patrol,
    missiles,
    cures,
    armor,
    fireball };

void replay_missing_patrol(bool graphics, server::RunMode mode, server::SimSessionRole role, WatchReplay replay = WatchReplay::patrol)
{
    namespace fs = std::filesystem;
    using Kind = server::SimCommandKind;
    TestGfxRuntime gpu;
    if (graphics && !gpu.initialize()) { GTEST_SKIP() << "Offscreen Vulkan unavailable"; }
    const bool dm = role == server::SimSessionRole::dm;
    // Only the pickup fixture spawns inside the pack's melee reach.
    // Both casters start by the scout on the normal Watch map.
    const bool spells = replay != WatchReplay::patrol;
    const bool near_sword = dm && !spells;
    const fs::path project{near_sword ? "tmp/gameplay/direct_pickup" : graphics ? "tmp/gameplay/patrol_visuals"
                                                                                : "tmp/gameplay/missing_patrol"};
    ASSERT_NO_FATAL_FAILURE(write_missing_patrol(project, near_sword));
    auto& objects = kernel::objects();
    auto& rt = kernel::runtime();

    // Replay the same module through normal server admission, navigation, Smalls
    // and inventory. Only the Direct tests can use DM commands to change HP.
    auto* module = kernel::load_module(project);
    ASSERT_NE(module, nullptr);
    auto* area = module->get_area(0);
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->creatures.size(), 4u);
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_FLOAT_EQ(sample_weather_keys(area->weather_track, 33).rain, 1);
    server::World world;
    ASSERT_TRUE(server::initialize_world(world, 1, 1));
    server::SimRuntime sim;
    ASSERT_TRUE(server::initialize_sim_runtime(sim, world, mode, 1, 0));
    std::string diagnostic;
    ASSERT_TRUE(server::populate_sim_runtime_from_module(sim, *module, diagnostic)) << diagnostic;
    sim.sessions[0].role = role;
    ObjectHandle hero{};
    server::AreaInstanceId bound{};
    ASSERT_TRUE(server::bind_sim_session_on_join(sim, 0, hero, bound, diagnostic)) << diagnostic;
    const auto scout = area->creatures.front()->handle();
    const auto sword = area->items.front()->handle();
    const auto* live = server::find_sim_area(sim.world, bound);
    ASSERT_NE(live, nullptr);
    EXPECT_FLOAT_EQ(live->poses[live->actor_index_by_handle.at(hero.to_ull())].collision_radius, 0.5f);
    EXPECT_FLOAT_EQ(live->poses[live->actor_index_by_handle.at(area->creatures[1]->handle().to_ull())].collision_radius, 0.7f);
    unsigned swings = 0, hits = 0, incoming = 0, kills = 0, pickups = 0;
    LivePlayRuntime play;
    auto& client = play.session;
    client.world = sim.world.incarnation;
    client.controlled_actor = hero;
    client.role = role;
    client.run_mode = mode;
    client.area_handle = live->area_handle;
    client.area_view.emplace();
    const server::WorkspaceAreaSource source{area->handle(), 1, 1, false};
    std::vector<server::WorkspaceAreaView> captured;
    ASSERT_TRUE(server::capture_workspace_areas(objects, client.world, {&source, 1}, captured, diagnostic)) << diagnostic;
    client.area_view->context = {client.world, 1, 1};
    client.area_view->view = std::move(captured.front().view);
    std::string area_wire;
    ASSERT_TRUE(server::encode_area_views({&*client.area_view, 1}, {&area_wire, 1}, diagnostic)) << diagnostic;
    const std::string_view area_bytes = area_wire;
    client.area_view.emplace();
    ASSERT_TRUE(server::decode_area_views({&area_bytes, 1}, {&*client.area_view, 1}, diagnostic)) << diagnostic;
    ASSERT_EQ(client.area_view->view.item_names.size(), 1u);
    EXPECT_FALSE(client.area_view->view.item_names.front().empty());
    render::viewer::ViewerDevice device{gpu.context, kernel::resman()};
    std::unique_ptr<render::viewer::ViewerSession> session;
    if (graphics) {
        ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
        session = device.make_session();
        ASSERT_TRUE(session);
    }
    auto check_gear = [&](ObjectHandle held) {
        if (!session) { return; }
        using Action = render::viewer::AreaCreatureActionAnimation;
        auto& viewer = *session;
        const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
        ASSERT_TRUE(sync_live_play_scene(play, viewer, now)) << play.diagnostic;
        ASSERT_TRUE(viewer.scene());
        auto& scene = *viewer.scene();
        const bool armed = held.type == ObjectType::item;
        size_t rig = scene.static_models.size();
        size_t ground_parts = 0;
        for (size_t i = 0; i < scene.static_models.size(); ++i) {
            const auto& info = scene.static_area_model_info[i];
            const auto* instance = scene.static_model_instance(i);
            ASSERT_TRUE(instance);
            if (info.object == sword && instance->visible && !scene.static_models[i]->primitives.empty()) { ++ground_parts; }
            if (info.object == hero && instance->scene_animation_enabled && !scene.static_models[i]->animations.empty()) {
                rig = i;
            }
        }
        EXPECT_EQ(ground_parts, held == sword ? 0u : 3u);
        ASSERT_LT(rig, scene.static_models.size());
        EXPECT_EQ(scene.static_area_model_info[rig].main_hand_occupied, armed);
        const auto& root = scene.static_model_instance(rig)->root_transform;
        const auto scale = objects.components().find_spatial(hero)->scale;
        for (int axis = 0; axis < 3; ++axis) {
            EXPECT_NEAR(glm::length(glm::vec3{root[axis]}), scale[axis], 0.0001f);
        }
        const auto& model = *scene.static_models[rig];
        const auto hand = model.socket_index("rhand");
        ASSERT_NE(hand, UINT32_MAX);
        std::vector<size_t> parts;
        for (size_t i = 0; i < scene.static_models.size(); ++i) {
            if (scene.static_area_model_info[i].object != hero || scene.static_models[i]->primitives.empty()) { continue; }
            const auto index = scene.static_model_attachment_binding_indices[i];
            if (index < scene.model_attachments.size() && scene.model_attachments[index].owner_socket_index == hand) {
                parts.push_back(i);
            }
        }
        ASSERT_EQ(parts.size(), armed ? 3u : 0u);
        if (!armed) { return; }
        // Interrupt a pickup before transfer. All parts of the existing
        // weapon must return on the first replacement pose.
        for (const auto action : {Action::pickup, Action::none, Action::drink, Action::none}) {
            const render::viewer::AreaCreatureAnimationInput input{.owner = hero, .action = action};
            ASSERT_EQ(viewer.update_area_creature_animations({&input, 1}).rejected_input_count, 0u);
            for (const auto i : parts) {
                EXPECT_EQ(scene.static_model_instance(i)->visible, action == Action::none);
            }
        }
        // Exercise the same rig and its socket children through two complete guard changes.
        const auto sample = [&](bool alternate, Action action, std::string_view expected) {
            const render::viewer::AreaCreatureAnimationInput input{
                .owner = hero, .action_time = action == Action::none ? 0.0f : 0.5f, .action = action, .combat_ready = true, .alternate_guard = alternate};
            (void)viewer.update_area_creature_animations({&input, 1});
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_NE(cmd, nullptr);
            viewer.tick(0);
            viewer.render(cmd, {0, 0, 256, 256});
            gfx::end_frame(gpu.context);
            gfx::wait_idle(gpu.context);
            const auto& state = scene.static_model_instance(rig)->animation;
            ASSERT_LT(state.clip, model.animations.size());
            EXPECT_EQ(model.animations[state.clip].name, expected);
            EXPECT_EQ(state.looping, action != Action::swing);
            if (action == Action::drink) {
                ASSERT_LT(state.overlay.clip, model.animations.size());
                EXPECT_EQ(model.animations[state.overlay.clip].name, "drink");
                EXPECT_FLOAT_EQ(state.overlay.time, 0.5f);
            } else {
                EXPECT_EQ(state.overlay.clip, UINT32_MAX);
            }
            for (auto i : parts) {
                EXPECT_EQ(scene.static_model_instance(i)->visible, action != Action::drink);
            }
        };
        ASSERT_NO_FATAL_FAILURE(sample(false, Action::drink, "1hreadyr"));
        const auto rotation_error = [](const render::Pose& a, const render::Pose& b) {
            float error = 0;
            for (size_t j = 0; j < a.local.size(); ++j) {
                error += 1.0f - std::abs(glm::dot(a.local[j].rotation, b.local[j].rotation));
            }
            return error;
        };
        const auto& state = scene.static_model_instance(rig)->animation;
        ASSERT_NO_FATAL_FAILURE(sample(false, Action::none, "1hreadyr"));
        for (bool alternate : {false, true}) {
            const auto before = state.pose;
            const auto grip = glm::vec3{scene.static_model_instance(parts.front())->root_transform[3]};
            ASSERT_NO_FATAL_FAILURE(sample(alternate, Action::swing, alternate ? "1hslashr" : "1hslashl"));
            for (auto i : parts) {
                const auto strike = glm::vec3{scene.static_model_instance(i)->root_transform[3]};
                EXPECT_GT(glm::distance(strike, grip), 0.1f);
            }
            render::Pose start, end;
            ASSERT_TRUE(state.backend);
            ASSERT_TRUE(state.backend->sample(state.clip, 0, start, false));
            ASSERT_TRUE(state.backend->sample(state.clip, model.animations[state.clip].duration, end, false));
            ASSERT_NO_FATAL_FAILURE(sample(!alternate, Action::none, alternate ? "1hreadyr" : "1hreadyl"));
            const auto& after = state.pose;
            ASSERT_FALSE(start.local.empty());
            ASSERT_EQ(start.local.size(), before.local.size());
            ASSERT_EQ(end.local.size(), start.local.size());
            ASSERT_EQ(after.local.size(), start.local.size());
            EXPECT_LT(rotation_error(start, before), rotation_error(start, after));
            EXPECT_LT(rotation_error(end, after), rotation_error(end, before));
        }
    };
    LivePlayHudState hud;
    LiveSceneFrameUpdates scene;
    PreviewCameraState camera{};
    bool hero_wound_up = false, wolf_wound_up = false;
    std::vector<uint64_t> expected_contact(live->actor_handles.size());
    bool checked_outline = false, checked_number = false;
    constexpr std::array<uint32_t, 1> peers{0};
    std::vector<uint32_t> recipients;
    std::vector<server::SimEventBatch> batches;
    std::vector<server::SimJournalSnapshot> journals;
    std::vector<std::string> inventories;
    auto step = [&]() {
        ++sim.world.clock.current_tick;
        server::SimTickStats stats{};
        ASSERT_TRUE(server::step_sim_world(sim, stats));
        ASSERT_EQ(stats.scripts.errors + stats.scripts.gas_exhausted + stats.scripts.missing, 0u);
        const double now = static_cast<double>(sim.world.clock.current_tick) / static_cast<double>(sim.world.clock.ticks_per_second);
        server::SimPoseFrame frame;
        uint8_t published = 0;
        ASSERT_TRUE(server::collect_sim_pose_frames(sim, peers, {&frame, 1}, {&published, 1}));
        if (published) {
            std::string wire;
            ASSERT_TRUE(server::encode_sim_pose_frames({&frame, 1}, {&wire, 1}, diagnostic)) << diagnostic;
            const std::string_view bytes = wire;
            server::SimPoseFrame decoded;
            ASSERT_TRUE(server::decode_sim_pose_frames({&bytes, 1}, {&decoded, 1}, diagnostic)) << diagnostic;
            ASSERT_EQ(apply_live_pose_frames(client, {&decoded, 1}, now).applied, 1u);
        }
        ASSERT_TRUE(server::collect_sim_event_batch_chunks(sim, peers, recipients, batches));
        for (auto& batch : batches) {
            std::string wire;
            ASSERT_TRUE(server::encode_sim_event_batches({&batch, 1}, {&wire, 1}, diagnostic)) << diagnostic;
            const std::string_view bytes = wire;
            server::SimEventBatch decoded;
            ASSERT_TRUE(server::decode_sim_event_batches({&bytes, 1}, {&decoded, 1}, diagnostic)) << diagnostic;
            ASSERT_EQ(batch, decoded);
            batch = std::move(decoded);
        }
        ASSERT_EQ(apply_live_event_batches(client, batches).applied, batches.size());
        ASSERT_TRUE(server::collect_sim_journal_snapshots(sim, peers, recipients, journals));
        ASSERT_EQ(apply_live_journal_snapshots(client, journals).applied, journals.size());
        server::collect_sim_inventory_updates(sim, peers, recipients, inventories);
        for (const std::string& wire : inventories) {
            const std::string_view bytes = wire;
            server::SimInventorySnapshot decoded;
            ASSERT_TRUE(server::decode_sim_inventory_updates({&bytes, 1}, {&decoded, 1}, diagnostic)) << diagnostic;
            EXPECT_EQ(apply_live_inventory_snapshots(client, {&decoded, 1}).applied, 1u);
        }
        if (batches.empty() && journals.empty() && !published) { return; }
        sync_live_play_hud_state(client, hud);
        ASSERT_TRUE(build_live_scene_frame_updates(client, now, camera, scene));
        if (graphics && !spells && !checked_number && !scene.damage.empty()) {
            auto& viewer = *session;
            ASSERT_TRUE(sync_live_play_scene(play, viewer, now));
            constexpr render::viewer::ViewerViewport viewport{0, 0, 256, 256};
            const auto& target = scene.poses[scene.damage[0].pose_index];
            viewer.camera().set_orbit_view(target.position + glm::vec3{0, 0, 0.85f}, 4.5f, 174.0f, 23.0f);
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_TRUE(cmd);
            viewer.tick(0);
            viewer.render(cmd, viewport);
            gfx::end_frame(gpu.context);
            project_live_damage_numbers(scene, hero, viewer, viewport, play.damage_numbers);
            ASSERT_FALSE(play.damage_numbers.empty());
            const auto& label = play.damage_numbers.front();
            EXPECT_EQ(label.amount, scene.damage[0].amount);
            EXPECT_EQ(label.incoming, target.actor == hero);
            EXPECT_NEAR(label.pixel.x, 128, 2);
            EXPECT_LT(label.pixel.y, 128);
            EXPECT_GT(label.pixel.y, 0);
            checked_number = true;
        }
        for (const auto& animation : scene.creature_animations) {
            if (animation.action == render::viewer::AreaCreatureActionAnimation::swing && animation.action_time < 0.5f) {
                hero_wound_up |= animation.owner == hero;
                wolf_wound_up |= animation.owner != hero;
            }
        }
        for (const auto& batch : batches) {
            for (const auto& ev : batch.events) {
                if (ev.kind == server::SimEventKind::attack_windup) {
                    auto& due = expected_contact[live->actor_index_by_handle.at(ev.source.to_ull())];
                    EXPECT_TRUE(ev.value0 == 0 || ev.value0 == 30);
                    due = ev.value0 ? batch.tick + ev.value0 : 0;
                }
                if (ev.kind == server::SimEventKind::attack_resolved) {
                    if (ev.flags >> 8) {
                        EXPECT_EQ(ev.flags >> 8, 30);
                        auto& due = expected_contact[live->actor_index_by_handle.at(ev.source.to_ull())];
                        EXPECT_EQ(batch.tick, due);
                        due = 0;
                    }
                    if (ev.source == hero) {
                        const auto& player_pose = live->poses[live->actor_index_by_handle.at(hero.to_ull())];
                        const auto& target_pose = live->poses[live->actor_index_by_handle.at(ev.target.to_ull())];
                        const auto distance = glm::distance(player_pose.position, target_pose.position);
                        if (!dm && ev.target != scout) {
                            // Dagger reach plus wolf hit distance, allowing the final approach step.
                            EXPECT_NEAR(distance, 1.8f, 0.1f);
                        } else {
                            EXPECT_LE(distance, live->actions[live->actor_index_by_handle.at(hero.to_ull())].ability_range);
                        }
                    }
                    if (graphics && !checked_outline && ev.target == hero) {
                        ASSERT_TRUE(is_live_hostile(client, ev.source));
                        auto& viewer = *session;
                        ASSERT_TRUE(sync_live_play_scene(play, viewer, now));
                        const auto& wolf = live->poses[live->actor_index_by_handle.at(ev.source.to_ull())];
                        viewer.camera().set_orbit_view(wolf.position + glm::vec3{0, 0, 0.7f}, 3.9f, 174.0f, 23.0f);
                        for (size_t i = 0; i < 2; ++i) {
                            viewer.set_area_hover_outline(i == 0 ? ev.source : ObjectHandle{}, false, true);
                            auto* cmd = gfx::begin_frame(gpu.context);
                            ASSERT_TRUE(cmd);
                            viewer.tick(0);
                            viewer.render(cmd, {0, 0, 256, 256});
                            const auto file = i == 0 ? "tmp/gameplay/hover.png" : "tmp/gameplay/clear.png";
                            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, file));
                            gfx::wait_idle(gpu.context);
                        }
                        Image red{fs::path{"tmp/gameplay/hover.png"}};
                        Image clear{fs::path{"tmp/gameplay/clear.png"}};
                        ASSERT_TRUE(red.valid() && clear.valid());
                        ASSERT_EQ(red.channels(), 4u);
                        ASSERT_EQ(clear.channels(), 4u);
                        ASSERT_EQ(red.width() * red.height(), clear.width() * clear.height());
                        size_t red_pixels = 0;
                        for (size_t i = 0; i < red.width() * red.height() * 4; i += 4) {
                            const int dr = red.data()[i] - clear.data()[i];
                            const int dg = red.data()[i + 1] - clear.data()[i + 1];
                            red_pixels += dr > 15 && dr > dg + 12;
                        }
                        EXPECT_GT(red_pixels, 50u);
                        checked_outline = true;
                    }
                    incoming += ev.target == hero;
                    swings += ev.source == hero;
                    hits += ev.source == hero && ev.value0 > 0;
                    kills += ev.source == hero && ev.value2 != 0;
                }
                pickups += ev.kind == server::SimEventKind::item_transferred && ev.target == sword;
            }
        }
    };
    auto dispatch = [&](const server::SimCommand& command) {
        server::Status status{};
        ASSERT_TRUE(server::enqueue_sim_commands(sim, 0, {&command, 1}, {&status, 1}));
        ASSERT_EQ(status, server::Status::ok);
        ASSERT_NO_FATAL_FAILURE(step());
    };
    auto submit = [&](Kind kind, ObjectHandle target, int param = -1, glm::vec3 point = {}, int cell = -1, uint8_t flags = 0) {
        dispatch({.sequence = client.next_command_sequence++, .actor = hero, .target = target, .point = point, .param0 = param, .param1 = cell, .kind = kind, .flags = flags});
    };
    const auto hero_idx = live->actor_index_by_handle.at(hero.to_ull());
    const auto check_pickup = [&](ObjectHandle pick) {
        const auto pickup = build_live_world_click_command({.kind = LiveWorldClickKind::item, .target = pick});
        ASSERT_TRUE(pickup);
        ASSERT_EQ(pickup->kind, Kind::pickup_item);
        ASSERT_NO_FATAL_FAILURE(submit(pickup->kind, pickup->target));
        using Motion = render::viewer::AreaCreatureActionAnimation;
        const auto& action = live->actions[hero_idx];
        float grab_time = 0, recovery_time = 0;
        bool recovered = false;
        bool rendered_grab = false, rendered_recovery = false;
        const auto render_pose = [&](const char* file, float sample_time, bool holding) {
            auto& viewer = *session;
            const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
            ASSERT_TRUE(sync_live_play_scene(play, viewer, now));
            viewer.camera().set_orbit_view(live->poses[hero_idx].position + glm::vec3{0, 0, 0.8f}, 4.5f, 174.0f, 23.0f);
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_NE(cmd, nullptr);
            viewer.tick(0);
            viewer.render(cmd, {0, 0, 256, 256});
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, file));
            gfx::wait_idle(gpu.context);
            const auto& installed = *viewer.scene();
            const auto& records = *installed.area_render_scene;
            size_t parts = 0;
            bool sampled = false;
            for (uint32_t k = 0; k < installed.static_models.size(); ++k) {
                const auto& info = installed.static_area_model_info[k];
                if (info.object != hero) { continue; }
                const auto* instance = installed.static_model_instance(k);
                ASSERT_NE(instance, nullptr);
                if (info.main_hand_item) {
                    ++parts;
                    EXPECT_EQ(instance->visible, holding);
                    const auto record = records.record_index_for_render_model(k);
                    ASSERT_LT(record, records.flags().size());
                    EXPECT_EQ((records.flags()[record] & render::viewer::AreaRenderScene::RecordFlag::render_enabled) != 0, holding);
                }
                if (info.main_hand_occupied && !holding) {
                    EXPECT_FALSE(instance->animation.looping);
                    EXPECT_NEAR(instance->animation.time, sample_time, 0.001f);
                    sampled = true;
                }
            }
            EXPECT_EQ(parts, 3u);
            EXPECT_EQ(sampled, !holding);
            ASSERT_TRUE(client.inventory);
            EXPECT_NE(client.inventory->grid.pages.front().equipment[4], ObjectHandle{});
        };
        for (int i = 0; i < 360; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
            const auto actor = std::ranges::find(scene.creature_animations, hero, &render::viewer::AreaCreatureAnimationInput::owner);
            ASSERT_NE(actor, scene.creature_animations.end());
            if (actor->action == Motion::pickup) {
                if (!pickups) {
                    ASSERT_EQ(area->items.size(), 1u);
                    EXPECT_GE(actor->action_time, grab_time);
                    grab_time = actor->action_time;
                    if (graphics && !rendered_grab && grab_time > 0.25f) {
                        ASSERT_NO_FATAL_FAILURE(render_pose("tmp/gameplay/grab.png", grab_time, false));
                        rendered_grab = true;
                    }
                } else {
                    EXPECT_TRUE(area->items.empty());
                    if (recovery_time > 0 && actor->action_time < recovery_time) { recovered = true; }
                    recovery_time = actor->action_time;
                    if (graphics && recovered && !rendered_recovery) {
                        ASSERT_NO_FATAL_FAILURE(render_pose("tmp/gameplay/recover.png", recovery_time, false));
                        rendered_recovery = true;
                    }
                }
            }
            if (pickups && action.phase == gameplay::ActionPhase::finished && actor->action != Motion::pickup) { break; }
        }
        ASSERT_EQ(pickups, 1u);
        if (test::has_full_game_assets()) {
            EXPECT_GT(action.pickup_ticks, 0u);
            EXPECT_GT(grab_time, 0);
            EXPECT_TRUE(recovered);
        }
        EXPECT_EQ(rendered_grab, graphics);
        EXPECT_EQ(rendered_recovery, graphics);
        if (graphics) { ASSERT_NO_FATAL_FAILURE(render_pose("tmp/gameplay/standing.png", 0, true)); }
        EXPECT_EQ(action.phase, gameplay::ActionPhase::finished);
        ASSERT_EQ(hud.outcomes.front().kind, server::SimEventKind::item_transferred);
        EXPECT_EQ(hud.outcomes.front().target, sword);
        EXPECT_TRUE(area->items.empty());
        ASSERT_EQ(client.inventory->grid.pages.front().items.size(), 1u);
        ASSERT_EQ(client.inventory->grid.pages.front().items.front().item, sword);
    };
    const auto drop_sword = [&](glm::vec3 ground) {
        const auto& action = live->actions[hero_idx];
        const auto pack_count = client.inventory->grid.pages.front().items.size();
        ASSERT_EQ(client.inventory->grid.pages.front().equipment[4], sword);
        ASSERT_NO_FATAL_FAILURE(submit(Kind::drop_item, sword, 4, ground, -1, server::sim_command_flag_has_point));
        bool bending = false;
        for (int i = 0; i < 480 && area->items.empty(); ++i) {
            ASSERT_EQ(client.inventory->grid.pages.front().equipment[4], sword);
            ASSERT_EQ(client.inventory->grid.pages.front().items.size(), pack_count);
            if (action.phase == gameplay::ActionPhase::grabbing) {
                const auto animation = std::ranges::find(scene.creature_animations, hero, &render::viewer::AreaCreatureAnimationInput::owner);
                ASSERT_NE(animation, scene.creature_animations.end());
                bending |= animation->action == render::viewer::AreaCreatureActionAnimation::pickup && animation->action_time > 0;
            }
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_EQ(area->items.size(), 1u);
        EXPECT_EQ(area->items.front()->handle(), sword);
        EXPECT_EQ(objects.components().find_spatial(sword)->position, ground);
        EXPECT_EQ(client.inventory->grid.pages.front().equipment[4], ObjectHandle{});
        EXPECT_EQ(client.inventory->grid.pages.front().items.size(), pack_count);
        if (test::has_full_game_assets()) {
            EXPECT_TRUE(bending);
            EXPECT_EQ(action.phase, gameplay::ActionPhase::recovering);
        }
        ASSERT_NO_FATAL_FAILURE(check_gear(ObjectHandle{}));
    };
    ASSERT_EQ(area->placeables.size(), 1u);
    const auto supplies = area->placeables.front()->handle();
    ASSERT_TRUE(lookup_live_object_interaction_flags(client, supplies) & object_interact_inventory);
    const auto check_lid = [&](bool opening) {
        if (!graphics) { return; }
        auto& viewer = *session;
        const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
        ASSERT_TRUE(sync_live_play_scene(play, viewer, now)) << play.diagnostic;
        const auto& rows = viewer.scene()->static_area_model_info;
        const auto found = std::ranges::find(rows, supplies, &render::viewer::AreaRenderSourceInfo::object);
        ASSERT_NE(found, rows.end());
        const auto index = size_t(found - rows.begin());
        const auto& model = viewer.scene()->static_models[index];
        const auto* instance = viewer.scene()->static_model_instance(index);
        ASSERT_TRUE(model && instance);
        const auto& animation = instance->animation;
        ASSERT_LT(animation.clip, model->animations.size());
        const auto& clip = model->animations[animation.clip];
        ASSERT_EQ(clip.name, opening ? "close2open" : "open2close");
        ASSERT_GT(clip.duration, 0.0f);
        EXPECT_FALSE(animation.looping);
        const int half = int(clip.duration * 500);
        const auto capture_lid = [&](int ms, const char* file) {
            const auto* spatial = objects.components().find_spatial(supplies);
            viewer.camera().set_orbit_view(spatial->position + glm::vec3{0, 0, 0.45f}, 4.5f, 180.0f, 30.0f);
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_TRUE(cmd);
            viewer.tick(ms);
            viewer.render(cmd, {0, 0, 256, 256});
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, file));
            gfx::wait_idle(gpu.context);
        };
        ASSERT_NO_FATAL_FAILURE(capture_lid(half, opening ? "tmp/gameplay/opening.png" : "tmp/gameplay/closing.png"));
        const auto midway = instance->attachment_node_world_transforms;
        EXPECT_GT(animation.time, 0.f);
        viewer.set_open_area_containers(client.open_containers);
        EXPECT_GT(animation.time, 0.f);
        ASSERT_NO_FATAL_FAILURE(capture_lid(half + 2, opening ? "tmp/gameplay/open.png" : "tmp/gameplay/closed.png"));
        ASSERT_LT(animation.clip, model->animations.size());
        EXPECT_EQ(model->animations[animation.clip].name, opening ? "open" : "close");
        EXPECT_EQ(animation.playback_rate, 0.f);
        EXPECT_NE(midway, instance->attachment_node_world_transforms);
    };
    const auto visit_chest = [&] {
        ASSERT_NO_FATAL_FAILURE(submit(Kind::interact_placeable, supplies));
        for (int i = 0; i < 360 && !client.loot; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        const auto p = live->poses[hero_idx].position;
        ASSERT_TRUE(client.loot) << "Stopped at " << p.x << ", " << p.y << ", " << p.z;
        EXPECT_EQ(client.loot->grid.scope, supplies);
        ASSERT_EQ(client.loot->grid.pages.front().items.size(), 3u);
        ASSERT_EQ(client.open_containers.size(), 1u);
        EXPECT_EQ(client.open_containers.front(), supplies);
        ASSERT_NO_FATAL_FAILURE(check_lid(true));
        ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, supplies, -1, {}, -1, uint8_t(server::LootOperation::close)));
        EXPECT_FALSE(client.loot);
        EXPECT_TRUE(client.open_containers.empty());
        ASSERT_NO_FATAL_FAILURE(check_lid(false));
    };
    std::shared_ptr<const render::viewer::SceneParticleDefinition> healing_effect;
    const auto drink_potions = [&] {
        ASSERT_NO_FATAL_FAILURE(submit(Kind::interact_placeable, supplies));
        for (int i = 0; i < 480 && !client.loot; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_TRUE(client.loot);
        const auto& contents = client.loot->grid.pages.front().items;
        ASSERT_EQ(contents.size(), 3u);
        const auto potion = contents.back().item;
        ASSERT_EQ(client.loot->stack_limits.size(), contents.size());
        ASSERT_EQ(client.loot->stack_limits.back(), 10);
        const auto& action = live->actions[hero_idx];
        const auto* hp = objects.components().find_vitals(hero);
        ASSERT_TRUE(hp);
        ASSERT_EQ(hp->hp_current, hp->hp_max);
        ASSERT_NO_FATAL_FAILURE(submit(Kind::use_item, potion));
        EXPECT_EQ(action.status, gameplay::ActionStatus::rejected);
        // Take just two doses, then put them back onto the original stack.
        // The source count changes even though the chest grid keeps its cells.
        const auto original_cell = server::pack_sim_inventory_cell(0, contents.back().row, contents.back().column);
        const auto transfer = [&](server::LootOperation op, ObjectHandle stack_item, int cell, server::StackTransfer stack) {
            const auto id = stack_item.to_ull();
            dispatch({.sequence = client.next_command_sequence++, .actor = hero, .target = op == server::LootOperation::pack ? hero : supplies, .param0 = int32_t(id), .param1 = int32_t(id >> 32), .param2 = server::pack_loot_drag_cell(0, cell), .kind = Kind::stack_item, .flags = uint8_t(op), .stack = stack});
        };
        auto& pack = objects.get<Creature>(hero)->inventory();
        const auto free = pack.find_slot(1, 1);
        ASSERT_EQ(free.page, 0);
        const auto pack_cell = server::pack_sim_inventory_cell(0, free.row, free.col);
        ASSERT_NO_FATAL_FAILURE(transfer(server::LootOperation::take, potion, pack_cell, {nw::ObjectHandle{}, 3, 2}));
        ASSERT_TRUE(client.loot && client.inventory);
        ASSERT_EQ(client.loot->summaries.back().rows.back().value, "1");
        const auto part = inventory_item_ptr(pack.items.back())->handle();
        ASSERT_NE(part, potion);
        ASSERT_EQ(client.inventory->summaries.back().selection.object, part);
        EXPECT_EQ(client.inventory->summaries.back().rows.back().value, "2");
        ASSERT_NO_FATAL_FAILURE(transfer(server::LootOperation::store, part, original_cell, {potion, 2, 0}));
        EXPECT_FALSE(objects.valid(part));
        ASSERT_TRUE(client.loot);
        EXPECT_EQ(client.loot->summaries.back().rows.back().value, "3");
        const auto key = potion.to_ull();
        ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, supplies, int32_t(key), {}, int32_t(key >> 32), uint8_t(server::LootOperation::take)));
        ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, supplies, -1, {}, -1, uint8_t(server::LootOperation::close)));
        const auto check_stack = [&](int count) {
            ASSERT_TRUE(client.inventory);
            const auto& summaries = client.inventory->summaries;
            const auto it = std::ranges::find_if(summaries, [&](const auto& summary) { return summary.selection.object == potion; });
            if (count) {
                ASSERT_NE(it, summaries.end());
                EXPECT_EQ(it->rows.back().value, std::to_string(count));
            } else {
                EXPECT_EQ(it, summaries.end());
                EXPECT_FALSE(objects.valid(potion));
            }
        };
        ASSERT_NO_FATAL_FAILURE(check_stack(3));
        // The potion has three icon layers but only its base item supplies a
        // ground mesh. Round-trip the actual Watch stack through the client.
        ASSERT_NO_FATAL_FAILURE(submit(Kind::drop_item, potion));
        for (int i = 0; i < 180 && !client.item_transfers.contains(key); ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_TRUE(client.item_transfers.contains(key));
        const auto& dropped = client.item_transfers.at(key);
        ASSERT_TRUE(dropped);
        ASSERT_EQ(dropped->visual.models.size(), 1u);
        EXPECT_EQ(dropped->visual.models.front().model, "it_potion_000");
        if (graphics) {
            constexpr render::viewer::ViewerViewport viewport{0, 0, 256, 256};
            auto& viewer = *session;
            const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
            ASSERT_TRUE(sync_live_play_scene(play, viewer, now));
            ASSERT_TRUE(play.installed_items.contains(key));
            viewer.camera().set_orbit_view(dropped->position, 3.0f, 90.0f, 48.0f);
            viewer.set_area_hover_outline(ObjectHandle{}, true);
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_TRUE(cmd);
            viewer.tick(0);
            viewer.render(cmd, viewport);
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, "tmp/gameplay/potion-locate.png"));
            gfx::wait_idle(gpu.context);
            const auto& records = *viewer.scene()->area_render_scene;
            const auto bounds = render::viewer::collect_area_object_bounds(potion, records.bounds(),
                records.flags(), records.kinds(), records.object_handles());
            ASSERT_EQ(bounds.status, render::viewer::AreaObjectBoundsStatus::found);
            const auto clip = viewer.camera().get_projection_matrix() * viewer.camera().get_view_matrix()
                * glm::vec4{bounds.bounds.center(), 1.0f};
            ASSERT_GT(clip.w, 0);
            EXPECT_EQ(viewer.update_area_hover((glm::vec2{clip} / clip.w + 1.0f) * 128.0f, viewport), potion);
        }
        ASSERT_NO_FATAL_FAILURE(submit(Kind::pickup_item, potion));
        for (int i = 0; i < 240 && client.item_transfers.at(key); ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_FALSE(client.item_transfers.at(key));
        ASSERT_NO_FATAL_FAILURE(check_stack(3));
        ASSERT_NO_FATAL_FAILURE(submit(Kind::inspect_item, potion, -1, {}, 501));
        ASSERT_EQ(client.item_inspection.actions, server::item_action_use);
        ASSERT_NO_FATAL_FAILURE(submit(Kind::bind_quickslot, potion, 35, {}, 20));
        ASSERT_EQ(client.inventory->quickbar_request, 20);
        ASSERT_EQ(client.inventory->quick_items[35].item, potion);
        EXPECT_EQ(client.inventory->quick_items[35].actions, server::item_action_use);
        EXPECT_EQ(client.inventory->quick_items[35].stack, 3);
        const auto& cells = client.inventory->grid.pages.front().items;
        const auto bound_item = std::ranges::find(cells, potion, &server::WorkspaceInventoryCell::item);
        ASSERT_NE(bound_item, cells.end());
        const auto bound_cell = server::pack_sim_inventory_cell(0, bound_item->row, bound_item->column);
        const auto empty = pack.find_slot(1, 1);
        ASSERT_EQ(empty.page, 0);
        const auto split_cell = server::pack_sim_inventory_cell(0, empty.row, empty.col);
        ASSERT_NO_FATAL_FAILURE(transfer(server::LootOperation::pack, potion, split_cell, {ObjectHandle{}, 3, 1}));
        ASSERT_EQ(client.inventory->quick_items[35].item, potion);
        ASSERT_EQ(client.inventory->quick_items[35].stack, 2);
        const auto single = inventory_item_ptr(pack.items.back())->handle();
        ASSERT_NE(single, potion);
        ASSERT_NO_FATAL_FAILURE(transfer(server::LootOperation::pack, single, bound_cell, {potion, 1, 0}));
        EXPECT_FALSE(objects.valid(single));
        ASSERT_EQ(client.inventory->quick_items[35].stack, 3);
        const auto use_potion = [&] {
            PreviewInputSample input{};
            ASSERT_TRUE(set_preview_item_action(input, {potion, -1, PreviewItemAction::use_item}));
            ASSERT_EQ(enqueue_live_preview_inputs(client, {&input, 1}).enqueued, 1u);
            server::SimCommandPacket packet;
            ASSERT_EQ(drain_live_command_packets(client, {&packet, 1}), 1u);
            ASSERT_EQ(packet.commands.size(), 1u);
            ASSERT_NO_FATAL_FAILURE(dispatch(packet.commands.front()));
        };
        ASSERT_NO_FATAL_FAILURE(use_potion());
        EXPECT_EQ(action.status, gameplay::ActionStatus::full_health);
        ASSERT_NO_FATAL_FAILURE(check_stack(3));
        EXPECT_EQ(client.pending_heal, 0);
        const auto capture_potion = [&](const char* file) {
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_TRUE(cmd);
            session->render(cmd, {0, 0, 256, 256});
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, file));
            gfx::wait_idle(gpu.context);
        };
        for (int remaining = 2; remaining >= 0; --remaining) {
            const auto amount = remaining == 1 ? std::min(12, hp->hp_max - 1) : 1;
            const auto hurt = rt.execute_script("nwn1.hitpoints", "apply_damage",
                {smalls::Value::make_object(hero), smalls::Value::make_int(amount)});
            ASSERT_TRUE(hurt.ok()) << hurt.error_message;
            const auto before_hp = hp->hp_current;
            if (graphics) { ASSERT_GT(action.drink_ticks, 1u); }
            // Interrupt a real attack before impact. Later drinks come from rest.
            // Direct starts by the wolves, outside safe reach of the scout.
            const bool in_guard = remaining == 2;
            const auto combat_target = dm ? area->creatures[2]->handle() : scout;
            if (in_guard) {
                ASSERT_NO_FATAL_FAILURE(submit(Kind::attack_target, combat_target));
                for (int i = 0; i < 360 && action.phase != gameplay::ActionPhase::attacking; ++i) {
                    ASSERT_NO_FATAL_FAILURE(step());
                }
                ASSERT_EQ(action.phase, gameplay::ActionPhase::attacking) << "HP " << hp->hp_current << "/" << hp->hp_max;
            }
            if (in_guard && action.drink_ticks) {
                ASSERT_NO_FATAL_FAILURE(use_potion());
                ASSERT_EQ(action.phase, gameplay::ActionPhase::drinking);
                if (dm) {
                    ASSERT_NO_FATAL_FAILURE(submit(Kind::move_axis, ObjectHandle{}, -1, {0, 1, 0}));
                    ASSERT_NO_FATAL_FAILURE(submit(Kind::move_axis, ObjectHandle{}));
                } else {
                    ASSERT_NO_FATAL_FAILURE(submit(Kind::cancel_action, ObjectHandle{}));
                }
                ASSERT_NO_FATAL_FAILURE(check_stack(3));
                EXPECT_EQ(hp->hp_current, before_hp);
                EXPECT_EQ(action.previous.target, ObjectHandle{});
                EXPECT_FALSE(sim.world.combat_scheduler.find(hero));
                ASSERT_NO_FATAL_FAILURE(submit(Kind::attack_target, combat_target));
                ASSERT_EQ(action.phase, gameplay::ActionPhase::attacking);
            }
            const bool walking = !dm && remaining == 1;
            const glm::vec3 walk_target{13.3f, 13.4f, 0.2f};
            if (walking) {
                ASSERT_NO_FATAL_FAILURE(submit(Kind::move_to, ObjectHandle{}, -1, walk_target));
                ASSERT_EQ(action.phase, gameplay::ActionPhase::moving);
            }
            const auto before_swings = swings;
            const auto revision = client.inventory->grid.context.sequence;
            ASSERT_NO_FATAL_FAILURE(use_potion());
            bool saw_drink = false;
            for (int i = 0; i < 180 && action.phase == gameplay::ActionPhase::drinking; ++i) {
                if (in_guard) {
                    const auto* row = sim.world.combat_scheduler.find(hero);
                    ASSERT_TRUE(row && row->paused);
                    EXPECT_EQ(action.previous.target, combat_target);
                    if (i >= 3) { EXPECT_EQ(client.attack_target, combat_target); }
                }
                EXPECT_TRUE(gameplay::is_drink_pose(gameplay::item_action_pose(action)));
                const auto pose = std::ranges::find(scene.creature_animations, hero, &render::viewer::AreaCreatureAnimationInput::owner);
                ASSERT_NE(pose, scene.creature_animations.end());
                if (pose->action == render::viewer::AreaCreatureActionAnimation::drink) {
                    saw_drink = true;
                    EXPECT_EQ(pose->combat_ready, in_guard);
                    EXPECT_LT(pose->action_time, 1.5f);
                }
                if (graphics && remaining > 0 && action.elapsed_ticks == action.drink_ticks / 2) {
                    const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
                    ASSERT_TRUE(sync_live_play_scene(play, *session, now));
                    session->camera().set_orbit_view(live->poses[hero_idx].position + glm::vec3{0, 0, 0.8f}, 3.8f, 0.0f, 23.0f);
                    session->tick(0);
                    ASSERT_NO_FATAL_FAILURE(capture_potion(in_guard ? "tmp/gameplay/drink-guard.png" : "tmp/gameplay/drink-midpoint.png"));
                }
                EXPECT_EQ(hp->hp_current, before_hp);
                EXPECT_EQ(client.inventory->grid.context.sequence, revision);
                ASSERT_NO_FATAL_FAILURE(step());
            }
            EXPECT_EQ(swings, before_swings);
            ASSERT_EQ(action.status, gameplay::ActionStatus::applied);
            if (in_guard) {
                ASSERT_EQ(action.previous.kind, gameplay::ActionKind::attack);
                EXPECT_EQ(action.previous.target, combat_target);
            }
            EXPECT_EQ(saw_drink, action.drink_ticks != 0);
            EXPECT_GT(client.inventory->grid.context.sequence, revision);
            ASSERT_NO_FATAL_FAILURE(check_stack(remaining));
            EXPECT_EQ(client.inventory->quick_items[35].stack, remaining);
            EXPECT_EQ(client.inventory->quick_items[35].item, remaining ? potion : ObjectHandle{});
            const auto healed = hp->hp_current - before_hp;
            EXPECT_EQ(client.pending_heal, healed);
            if (amount == 1 && remaining == 2) { EXPECT_EQ(healed, 1); }
            EXPECT_GE(healed, std::min(3, amount));
            EXPECT_LE(healed, 10);
            EXPECT_LE(hp->hp_current, hp->hp_max);
            if (graphics) {
                auto& viewer = *session;
                const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
                ASSERT_TRUE(sync_live_play_scene(play, viewer, now));
                auto& installed = *viewer.scene();
                const auto pos = live->poses[hero_idx].position;
                viewer.camera().set_orbit_view(pos + glm::vec3{0, 0, 0.8f}, 3.8f, 90.0f * float(remaining), 42.0f);
                const auto count = installed.particles.size();
                emit_potion_healing(installed, pos);
                ASSERT_EQ(installed.particles.size(), count);
                const auto burst = std::ranges::find(installed.particles, healing_effect, &render::viewer::SceneParticleSystem::definition);
                ASSERT_NE(burst, installed.particles.end());
                for (int i = 0; i < 12; ++i) {
                    viewer.tick(33);
                }
                ASSERT_EQ(burst->system.live_particles_per_emitter.front(), 30u);
                const auto file = "tmp/gameplay/drink" + std::to_string(remaining) + ".png";
                ASSERT_NO_FATAL_FAILURE(capture_potion(file.c_str()));
                for (int i = 0; i < 40; ++i) {
                    viewer.tick(33);
                }
                EXPECT_EQ(burst->system.live_particles_per_emitter.front(), 0u);
            }
            client.pending_heal = 0;
            if (in_guard) {
                ASSERT_NO_FATAL_FAILURE(step());
                const auto* row = sim.world.combat_scheduler.find(hero);
                ASSERT_TRUE(row && !row->paused);
                EXPECT_EQ(row->target, combat_target);
                const auto contact = row->next_attack_tick;
                ASSERT_EQ(contact, kernel::events().current_tick() + 30);
                while (kernel::events().current_tick() < contact) {
                    ASSERT_EQ(swings, before_swings);
                    ASSERT_NO_FATAL_FAILURE(step());
                }
                EXPECT_EQ(swings, before_swings + 1);
                ASSERT_NO_FATAL_FAILURE(submit(Kind::stop_attack, ObjectHandle{}));
                EXPECT_FALSE(sim.world.combat_scheduler.find(hero));
            } else if (walking) {
                ASSERT_NO_FATAL_FAILURE(step());
                ASSERT_EQ(action.kind, gameplay::ActionKind::move_to);
                EXPECT_EQ(action.destination, walk_target);
                for (int i = 0; i < 240 && action.phase == gameplay::ActionPhase::moving; ++i) {
                    ASSERT_NO_FATAL_FAILURE(step());
                }
                EXPECT_EQ(action.status, gameplay::ActionStatus::applied);
                EXPECT_LT(glm::distance(live->poses[hero_idx].position, walk_target), 0.5f);
                ASSERT_NO_FATAL_FAILURE(check_stack(remaining));
            }
        }
        ASSERT_NO_FATAL_FAILURE(submit(Kind::use_item, potion));
        EXPECT_EQ(action.status, gameplay::ActionStatus::rejected);
        EXPECT_EQ(client.pending_heal, 0);
    };
    const auto render_time = [&] {
        return double(sim.world.clock.current_tick) / 60.0 - live_interpolation_delay_s;
    };
    const auto check_armor = [&] {
        const auto spell = client.inventory->quick_abilities.at(3);
        ASSERT_EQ(spell.name, "Mage Armor");
        EXPECT_EQ(spell.ability, 102);
        EXPECT_EQ(spell.uses, 3);
        EXPECT_FALSE(spell.hostile);
        const auto target = dm ? scout : hero;
        const auto& action = live->actions[hero_idx];
        auto* recipient = objects.get<Creature>(target);
        ASSERT_NE(recipient, nullptr);
        const auto ac = [&] {
            auto result = rt.execute_script("nwn1.modifier", "compute_armor_class",
                {smalls::Value::make_object(target), smalls::Value::make_object(ObjectHandle{})});
            EXPECT_TRUE(result.ok()) << result.error_message;
            return result.value.data.ival;
        };
        const bool record = graphics && std::getenv("ROLLNW_CAPTURE_CAST");
        const uint32_t side = record ? 768u : 256u;
        if (record) { ASSERT_TRUE(gfx::resize_context(gpu.context, side, side)); }
        const auto capture = [&](const char* file, float yaw = 155.f, float pitch = 25.f, float distance = 4.5f) {
            auto& viewer = *session;
            viewer.camera().set_orbit_view(live->poses[hero_idx].position + glm::vec3{0, 0, 1.f}, distance, yaw, pitch);
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_NE(cmd, nullptr);
            viewer.render(cmd, {0, 0, side, side});
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, file));
            gfx::wait_idle(gpu.context);
        };
        if (graphics) {
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            const auto saved = session->camera();
            session->set_area_hover_outline(hero);
            ASSERT_NO_FATAL_FAILURE(capture("tmp/gameplay/armor-hover.png", 180.f, 38.f, 3.25f));
            session->set_area_hover_outline(ObjectHandle{});
            ASSERT_NO_FATAL_FAILURE(capture("tmp/gameplay/armor-clear.png", 180.f, 38.f, 3.25f));
            session->camera() = saved;
            Image white{fs::path{"tmp/gameplay/armor-hover.png"}};
            Image clear{fs::path{"tmp/gameplay/armor-clear.png"}};
            ASSERT_TRUE(white.valid() && clear.valid());
            ASSERT_EQ(white.channels(), 4u);
            ASSERT_EQ(clear.channels(), 4u);
            ASSERT_EQ(white.width() * white.height(), clear.width() * clear.height());
            size_t brightened = 0;
            for (size_t i = 0; i < white.width() * white.height() * 4; i += 4) {
                brightened += white.data()[i] > clear.data()[i] + 10
                    && white.data()[i + 1] > clear.data()[i + 1] + 10
                    && white.data()[i + 2] > clear.data()[i + 2] + 10;
            }
            EXPECT_GT(brightened, 50u);
        }
        const int before = ac();
        dispatch({.sequence = client.next_command_sequence++, .actor = hero, .target = target, .param0 = spell.domain, .param1 = spell.ability, .param2 = spell.source, .kind = Kind::use_ability});
        ASSERT_EQ(action.phase, gameplay::ActionPhase::casting);
        EXPECT_FLOAT_EQ(action.ability_range, 2.5f);
        constexpr int impact = 120;
        ASSERT_EQ(action.cast_ticks, impact);
        for (int i = 0; i < impact; ++i) {
            ASSERT_TRUE(client.effect_visuals.empty());
            if (graphics) {
                ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                session->tick(17);
                if (record && (i % 9 == 0 || i == impact - 1)) {
                    const auto saved = session->camera();
                    const auto file = "tmp/gameplay/armor-windup-" + std::to_string(i) + ".png";
                    ASSERT_NO_FATAL_FAILURE(capture(file.c_str(), 180.f, 38.f, 3.25f));
                    session->camera() = saved;
                }
            }
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_EQ(action.status, gameplay::ActionStatus::applied);
        EXPECT_EQ(ac(), before + 4);
        ASSERT_EQ(client.inventory->quick_abilities.at(3).uses, 2);
        ASSERT_EQ(client.pending_visuals.size(), 1u);
        EXPECT_EQ(client.pending_visuals[0].target, target);
        EXPECT_EQ(client.pending_visuals[0].visual, 42);
        ASSERT_TRUE(client.effect_visuals.empty());
        const auto& effects = recipient->effects();
        TypedHandle armor_root{};
        size_t members = 0;
        for (const auto& row : effects) {
            if (*row.spell_id != 102) { continue; }
            if (members == 0) { armor_root = row.effect->link_root; }
            ++members;
            EXPECT_EQ(row.effect->link_root, armor_root);
            EXPECT_EQ(row.category, EffectCategory::magical);
            EXPECT_EQ(row.visual, -1);
            EXPECT_EQ(row.creator, hero);
            EXPECT_FLOAT_EQ(row.effect->duration, 18.f);
        }
        ASSERT_EQ(members, 5u);
        ASSERT_TRUE(armor_root.is_valid());

        // A peer arriving after impact sees neither a replay nor an aura.
        server::SimPoseFrame baseline;
        uint8_t published = 0;
        ASSERT_TRUE(server::collect_sim_pose_frames(sim, peers, {&baseline, 1}, {&published, 1}, true));
        ASSERT_NE(published, 0);
        LivePlaySession observer;
        ASSERT_EQ(apply_live_pose_frames(observer, {&baseline, 1}, render_time()).applied, 1u);
        ASSERT_TRUE(observer.effect_visuals.empty());
        if (dm) {
            EXPECT_TRUE(observer.active_spells.empty());
        } else {
            EXPECT_EQ(observer.active_spells, (std::vector<ActiveSpell>{{102, 100}}));
        }
        EXPECT_TRUE(observer.pending_visuals.empty());

        int impact_frame = 0;
        const auto advance_animation = [&](int frames) {
            for (int i = 0; i < frames; ++i) {
                ASSERT_NO_FATAL_FAILURE(step());
                ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                session->tick(17);
                if (record && ++impact_frame <= 144 && impact_frame % 9 == 0) {
                    const auto saved = session->camera();
                    const auto suffix = "-" + std::to_string(impact_frame) + ".png";
                    ASSERT_NO_FATAL_FAILURE(capture(("tmp/gameplay/armor-low" + suffix).c_str(), 245.f, 10.f));
                    ASSERT_NO_FATAL_FAILURE(capture(("tmp/gameplay/armor-orbit" + suffix).c_str()));
                    ASSERT_NO_FATAL_FAILURE(capture(("tmp/gameplay/armor-reference" + suffix).c_str(), 180.f, 38.f, 3.25f));
                    const PreviewCameraState follow;
                    ASSERT_NO_FATAL_FAILURE(capture(("tmp/gameplay/armor-play" + suffix).c_str(),
                        180.f, glm::degrees(-follow.view_pitch()), follow.view_distance()));
                    ASSERT_NO_FATAL_FAILURE(capture(("tmp/gameplay/armor-top" + suffix).c_str(), 155.f, 85.f));
                    session->camera() = saved;
                }
            }
        };
        const auto check_cue = [&](int visual, std::string_view sound, std::string_view socket, size_t emitters, int frames, const char* file) {
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            const auto& armor_scene = *session->scene();
            const auto match = [&](const auto& row) { return row.playback && row.playback->visual == visual; };
            ASSERT_EQ(std::ranges::count_if(armor_scene.particles, match), 1);
            const auto playback = *std::ranges::find_if(armor_scene.particles, match)->playback;
            ASSERT_EQ(playback.target, target);
            ASSERT_FALSE(playback.persistent);
            glm::mat4 anchor{1.f};
            ASSERT_TRUE(render::viewer::visual_anchor_transform(armor_scene, target, socket, anchor));
            EXPECT_LT(glm::distance(playback.origin, glm::vec3{anchor[3]}), 0.01f);
            ASSERT_NO_FATAL_FAILURE(advance_animation(frames));
            const auto live_row = std::ranges::find_if(armor_scene.particles, match);
            ASSERT_NE(live_row, armor_scene.particles.end());
            ASSERT_EQ(live_row->system.live_particles_per_emitter.size(), emitters);
            for (auto count : live_row->system.live_particles_per_emitter) {
                // Each AC emitter travels about five metres by .9s at ten particles per metre.
                EXPECT_GT(count, visual == 42 ? 41u : 0u);
            }
            if (visual == 42) {
                ASSERT_EQ(armor_scene.casts.size(), 1u);
                EXPECT_NEAR(armor_scene.casts.front().recovery, 0.9f, 0.03f);
                EXPECT_TRUE(std::ranges::any_of(armor_scene.particles, [&](const auto& row) {
                    return row.playback && row.playback->cast_key != UINT64_MAX && row.playback->target == hero;
                }));
                const auto& core = live_row->system.particles.core;
                for (size_t i = 0; i < core.position.size(); ++i) {
                    const glm::vec2 radius{core.position[i] - playback.origin};
                    const glm::vec2 tangent{core.render_direction[i]};
                    EXPECT_NEAR(glm::length(radius), 1.13f, 0.02f);
                    EXPECT_NEAR(glm::length(tangent), 1.f, 0.001f);
                    EXPECT_NEAR(glm::dot(radius, tangent), 0.f, 0.06f);
                }
            }
            ASSERT_NO_FATAL_FAILURE(capture(file));
            const auto area_lights = armor_scene.local_lights.size();
            EXPECT_EQ(session->last_frame_stats().local_light_count, area_lights + (visual == 42 ? 1 : 0));
            ASSERT_NO_FATAL_FAILURE(advance_animation(150));
            EXPECT_TRUE(armor_scene.casts.empty());
            for (const auto& row : armor_scene.particles) {
                if (row.playback) {
                    EXPECT_FALSE(row.playback->persistent);
                    EXPECT_TRUE(row.system.particles.core.position.empty());
                }
            }
            EXPECT_EQ(std::ranges::count_if(play.pending_sounds, [&](const auto& cue) { return cue.resource.view() == sound; }), 1);
            play.pending_sounds.clear();
        };
        if (graphics) {
            ASSERT_NO_FATAL_FAILURE(check_cue(42, "sim_bonac", "", 2, 54, "tmp/gameplay/armor.png"));
            ASSERT_NO_FATAL_FAILURE(capture("tmp/gameplay/armor-active.png"));
        }
        client.pending_visuals.clear();
        // Use the profile's dispel roll at a guaranteed caster level. Only
        // remove the test spell, leaving any unrelated equipment untouched.
        ASSERT_NE(rt.load_module_from_source("test.watch_dispel", R"(
import core.object as O;
import core.effects as E;
import nwn1.on_hit as Hit;
fn strip(target: object): bool {
    var removed = Hit._resolve_dispel(target, 40, 6);
    for (var effect in removed) {
        if (E.get_spell_id(effect) == 102) { return O.remove_effect(target, effect); }
    }
    return false;
}
)"),
            nullptr);
        {
            server::SimExecutionScope scope{sim.world};
            const auto dispelled = rt.execute_script("test.watch_dispel", "strip", {smalls::Value::make_object(target)});
            ASSERT_TRUE(dispelled.ok()) << dispelled.error_message;
            ASSERT_TRUE(dispelled.value.data.bval);
        }
        EXPECT_EQ(ac(), before);
        EXPECT_FALSE(kernel::effects().get(armor_root));
        for (int i = 0; i < 4; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        EXPECT_TRUE(client.effect_visuals.empty());
        EXPECT_TRUE(client.active_spells.empty());
        ASSERT_EQ(client.pending_visuals.size(), 1u);
        EXPECT_EQ(client.pending_visuals.front().visual, 206);
        EXPECT_EQ(client.pending_visuals.front().target, target);
        if (graphics) {
            ASSERT_NO_FATAL_FAILURE(check_cue(206, "sce_positive", "headconjure", 3, 12, "tmp/gameplay/armor-end.png"));

            // Separately exercise a profile that supplies duration art.
            const auto& armor_scene = *session->scene();
            const auto start = render::viewer::visual_anchor(armor_scene, target, "", glm::vec3{NAN});
            const auto attached = [](const auto& row) { return row.playback && row.playback->persistent; };
            for (int i = 0; i < 35; ++i) {
                ASSERT_NO_FATAL_FAILURE(submit(Kind::move_axis, ObjectHandle{}, -1, {0, 1, 0}));
                client.effect_visuals = {{target, 13}};
                ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                session->tick(17);
            }
            ASSERT_EQ(std::ranges::count_if(armor_scene.particles, attached), 1);
            const auto& row = *std::ranges::find_if(armor_scene.particles, attached);
            EXPECT_EQ(row.playback->target, target);
            EXPECT_FALSE(row.system.particles.core.position.empty());
            ASSERT_FALSE(row.system.emitters.empty());
            const auto root = render::viewer::visual_anchor(armor_scene, target, "", start);
            EXPECT_GT(glm::distance(start, root), 0.5f);
            EXPECT_LT(glm::distance(root, glm::vec3{row.system.emitters.front().world_transform[3]}), 2.f);
            client.effect_visuals.clear();
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            EXPECT_TRUE(std::ranges::none_of(armor_scene.particles, attached));
        }
    };
    const auto check_cures = [&] {
        const auto cure = client.inventory->quick_abilities.at(1);
        ASSERT_EQ(cure.name, "Cure Light Wounds");
        EXPECT_EQ(cure.ability, 32);
        EXPECT_EQ(cure.source, 2);
        ASSERT_EQ(cure.uses, 2);
        EXPECT_FALSE(cure.hostile);
        const auto& action = live->actions[hero_idx];
        const auto cast = [&](ObjectHandle target) {
            dispatch({.sequence = client.next_command_sequence++, .actor = hero, .target = target, .param0 = cure.domain, .param1 = cure.ability, .param2 = cure.source, .kind = Kind::use_ability});
            ASSERT_EQ(action.phase, gameplay::ActionPhase::casting);
            ASSERT_EQ(action.cast_ticks, 150u);
            EXPECT_FLOAT_EQ(action.ability_range, 2.5f);
        };
        const auto complete = [&] {
            for (int i = 0; i < 149; ++i) {
                ASSERT_NO_FATAL_FAILURE(step());
                ASSERT_EQ(action.phase, gameplay::ActionPhase::casting)
                    << "Cast ended after " << i + 1 << " ticks, status " << int(action.status)
                    << ", HP " << objects.components().find_vitals(hero)->hp_current
                    << ", incoming hits " << incoming;
                if (graphics && action.target == scout) {
                    ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                    session->tick(i % 3 == 0 ? 16 : 17);
                }
            }
            EXPECT_TRUE(client.pending_visuals.empty());
            ASSERT_NO_FATAL_FAILURE(step());
            EXPECT_EQ(action.phase, gameplay::ActionPhase::finished);
        };
        const auto* hp = objects.components().find_vitals(scout);
        ASSERT_TRUE(hp);
        const int before = hp->hp_current;
        ASSERT_EQ(hp->hp_max - before, 10);
        ASSERT_NO_FATAL_FAILURE(cast(scout));
        ASSERT_NO_FATAL_FAILURE(submit(Kind::cancel_action, ObjectHandle{}));
        EXPECT_EQ(hp->hp_current, before);
        EXPECT_EQ(client.inventory->quick_abilities.at(1).uses, 2);
        ASSERT_NO_FATAL_FAILURE(cast(scout));
        ASSERT_NO_FATAL_FAILURE(complete());
        ASSERT_EQ(action.status, gameplay::ActionStatus::applied);
        const int gain = hp->hp_current - before;
        EXPECT_GE(gain, 2);
        EXPECT_LE(gain, 9);
        EXPECT_EQ(client.inventory->quick_abilities.at(1).uses, 1);
        ASSERT_EQ(client.pending_visuals.size(), 1u);
        EXPECT_EQ(client.pending_visuals.front().target, scout);
        EXPECT_EQ(client.pending_visuals.front().visual, 69);
        EXPECT_EQ(client.pending_visuals.front().flight_ticks, 0);
        EXPECT_EQ(client.pending_heal, 0); // No potion sound or particles.
        if (graphics) {
            auto& viewer = *session;
            ASSERT_TRUE(sync_live_play_scene(play, viewer, render_time()));
            EXPECT_TRUE(std::ranges::any_of(play.pending_sounds, [](const auto& cue) {
                return cue.resource.view() == "sco_mehanheal01";
            }));
            EXPECT_TRUE(std::ranges::any_of(play.pending_sounds, [](const auto& cue) {
                return cue.resource.view() == "sim_heal01";
            }));
            const auto target = live->poses[live->actor_index_by_handle.at(scout.to_ull())].position;
            viewer.camera().set_orbit_view(target + glm::vec3{0, -0.4f, 0.8f}, 4.5f, 155.f, 22.f);
            for (int i = 0; i < 15; ++i) {
                viewer.tick(17);
            }
            EXPECT_TRUE(std::ranges::any_of(viewer.scene()->particles, [&](const auto& row) {
                return row.playback && row.playback->visual == 69 && row.playback->target == scout
                    && !row.system.particles.core.position.empty();
            }));
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_NE(cmd, nullptr);
            viewer.render(cmd, {0, 0, 256, 256});
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, "tmp/gameplay/cure.png"));
            gfx::wait_idle(gpu.context);
        }
        EXPECT_TRUE(std::ranges::any_of(batches, [&](const auto& batch) {
            return std::ranges::any_of(batch.events, [&](const auto& event) {
                return event.kind == server::SimEventKind::vitals_changed && event.source == hero
                    && event.target == scout && event.value0 == before + gain && event.value2 == gain;
            });
        }));
        client.pending_visuals.clear();
        for (int i = 0; i < 3; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        EXPECT_EQ(client.actors[client.actor_index_by_handle.at(scout.to_ull())].current.hp_current, before + gain);
        const auto* self = objects.components().find_vitals(hero);
        ASSERT_TRUE(self);
        ASSERT_EQ(self->hp_current, self->hp_max);
        ASSERT_NO_FATAL_FAILURE(cast(hero));
        ASSERT_NO_FATAL_FAILURE(complete());
        EXPECT_EQ(action.status, gameplay::ActionStatus::full_health);
        EXPECT_EQ(client.inventory->quick_abilities.at(1).uses, 1);
        EXPECT_TRUE(client.pending_visuals.empty());
        if (dm) {
            ASSERT_NO_FATAL_FAILURE(submit(Kind::dm_set_vitals, hero, self->hp_max - 1));
            ASSERT_NO_FATAL_FAILURE(cast(hero));
            ASSERT_NO_FATAL_FAILURE(complete());
            EXPECT_EQ(action.status, gameplay::ActionStatus::applied);
            EXPECT_EQ(self->hp_current, self->hp_max);
            EXPECT_EQ(client.inventory->quick_abilities.at(1).uses, 0);
            ASSERT_EQ(client.pending_visuals.size(), 1u);
            EXPECT_EQ(client.pending_visuals.front().target, hero);
            client.pending_visuals.clear();
        }
    };
    const auto check_missiles = [&] {
        const auto spell = client.inventory->quick_abilities.front();
        EXPECT_EQ(spell.name, "Magic Missile");
        EXPECT_TRUE(spell.hostile);
        EXPECT_EQ(spell.uses, 3);
        const auto wolf = area->creatures[1]->handle();
        ASSERT_TRUE(is_live_hostile(client, wolf));
        // Guarantee overkill in Direct. The hit must report only the last HP
        // and grant quest credit on arrival, even if the caster dies in flight.
        if (dm) { ASSERT_NO_FATAL_FAILURE(submit(Kind::dm_set_vitals, wolf, 1)); }
        const auto cast = [&](ObjectHandle target) {
            dispatch({.sequence = client.next_command_sequence++, .actor = hero, .target = target, .param0 = spell.domain, .param1 = spell.ability, .param2 = spell.source, .kind = Kind::use_ability, .flags = server::sim_command_flag_hostile});
        };
        const auto& action = live->actions[hero_idx];
        const auto hp = [&] { return objects.components().find_vitals(wolf)->hp_current; };
        const auto before = hp();
        if (graphics) {
            auto& viewer = *session;
            ASSERT_TRUE(sync_live_play_scene(play, viewer, render_time()));
            const auto target = live->poses[live->actor_index_by_handle.at(wolf.to_ull())].position;
            viewer.camera().set_orbit_view(target + glm::vec3{0, 0, 0.5f}, 4.5f, 174.f, 23.f);
            viewer.tick(0);
            const auto picked = viewer.select_area_object_candidate(128, 128, {0, 0, 256, 256}, {&wolf, 1});
            ASSERT_EQ(picked.object, wolf);
        }
        const auto capture = [&](int ms, const std::string& name) {
            auto& viewer = *session;
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_TRUE(cmd);
            viewer.tick(ms);
            viewer.render(cmd, {0, 0, 256, 256});
            if (name.empty()) {
                gfx::end_frame(gpu.context);
                return;
            }
            const auto path = "tmp/gameplay/missile-" + name + ".png";
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, path.c_str()));
            gfx::wait_idle(gpu.context);
        };
        const auto attached = [](const auto& row) { return row.playback && row.playback->cast_key != UINT64_MAX; };
        ASSERT_NO_FATAL_FAILURE(cast(wolf));
        ASSERT_EQ(action.phase, gameplay::ActionPhase::casting);
        EXPECT_EQ(action.cast_ticks, 150u);
        if (graphics) {
            for (int i = 0; i < 6; ++i) {
                ASSERT_NO_FATAL_FAILURE(step());
            }
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            ASSERT_NO_FATAL_FAILURE(capture(17, {}));
            ASSERT_EQ(play.pending_sounds.size(), 2u);
            EXPECT_EQ(play.pending_sounds[0].resource.view(), "sco_mehancold03");
            EXPECT_EQ(play.pending_sounds[1].resource.view(), "vs_chant_evoc_lm");
            play.pending_sounds.clear();
            const auto& particles = session->scene()->particles;
            const auto fx = std::ranges::find_if(particles, attached);
            ASSERT_NE(fx, particles.end());
            const float age = fx->animation_time;
            ASSERT_GT(age, 0.f);
            // Rendering another frame without a simulation tick must hold
            // both the particles and their light at the same stage.
            ASSERT_NO_FATAL_FAILURE(capture(17, {}));
            EXPECT_EQ(fx->animation_time, age);
            EXPECT_EQ(session->last_frame_stats().local_light_count, session->scene()->local_lights.size() + 1);
        }
        ASSERT_NO_FATAL_FAILURE(submit(Kind::cancel_action, ObjectHandle{}));
        if (graphics) {
            // Wait for the next 20 Hz pose to confirm the cancellation.
            for (int i = 0; i < 3; ++i) {
                ASSERT_NO_FATAL_FAILURE(step());
            }
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            ASSERT_NO_FATAL_FAILURE(capture(17, {}));
            ASSERT_EQ(play.pending_sounds.size(), 1u);
            EXPECT_EQ(play.pending_sounds.front().caster, hero);
            EXPECT_TRUE(play.pending_sounds.front().resource.empty());
            play.pending_sounds.clear();
            EXPECT_TRUE(std::ranges::none_of(session->scene()->particles, attached));
            EXPECT_EQ(session->last_frame_stats().local_light_count, session->scene()->local_lights.size());
        }
        EXPECT_EQ(hp(), before);
        EXPECT_EQ(server::project_quick_abilities(hero).at(0).uses, 3);
        EXPECT_TRUE(client.pending_visuals.empty());
        EXPECT_EQ(sim.world.delayed_commands->size(), 0u);

        ASSERT_NO_FATAL_FAILURE(cast(wolf));
        using Motion = render::viewer::AreaCreatureActionAnimation;
        bool conjuring = false;
        bool releasing = false;
        // Optional fixed-tick footage for inspecting the same release from
        // three angles. Extra views never advance the simulation or emitters.
        const bool record = graphics && std::getenv("ROLLNW_CAPTURE_CAST");
        int flight = 0;
        const auto face = glm::degrees(live->poses[hero_idx].yaw);
        const auto start = live->poses[hero_idx].position;
        const auto record_views = [&](int frame) {
            if (!record) { return; }
            auto& view_camera = session->camera();
            const auto original = view_camera;
            const auto aim = live->poses[live->actor_index_by_handle.at(wolf.to_ull())].position;
            const float fraction = flight ? float(frame - 150) / float(flight) : 0.f;
            const float zoom = glm::smoothstep(0.f, 0.8f, fraction);
            const float hit = glm::smoothstep(0.7f, 1.2f, fraction);
            const auto focus = glm::mix(start, aim, (zoom + hit) * 0.5f) + glm::vec3{0, 0, 1.f - hit * 0.5f};
            const float radius = 4.5f + glm::distance(aim, start) * (zoom - hit);
            // Track from the water side to keep the buildings behind the caster.
            const float travel = std::clamp(fraction, 0.f, 1.f);
            const auto side = glm::mix(start, aim, travel * travel) + glm::vec3{0, 0, 1.f - hit * 0.5f};
            constexpr std::array pitch{13.f, 20.f, 27.f};
            for (size_t angle = 0; angle < pitch.size(); ++angle) {
                view_camera.set_orbit_view(angle == 1 ? side : focus, angle == 1 ? 3.6f : radius,
                    face - 90.f * float(angle), pitch[angle]);
                ASSERT_NO_FATAL_FAILURE(capture(0, std::to_string(angle) + "-" + std::to_string(frame)));
            }
            view_camera = original;
        };
        for (int tick = 0; tick < 150; ++tick) {
            EXPECT_EQ(hp(), before);
            ASSERT_NO_FATAL_FAILURE(step());
            if (tick == 149) {
                ASSERT_EQ(client.pending_visuals.size(), 1u);
                flight = client.pending_visuals.front().flight_ticks;
                EXPECT_EQ(client.pending_visuals.front().visual, 181);
                ASSERT_GT(flight, 12);
                ASSERT_LT(flight, 300);
            } else {
                EXPECT_TRUE(client.pending_visuals.empty());
            }
            if (graphics) {
                auto& viewer = *session;
                ASSERT_TRUE(sync_live_play_scene(play, viewer, render_time()));
                const auto caster = live->poses[hero_idx].position;
                const auto target = live->poses[live->actor_index_by_handle.at(wolf.to_ull())].position;
                if (tick < 149) {
                    viewer.camera().set_orbit_view(caster + glm::vec3{0, 0, 1}, 3.8f, 155.0f, 18.0f);
                } else {
                    viewer.camera().set_orbit_view((caster + target) * 0.5f + glm::vec3{0, 0, 0.85f}, 12.0f, 90.0f, 27.0f);
                }
                // Advance every frame. Large steps hide problems with moving
                // particle targets and skip the conjure-to-cast transition.
                constexpr std::array captures{30, 60, 78, 88, 93, 100, 120, 140, 149};
                if (std::ranges::find(captures, tick) == captures.end()) {
                    ASSERT_NO_FATAL_FAILURE(capture(17, {}));
                    ASSERT_NO_FATAL_FAILURE(record_views(tick + 1));
                    continue;
                }
                ASSERT_NO_FATAL_FAILURE(capture(tick == 149 ? 0 : 17, tick == 149 ? "release" : std::to_string(tick)));
                ASSERT_NO_FATAL_FAILURE(record_views(tick + 1));
                const auto& installed = *viewer.scene();
                // Only the conjure model has an authored blue light. It must
                // disappear on transition without changing area light indices.
                EXPECT_EQ(viewer.last_frame_stats().local_light_count, installed.local_lights.size() + (tick < 89 ? 1 : 0)) << tick;
                if (tick < 149) {
                    ASSERT_EQ(std::ranges::count_if(installed.particles, attached), 1) << tick;
                    ASSERT_EQ(play.pending_sounds.size(), tick < 89 ? 2u : 3u) << tick;
                    if (tick >= 89) { EXPECT_EQ(play.pending_sounds.back().resource.view(), "sca_outsonic"); }
                    const auto& fx = *std::ranges::find_if(installed.particles, attached);
                    const bool cast_stage = tick >= 89;
                    EXPECT_EQ(fx.playback->releasing, cast_stage);
                    EXPECT_EQ(fx.playback->target, hero);
                    EXPECT_EQ(fx.system.emitters.size(), cast_stage ? 2u : 1u);
                    EXPECT_FALSE(fx.system.particles.core.position.empty()) << tick;
                    const auto& anchor = fx.system.emitters.front().world_transform[3];
                    const auto hand = render::viewer::visual_anchor(installed, hero, "handconjure", glm::vec3{NAN});
                    const auto& binding = fx.definition->compiled.effect.emitters.front().attachment;
                    EXPECT_NEAR(glm::distance(glm::vec3{anchor}, hand), glm::length(binding.default_position), 0.001f) << tick;
                    if (!cast_stage) {
                        ASSERT_TRUE(binding.has_default_target_offset);
                        EXPECT_LT(glm::distance(fx.system.emitters.front().target_point, hand), 0.01f) << tick;
                    }
                    EXPECT_LT(glm::distance(glm::vec3{anchor}, caster), 3.0f);
                    bool sampled = false;
                    for (const auto& entry : installed.area_object_model_indices) {
                        if (entry.object != hero) { continue; }
                        const auto& model = installed.static_models[entry.model_index];
                        const auto* instance = installed.static_model_instance(entry.model_index);
                        if (!model || !instance || instance->animation.clip >= model->animations.size()) { continue; }
                        const auto& animation = instance->animation;
                        const auto& clip = model->animations[animation.clip];
                        if (clip.name != (cast_stage ? "castout" : "conjure1")) { continue; }
                        const float progress = cast_stage ? float(tick + 1 - 90) / 60.f : float(tick + 1) / 90.f;
                        EXPECT_NEAR(animation.time, clip.duration * progress, 0.02f) << tick;
                        if (tick == 93) {
                            EXPECT_NE(animation.overlay.clip, UINT32_MAX);
                            EXPECT_GT(animation.overlay.weight, 0.f);
                            EXPECT_LT(animation.overlay.weight, 1.f);
                        }
                        sampled = true;
                    }
                    EXPECT_TRUE(sampled) << tick;
                } else {
                    EXPECT_EQ(std::ranges::count_if(installed.particles, attached), 0);
                    ASSERT_TRUE(viewer.scene()->visual_recipes.contains(181));
                    EXPECT_TRUE(viewer.scene()->visual_recipes.at(181).burst_up);
                    ASSERT_FALSE(viewer.scene()->particles.empty());
                    const auto& row = viewer.scene()->particles.back();
                    ASSERT_TRUE(row.playback);
                    ASSERT_EQ(play.pending_sounds.size(), 5u);
                    EXPECT_TRUE(play.pending_sounds[3].resource.empty());
                    EXPECT_EQ(play.pending_sounds[4].resource.view(), "spr_magicmissile");
                    EXPECT_NEAR(play.pending_sounds[4].duration_seconds, float(flight) / 60.f, 0.001f);
                    play.pending_sounds.clear();
                    EXPECT_EQ(row.playback->visual, 181);
                    EXPECT_EQ(row.system.emitters.size(), 3u);
                    ASSERT_EQ(row.system.particles.core.position.size(), 1u);
                    EXPECT_LT(glm::distance(row.system.particles.core.position.front(), row.playback->origin), 0.01f);
                    EXPECT_FALSE(row.system.render_packets.packets.empty());
                    const auto hand = render::viewer::visual_anchor(installed, hero, installed.visual_recipes.at(181).source_socket, glm::vec3{NAN});
                    EXPECT_LT(glm::distance(row.playback->origin, hand), 0.1f);
                    bool held_release = false;
                    for (const auto& entry : installed.area_object_model_indices) {
                        if (entry.object != hero) { continue; }
                        const auto& model = installed.static_models[entry.model_index];
                        const auto* instance = installed.static_model_instance(entry.model_index);
                        if (!model || !instance) { continue; }
                        const auto& overlay = instance->animation.overlay;
                        if (overlay.clip >= model->animations.size()) { continue; }
                        const auto& clip = model->animations[overlay.clip];
                        EXPECT_EQ(clip.name, "castout");
                        EXPECT_NEAR(overlay.time, clip.duration, 0.02f);
                        EXPECT_FLOAT_EQ(overlay.weight, 1.f);
                        held_release = true;
                    }
                    EXPECT_TRUE(held_release);
                }
            }
            for (const auto& animation : scene.creature_animations) {
                if (animation.owner != hero) { continue; }
                conjuring |= animation.action == Motion::conjure;
                releasing |= animation.action == Motion::cast;
            }
        }
        EXPECT_TRUE(conjuring);
        EXPECT_TRUE(releasing);
        ASSERT_EQ(action.status, gameplay::ActionStatus::applied);
        EXPECT_EQ(hp(), before);
        ASSERT_EQ(client.inventory->quick_abilities.size(), 4u);
        EXPECT_EQ(client.inventory->quick_abilities.front().uses, 2);
        ASSERT_EQ(sim.world.delayed_commands->size(), 3u);
        const auto release_tick = sim.world.clock.current_tick;
        const auto release_position = live->poses[hero_idx].position;
        client.pending_visuals.clear();
        if (dm) { ASSERT_EQ(before, 1); }
        for (int elapsed = 1; elapsed <= flight + 6; ++elapsed) {
            const int prior = hp();
            if (elapsed <= flight) {
                ASSERT_EQ(prior, before);
                if (!dm) { EXPECT_EQ(sim.journal.rows.at(0).objective.progress, 0u); }
            }
            if (elapsed == 1) {
                ASSERT_NO_FATAL_FAILURE(submit(Kind::move_axis, ObjectHandle{}, -1, {0, 1, 0}));
            } else if (elapsed == 4) {
                ASSERT_NO_FATAL_FAILURE(submit(Kind::move_axis, ObjectHandle{}));
            } else if (dm && elapsed == 7) {
                ASSERT_NO_FATAL_FAILURE(submit(Kind::dm_set_vitals, hero, 0));
                ASSERT_TRUE(live->poses[hero_idx].flags & server::pose_flag_dead);
            } else {
                ASSERT_NO_FATAL_FAILURE(step());
            }
            const bool impact = prior > 0 && (elapsed == flight || elapsed == flight + 6);
            if (elapsed == 6 || impact) {
                ASSERT_EQ(client.pending_visuals.size(), 1u) << elapsed;
                const auto& cue = client.pending_visuals.front();
                EXPECT_EQ(cue.visual, impact ? 76 : 181);
                EXPECT_EQ(cue.flight_ticks, impact ? 0 : flight);
                EXPECT_EQ(cue.target, wolf);
                if (graphics) {
                    ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                    ASSERT_EQ(play.pending_sounds.size(), 1u);
                    EXPECT_EQ(play.pending_sounds.front().resource.view(), impact ? "sim_magblue" : "spr_magicmissile");
                    play.pending_sounds.clear();
                }
                client.pending_visuals.clear();
            } else {
                EXPECT_TRUE(client.pending_visuals.empty()) << elapsed;
            }
            if (impact) {
                EXPECT_GE(prior - hp(), std::min(2, prior));
                EXPECT_LE(prior - hp(), std::min(5, prior));
                const auto& victim = client.actors.at(client.actor_index_by_handle.at(wolf.to_ull()));
                EXPECT_EQ(victim.damage.front().tick, release_tick + elapsed);
                EXPECT_EQ(victim.damage.front().amount, prior - hp());
                EXPECT_EQ(victim.damage.front().lethal, hp() == 0);
            } else {
                EXPECT_EQ(hp(), prior);
            }
            if (graphics) {
                if (elapsed != 6 && !impact) {
                    ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                }
                if (elapsed == 6) {
                    ASSERT_EQ(session->scene()->casts.size(), 1u);
                    EXPECT_GT(session->scene()->casts.front().recovery, 0.f);
                } else if (elapsed == 16) {
                    EXPECT_TRUE(session->scene()->casts.empty());
                }
                const auto ms = [](int t) { return (t * 1000 + 59) / 60; };
                const auto dt = ms(elapsed) - ms(elapsed - 1);
                if (elapsed == flight / 2 || elapsed == flight + 1) {
                    const bool mid = elapsed == flight / 2;
                    const auto caster = live->poses[hero_idx].position;
                    const auto target = live->poses[live->actor_index_by_handle.at(wolf.to_ull())].position;
                    if (mid) {
                        session->camera().set_orbit_view((caster + target) * 0.5f + glm::vec3{0, 0, 0.85f}, 12.0f, 90.0f, 27.0f);
                    } else {
                        session->camera().set_orbit_view(target + glm::vec3{0, 0, 0.5f}, 4.5f, 174.f, 23.f);
                    }
                    ASSERT_NO_FATAL_FAILURE(capture(dt, mid ? "149" : "impact"));
                    int visible = 0;
                    for (const auto& row : session->scene()->particles) {
                        if (!row.playback || row.playback->visual != (mid ? 181 : 76)) { continue; }
                        EXPECT_EQ(row.system.emitters.size(), mid ? 3u : 2u);
                        if (!row.system.particles.core.position.empty()) { ++visible; }
                    }
                    EXPECT_EQ(visible, mid ? 2 : 1);
                } else {
                    session->tick(dt);
                }
                ASSERT_NO_FATAL_FAILURE(record_views(150 + elapsed));
            }
        }
        if (record) {
            // Follow the second impact through the end of its burst.
            for (int frame = 1; frame <= 108; ++frame) {
                ASSERT_NO_FATAL_FAILURE(step());
                ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                session->tick(frame % 3 == 0 ? 16 : 17);
                ASSERT_NO_FATAL_FAILURE(record_views(156 + flight + frame));
            }
        }
        if (graphics) {
            session->tick(3000);
            for (const auto& row : session->scene()->particles) {
                if (row.playback) { EXPECT_TRUE(row.system.particles.core.position.empty()); }
            }
            // Reuse completed slots, skip unavailable art and keep identical
            // effects independent even when both arrive in one network batch.
            auto& area_scene = *session->scene();
            const auto slots = area_scene.particles.size();
            const std::array cues{
                VisualCue{.source = wolf, .target = wolf, .visual = INT32_MAX},
                VisualCue{.source = wolf, .target = wolf, .visual = 250},
                VisualCue{.source = wolf, .target = wolf, .visual = 76},
                VisualCue{.source = wolf, .target = wolf, .visual = 76}};
            play_visuals(area_scene, cues, play.pending_sounds);
            EXPECT_EQ(area_scene.particles.size(), slots);
            ASSERT_TRUE(area_scene.visual_recipes.contains(250));
            EXPECT_EQ(area_scene.visual_recipes.at(250).target_socket, "headconjure");
            EXPECT_EQ(area_scene.visual_recipes.size(), 3u);
            EXPECT_EQ(std::ranges::count_if(area_scene.particles, [](const auto& row) {
                return row.playback && row.playback->visual == 76 && row.animation_time == 0.0f;
            }),
                2);
        }
        EXPECT_NE(live->poses[hero_idx].position, release_position);
        EXPECT_EQ(sim.world.delayed_commands->size(), 0u);
        EXPECT_GE(before - hp(), std::min(4, before));
        EXPECT_LE(before - hp(), 10);
        const auto& pose = live->poses[live->actor_index_by_handle.at(wolf.to_ull())];
        EXPECT_EQ(bool(pose.flags & server::pose_flag_dead), hp() == 0);
        EXPECT_EQ(server::lootable_remains(pose.flags), hp() == 0);
        if (hp() == 0) {
            ASSERT_FALSE(sim.journal.rows.empty());
            EXPECT_EQ(sim.journal.rows[0].objective.progress, 1u);
        }
        ASSERT_EQ(client.inventory->quick_abilities.size(), 4u);
        EXPECT_EQ(client.inventory->quick_abilities.front().uses, 2);
    };
    const auto check_fireball = [&] {
        const auto spell = client.inventory->quick_abilities.at(2);
        ASSERT_EQ(spell.ability, 58);
        EXPECT_TRUE(spell.hostile);
        EXPECT_EQ(spell.uses, 6);
        EXPECT_FLOAT_EQ(spell.ground_radius, 5.f);
        // In Direct include the caster and scout with just the nearest wolf.
        const auto point = dm ? glm::vec3{13.3f, 13.9f, 0.2f} : glm::vec3{13.4f, 7.2f, 0.2f};
        const std::array wolves{area->creatures[1]->handle(), area->creatures[2]->handle(), area->creatures[3]->handle()};
        const auto hp = [&](ObjectHandle id) { return objects.components().find_vitals(id)->hp_current; };
        const auto before = std::array{hp(wolves[0]), hp(wolves[1]), hp(wolves[2])};
        const auto ally_hp = hp(scout);
        const auto hero_hp = hp(hero);
        if (dm) {
            for (auto id : {scout, hero, wolves.front()}) {
                EXPECT_LT(glm::distance(point, objects.components().find_spatial(id)->position), spell.ground_radius);
            }
        }
        const bool record = graphics && std::getenv("ROLLNW_CAPTURE_CAST");
        const auto start = live->poses[hero_idx].position;
        const auto hand_flame = [hero](const auto& row) {
            return row.playback && row.playback->target == hero && row.playback->cast_key != UINT64_MAX;
        };
        const auto record_views = [&](int frame, int flight) {
            if (!record) { return; }
            auto& view_camera = session->camera();
            const auto saved = view_camera;
            const float yaw = glm::degrees(live->poses[hero_idx].yaw);
            const float progress = flight ? glm::clamp(float(frame - 150) / float(flight), 0.f, 1.f) : 0.f;
            const auto focus = glm::mix(start, point, progress) + glm::vec3{0, 0, 1.f - progress * 0.5f};
            constexpr std::array names{"front", "side", "back"};
            constexpr std::array pitch{13.f, 20.f, 27.f};
            for (size_t angle = 0; angle < names.size(); ++angle) {
                view_camera.set_orbit_view(focus, 3.8f + 4.2f * progress, yaw - 90.f * float(angle), pitch[angle]);
                auto* cmd = gfx::begin_frame(gpu.context);
                ASSERT_TRUE(cmd);
                session->render(cmd, {0, 0, 256, 256});
                const auto path = std::string{"tmp/gameplay/fireball-"} + names[angle] + "-" + std::to_string(frame) + ".png";
                ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, path.c_str()));
                gfx::wait_idle(gpu.context);
            }
            view_camera = saved;
        };
        const auto capture = [&](int ms, const char* name, bool flight = false) {
            auto& viewer = *session;
            if (flight) {
                viewer.camera().set_orbit_view((live->poses[hero_idx].position + point) * 0.5f + glm::vec3{0, 0, 0.85f}, 14.f, 90.f, 45.f);
            } else {
                viewer.camera().set_orbit_view(point + glm::vec3{0, 0, 0.4f}, 12.f, 180.f, 55.f);
            }
            auto* cmd = gfx::begin_frame(gpu.context);
            ASSERT_TRUE(cmd);
            viewer.tick(ms);
            viewer.render(cmd, {0, 0, 256, 256});
            if (!name) {
                gfx::end_frame(gpu.context);
                return;
            }
            ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, name));
            gfx::wait_idle(gpu.context);
        };
        if (graphics) {
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            GroundAim aim;
            for (auto wolf : wolves) {
                aim.enemies.push_back(live->poses[live->actor_index_by_handle.at(wolf.to_ull())].position);
            }
            ASSERT_TRUE(build_ground_indicator(aim, play.ground_mesh(), point, live->poses[hero_idx].position, spell.ground_radius));
            ASSERT_TRUE(session->set_transient_debug_geometry(aim.vertices, aim.indices, true));
            ASSERT_NO_FATAL_FAILURE(capture(17, "tmp/gameplay/fireball-aim.png"));
            const auto picked = session->area_surface_point(128, 131, {0, 0, 256, 256});
            ASSERT_TRUE(picked);
            EXPECT_TRUE(build_ground_indicator(aim, play.ground_mesh(), *picked, live->poses[hero_idx].position, spell.ground_radius));
            session->clear_transient_debug_geometry();
        }
        ASSERT_NO_FATAL_FAILURE(dispatch({.sequence = client.next_command_sequence++, .actor = hero, .point = point, .param0 = spell.domain, .param1 = spell.ability, .param2 = spell.source, .kind = Kind::use_ability, .flags = server::sim_command_flag_hostile | server::sim_command_flag_has_point}));
        const auto& action = live->actions[hero_idx];
        ASSERT_EQ(action.phase, gameplay::ActionPhase::casting);
        EXPECT_EQ(action.cast_ticks, 150u);
        for (int i = 0; i < 150; ++i) {
            ASSERT_TRUE(client.pending_visuals.empty());
            ASSERT_NO_FATAL_FAILURE(step());
            if (graphics && i < 149) {
                ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
                // Hand particles advance after render samples the current pose.
                // Keep that step independent of the optional camera captures.
                const char* path = i == 59 ? "tmp/gameplay/fireball-conjure.png"
                    : i == 144             ? "tmp/gameplay/fireball-cast.png"
                                           : nullptr;
                ASSERT_NO_FATAL_FAILURE(capture(i % 3 == 0 ? 16 : 17, path, true));
                if (i == 89 || i == 119 || i == 148) {
                    const auto& systems = session->scene()->particles;
                    const auto attached = std::ranges::find_if(systems, hand_flame);
                    ASSERT_NE(attached, systems.end());
                    EXPECT_NEAR(attached->animation_time, float(i + 1) / 60.f, 0.02f);
                    EXPECT_FALSE(attached->system.particles.core.position.empty()) << i;
                }
                ASSERT_NO_FATAL_FAILURE(record_views(i + 1, 0));
                if (i == 59) {
                    EXPECT_TRUE(std::ranges::any_of(play.pending_sounds, [](const auto& sound) { return sound.resource.view() == "sco_mehanfire03"; }));
                }
                if (i == 59 || i == 144) { play.pending_sounds.clear(); }
            }
        }
        ASSERT_EQ(client.pending_visuals.size(), 1u);
        const auto launch = client.pending_visuals.front();
        EXPECT_EQ(launch.visual, 1000058);
        EXPECT_EQ(launch.target, area->handle());
        EXPECT_NEAR(glm::distance(launch.destination, point), 0.f, 0.01f);
        ASSERT_GT(launch.flight_ticks, 1);
        if (graphics) {
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            ASSERT_NO_FATAL_FAILURE(capture(0, nullptr, true));
            const auto& systems = session->scene()->particles;
            const auto attached = std::ranges::find_if(systems, hand_flame);
            ASSERT_NE(attached, systems.end());
            EXPECT_FLOAT_EQ(attached->animation_time, attached->playback->duration);
            EXPECT_FALSE(attached->system.particles.core.position.empty());
            ASSERT_NO_FATAL_FAILURE(record_views(150, launch.flight_ticks));
            EXPECT_TRUE(std::ranges::any_of(play.pending_sounds, [](const auto& sound) { return sound.resource.view() == "spr_fireball"; }));
            play.pending_sounds.clear();
        }
        client.pending_visuals.clear();
        for (int tick = 1; tick <= launch.flight_ticks; ++tick) {
            ASSERT_TRUE(client.pending_visuals.empty());
            for (size_t i = 0; i < wolves.size(); ++i) {
                EXPECT_EQ(hp(wolves[i]), before[i]);
            }
            ASSERT_NO_FATAL_FAILURE(step());
            if (graphics) {
                const int dt = tick * 1000 / 60 - (tick - 1) * 1000 / 60;
                if (tick < launch.flight_ticks) { ASSERT_TRUE(sync_live_play_scene(play, *session, render_time())); }
                if (tick == launch.flight_ticks / 2) {
                    ASSERT_NO_FATAL_FAILURE(capture(dt, "tmp/gameplay/fireball-flight.png", true));
                    EXPECT_TRUE(std::ranges::any_of(session->scene()->particles, [&](const auto& row) {
                        return row.playback && row.playback->visual == launch.visual && row.playback->destination == point && !row.system.particles.core.position.empty();
                    }));
                } else {
                    session->tick(dt);
                }
                if (tick == 1) {
                    const auto& systems = session->scene()->particles;
                    EXPECT_TRUE(std::ranges::none_of(systems, hand_flame));
                    EXPECT_TRUE(std::ranges::any_of(systems, [&](const auto& row) {
                        return row.playback && row.playback->visual == launch.visual && !row.system.particles.core.position.empty();
                    }));
                }
                if (tick < launch.flight_ticks) { ASSERT_NO_FATAL_FAILURE(record_views(150 + tick, launch.flight_ticks)); }
            }
        }
        ASSERT_EQ(client.pending_visuals.size(), 1u);
        const auto& blast = client.pending_visuals.front();
        EXPECT_EQ(blast.visual, 22);
        EXPECT_EQ(blast.target, area->handle());
        EXPECT_EQ(blast.destination, launch.destination);
        EXPECT_EQ(blast.flight_ticks, 0);
        for (size_t i = 0; i < wolves.size(); ++i) {
            if (dm && i > 0) {
                EXPECT_EQ(hp(wolves[i]), before[i]);
            } else {
                EXPECT_LT(hp(wolves[i]), before[i]);
            }
        }
        EXPECT_EQ(hp(scout), ally_hp);
        if (dm) { EXPECT_EQ(hp(hero), hero_hp); }
        EXPECT_EQ(client.inventory->quick_abilities.at(2).uses, 5);
        if (graphics) {
            ASSERT_TRUE(sync_live_play_scene(play, *session, render_time()));
            for (int i = 0; i < 12; ++i) {
                session->tick(i % 3 == 0 ? 16 : 17);
                ASSERT_NO_FATAL_FAILURE(record_views(150 + launch.flight_ticks + i, launch.flight_ticks));
            }
            EXPECT_TRUE(std::ranges::any_of(play.pending_sounds, [](const auto& sound) { return sound.resource.view() == "sff_explfire"; }));
            ASSERT_NO_FATAL_FAILURE(capture(17, "tmp/gameplay/fireball-impact.png"));
            EXPECT_TRUE(std::ranges::any_of(session->scene()->particles, [](const auto& row) {
                return row.playback && row.playback->visual == 22 && !row.system.particles.core.position.empty();
            }));
            if (record) {
                for (int i = 12; i <= 60; ++i) {
                    if (i > 12) { session->tick(i % 3 == 0 ? 16 : 17); }
                    ASSERT_NO_FATAL_FAILURE(record_views(150 + launch.flight_ticks + i, launch.flight_ticks));
                }
            }
        }
    };
    const auto check_spells = [&] {
        ASSERT_TRUE(client.inventory);
        ASSERT_EQ(client.inventory->quick_abilities.size(), 4u);
        // Keep the full-health and interruption cases independent of wolf attacks.
        if (replay == WatchReplay::fireball) {
            ASSERT_NO_FATAL_FAILURE(check_fireball());
        } else if (replay == WatchReplay::armor) {
            ASSERT_NO_FATAL_FAILURE(check_armor());
        } else if (replay == WatchReplay::cures) {
            ASSERT_NO_FATAL_FAILURE(check_cures());
        } else {
            ASSERT_NO_FATAL_FAILURE(check_missiles());
        }
        server::release_sim_session_on_disconnect(sim, 0);
        session.reset();
        if (graphics) { device.shutdown(); }
        kernel::unload_module();
    };
    if (dm && spells) {
        ASSERT_NO_FATAL_FAILURE(submit(Kind::inventory_page, ObjectHandle{}, 0));
        ASSERT_NO_FATAL_FAILURE(check_spells());
        return;
    }
    if (dm) {
        // Direct controls the DM avatar and skips the player's quest and combat.
        ASSERT_NO_FATAL_FAILURE(check_pickup(sword));
        ASSERT_NO_FATAL_FAILURE(submit(Kind::dm_set_vitals, hero, 0));
        ASSERT_TRUE(live->poses[hero_idx].flags & server::pose_flag_dead);
        ASSERT_NO_FATAL_FAILURE(submit(Kind::respawn, ObjectHandle{}));
        ASSERT_FALSE(live->poses[hero_idx].flags & server::pose_flag_dead);
        ASSERT_EQ(client.inventory->grid.pages.front().items.front().item, sword);
        // Direct skips the scout's training in patrol.accept. Give only this
        // fixture the martial weapon proficiency required to equip the sword.
        const auto training = rt.execute_script("nwn1.creature_state", "add_feat",
            {smalls::Value::make_object(hero), smalls::Value::make_int(45)});
        ASSERT_TRUE(training.ok()) << training.error_message;
        ASSERT_NO_FATAL_FAILURE(submit(Kind::equip_item, sword, 4));
        for (int i = 0; i < 240 && live->actions[hero_idx].phase == gameplay::ActionPhase::drawing; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_NO_FATAL_FAILURE(drop_sword(live->poses[hero_idx].position));
        ASSERT_NO_FATAL_FAILURE(visit_chest());
        ASSERT_NO_FATAL_FAILURE(drink_potions());
        server::release_sim_session_on_disconnect(sim, 0);
        kernel::unload_module();
        return;
    }
    ASSERT_NO_FATAL_FAILURE(step());
    if (graphics) {
        auto& viewer = *session;
        ASSERT_TRUE(sync_live_play_scene(play, viewer, 0)) << play.diagnostic;
        EXPECT_TRUE(viewer.area_container(supplies));
        const auto* spatial = objects.components().find_spatial(supplies);
        ASSERT_TRUE(spatial);
        viewer.camera().set_orbit_view(spatial->position + glm::vec3{0, 0, 0.45f}, 4.5f, 180.0f, 30.0f);
        viewer.set_area_hover_outline(ObjectHandle{}, true);
        auto* cmd = gfx::begin_frame(gpu.context);
        ASSERT_TRUE(cmd);
        viewer.tick(0);
        viewer.render(cmd, {0, 0, 256, 256});
        ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, "tmp/gameplay/supplies.png"));
        gfx::wait_idle(gpu.context);
        EXPECT_EQ(viewer.update_area_hover(glm::vec2{128, 128}, {0, 0, 256, 256}), supplies);
        viewer.set_area_hover_outline(ObjectHandle{});
    }
    const auto* helmet = get_equipped_item(objects.get<Creature>(hero), EquipIndex::head);
    ASSERT_NE(helmet, nullptr);
    EXPECT_EQ(helmet->resref, Resref{"watch_helm"});
    const auto& turns = sim.sessions[0].pending_conversation_snapshots;
    // Leave the hero stationary and go through the normal replication cadence.
    // The client must also return to unit scale on the next v1 frame.
    ASSERT_NE(rt.load_module_from_source("test.resize_patrol", R"(
import core.math as Math;
import core.object as Obj;
fn resize(actor: object, x: float, y: float, z: float): bool {
    return Obj.set_scale(actor, Math.make_vec3(x, y, z));
}
)"),
        nullptr);
    for (const auto scale : {glm::vec3{1.25f, 1.5f, 1.75f}, glm::vec3{1.0f}}) {
        const auto changed = rt.execute_script("test.resize_patrol", "resize",
            {smalls::Value::make_object(hero), smalls::Value::make_float(scale.x),
                smalls::Value::make_float(scale.y), smalls::Value::make_float(scale.z)});
        ASSERT_TRUE(changed.ok()) << changed.error_message;
        ASSERT_TRUE(changed.value.data.bval);
        ASSERT_EQ(objects.components().find_spatial(hero)->scale, scale);
        for (int tick = 0; tick < 12; ++tick) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        EXPECT_FLOAT_EQ(live->poses[live->actor_index_by_handle.at(hero.to_ull())].collision_radius, 0.5f * scale.y);
        ASSERT_TRUE(client.actor_index_by_handle.contains(hero.to_ull()));
        EXPECT_EQ(client.actors[client.actor_index_by_handle.at(hero.to_ull())].current.scale, scale);
        ASSERT_NO_FATAL_FAILURE(check_gear(ObjectHandle{}));
    }
    ASSERT_NO_FATAL_FAILURE(visit_chest());
    ASSERT_NO_FATAL_FAILURE(submit(Kind::start_conversation, scout));
    for (int i = 0; i < 120 && turns.empty(); ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    ASSERT_FALSE(turns.empty());
    ASSERT_EQ(turns.back().replies.size(), 2u);
    EXPECT_FALSE(turns.back().replies[0].locked_reason.empty());
    ASSERT_NO_FATAL_FAILURE(check_gear(ObjectHandle{}));
    ASSERT_NO_FATAL_FAILURE(submit(Kind::select_conversation_reply, ObjectHandle{}, 1));
    ASSERT_NO_FATAL_FAILURE(submit(Kind::select_conversation_reply, ObjectHandle{}, 0));
    ASSERT_TRUE(sim.conversations.active.empty());
    ASSERT_EQ(sim.journal.rows.size(), 2u);
    const auto* player = objects.get<Creature>(hero);
    ASSERT_NE(player, nullptr);
    const auto& weapon = player->equipment.equips[static_cast<size_t>(EquipIndex::righthand)];
    ASSERT_TRUE(weapon.is<ObjectHandle>());
    const auto starter = weapon.as<ObjectHandle>();
    ASSERT_NE(starter, sword);
    ASSERT_TRUE(client.inventory);
    ASSERT_EQ(client.inventory->grid.pages.front().equipment[4], starter);
    ASSERT_EQ(client.inventory->grid.pages.front().equipment[0], helmet->handle());
    ASSERT_EQ(client.inventory->summaries.size(), 2u);
    EXPECT_FALSE(client.inventory->summaries.front().rows.front().value.empty());
    ASSERT_TRUE(client.pending_equipment_visuals.contains(hero.to_ull()));
    EXPECT_EQ(client.pending_equipment_visuals.at(hero.to_ull()).scope, hero);
    EXPECT_TRUE(std::ranges::any_of(client.pending_equipment_visuals.at(hero.to_ull()).view.models, [](const auto& model) {
        return model.slot == static_cast<int>(EquipIndex::righthand);
    }));
    ASSERT_NO_FATAL_FAILURE(check_gear(starter));
    if (spells) {
        ASSERT_NO_FATAL_FAILURE(check_spells());
        return;
    }
    // Exercise a private inspection through command admission, RNIV and the
    // same client that owns the open page. A card cannot replace either grid.
    int request_id = 0;
    auto inspect = [&](ObjectHandle target, int source_slot) {
        const auto revision = client.inventory->grid.context.sequence;
        ASSERT_NO_FATAL_FAILURE(submit(Kind::inspect_item, target, source_slot, {}, ++request_id));
        ASSERT_EQ(client.item_inspection.request, request_id);
        EXPECT_EQ(client.item_inspection.details.selection.object, target);
        EXPECT_EQ(client.inventory->grid.context.sequence, revision);
    };
    const auto& fields = client.item_inspection.details.rows;
    ASSERT_NO_FATAL_FAILURE(inspect(helmet->handle(), 0));
    ASSERT_EQ(fields.size(), 3u);
    EXPECT_EQ(fields[1].value, "Unidentified");
    EXPECT_EQ(fields[2].value, "A battered iron helmet. Something is scratched into the rim.");
    ASSERT_NO_FATAL_FAILURE(inspect(starter, 4));
    ASSERT_EQ(fields.size(), 4u);
    EXPECT_EQ(fields[1].value, "Identified");
    EXPECT_NE(fields[2].value.find("scout's dagger"), std::string::npos);
    EXPECT_EQ(fields[3].label, "Value");
    EXPECT_TRUE(fields[3].value.ends_with(" gp"));
    EXPECT_EQ(client.item_inspection.actions, 0u);
    ASSERT_NO_FATAL_FAILURE(inspect(sword, -1));
    EXPECT_TRUE(fields.empty());
    ASSERT_NO_FATAL_FAILURE(inspect(starter, 0));
    EXPECT_TRUE(fields.empty());
    // The healing burst can still be running during a gear change. Its
    // emitter remains in the area after it expires, including through deaths.
    if (graphics) {
        auto& installed = *session->scene();
        const auto count = installed.particles.size();
        emit_potion_healing(installed, live->poses[hero_idx].position);
        ASSERT_EQ(installed.particles.size(), count + 1);
        healing_effect = installed.particles.back().definition;
        session->tick(33);
        ASSERT_EQ(installed.particles.back().system.live_particles_per_emitter.front(), 30u);
    }
    const auto equip_version = player->equipment.equip_version;
    for (const bool hidden : {true, false}) {
        ASSERT_NO_FATAL_FAILURE(submit(Kind::equipment_visibility, starter, 4, {}, int(hidden)));
        ASSERT_TRUE(client.inventory);
        EXPECT_EQ(client.inventory->hidden_slots, hidden ? (1u << 4) : 0u);
        EXPECT_EQ(client.inventory->grid.pages.front().equipment[4], starter);
        EXPECT_EQ(player->equipment.equip_version, equip_version);
        ASSERT_TRUE(client.pending_equipment_visuals.contains(hero.to_ull()));
        EXPECT_EQ(std::ranges::any_of(client.pending_equipment_visuals.at(hero.to_ull()).view.models, [](const auto& model) {
            return model.slot == static_cast<int>(EquipIndex::righthand);
        }),
            !hidden);
        ASSERT_NO_FATAL_FAILURE(check_gear(hidden ? ObjectHandle{} : starter));
        if (graphics) {
            const auto& rows = session->scene()->particles;
            const auto burst = std::ranges::find(rows, healing_effect, &render::viewer::SceneParticleSystem::definition);
            ASSERT_NE(burst, rows.end());
            EXPECT_EQ(burst->system.live_particles_per_emitter.front(), 30u);
        }
    }
    if (graphics) {
        for (int i = 0; i < 40; ++i) {
            session->tick(33);
        }
    }
    EXPECT_FALSE(is_live_hostile(client, scout));
    EXPECT_STREQ(resolve_live_hover_cursor_name(client, ObjectHandle{}, scout, false), "game_talk");
    for (size_t i = 1; i <= 3; ++i) {
        const auto wolf = area->creatures[i]->handle();
        EXPECT_STREQ(resolve_live_hover_cursor_name(client, ObjectHandle{}, wolf, false), "game_attack");
        EXPECT_TRUE(live_click_attacks(client, wolf, false));
        const auto position = live->poses[live->actor_index_by_handle.at(wolf.to_ull())].position;
        EXPECT_FALSE(server::can_loot(wolf, live->area_handle, position, live));
    }
    ASSERT_NO_FATAL_FAILURE(submit(Kind::inventory_page, ObjectHandle{}, 1));
    ASSERT_EQ(client.inventory->grid.pages.front().selection.page, 1u);
    ASSERT_EQ(inventories.size(), 1u);
    const auto truncated = std::string_view{inventories.front()}.substr(0, inventories.front().size() - 1);
    server::SimInventorySnapshot invalid;
    EXPECT_FALSE(server::decode_sim_inventory_updates({&truncated, 1}, {&invalid, 1}, diagnostic));
    ASSERT_NO_FATAL_FAILURE(submit(Kind::inventory_page, ObjectHandle{}, 0));
    ASSERT_EQ(client.inventory->grid.pages.front().selection.page, 0u);
    const auto* layout = objects.components().find_item_layout(starter);
    ASSERT_TRUE(layout);
    EXPECT_EQ(client.inventory->equipment_sizes[4].width, layout->inventory_width);
    EXPECT_EQ(client.inventory->equipment_sizes[4].height, layout->inventory_height);
    ASSERT_NO_FATAL_FAILURE(submit(Kind::bind_quickslot, starter, 0, {}, 1));
    ASSERT_EQ(client.inventory->quick_items[0].item, starter);
    EXPECT_EQ(client.inventory->quick_items[0].actions, server::item_action_stow);
    EXPECT_EQ(client.inventory->quick_items[0].worn_slot, 4);
    const auto change_hand = [&](Kind kind) {
        const bool equip = kind == Kind::equip_item;
        ASSERT_NO_FATAL_FAILURE(submit(kind, starter, 4));
        const auto& action = live->actions[hero_idx];
        const auto duration = action.hand_timings[0].duration_ticks;
        if (test::has_full_game_assets()) { ASSERT_GT(duration, 0u); }
        size_t samples = 0;
        float previous = equip ? -1.0f : 1000.0f;
        bool rendered = false;
        for (int i = 0; i < 240 && action.phase != gameplay::ActionPhase::finished; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
            const auto& page = client.inventory->grid.pages.front();
            EXPECT_EQ(page.equipment[4] == starter, weapon.is<ObjectHandle>());
            EXPECT_EQ(page.items.size(), weapon.empty() ? 1u : 0u);
            const auto pose = std::ranges::find(scene.creature_animations, hero, &render::viewer::AreaCreatureAnimationInput::owner);
            ASSERT_NE(pose, scene.creature_animations.end());
            if (pose->action != render::viewer::AreaCreatureActionAnimation::draw_right) { continue; }
            if (pose->action_time == previous) { continue; }
            EXPECT_TRUE(equip ? pose->action_time > previous : pose->action_time < previous);
            previous = pose->action_time;
            ++samples;
            if (graphics && !rendered && previous > 0.1f && previous < 0.8f * static_cast<float>(duration) / gameplay::action_ticks_per_second) {
                const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
                ASSERT_TRUE(sync_live_play_scene(play, *session, now));
                auto* cmd = gfx::begin_frame(gpu.context);
                ASSERT_TRUE(cmd);
                session->tick(16);
                session->render(cmd, {0, 0, 256, 256});
                gfx::end_frame(gpu.context);
                const auto& installed = *session->scene();
                for (size_t k = 0; k < installed.static_models.size(); ++k) {
                    if (installed.static_area_model_info[k].object != hero) { continue; }
                    const auto* instance = installed.static_model_instance(k);
                    if (!instance || !instance->animation.enabled) { continue; }
                    const auto overlay = instance->animation.overlay;
                    const auto& clips = installed.static_models[k]->animations;
                    if (overlay.clip >= clips.size() || clips[overlay.clip].name != "drwright") { continue; }
                    EXPECT_NEAR(overlay.time, previous, 0.001f);
                    rendered = true;
                }
            }
        }
        EXPECT_EQ(action.phase, gameplay::ActionPhase::finished);
        if (duration) { EXPECT_GT(samples, 2u); }
        EXPECT_EQ(rendered, graphics);
    };
    ASSERT_NO_FATAL_FAILURE(change_hand(Kind::unequip_item));
    ASSERT_TRUE(weapon.empty());
    ASSERT_NO_FATAL_FAILURE(inspect(starter, -1));
    EXPECT_NE(client.item_inspection.actions & (1u << 4), 0u);
    EXPECT_EQ(client.item_inspection.actions & 1u, 0u);
    ASSERT_NO_FATAL_FAILURE(submit(Kind::inventory_page, ObjectHandle{}, 1));
    ASSERT_EQ(client.inventory->quick_items[0].item, starter);
    EXPECT_EQ(client.inventory->quick_items[0].actions, 1u << 4);
    EXPECT_EQ(client.inventory->quick_items[0].worn_slot, -1);
    ASSERT_NO_FATAL_FAILURE(inspect(starter, -1));
    EXPECT_TRUE(fields.empty());
    ASSERT_NO_FATAL_FAILURE(submit(Kind::inventory_page, ObjectHandle{}, 0));
    ASSERT_NO_FATAL_FAILURE(check_gear(ObjectHandle{}));
    ASSERT_EQ(client.inventory->grid.pages.front().items.size(), 1u);
    EXPECT_EQ(client.inventory->grid.pages.front().items[0].item, starter);
    ASSERT_NO_FATAL_FAILURE(submit(Kind::move_inventory, starter, -1, {}, server::pack_sim_inventory_cell(0, 4, 4)));
    ASSERT_EQ(client.inventory->grid.pages.front().items.size(), 1u);
    EXPECT_EQ(client.inventory->grid.pages.front().items[0].row, 4);
    EXPECT_EQ(client.inventory->grid.pages.front().items[0].column, 4);
    ASSERT_NO_FATAL_FAILURE(submit(Kind::equip_item, starter, 0)); // head is not a weapon slot
    const auto equip_rejected = [&] {
        return std::ranges::any_of(client.recent_events, [&](const auto& row) {
            return row.event.kind == server::SimEventKind::command_rejected && row.event.source == hero
                && row.event.value0 == static_cast<int32_t>(Kind::equip_item);
        });
    };
    for (int i = 0; i < 180 && !equip_rejected(); ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    ASSERT_TRUE(equip_rejected());
    EXPECT_TRUE(weapon.empty());
    ASSERT_NO_FATAL_FAILURE(change_hand(Kind::equip_item));
    ASSERT_TRUE(weapon.is<ObjectHandle>());
    ASSERT_EQ(client.inventory->grid.pages.front().equipment[4], starter);
    EXPECT_TRUE(client.inventory->grid.pages.front().items.empty());
    ASSERT_NO_FATAL_FAILURE(submit(Kind::move_to, ObjectHandle{}, -1, {13.3f, 13.4f, 0.2f}));
    // Wait for an authored heartbeat. The nearest wolf must approach on its own.
    for (int i = 0; i < 540 && incoming == 0; ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    ASSERT_GT(incoming, 0u);
    // Reuse an admitted point on the road, including its actual ground height.
    const auto drop_spot = live->poses[hero_idx].position;
    auto target = area->creatures[1]->handle();
    const auto click = build_live_world_click_command({.kind = LiveWorldClickKind::creature, .target = target, .hostile_modifier = live_click_attacks(client, target, false)});
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, Kind::attack_target);
    ASSERT_NO_FATAL_FAILURE(submit(click->kind, click->target));
    for (size_t i = 1; i <= 3; ++i) {
        const auto idx = live->actor_index_by_handle.at(target.to_ull());
        for (int j = 0; j < 3600 && !(live->poses[idx].flags & server::pose_flag_dead); ++j) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_TRUE(live->poses[idx].flags & server::pose_flag_dead) << i;
        EXPECT_EQ(server::lootable_remains(live->poses[idx].flags), target == area->creatures[1]->handle());
        EXPECT_FALSE(live->poses[idx].flags & server::pose_flag_decayed);
        target = ObjectHandle{};
        float nearest = std::numeric_limits<float>::infinity();
        for (size_t w = 1; w <= 3; ++w) {
            const auto wolf = area->creatures[w]->handle();
            const auto& pose = live->poses[live->actor_index_by_handle.at(wolf.to_ull())];
            const float distance = glm::distance(live->poses[hero_idx].position, pose.position);
            if (!(pose.flags & server::pose_flag_dead) && distance < nearest) {
                nearest = distance;
                target = wolf;
            }
        }
        if (i < 3) { ASSERT_EQ(live->actions[hero_idx].target, target); }
        for (int j = 0; j < 3; ++j) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        EXPECT_EQ(client.attack_target, target);
        if (i < 3) {
            const auto* vitals = objects.components().find_vitals(target);
            ASSERT_NE(vitals, nullptr);
            EXPECT_GT(vitals->hp_current, 0);
            EXPECT_EQ(hud.opponent_hp, vitals->hp_current);
            EXPECT_EQ(hud.opponent_max, vitals->hp_max);
        } else {
            EXPECT_EQ(hud.opponent_max, 0);
        }
    }
    EXPECT_EQ(live->actions[hero_idx].phase, gameplay::ActionPhase::finished);
    EXPECT_GE(hits, 3u);
    EXPECT_EQ(kills, 3u);
    EXPECT_TRUE(hero_wound_up);
    EXPECT_TRUE(wolf_wound_up);
    if (graphics) {
        EXPECT_TRUE(checked_outline);
        EXPECT_TRUE(checked_number);
    }
    ASSERT_EQ(hud.journal_entries.size(), 2u);
    EXPECT_EQ(sim.journal.rows[0].objective.progress, 3u);
    EXPECT_TRUE(sim.journal.rows[0].completed);
    EXPECT_FALSE(sim.journal.rows[1].completed);
    auto pick = sword;
    constexpr render::viewer::ViewerViewport pickup_view{0, 0, 256, 256};
    auto render_pickups = [&](ObjectHandle hover, bool locate, const char* file, size_t& blue) {
        auto& viewer = *session;
        play.camera.yaw = -glm::half_pi<float>();
        const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
        ASSERT_TRUE(sync_live_play_scene(play, viewer, now));
        viewer.set_area_hover_outline(hover, locate);
        auto* cmd = gfx::begin_frame(gpu.context);
        ASSERT_TRUE(cmd);
        viewer.tick(0);
        viewer.render(cmd, pickup_view);
        ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, file));
        gfx::wait_idle(gpu.context);
        Image image{fs::path{file}};
        ASSERT_TRUE(image.valid());
        ASSERT_EQ(image.channels(), 4u);
        blue = 0;
        for (size_t px = 0; px < image.width() * image.height(); ++px) {
            const auto* rgb = image.data() + 4 * px;
            blue += rgb[0] < 110 && rgb[1] > 90 && rgb[2] > 235;
        }
    };
    size_t clear = 0, located = 0, hovered = 0, collected = 0;
    if (graphics) {
        ASSERT_NO_FATAL_FAILURE(render_pickups(ObjectHandle{}, false, "tmp/gameplay/sword.png", clear));
        ASSERT_NO_FATAL_FAILURE(render_pickups(ObjectHandle{}, true, "tmp/gameplay/locate.png", located));
        EXPECT_GT(located, clear);
        const auto& render_area = *session->scene()->area_render_scene;
        const auto bounds = render::viewer::collect_area_object_bounds(sword, render_area.bounds(),
            render_area.flags(), render_area.kinds(), render_area.object_handles());
        ASSERT_EQ(bounds.status, render::viewer::AreaObjectBoundsStatus::found);
        const auto clip = session->camera().get_projection_matrix() * session->camera().get_view_matrix()
            * glm::vec4{(bounds.bounds.min + bounds.bounds.max) * 0.5f, 1.0f};
        ASSERT_GT(clip.w, 0);
        const auto anchor = (glm::vec2{clip} / clip.w + 1.0f) * 128.0f;
        // Hover and click on empty pavement next to the blade. A direct
        // geometry query at that pixel must miss, even when assistance hits.
        const auto nearby = anchor + glm::vec2{14.0f, 0.0f};
        EXPECT_NE(session->select_area_object_candidate(nearby.x, nearby.y, pickup_view, play.ground_items).object, sword);
        pick = session->update_area_hover(nearby, pickup_view);
        ASSERT_EQ(pick, sword);
        ObjectHandle direct{};
        for (int y = -6; y <= 6 && direct != sword; ++y) {
            for (int x = -6; x <= 6 && direct != sword; ++x) {
                const auto pixel = anchor + glm::vec2{x, y};
                const auto hit = session->select_area_object_candidate(pixel.x, pixel.y, pickup_view, play.ground_items);
                direct = hit.object;
                if (direct == sword) {
                    const auto tile = session->area_tile_hit(pixel.x, pixel.y, pickup_view);
                    EXPECT_EQ(tile.status, render::viewer::AreaObjectSelectionStatus::hit);
                    EXPECT_LT(hit.distance, tile.distance);
                    EXPECT_NEAR(hit.bounds.min.z, tile.position.z, 0.03f);
                }
            }
        }
        EXPECT_EQ(direct, sword);
        ASSERT_NO_FATAL_FAILURE(render_pickups(direct, false, "tmp/gameplay/sword-hover.png", hovered));
        EXPECT_GT(hovered, clear);
    }
    ASSERT_NO_FATAL_FAILURE(check_pickup(pick));
    if (graphics) {
        ASSERT_NO_FATAL_FAILURE(render_pickups(ObjectHandle{}, true, "tmp/gameplay/collected.png", collected));
        EXPECT_EQ(collected, clear);
        EXPECT_FALSE(play.installed_items.contains(sword.to_ull()));
    }
    ASSERT_NO_FATAL_FAILURE(submit(Kind::equip_item, sword, 4));
    for (int i = 0; i < 240 && client.inventory->grid.pages.front().equipment[4] != sword; ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    ASSERT_EQ(client.inventory->grid.pages.front().equipment[4], sword);
    ASSERT_NO_FATAL_FAILURE(check_gear(sword));
    ASSERT_EQ(client.inventory->grid.pages.front().items.size(), 1u);
    EXPECT_EQ(client.inventory->grid.pages.front().items.front().item, starter);

    // The watch dagger began in the scout's pack, outside the area snapshot.
    ASSERT_EQ(std::ranges::count(client.area_view->view.objects, starter, &server::ViewObject::object), 0);
    const auto dagger_name = client.inventory->summaries.back().rows.front().value;
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        SCOPED_TRACE(cycle);
        auto ground = drop_spot;
        if (cycle == 0) {
            ASSERT_NO_FATAL_FAILURE(submit(Kind::drop_item, starter));
        } else {
            if (graphics) {
                session->camera().set_orbit_view(drop_spot, 6.0f, 0.0f, 65.0f);
                const auto hit = session->area_surface_point(128, 128, pickup_view);
                ASSERT_TRUE(hit);
                ground = *hit;
            }
            ASSERT_GT(glm::distance(live->poses[hero_idx].position, ground), sim.pickup_reach);
            ASSERT_NO_FATAL_FAILURE(submit(Kind::drop_item, starter, -1, ground, -1, server::sim_command_flag_has_point));
            ASSERT_NO_FATAL_FAILURE(submit(Kind::move_axis, ObjectHandle{}, -1, {0, 1, 0}));
            EXPECT_EQ(live->actions[hero_idx].status, gameplay::ActionStatus::cancelled);
            ASSERT_NO_FATAL_FAILURE(submit(Kind::move_axis, ObjectHandle{}));
            ASSERT_TRUE(area->items.empty());
            ASSERT_NO_FATAL_FAILURE(submit(Kind::drop_item, starter, -1, ground, -1, server::sim_command_flag_has_point));
            EXPECT_TRUE(area->items.empty());
            EXPECT_EQ(live->actions[hero_idx].phase, gameplay::ActionPhase::moving);
        }
        const auto& action = live->actions[hero_idx];
        bool bending = false;
        for (int i = 0; i < 480 && area->items.empty(); ++i) {
            ASSERT_EQ(client.inventory->grid.pages.front().items.size(), 1u);
            if (action.phase == gameplay::ActionPhase::grabbing) {
                bending = true;
                EXPECT_NE(gameplay::item_action_pose(action), 0);
                EXPECT_FALSE(live->poses[hero_idx].flags & server::pose_flag_moving);
            }
            ASSERT_NO_FATAL_FAILURE(step());
        }
        if (test::has_full_game_assets()) { EXPECT_TRUE(bending); }
        if (bending) {
            EXPECT_EQ(action.phase, gameplay::ActionPhase::recovering);
            for (int i = 0; i < 120 && action.phase == gameplay::ActionPhase::recovering; ++i) {
                ASSERT_NO_FATAL_FAILURE(step());
            }
            EXPECT_EQ(action.phase, gameplay::ActionPhase::finished);
        }
        ASSERT_EQ(area->items.size(), 1u) << " action status " << int(live->actions[hero_idx].status)
                                          << " distance " << glm::distance(live->poses[hero_idx].position, ground);
        if (cycle == 1) {
            EXPECT_EQ(objects.components().find_spatial(starter)->position, ground);
            EXPECT_LE(glm::distance(live->poses[hero_idx].position, ground), sim.pickup_reach);
            EXPECT_FALSE(live->poses[hero_idx].flags & server::pose_flag_moving);
        }
        ASSERT_EQ(area->items.front()->handle(), starter);
        ASSERT_TRUE(client.inventory->grid.pages.front().items.empty());
        ASSERT_TRUE(client.item_transfers.contains(starter.to_ull()));
        const auto& drop = client.item_transfers.at(starter.to_ull());
        ASSERT_TRUE(drop);
        EXPECT_EQ(drop->name, dagger_name);
        EXPECT_EQ(drop->position, objects.components().find_spatial(starter)->position);
        ASSERT_EQ(drop->visual.objects.size(), 1u);
        EXPECT_EQ(drop->visual.objects.front().object, starter);
        ASSERT_FALSE(drop->visual.models.empty());
        if (cycle == 0) {
            std::vector<server::SimEventBatch> recovery;
            absl::flat_hash_set<uint64_t> visible;
            ASSERT_TRUE(server::build_sim_resync_event_batches(sim, 0, recovery, visible));
            LivePlaySession observer;
            observer.world = client.world;
            observer.area_handle = client.area_handle;
            observer.area_view = client.area_view;
            for (const auto& batch : recovery) {
                std::string wire;
                ASSERT_TRUE(server::encode_sim_event_batches({&batch, 1}, {&wire, 1}, diagnostic)) << diagnostic;
                std::string_view bytes = wire;
                server::SimEventBatch decoded;
                ASSERT_TRUE(server::decode_sim_event_batches({&bytes, 1}, {&decoded, 1}, diagnostic)) << diagnostic;
                EXPECT_EQ(apply_live_event_batches(observer, {&decoded, 1}).applied, 1u);
                if (decoded.dropped_items.objects.empty()) { continue; }
                bytes.remove_suffix(1);
                EXPECT_FALSE(server::decode_sim_event_batches({&bytes, 1}, {&decoded, 1}, diagnostic));
                EXPECT_EQ(decoded, batch);
                decoded.dropped_items.objects.front().object = sword;
                EXPECT_FALSE(server::encode_sim_event_batches({&decoded, 1}, {&wire, 1}, diagnostic));
            }
            ASSERT_TRUE(observer.item_transfers.contains(starter.to_ull()));
            ASSERT_TRUE(observer.item_transfers.at(starter.to_ull()));
            EXPECT_EQ(observer.item_transfers.at(starter.to_ull())->visual, drop->visual);
            EXPECT_EQ(observer.item_transfers.at(starter.to_ull())->name, drop->name);
            EXPECT_EQ(observer.outcomes.front().event.kind, server::SimEventKind::none);
        }
        std::vector<ObjectHandle> doors, picks;
        std::vector<uint32_t> indices;
        collect_live_interactive_pick_candidates(client, doors, indices, picks);
        EXPECT_EQ(std::ranges::count(picks, starter), 1);
        if (graphics) {
            ASSERT_NO_FATAL_FAILURE(render_pickups(ObjectHandle{}, false, "tmp/gameplay/dagger.png", clear));
            ASSERT_NO_FATAL_FAILURE(render_pickups(ObjectHandle{}, true, "tmp/gameplay/dagger-locate.png", located));
            EXPECT_GT(located, clear);
            ASSERT_TRUE(play.installed_items.contains(starter.to_ull()));
            const auto& records = *session->scene()->area_render_scene;
            const auto bounds = render::viewer::collect_area_object_bounds(starter, records.bounds(),
                records.flags(), records.kinds(), records.object_handles());
            ASSERT_EQ(bounds.status, render::viewer::AreaObjectBoundsStatus::found);
            const auto clip = session->camera().get_projection_matrix() * session->camera().get_view_matrix()
                * glm::vec4{bounds.bounds.center(), 1.0f};
            ASSERT_GT(clip.w, 0);
            EXPECT_EQ(session->update_area_hover((glm::vec2{clip} / clip.w + 1.0f) * 128.0f, pickup_view), starter);
        }
        ASSERT_NO_FATAL_FAILURE(submit(Kind::pickup_item, starter));
        const bool animated = live->actions[hero_idx].pickup_ticks != 0;
        if (test::has_full_game_assets()) { EXPECT_TRUE(animated); }
        if (!animated) { EXPECT_TRUE(area->items.empty()); }
        bool grabbing = false;
        for (int i = 0; i < 240 && !area->items.empty(); ++i) {
            grabbing |= live->actions[hero_idx].phase == gameplay::ActionPhase::grabbing;
            ASSERT_NO_FATAL_FAILURE(step());
        }
        EXPECT_EQ(grabbing, animated);
        ASSERT_TRUE(area->items.empty());
        ASSERT_EQ(client.inventory->grid.pages.front().items.size(), 1u);
        EXPECT_EQ(client.inventory->grid.pages.front().items.front().item, starter);
        EXPECT_EQ(client.inventory->grid.pages.front().equipment[4], sword);
        collect_live_interactive_pick_candidates(client, doors, indices, picks);
        EXPECT_EQ(std::ranges::count(picks, starter), 0);
        if (graphics) {
            ASSERT_NO_FATAL_FAILURE(render_pickups(ObjectHandle{}, true, "tmp/gameplay/dagger-collected.png", collected));
            EXPECT_FALSE(play.installed_items.contains(starter.to_ull()));
        }
    }
    ASSERT_NO_FATAL_FAILURE(submit(Kind::start_conversation, scout));
    for (int i = 0; i < 480 && sim.conversations.active.empty(); ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    ASSERT_FALSE(sim.conversations.active.empty());
    ASSERT_EQ(turns.back().replies.size(), 2u);
    ASSERT_TRUE(turns.back().replies[0].locked_reason.empty());
    ASSERT_NO_FATAL_FAILURE(submit(Kind::select_conversation_reply, ObjectHandle{}, 0));
    EXPECT_TRUE(sim.journal.rows[1].completed);
    ASSERT_EQ(hud.journal_entries.size(), 2u);
    EXPECT_TRUE(std::ranges::all_of(hud.journal_entries, [](const auto& entry) { return entry.completed; }));
    ASSERT_NO_FATAL_FAILURE(submit(Kind::select_conversation_reply, ObjectHandle{}, 0));
    ASSERT_NO_FATAL_FAILURE(submit(Kind::start_conversation, scout));
    EXPECT_NE(turns.back().entry_text.find("lit the south road"), std::string::npos);

    // The quest has finished. Exercise death during dialogue using actual
    // profile damage, then verify both the server state and replicated player.
    ASSERT_NE(rt.load_module_from_source("test.res", R"(
        import core.math as Math;
        fn deny(self: object, pc: object): bool { return false; }
        fn point(self: object, pc: object): vec3 { return Math.make_vec3(13.3, 15.8, 0.2); }
    )"),
        nullptr);
    auto damage = [&](int amount) {
        const auto result = rt.execute_script("nwn1.hitpoints", "apply_damage",
            {smalls::Value::make_object(hero), smalls::Value::make_int(amount)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(result.value.data.ival, amount);
        ASSERT_NO_FATAL_FAILURE(step());
    };
    const auto* vitals = objects.components().find_vitals(hero);
    ASSERT_NE(vitals, nullptr);
    ASSERT_GT(vitals->hp_current, 0);
    const auto maximum = vitals->hp_max;
    const auto before = live->poses[hero_idx].position;
    ASSERT_NO_FATAL_FAILURE(submit(Kind::respawn, ObjectHandle{}));
    EXPECT_EQ(live->poses[hero_idx].position, before);
    ASSERT_NO_FATAL_FAILURE(damage(vitals->hp_current));
    for (int i = 0; i < 6; ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    EXPECT_TRUE(live_controlled_actor_dead(client));
    EXPECT_EQ(live->poses[hero_idx].flags & server::pose_remains_mask, 0);
    EXPECT_TRUE(sim.conversations.active.empty());
    ASSERT_NO_FATAL_FAILURE(submit(Kind::move_to, ObjectHandle{}, -1, sim.entry_position));
    module->scripts.on_spawnbtndn = Resref{"test.res:deny"};
    ASSERT_NO_FATAL_FAILURE(submit(Kind::respawn, ObjectHandle{}));
    EXPECT_EQ(vitals->hp_current, 0);
    EXPECT_EQ(live->poses[hero_idx].position, before);
    // A broken explicit binding must never silently allow a respawn.
    module->scripts.on_spawnbtndn = Resref{"test.res:absent"};
    ASSERT_NO_FATAL_FAILURE(submit(Kind::respawn, ObjectHandle{}));
    EXPECT_EQ(vitals->hp_current, 0);
    module->scripts.on_spawnbtndn = Resref{"test.res:point"};
    ASSERT_NO_FATAL_FAILURE(submit(Kind::respawn, ObjectHandle{}));
    ASSERT_EQ(vitals->hp_current, maximum);
    EXPECT_NEAR(live->poses[hero_idx].position.y, 15.8f, 0.1f);
    for (int i = 0; i < 6; ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    EXPECT_FALSE(live_controlled_actor_dead(client));
    ASSERT_NO_FATAL_FAILURE(damage(1));
    EXPECT_EQ(vitals->hp_current, maximum - 1);
    ASSERT_NO_FATAL_FAILURE(damage(maximum - 1));
    module->scripts.on_spawnbtndn = Resref{};
    ASSERT_NO_FATAL_FAILURE(submit(Kind::respawn, ObjectHandle{}));
    for (int i = 0; i < 6; ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    EXPECT_EQ(vitals->hp_current, maximum);
    EXPECT_NEAR(live->poses[hero_idx].position.y, sim.entry_position.y, 0.1f);
    EXPECT_FALSE(live_controlled_actor_dead(client));
    EXPECT_EQ(hud.hp_current, maximum);
    EXPECT_EQ(client.controlled_actor, hero);
    EXPECT_EQ(client.inventory->grid.pages.front().equipment[4], sword);
    EXPECT_TRUE(sim.journal.rows[1].completed);
    ASSERT_EQ(hud.journal_entries.size(), 2u);
    EXPECT_TRUE(std::ranges::all_of(hud.journal_entries, [](const auto& entry) { return entry.completed; }));
    ASSERT_NO_FATAL_FAILURE(drop_sword(drop_spot));

    const auto body = area->creatures[1]->handle();
    const auto bag = area->creatures[2]->handle();
    const auto empty = area->creatures[3]->handle();
    const auto flags = [&](ObjectHandle h) { return live->poses[live->actor_index_by_handle.at(h.to_ull())].flags; };
    EXPECT_EQ(flags(body) & server::pose_remains_mask, server::pose_flag_lootable);
    EXPECT_EQ(flags(bag) >> 8, 6);
    EXPECT_TRUE(flags(bag) & server::pose_flag_decayed);
    EXPECT_EQ(flags(empty) & server::pose_remains_mask, server::pose_flag_decayed);
    std::vector<ObjectHandle> doors, picks;
    std::vector<uint32_t> indices;
    collect_live_interactive_pick_candidates(client, doors, indices, picks);
    EXPECT_EQ(std::ranges::count(picks, empty), 0);
    if (graphics) {
        // One frame removes a former creature model, the next installs its bag.
        ASSERT_NO_FATAL_FAILURE(render_pickups(ObjectHandle{}, true, "tmp/gameplay/remains.png", located));
        ASSERT_NO_FATAL_FAILURE(render_pickups(bag, false, "tmp/gameplay/bag.png", hovered));
        EXPECT_TRUE(play.installed_bags.contains(bag.to_ull()));
        const auto& rows = session->scene()->static_area_model_info;
        const auto record = std::ranges::find(rows, bag, &render::viewer::AreaRenderSourceInfo::object);
        ASSERT_NE(record, rows.end());
        const auto& model = session->scene()->static_models[size_t(record - rows.begin())];
        ASSERT_TRUE(model);
        const auto resource = rt.execute_script("nwn1.profile", "treasure_model_resource", {smalls::Value::make_int(6)});
        ASSERT_TRUE(resource.ok()) << resource.error_message;
        EXPECT_EQ(model->name, rt.get_string_view(resource.value.data.hptr));
        const auto bag_position = live->poses[live->actor_index_by_handle.at(bag.to_ull())].position;
        session->camera().set_orbit_view(bag_position + glm::vec3{0, 0, 0.15f}, 2.2f, 180.0f, 40.0f);
        auto* cmd = gfx::begin_frame(gpu.context);
        ASSERT_TRUE(cmd);
        session->tick(0);
        session->render(cmd, pickup_view);
        ASSERT_TRUE(gfx::capture_screenshot(gpu.context, cmd, "tmp/gameplay/bag-closeup.png"));
        gfx::wait_idle(gpu.context);
        const auto hit = session->select_area_object_candidate(128, 128, pickup_view, picks);
        EXPECT_EQ(hit.object, bag);
        EXPECT_TRUE(session->area_container(bag));
        EXPECT_TRUE(session->area_container(body));
        EXPECT_FALSE(play.scene_actors.contains(empty.to_ull()));
    }
    for (const auto remains : {body, bag}) {
        EXPECT_EQ(std::ranges::count(picks, remains), 1);
        EXPECT_STREQ(resolve_live_hover_cursor_name(client, ObjectHandle{}, remains, false), "game_use");
        const auto open = build_live_world_click_command({.kind = LiveWorldClickKind::remains, .target = remains});
        ASSERT_TRUE(open);
        ASSERT_NO_FATAL_FAILURE(submit(open->kind, open->target, -1, {}, -1, open->flags));
        for (int i = 0; i < 480 && !client.loot; ++i) {
            ASSERT_NO_FATAL_FAILURE(step());
        }
        ASSERT_TRUE(client.loot);
        EXPECT_TRUE(client.open_containers.empty());
        ASSERT_EQ(client.loot->grid.scope, remains);
        const auto& page = client.loot->grid.pages.front();
        EXPECT_TRUE(std::ranges::all_of(page.equipment, [](auto h) { return h == ObjectHandle{}; }));
        ASSERT_EQ(page.items.size(), 1u);
        const auto drop = page.items.front().item;
        ASSERT_NO_FATAL_FAILURE(inspect(drop, server::inspect_loot));
        ASSERT_FALSE(fields.empty());
        if (remains == body) {
            EXPECT_EQ(fields.back().group, "Properties");
            EXPECT_FALSE(fields.back().label.empty());
        }
        const auto before_count = player->inventory().items.size();
        using Op = server::LootOperation;
        ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, remains, int32_t(starter.to_ull()), {}, int32_t(starter.to_ull() >> 32), uint8_t(Op::store)));
        EXPECT_EQ(player->inventory().items.size(), before_count);
        if (remains == body) {
            const auto& items = area->creatures[1]->inventory().items;
            ASSERT_EQ(items.size(), 2u);
            const auto kept = std::ranges::find_if(items, [&](const InventoryItem& row) { return row.item.as<ObjectHandle>() != drop; });
            ASSERT_NE(kept, items.end());
            ASSERT_NO_FATAL_FAILURE(inspect(kept->item.as<ObjectHandle>(), server::inspect_loot));
            EXPECT_TRUE(fields.empty());
            const auto key = kept->item.as<ObjectHandle>().to_ull();
            ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, remains, int32_t(key), {}, int32_t(key >> 32), uint8_t(Op::take)));
            ASSERT_EQ(items.size(), 2u);
            ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, remains, -1, {}, -1, uint8_t(Op::take_all)));
            EXPECT_EQ(items.size(), 1u);
        } else {
            ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, remains, int32_t(drop.to_ull()), {}, int32_t(drop.to_ull() >> 32), uint8_t(Op::take)));
        }
        const auto emptied_at = sim.world.clock.current_tick;
        EXPECT_FALSE(client.loot);
        EXPECT_EQ(player->inventory().items.size(), before_count + 1);
        EXPECT_TRUE(std::ranges::any_of(client.inventory->grid.pages.front().items, [&](const auto& cell) { return cell.item == drop; }));
        EXPECT_EQ(flags(remains) & server::pose_remains_mask, remains == bag ? server::pose_flag_decayed : 0);
        ASSERT_NO_FATAL_FAILURE(submit(Kind::loot, remains, -1, {}, -1, uint8_t(server::LootOperation::take_all)));
        EXPECT_EQ(player->inventory().items.size(), before_count + 1);
        if (remains == body) {
            const auto expires = emptied_at + 5 * sim.world.clock.ticks_per_second;
            while (sim.world.clock.current_tick + 1 < expires) {
                ASSERT_NO_FATAL_FAILURE(step());
            }
            EXPECT_EQ(flags(body) & server::pose_remains_mask, 0);
            ASSERT_NO_FATAL_FAILURE(step());
            EXPECT_EQ(flags(body) & server::pose_remains_mask, server::pose_flag_decayed);
            EXPECT_TRUE(server::lootable_remains(flags(bag)));
        }
    }
    for (int i = 0; i < 6; ++i) {
        ASSERT_NO_FATAL_FAILURE(step());
    }
    EXPECT_TRUE(live->remains.empty());
    collect_live_interactive_pick_candidates(client, doors, indices, picks);
    EXPECT_EQ(std::ranges::count(picks, body), 0);
    EXPECT_EQ(std::ranges::count(picks, bag), 0);
    if (graphics) {
        const auto now = double(sim.world.clock.current_tick) / double(sim.world.clock.ticks_per_second);
        ASSERT_TRUE(sync_live_play_scene(play, *session, now));
        EXPECT_FALSE(play.installed_bags.contains(bag.to_ull()));
        const auto& installed = *session->scene();
        for (const auto removed : {body, bag, empty}) {
            EXPECT_FALSE(play.scene_actors.contains(removed.to_ull()));
            EXPECT_EQ(std::ranges::count(installed.static_area_model_info, removed, &render::viewer::AreaRenderSourceInfo::object), 0);
        }
        const auto burst = std::ranges::find(installed.particles, healing_effect, &render::viewer::SceneParticleSystem::definition);
        ASSERT_NE(burst, installed.particles.end());
        EXPECT_EQ(burst->system.live_particles_per_emitter.front(), 0u);
    }
    ASSERT_NO_FATAL_FAILURE(drink_potions());
    server::release_sim_session_on_disconnect(sim, 0);
    session.reset();
    if (graphics) { device.shutdown(); }
    kernel::unload_module();
}

TEST(GameplayNarrative, MissingPatrol)
{
    replay_missing_patrol(false, server::RunMode::preview_game, server::SimSessionRole::player);
}

TEST(GameplayNarrative, WatchPreviewTargetsCasterWithoutCloningOrBypassingSpellChecks)
{
    const std::filesystem::path path{"tmp/gameplay/watch_self"};
    ASSERT_NO_FATAL_FAILURE(write_missing_patrol(path, false));
    auto* module = kernel::load_module(path);
    ASSERT_TRUE(module);
    auto* area = module->get_area(0);
    ASSERT_TRUE(area);
    ToolsetPreviewSession preview;
    const auto started = start_toolset_preview(preview, {.area = area->handle(), .actor = Resource{Resref{"watch_recruit"}, ResourceType::utc}, .spawn_position = module->entry_position, .camera = {.focus = module->entry_position}});
    ASSERT_TRUE(started.ok()) << started.diagnostic;
    const auto* detached = kernel::objects().get<Area>(toolset_preview_item_world(preview).area);
    ASSERT_TRUE(detached);
    const auto count = detached->creatures.size();
    const auto spells = server::project_quick_abilities(started.actor);
    ASSERT_EQ(spells.size(), 4u);
    server::SimCommand cast{.target = started.actor, .param0 = spells[0].domain, .param1 = spells[0].ability, .param2 = spells[0].source, .kind = server::SimCommandKind::use_ability, .flags = server::sim_command_flag_hostile};
    EXPECT_FALSE(preview.queue_ability(cast));

    // The recruit cannot cast a prepared wizard spell from a cleric slot.
    cast.param1 = spells[3].ability;
    cast.param2 = spells[1].source;
    cast.flags = 0;
    ASSERT_TRUE(preview.queue_ability(cast));
    std::array<PreviewInputSample, 1> samples{};
    std::array<ObjectSpatialState, 1> position{};
    std::array<PreviewActorLocomotion, 1> motion{};
    const auto result = tick_toolset_preview(preview, samples, position, motion);
    EXPECT_EQ(result.status, PreviewStatus::ok);
    EXPECT_EQ(toolset_preview_action_state(preview).target, started.actor);
    EXPECT_EQ(result.action_result.status, gameplay::ActionStatus::rejected);
    EXPECT_EQ(detached->creatures.size(), count);
    EXPECT_EQ(server::project_quick_abilities(started.actor).at(0).uses, spells[0].uses);
    stop_toolset_preview(preview);
    kernel::unload_module();
}

TEST(GameplayNarrative, WatchPreviewMageArmorRefreshesAndExpiresInIsolation)
{
    const std::filesystem::path path{"tmp/gameplay/watch_armor"};
    ASSERT_NO_FATAL_FAILURE(write_missing_patrol(path, false));
    auto* module = kernel::load_module(path);
    ASSERT_TRUE(module);
    auto* area = module->get_area(0);
    ASSERT_TRUE(area);
    auto* scout = area->creatures.front();
    const auto authored_count = scout->effects().size();
    ToolsetPreviewSession preview;
    const auto started = start_toolset_preview(preview, {.area = area->handle(), .actor = Resource{Resref{"watch_recruit"}, ResourceType::utc}, .spawn_position = module->entry_position, .camera = {.focus = module->entry_position}});
    ASSERT_TRUE(started.ok()) << started.diagnostic;
    EXPECT_EQ(preview.hover_hostile(started.actor), false);
    EXPECT_EQ(preview.hover_hostile(scout->handle()), false);
    EXPECT_EQ(preview.hover_hostile(area->creatures[1]->handle()), true);
    const auto spell = server::project_quick_abilities(started.actor).at(3);
    ASSERT_EQ(spell.uses, 3);
    server::SimCommand cast{.target = area->creatures[1]->handle(), .param0 = spell.domain, .param1 = spell.ability, .param2 = spell.source, .kind = server::SimCommandKind::use_ability};
    EXPECT_FALSE(preview.queue_ability(cast));
    cast.target = scout->handle();
    const auto clock = kernel::events().current_tick();
    const auto pending = kernel::events().pending();
    std::vector<PreviewInputSample> samples(1080);
    std::array<ObjectSpatialState, 1> position{};
    std::array<PreviewActorLocomotion, 1> motion{};
    const auto advance = [&](size_t ticks) {
        return tick_toolset_preview(preview, std::span{samples}.first(ticks), position, motion);
    };
    const auto is_armor = [](const auto& row) { return *row.spell_id == 102; };
    for (int i = 0; i < 2; ++i) {
        ASSERT_TRUE(preview.queue_ability(cast));
        const auto release = advance(121);
        ASSERT_EQ(release.action_result.status, gameplay::ActionStatus::applied);
        ASSERT_EQ(release.visual_cues.size(), 1u);
        EXPECT_EQ(release.visual_cues.front().target, scout->handle());
        EXPECT_EQ(release.visual_cues.front().visual, 42);
        EXPECT_TRUE(release.effect_visuals.empty());
        EXPECT_TRUE(release.active_spells.empty());
        auto* copy = kernel::objects().get<Creature>(toolset_preview_action_state(preview).target);
        ASSERT_TRUE(copy);
        ASSERT_NE(scout, copy);
        EXPECT_EQ(std::ranges::count_if(copy->effects(), is_armor), 5);
        EXPECT_EQ(scout->effects().size(), authored_count);
    }
    // The first deadline passes while the replacement stays active.
    auto active = advance(1078);
    auto* recipient = kernel::objects().get<Creature>(toolset_preview_action_state(preview).target);
    ASSERT_TRUE(recipient);
    EXPECT_EQ(std::ranges::count_if(recipient->effects(), is_armor), 5);
    EXPECT_TRUE(active.effect_visuals.empty());
    EXPECT_TRUE(active.visual_cues.empty());
    const auto expired = advance(2);
    EXPECT_TRUE(expired.effect_visuals.empty());
    ASSERT_EQ(expired.visual_cues.size(), 1u);
    EXPECT_EQ(expired.visual_cues.front().visual, 206);
    EXPECT_EQ(expired.visual_cues.front().target, scout->handle());
    EXPECT_EQ(std::ranges::count_if(recipient->effects(), is_armor), 0);
    EXPECT_TRUE(advance(1).visual_cues.empty());
    EXPECT_EQ(server::project_quick_abilities(started.actor).at(3).uses, 1);
    cast.target = started.actor;
    ASSERT_TRUE(preview.queue_ability(cast));
    EXPECT_EQ(advance(121).active_spells, (std::vector<ActiveSpell>{{102, 100}}));
    EXPECT_EQ(advance(540).active_spells, (std::vector<ActiveSpell>{{102, 50}}));
    EXPECT_TRUE(advance(540).active_spells.empty());
    EXPECT_EQ(kernel::events().current_tick(), clock);
    EXPECT_EQ(kernel::events().pending(), pending);
    stop_toolset_preview(preview);
    EXPECT_EQ(scout->effects().size(), authored_count);
    kernel::unload_module();
}

TEST(GameplayNarrative, WatchPreviewCuresDetachedScoutAndChecksReachAtRelease)
{
    const std::filesystem::path path{"tmp/gameplay/watch_cure"};
    ASSERT_NO_FATAL_FAILURE(write_missing_patrol(path, false));
    auto* module = kernel::load_module(path);
    ASSERT_TRUE(module);
    auto* area = module->get_area(0);
    ASSERT_TRUE(area);
    const auto scout = area->creatures.front()->handle();
    auto& objects = kernel::objects();
    const int original = objects.components().find_vitals(scout)->hp_current;
    ToolsetPreviewSession preview;
    const auto started = start_toolset_preview(preview, {.area = area->handle(), .actor = Resource{Resref{"watch_recruit"}, ResourceType::utc}, .spawn_position = {13.3f, 14.f, 0.2f}, .camera = {.focus = module->entry_position}});
    ASSERT_TRUE(started.ok()) << started.diagnostic;
    const auto spells = server::project_quick_abilities(started.actor);
    ASSERT_EQ(spells.size(), 4u);
    const auto& cure = spells.at(1);
    ASSERT_EQ(cure.uses, 2);
    server::SimCommand cast{.target = area->creatures.at(1)->handle(), .param0 = cure.domain, .param1 = cure.ability, .param2 = cure.source, .kind = server::SimCommandKind::use_ability};
    EXPECT_FALSE(preview.queue_ability(cast));
    cast.target = scout;
    ASSERT_TRUE(preview.queue_ability(cast));
    std::array<PreviewInputSample, 151> samples{};
    std::array<ObjectSpatialState, 1> position{};
    std::array<PreviewActorLocomotion, 1> motion{};
    const auto advance = [&](int ticks) {
        return tick_toolset_preview(preview, std::span{samples}.first(ticks), position, motion);
    };
    ASSERT_EQ(advance(1).status, PreviewStatus::ok);
    ASSERT_EQ(toolset_preview_action_state(preview).phase, gameplay::ActionPhase::moving);
    for (int i = 0; i < 150 && toolset_preview_action_state(preview).phase == gameplay::ActionPhase::moving; ++i) {
        ASSERT_EQ(advance(1).status, PreviewStatus::ok);
    }
    ASSERT_EQ(toolset_preview_action_state(preview).phase, gameplay::ActionPhase::casting);
    const auto copy = toolset_preview_action_state(preview).target;
    ASSERT_NE(copy, scout);
    ASSERT_TRUE(objects.valid(copy));
    const auto* hp = objects.components().find_vitals(copy);
    ASSERT_TRUE(hp);
    const int before = hp->hp_current;
    ASSERT_EQ(hp->hp_max - before, 10);
    const auto result = advance(150);
    EXPECT_EQ(result.action_result.status, gameplay::ActionStatus::applied);
    EXPECT_EQ(result.action_result.healed, hp->hp_current - before);
    EXPECT_GE(result.action_result.healed, 2);
    EXPECT_LE(result.action_result.healed, 9);
    ASSERT_EQ(result.visual_cues.size(), 1u);
    EXPECT_EQ(result.visual_cues.front().target, scout);
    EXPECT_EQ(result.visual_cues.front().visual, 69);
    EXPECT_EQ(objects.components().find_vitals(scout)->hp_current, original);
    ASSERT_TRUE(preview.queue_ability(cast));
    ASSERT_EQ(advance(1).status, PreviewStatus::ok);
    ASSERT_EQ(toolset_preview_action_state(preview).target, copy);
    ASSERT_TRUE(objects.components().set_position(copy, {13.3f, 12.0f, 0.2f}));
    const auto missed = advance(150);
    EXPECT_EQ(missed.action_result.status, gameplay::ActionStatus::rejected);
    EXPECT_TRUE(missed.visual_cues.empty());
    EXPECT_EQ(hp->hp_current, before + result.action_result.healed);
    EXPECT_EQ(server::project_quick_abilities(started.actor).at(1).uses, 1);
    stop_toolset_preview(preview);
    EXPECT_FALSE(objects.valid(copy));
    kernel::unload_module();
}

TEST(GameplayNarrative, WatchPreviewFireball)
{
    const std::filesystem::path path{"tmp/gameplay/watch_preview"};
    ASSERT_NO_FATAL_FAILURE(write_missing_patrol(path, false));
    auto* module = kernel::load_module(path);
    ASSERT_TRUE(module);
    auto* area = module->get_area(0);
    ASSERT_TRUE(area);
    const auto wolf = area->creatures.at(1)->handle();
    auto& objects = kernel::objects();
    const auto original_hp = objects.components().find_vitals(wolf)->hp_current;
    ToolsetPreviewSession preview;
    const auto started = start_toolset_preview(preview, {.area = area->handle(), .actor = Resource{Resref{"watch_recruit"}, ResourceType::utc}, .spawn_position = module->entry_position, .camera = {.focus = module->entry_position}});
    ASSERT_TRUE(started.ok()) << started.diagnostic;
    const auto spells = server::project_quick_abilities(started.actor);
    ASSERT_EQ(spells.size(), 4u);
    const auto& fire = spells.at(2);
    ASSERT_EQ(fire.ability, 58);
    const server::SimCommand cast{.point = {13.4f, 7.2f, 0.2f}, .param0 = fire.domain, .param1 = fire.ability, .param2 = fire.source, .kind = server::SimCommandKind::use_ability, .flags = server::sim_command_flag_hostile | server::sim_command_flag_has_point};
    std::vector<glm::vec3> enemies;
    preview.collect_ground_enemies(enemies);
    EXPECT_EQ(enemies.size(), 3u);
    auto invalid = cast;
    invalid.point.z += 10.f;
    EXPECT_FALSE(preview.queue_ability(invalid));
    invalid = cast;
    invalid.target = wolf;
    EXPECT_FALSE(preview.queue_ability(invalid));
    ASSERT_TRUE(preview.queue_ability(cast));
    std::array<PreviewInputSample, 151> samples{};
    std::array<ObjectSpatialState, 1> position{};
    std::array<PreviewActorLocomotion, 1> motion{};
    const auto fly = [&](int ticks) { return tick_toolset_preview(preview, std::span{samples}.first(ticks), position, motion); };
    const auto release = fly(151);
    ASSERT_EQ(release.status, PreviewStatus::ok);
    EXPECT_EQ(release.ability_damage, 0);
    ASSERT_EQ(release.visual_cues.size(), 1u);
    const auto flight = release.visual_cues.front().flight_ticks;
    ASSERT_GT(flight, 1);
    ASSERT_LE(flight, samples.size());
    auto* detached = objects.get<Area>(toolset_preview_item_world(preview).area);
    ASSERT_TRUE(detached);
    ASSERT_EQ(detached->creatures.size(), 4u);
    ASSERT_EQ(detached->creatures[0]->handle(), started.actor);
    const auto escaped = detached->creatures[1]->handle();
    const auto stayed = detached->creatures[2]->handle();
    const auto hp = [&](ObjectHandle target) { return objects.components().find_vitals(target)->hp_current; };
    const auto safe_hp = hp(escaped);
    const auto hit_hp = hp(stayed);
    EXPECT_EQ(fly(flight - 1).ability_damage, 0);
    ASSERT_TRUE(objects.components().set_position(escaped, module->entry_position));
    const auto impact = fly(1);
    ASSERT_EQ(impact.visual_cues.size(), 1u);
    EXPECT_EQ(impact.visual_cues.front().visual, 22);
    EXPECT_GT(impact.ability_damage, 0);
    EXPECT_EQ(hp(escaped), safe_hp);
    EXPECT_LT(hp(stayed), hit_hp);
    EXPECT_EQ(server::project_quick_abilities(started.actor).at(2).uses, 5);
    stop_toolset_preview(preview);
    EXPECT_EQ(objects.components().find_vitals(wolf)->hp_current, original_hp);
    kernel::unload_module();
}

TEST(GameplayNarrative, GroundExposureUsesActiveDoorAndPlaceableMeshes)
{
    if (!test::has_full_game_assets()) { GTEST_SKIP() << "Desktop walkmeshes unavailable"; }
    LivePlayRuntime play;
    play.ground_geometry.vertices = {{-20, -20, 0}, {20, -20, 0}, {20, 20, 0}, {-20, 20, 0}};
    play.ground_geometry.indices = {0, 1, 2, 0, 2, 3};
    play.ground_geometry.surface = {1, 1};
    play.ground_walkable = {0, 1};
    const auto door = make_handle(450, ObjectType::door);
    const std::array inputs{
        nav::NavObstacleInput{make_handle(451, ObjectType::placeable), Resource{Resref{"plc_dwchair"}, ResourceType::pwk}, {{10, 10, 0}}, nav::NavGeometryKind::placeable_pwk},
        nav::NavObstacleInput{door, Resource{Resref{"tn_sdoor_18"}, ResourceType::dwk}, {}, nav::NavGeometryKind::door_dwk}};
    const auto stats = nav::build_object_nav_obstacles(inputs, kernel::resman(), play.ground_obstacles);
    ASSERT_EQ(stats.rejected_object_count, 0u);
    ASSERT_EQ(play.ground_obstacles.doors.size(), 1u);
    const auto normal = play.ground_obstacles.doors[0].normal;
    const auto crosses = [&](glm::vec3 a, glm::vec3 b) {
        gameplay::GroundPatch patch;
        return gameplay::prepare_ground_aim(play.ground_mesh(), a, b, 5.f, patch);
    };
    EXPECT_FALSE(crosses({8, 10, 0}, {12, 10, 0}));
    EXPECT_TRUE(crosses({8, 11, 0}, {12, 11, 0}));
    EXPECT_FALSE(crosses(-9.f * normal, 9.f * normal));
    play.session.doors.push_back({.door = door, .door_index = 7, .state = nav::NavDoorState::open1});
    play.session.door_slot_by_index[7] = 0;
    EXPECT_TRUE(crosses(-9.f * normal, 9.f * normal));
    play.session.doors[0].state = nav::NavDoorState::open2;
    EXPECT_TRUE(crosses(9.f * normal, -9.f * normal));
    play.session.doors[0].state = nav::NavDoorState::closed;
    EXPECT_FALSE(crosses(9.f * normal, -9.f * normal));
}

TEST(GameplayNarrative, GroundExposureClipsWallsGapsAndRange)
{
    const std::array<glm::vec3, 7> vertices{{{-5, -5, 0}, {5, -5, 0}, {5, 5, 0}, {-5, 5, 0}, {1, -3, 0}, {1, 3, 0}, {1, 0, 3}}};
    const std::array<uint32_t, 9> indices{0, 1, 2, 0, 2, 3, 4, 5, 6};
    const std::array<uint32_t, 3> materials{0, 0, 1};
    const std::array<uint8_t, 2> walkable{1, 0};
    const gameplay::GroundMesh mesh{vertices, indices, materials, walkable};
    gameplay::GroundPatch patch;
    EXPECT_FALSE(gameplay::prepare_ground_patch(mesh, {0, 0, 2}, 4, patch));
    EXPECT_FALSE(gameplay::prepare_ground_patch(mesh, {0, 0, 0}, 0, patch));
    EXPECT_FALSE(gameplay::prepare_ground_patch(mesh, {NAN, 0, 0}, 4, patch));
    EXPECT_FALSE(gameplay::prepare_ground_aim(mesh, {0, 0, 0}, {2, 0, 0}, 4, patch));
    EXPECT_TRUE(gameplay::prepare_ground_aim(mesh, {0, 0, 0}, {-3, 0, 0}, 2, patch));
    ASSERT_TRUE(gameplay::prepare_ground_patch(mesh, {0, 0, 0}, 4, patch));
    std::array<gameplay::GroundRay, 4> rays{{{{2, 0, 0}}, {{-3, 0, 0}}, {{0, 6, 0}}, {{0, 0, 2}}}};
    gameplay::trace_ground_rays(patch, rays);
    EXPECT_FALSE(rays[0].reached);
    EXPECT_FLOAT_EQ(rays[0].end.x, 1.f);
    EXPECT_TRUE(rays[1].reached);
    EXPECT_FALSE(rays[2].reached);
    EXPECT_FLOAT_EQ(rays[2].end.y, 4.f);
    EXPECT_FALSE(rays[3].reached);
    ASSERT_TRUE(gameplay::prepare_ground_patch(mesh, {2, 0, 0}, 8, patch));
    rays[0].end = {0, 0, 0};
    rays[1].end = {2, 6, 0};
    gameplay::trace_ground_rays(patch, rays);
    EXPECT_FALSE(rays[0].reached);
    EXPECT_FLOAT_EQ(rays[0].end.x, 1.f);
    EXPECT_FALSE(rays[1].reached);
    EXPECT_FLOAT_EQ(rays[1].end.y, 5.f);
}

TEST(GameplayNarrative, WatchPreviewSpellLeavesAuthoredWolfUntouched)
{
    const std::filesystem::path path{"tmp/gameplay/watch_preview"};
    ASSERT_NO_FATAL_FAILURE(write_missing_patrol(path, false));
    auto* module = kernel::load_module(path);
    ASSERT_TRUE(module);
    auto* area = module->get_area(0);
    ASSERT_TRUE(area);
    const auto wolf = area->creatures.at(1)->handle();
    auto& objects = kernel::objects();
    const auto original_hp = objects.components().find_vitals(wolf)->hp_current;
    ToolsetPreviewSession preview;
    const auto started = start_toolset_preview(preview, {.area = area->handle(), .actor = Resource{Resref{"watch_recruit"}, ResourceType::utc}, .spawn_position = module->entry_position, .camera = {.focus = module->entry_position}});
    ASSERT_TRUE(started.ok()) << started.diagnostic;
    const auto spells = server::project_quick_abilities(started.actor);
    ASSERT_EQ(spells.size(), 4u);
    ASSERT_EQ(spells[0].uses, 3);
    const server::SimCommand cast{.target = wolf, .param0 = spells[0].domain, .param1 = spells[0].ability, .param2 = spells[0].source, .kind = server::SimCommandKind::use_ability, .flags = server::sim_command_flag_hostile};
    auto friendly = cast;
    friendly.target = area->creatures.front()->handle();
    EXPECT_FALSE(preview.queue_ability(friendly));
    ASSERT_TRUE(preview.queue_ability(cast));
    std::array<PreviewInputSample, 151> samples{};
    std::array<ObjectSpatialState, 1> position{};
    std::array<PreviewActorLocomotion, 1> motion{};
    const auto result = tick_toolset_preview(preview, samples, position, motion);
    ASSERT_EQ(result.status, PreviewStatus::ok);
    ASSERT_EQ(result.ability_damage, 0);
    const auto fly = [&](int ticks) {
        return tick_toolset_preview(preview, std::span{samples}.first(ticks), position, motion);
    };
    ASSERT_EQ(result.visual_cues.size(), 1u);
    EXPECT_EQ(result.visual_cues.front().visual, 181);
    EXPECT_EQ(result.visual_cues.front().target, wolf);
    const auto flight = result.visual_cues.front().flight_ticks;
    ASSERT_GT(flight, 6);
    ASSERT_LE(flight, int(samples.size()));
    const auto copy = toolset_preview_action_state(preview).target;
    ASSERT_NE(copy, wolf);
    // Outside a simulation scope delay_ticks rejects the volley. The profile
    // must leave the remaining uses and the existing in-flight shot alone.
    smalls::ProfileAbilityImpactResult rejected;
    const std::array<int32_t, 4> context{3, 1, 11, 0};
    ASSERT_TRUE(kernel::runtime().profile_complete_ability(toolset_preview_item_world(preview).area,
        started.actor, cast.param0, cast.param1, cast.param2, 0, copy, false, {}, 0.0f,
        gameplay::action_ability_flag_hostile, context, rejected));
    EXPECT_EQ(rejected.status, -1);
    {
        // Admit the first impact, then reject the rest. The queued callback
        // must stay inert and a partial cast must never launch or spend a use.
        auto& rt = kernel::runtime();
        ASSERT_TRUE(rt.load_module_from_source("test.watch_visuals", R"(
import core.time as Time;
import core.visual as Visual;
fn fill(count: int): bool {
    for (var i = 0; i < count; i += 1) {
        if (!Time.delay_ticks(1000, fn() {})) { return false; }
    }
    return true;
}
fn show(a: object, b: object, id: int, ticks: int): bool {
    return Visual.play_visual(a, b, id, ticks);
}
)"));
        using smalls::Value;
        const auto show = [&](ObjectHandle source, int id, int ticks) {
            auto played = rt.execute_script("test.watch_visuals", "show",
                {Value::make_object(source), Value::make_object(copy), Value::make_int(id), Value::make_int(ticks)});
            EXPECT_TRUE(played.ok()) << played.error_message;
            return played.ok() && played.value.data.bval;
        };
        EXPECT_FALSE(show(started.actor, 181, 1));
        server::SimWorld busy;
        busy.delayed_commands = std::make_unique<smalls::DelayedCommands>();
        server::SimExecutionScope scope{busy};
        const auto filled = rt.execute_script("test.watch_visuals", "fill",
            {Value::make_int(smalls::DelayedCommands::capacity - 1)}, 1'000'000);
        ASSERT_TRUE(filled.ok()) << filled.error_message;
        ASSERT_TRUE(filled.value.data.bval);
        ASSERT_TRUE(rt.profile_complete_ability(toolset_preview_item_world(preview).area,
            started.actor, cast.param0, cast.param1, cast.param2, 0, copy, false, {}, 0.0f,
            gameplay::action_ability_flag_hostile, context, rejected));
        EXPECT_EQ(rejected.status, -1);
        EXPECT_EQ(busy.delayed_commands->size(), smalls::DelayedCommands::capacity);
        smalls::ExecutionResult callback;
        ASSERT_TRUE(busy.delayed_commands->execute_due(flight, 50000, callback));
        EXPECT_TRUE(callback.ok()) << callback.error_message;
        EXPECT_EQ(objects.components().find_vitals(copy)->hp_current, original_hp);
        EXPECT_TRUE(busy.visual_cues.empty());
        EXPECT_FALSE(show(started.actor, -1, 1));
        EXPECT_FALSE(show(started.actor, 181, -1));
        EXPECT_FALSE(show(started.actor, 181, 65536));
        EXPECT_FALSE(show(wolf, 181, 1)); // Authored wolf and preview copy are in different areas.
        EXPECT_TRUE(show(started.actor, 181, 65535));
        EXPECT_TRUE(show(ObjectHandle{}, 76, 0));
        ASSERT_EQ(busy.visual_cues.size(), 2u);
        EXPECT_EQ(busy.visual_cues.back().source, copy);
    }
    EXPECT_EQ(server::project_quick_abilities(started.actor).at(0).uses, 2);
    EXPECT_TRUE(fly(5).visual_cues.empty());
    const auto second = fly(1);
    ASSERT_EQ(second.visual_cues.size(), 1u);
    EXPECT_EQ(second.visual_cues.front().visual, 181);
    EXPECT_EQ(second.visual_cues.front().flight_ticks, flight);
    EXPECT_EQ(fly(flight - 7).ability_damage, 0);
    int remaining = original_hp;
    for (int i = 0; i < 2; ++i) {
        if (i) { EXPECT_TRUE(fly(5).visual_cues.empty()); }
        ASSERT_EQ(objects.components().find_vitals(copy)->hp_current, remaining);
        const auto impact = fly(1);
        ASSERT_EQ(impact.visual_cues.size(), 1u);
        EXPECT_EQ(impact.visual_cues.front().target, wolf);
        EXPECT_EQ(impact.visual_cues.front().visual, 76);
        EXPECT_EQ(impact.visual_cues.front().flight_ticks, 0);
        EXPECT_GE(impact.ability_damage, std::min(remaining, 2));
        EXPECT_LE(impact.ability_damage, std::min(remaining, 5));
        remaining -= impact.ability_damage;
        EXPECT_EQ(objects.components().find_vitals(copy)->hp_current, remaining);
    }
    EXPECT_EQ(server::project_quick_abilities(started.actor).at(0).uses, 2);
    for (int index : {2, 3}) {
        auto next = cast;
        next.target = area->creatures.at(index)->handle();
        ASSERT_TRUE(preview.queue_ability(next));
        const auto hit = tick_toolset_preview(preview, samples, position, motion);
        ASSERT_EQ(hit.status, PreviewStatus::ok);
        EXPECT_EQ(hit.ability_damage, 0);
        ASSERT_EQ(hit.visual_cues.size(), 1u);
        const int duration = hit.visual_cues.front().flight_ticks + 6;
        ASSERT_LE(duration, int(samples.size()));
        const auto other = toolset_preview_action_state(preview).target;
        const auto hp = objects.components().find_vitals(other)->hp_current;
        if (index == 2) {
            ASSERT_TRUE(objects.components().set_area(other, area->handle().id));
            const auto skipped = fly(duration);
            EXPECT_EQ(skipped.ability_damage, 0);
            EXPECT_TRUE(skipped.visual_cues.empty());
            EXPECT_EQ(objects.components().find_vitals(other)->hp_current, hp);
            ASSERT_TRUE(objects.components().set_area(other, toolset_preview_item_world(preview).area.id));
        } else {
            auto* detached = objects.get<Area>(toolset_preview_item_world(preview).area);
            ASSERT_TRUE(detached);
            ASSERT_EQ(detached->creatures.back()->handle(), other);
            detached->creatures.pop_back();
            objects.destroy(other);
            const auto skipped = fly(duration);
            EXPECT_EQ(skipped.ability_damage, 0);
            EXPECT_TRUE(skipped.visual_cues.empty());
            EXPECT_FALSE(preview.queue_ability(next));
        }
        EXPECT_EQ(server::project_quick_abilities(started.actor).at(0).uses, 3 - index);
    }
    // Even if a stale shortcut sends another request, the profile cannot spend a fourth slot.
    if (objects.components().find_vitals(copy)->hp_current > 0) {
        ASSERT_TRUE(preview.queue_ability(cast));
        const auto empty = tick_toolset_preview(preview, samples, position, motion);
        EXPECT_EQ(empty.action_result.status, gameplay::ActionStatus::rejected);
        EXPECT_EQ(empty.ability_damage, 0);
        EXPECT_TRUE(empty.visual_cues.empty());
    } else {
        EXPECT_FALSE(preview.queue_ability(cast));
    }
    stop_toolset_preview(preview);
    EXPECT_FALSE(objects.valid(copy));
    EXPECT_EQ(objects.components().find_vitals(wolf)->hp_current, original_hp);
    kernel::unload_module();
}

TEST(GameplayNarrative, WatchMageArmor)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::armor);
}

TEST(GameplayNarrative, WatchDirectMageArmor)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::dm, WatchReplay::armor);
}

TEST(ClientGfxResources, WatchMageArmor)
{
    if (!test::has_full_game_assets()) { GTEST_SKIP() << "Desktop models unavailable"; }
    replay_missing_patrol(true, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::armor);
}

TEST(GameplayNarrative, WatchFireball)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::fireball);
}

TEST(GameplayNarrative, WatchMagicMissile)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::missiles);
}

TEST(GameplayNarrative, WatchCureLightWounds)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::cures);
}

TEST(GameplayNarrative, WatchDirectFireball)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::dm, WatchReplay::fireball);
}

TEST(GameplayNarrative, WatchDirectMagicMissile)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::dm, WatchReplay::missiles);
}

TEST(GameplayNarrative, WatchDirectCureLightWounds)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::dm, WatchReplay::cures);
}

TEST(GameplayNarrative, MissingPatrolLive)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::player);
}

TEST(GameplayNarrative, MissingPatrolDirectPickup)
{
    replay_missing_patrol(false, server::RunMode::live_game, server::SimSessionRole::dm);
}

TEST(ClientGfxResources, WatchFireball)
{
    if (!test::has_full_game_assets()) { GTEST_SKIP() << "Desktop models unavailable"; }
    replay_missing_patrol(true, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::fireball);
}

TEST(ClientGfxResources, WatchMagicMissile)
{
    if (!test::has_full_game_assets()) { GTEST_SKIP() << "Desktop models unavailable"; }
    replay_missing_patrol(true, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::missiles);
}

TEST(ClientGfxResources, WatchCureLightWounds)
{
    if (!test::has_full_game_assets()) { GTEST_SKIP() << "Desktop models unavailable"; }
    replay_missing_patrol(true, server::RunMode::live_game, server::SimSessionRole::player, WatchReplay::cures);
}

TEST(ClientGfxResources, PatrolCombat)
{
    if (!test::has_full_game_assets()) { GTEST_SKIP() << "Desktop models unavailable"; }
    replay_missing_patrol(true, server::RunMode::live_game, server::SimSessionRole::player);
}

TEST(GameplayNarrative, ScoutAtTheGate)
{
    namespace fs = std::filesystem;
    const fs::path project{"tmp/gameplay/scout_gate"};
    auto* block = kernel::objects().make<Area>();
    ASSERT_NE(block, nullptr);
    ASSERT_NO_FATAL_FAILURE(build_scout_block(block));
    ASSERT_NO_FATAL_FAILURE(test::write_gameplay_module(project, *block, {13.3f, 17.2f, 0.2f}));

    const auto shared = project / "shared";
    fs::create_directories(shared / "scripts");
    fs::create_directories(shared / "conversations");
    ASSERT_TRUE(std::ofstream(shared / "scripts/scout.smalls") << R"(
import core.journal as J;
fn offer(_self: object, pc: object) {
    J.set_objective(pc, "The missing patrol", "Learn the signal", 1, 0, 1, 0, false);
}
fn knows(_self: object, pc: object): bool {
    return J.objective_progress(pc, "The missing patrol", "Learn the signal", 1) == 1;
}
fn learn(_self: object, pc: object) {
    J.set_objective(pc, "The missing patrol", "Learn the signal", 1, 1, 1, 1, false);
    J.set_objective(pc, "The missing patrol", "Warn the watch", 0, 0, 1, 0, true);
}
fn signal(_self: object, pc: object) {
    J.set_objective(pc, "The missing patrol", "Signal the patrol", 2, 1, 1, 1, false);
}
)" << std::flush);
    Dialog dialog;
    auto* start = dialog.add_string("The patrol is still outside. Do you know the signal?");
    start->node->speaker = "Gate scout";
    start->node->script_action = Resref{"scout:offer"};
    auto* answer = start->add_string("Whistle the patrol signal.");
    answer->set_condition_param("rollnw.tag", "Signal");
    answer->set_condition_param("rollnw.locked", "Learn the signal first");
    answer->script_appears = Resref{"scout:knows"};
    answer->node->script_action = Resref{"scout:signal"};
    auto* response = answer->add_string("There! A lantern by the east wall. They heard you.");
    response->node->speaker = "Gate scout";
    response->add_string("I will tell the watch.");
    auto* learn = start->add_string("Teach me.");
    learn->node->script_action = Resref{"scout:learn"};
    auto* lesson = learn->add_string("Two short whistles and one long. Come back when you are ready.");
    lesson->node->speaker = "Gate scout";
    lesson->add_string("Understood.");
    nlohmann::json json;
    nw::serialize(json, dialog);
    ASSERT_TRUE(std::ofstream(shared / "conversations/scout_talk.dlg.json") << json << std::flush);

    auto* module = kernel::load_module(project);
    ASSERT_NE(module, nullptr);
    auto* area = module->get_area(0);
    ASSERT_NE(area, nullptr);
    ASSERT_EQ(area->creatures.size(), 1u);
    ASSERT_EQ(area->weather_track.size(), 6u);
    EXPECT_FLOAT_EQ(sample_weather_keys(area->weather_track, 9).rain, 1);
    EXPECT_FLOAT_EQ(sample_weather_keys(area->weather_track, 17).snow, 1);
    EXPECT_EQ(sample_weather_keys(area->weather_track, 26), area->weather_track.front().state);
    const auto* visual = kernel::objects().components().find_visual(area->creatures.front()->handle());
    ASSERT_NE(visual, nullptr);
    EXPECT_TRUE(std::ranges::any_of(visual->models, [](const auto& row) {
        return row.model == Resref{"pmh0_head001"};
    }));
    server::World world;
    ASSERT_TRUE(server::initialize_world(world, 1, 1));
    server::SimRuntime sim;
    ASSERT_TRUE(server::initialize_sim_runtime(sim, world, server::RunMode::live_game, 1, 0));
    std::string diagnostic;
    ASSERT_TRUE(server::populate_sim_runtime_from_module(sim, *module, diagnostic)) << diagnostic;
    ObjectHandle actor{};
    server::AreaInstanceId bound{};
    ASSERT_TRUE(server::bind_sim_session_on_join(sim, 0, actor, bound, diagnostic)) << diagnostic;
    const gameplay::ConversationStartRequest talk{actor, area->creatures.front()->handle()};
    auto& conversations = sim.conversations;
    auto& journal = sim.journal;
    gameplay::ConversationView view;
    auto& scripts = kernel::runtime();
    ASSERT_TRUE(gameplay::start_conversations(conversations, scripts, &journal, 1, {&talk, 1}, {&view, 1}));
    ASSERT_EQ(view.status, gameplay::ConversationStatus::active);
    ASSERT_EQ(view.replies.size(), 2u);
    EXPECT_FALSE(view.replies[0].locked_reason.empty());
    const gameplay::ConversationReplyRequest teach{actor, 1};
    const gameplay::ConversationReplyRequest first{actor, 0};
    ASSERT_TRUE(gameplay::select_conversation_replies(conversations, scripts, &journal, 2, {&teach, 1}, {&view, 1}));
    ASSERT_TRUE(gameplay::select_conversation_replies(conversations, scripts, &journal, 3, {&first, 1}, {&view, 1}));
    ASSERT_EQ(view.status, gameplay::ConversationStatus::ended);
    ASSERT_TRUE(gameplay::start_conversations(conversations, scripts, &journal, 4, {&talk, 1}, {&view, 1}));
    ASSERT_EQ(view.replies.size(), 2u);
    EXPECT_TRUE(view.replies[0].locked_reason.empty());
    ASSERT_TRUE(gameplay::select_conversation_replies(conversations, scripts, &journal, 5, {&first, 1}, {&view, 1}));
    EXPECT_EQ(view.status, gameplay::ConversationStatus::active);
    ASSERT_EQ(journal.rows.size(), 3u);
    EXPECT_EQ(view.speaker_tag, "Gate scout");
    EXPECT_EQ(journal.rows[0].objective.scope, gameplay::JournalScope::party);
    EXPECT_TRUE(journal.rows[0].completed);
    EXPECT_TRUE(journal.rows[1].objective.optional);
    EXPECT_EQ(journal.rows[2].objective.scope, gameplay::JournalScope::world);
    EXPECT_TRUE(journal.rows[2].completed);
    ASSERT_TRUE(gameplay::select_conversation_replies(conversations, scripts, &journal, 6, {&first, 1}, {&view, 1}));
    ASSERT_EQ(view.status, gameplay::ConversationStatus::ended);

    // Click the ground beyond the scout's reach. A hostile
    // scout can kill the default avatar with a single movement reaction.
    auto* live_area = server::find_sim_area(sim.world, bound);
    ASSERT_NE(live_area, nullptr);
    const auto& pose = live_area->poses[sim.world.session_controls[0].actor_index];
    // Start the guide facing across the street to distinguish an actual
    // greeting from its usual spawn orientation.
    const auto scout_index = live_area->actor_index_by_handle.at(talk.speaker.to_ull());
    auto& scout_pose = live_area->poses[scout_index];
    scout_pose.yaw = 0.0f;
    ASSERT_TRUE(kernel::objects().components().set_orientation(talk.speaker, {1, 0, 0}));
    const auto start_y = pose.position.y;
    const server::SimCommand walk{.sequence = 1, .actor = actor, .point = {pose.position.x, start_y - 4.0f, pose.position.z}, .kind = server::SimCommandKind::move_to};
    server::Status status{};
    server::SimTickStats stats{};
    ASSERT_TRUE(server::enqueue_sim_commands(sim, 0, {&walk, 1}, {&status, 1}));
    ASSERT_EQ(status, server::Status::ok);
    sim.world.clock.current_tick = 6;
    for (int i = 0; i < 40; ++i) {
        ++sim.world.clock.current_tick;
        ASSERT_TRUE(server::step_sim_world(sim, stats));
        ASSERT_EQ(stats.attacks_resolved, 0u);
    }
    EXPECT_LT(pose.position.y, start_y - 0.8f);
    EXPECT_EQ(pose.flags & server::pose_flag_dead, 0u);
    EXPECT_EQ(pose.locomotion, server::locomotion_walking_forward);

    // A distant click first replaces the ground route. Another ground click
    // must cancel the greeting as well as the approach.
    server::SimCommand approach{.sequence = 2, .actor = actor, .target = talk.speaker, .kind = server::SimCommandKind::start_conversation};
    auto submit = [&](const server::SimCommand& command) {
        ASSERT_TRUE(server::enqueue_sim_commands(sim, 0, {&command, 1}, {&status, 1}));
        ASSERT_EQ(status, server::Status::ok);
        ++sim.world.clock.current_tick;
        ASSERT_TRUE(server::step_sim_world(sim, stats));
    };
    const float away_y = pose.position.y;
    ASSERT_NO_FATAL_FAILURE(submit(approach));
    EXPECT_GT(pose.position.y, away_y);
    EXPECT_FLOAT_EQ(scout_pose.yaw, 0.0f);
    EXPECT_TRUE(conversations.active.empty());
    EXPECT_TRUE(sim.sessions[0].pending_conversation_snapshots.empty());
    auto interrupt = walk;
    interrupt.sequence = 3;
    ASSERT_NO_FATAL_FAILURE(submit(interrupt));
    EXPECT_EQ(sim.sessions[0].approaching_speaker.kind, server::SimCommandKind::none);
    EXPECT_TRUE(conversations.active.empty());
    approach.sequence = 4;
    ASSERT_NO_FATAL_FAILURE(submit(approach));
    for (int i = 0; conversations.active.empty() && i < 90; ++i) {
        ++sim.world.clock.current_tick;
        ASSERT_TRUE(server::step_sim_world(sim, stats));
    }
    ASSERT_EQ(conversations.active.size(), 1u);
    EXPECT_EQ(sim.sessions[0].pending_conversation_snapshots.size(), 1u);
    EXPECT_LE(18.8f - pose.position.y, server::sim_default_conversation_reach);
    EXPECT_GT(18.8f - pose.position.y, 1.0f);
    EXPECT_NEAR(pose.yaw, glm::half_pi<float>(), 0.05f);
    EXPECT_NEAR(scout_pose.yaw, -glm::half_pi<float>(), 0.05f);
    EXPECT_EQ(pose.speed, 0.0f);
    server::release_sim_session_on_disconnect(sim, 0);
    kernel::unload_module();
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
