#include <gtest/gtest.h>

#include "live_session.hpp"

#include <nw/gameplay/conversation.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_world.hpp>

#ifdef ROLLNW_WITH_SERVER
#include "live_connection.hpp"
#endif

#if defined(ROLLNW_WITH_SERVER) && defined(ROLLNW_TEST_SERVER_EXECUTABLE) && defined(ROLLNW_TEST_HAS_LOCAL_SERVER)
#include "local_server.hpp"
#include "project.hpp"
#ifdef ROLLNW_TEST_HAS_SCENE
#include "gameplay_module.hpp"
#include "test_nwn_root.hpp"
#endif

#include <nw/kernel/Kernel.hpp>
#include <nw/util/platform.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unordered_set>
#endif

#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace nw::toolset {
namespace {

constexpr float k_pi = 3.14159265358979323846f;

ObjectHandle make_handle(uint32_t id, ObjectType type, uint16_t version = 1) noexcept
{
    ObjectHandle h{};
    h.id = static_cast<ObjectID>(id);
    h.type = type;
    h.version = version;
    return h;
}

TEST(LivePlaySessionTest, SessionReadyJsonParsesEnrichedFieldsAndRejectsInvalid)
{
    LivePlaySession session;
    session.dependencies.world = 999888777ULL;

    const ObjectHandle expected_actor = make_handle(42, ObjectType::creature);
    const ObjectHandle expected_area = make_handle(7, ObjectType::area);
    const std::string valid_json = std::string{"{\"version\":"}
        + std::to_string(server::protocol_version)
        + ",\"kind\":\"session_ready\",\"world\":\"999888777\",\"run_mode\":\"live\""
        + ",\"actor\":\"" + std::to_string(expected_actor.to_ull())
        + "\",\"area\":\"" + std::to_string(expected_area.to_ull())
        + "\",\"area_resref\":\"start\",\"area_document_id\":3,\"catalog_generation\":12}";

    std::string error;
    ASSERT_TRUE(apply_live_session_ready_json(session, valid_json, error)) << error;
    EXPECT_EQ(session.phase, LiveSessionPhase::ready);
    EXPECT_EQ(session.world, 999888777ULL);
    EXPECT_EQ(session.run_mode, server::RunMode::live_game);
    EXPECT_EQ(session.controlled_actor, expected_actor);
    EXPECT_EQ(session.area_handle, expected_area);
    EXPECT_EQ(session.area_resref, "start");
    EXPECT_EQ(session.area_document_id, 3u);
    EXPECT_EQ(session.catalog_generation, 12u);

    // Edit mode must be rejected for live play sessions.
    LivePlaySession edit_session;
    const std::string edit_json = std::string{"{\"version\":"}
        + std::to_string(server::protocol_version)
        + ",\"kind\":\"session_ready\",\"world\":\"123\",\"run_mode\":\"edit\"}";
    EXPECT_FALSE(apply_live_session_ready_json(edit_session, edit_json, error));
    EXPECT_FALSE(error.empty());

    // World mismatch against module_dependencies must be rejected.
    LivePlaySession mismatch_session;
    mismatch_session.dependencies.world = 100;
    const std::string mismatch_json = std::string{"{\"version\":"}
        + std::to_string(server::protocol_version)
        + ",\"kind\":\"session_ready\",\"world\":\"200\",\"run_mode\":\"preview\"}";
    EXPECT_FALSE(apply_live_session_ready_json(mismatch_session, mismatch_json, error));
}

TEST(LivePlaySessionTest, PoseInterpolationHandlesLinearPositionAndYawWraparound)
{
    LivePlaySession session;
    session.world = 55;
    const ObjectHandle area = make_handle(1, ObjectType::area);
    const ObjectHandle actor_pos_wrap = make_handle(10, ObjectType::creature);
    const ObjectHandle actor_neg_wrap = make_handle(11, ObjectType::creature);

    server::SimPoseFrame f0{
        .world = 55,
        .tick = 100,
        .area = area,
        .flags = server::sim_pose_frame_flag_baseline,
        .actors = {
            server::SimPoseWireRow{
                .actor = actor_pos_wrap,
                .position = {0.0f, 0.0f, 0.0f},
                .yaw = 3.0f,
                .speed = 2.0f,
                .locomotion = server::locomotion_walking_forward,
                .pose_flags = server::pose_flag_moving | server::pose_flag_grounded,
                .action_kind = 1,
                .action_phase = 2,
                .hp_current = 80,
                .hp_max = 100,
            },
            server::SimPoseWireRow{
                .actor = actor_neg_wrap,
                .position = {10.0f, 20.0f, 4.0f},
                .yaw = -3.0f,
                .speed = 4.0f,
                .locomotion = server::locomotion_strafing_left,
                .pose_flags = server::pose_flag_moving,
                .action_kind = 3,
                .action_phase = 1,
                .hp_current = 45,
                .hp_max = 50,
            },
        },
    };
    const auto s0 = apply_live_pose_frames(session, std::span{&f0, 1}, 10.0);
    EXPECT_EQ(s0.applied, 1u);
    EXPECT_EQ(session.actors.size(), 2u);

    server::SimPoseFrame f1{
        .world = 55,
        .tick = 103,
        .area = area,
        .flags = 0,
        .actors = {
            server::SimPoseWireRow{
                .actor = actor_pos_wrap,
                .position = {10.0f, 4.0f, 2.0f},
                .yaw = -3.0f,
                .speed = 6.0f,
                .locomotion = server::locomotion_walking_forward,
                .pose_flags = server::pose_flag_moving | server::pose_flag_grounded,
                .action_kind = 4,
                .action_phase = 3,
                .hp_current = 75,
                .hp_max = 100,
            },
            server::SimPoseWireRow{
                .actor = actor_neg_wrap,
                .position = {14.0f, 24.0f, 6.0f},
                .yaw = 3.0f,
                .speed = 0.0f,
                .locomotion = server::locomotion_idle,
                .pose_flags = server::pose_flag_grounded,
                .action_kind = 0,
                .action_phase = 0,
                .hp_current = 40,
                .hp_max = 50,
            },
        },
    };
    const auto s1 = apply_live_pose_frames(session, std::span{&f1, 1}, 10.05);
    EXPECT_EQ(s1.applied, 1u);

    std::array<LiveActorRenderPose, 4> poses{};

    // Midpoint (t = 0.5) must interpolate linearly and cross +-pi via the short arc.
    ASSERT_EQ(sample_interpolated_live_poses(session, 10.025, poses), 2u);
    EXPECT_EQ(poses[0].actor, actor_pos_wrap);
    EXPECT_NEAR(poses[0].position.x, 5.0f, 1e-4f);
    EXPECT_NEAR(poses[0].position.y, 2.0f, 1e-4f);
    EXPECT_NEAR(poses[0].position.z, 1.0f, 1e-4f);
    EXPECT_NEAR(std::abs(poses[0].yaw), k_pi, 1e-4f);
    EXPECT_NEAR(poses[0].speed, 4.0f, 1e-4f);
    EXPECT_EQ(poses[0].locomotion, server::locomotion_walking_forward);
    EXPECT_EQ(poses[0].pose_flags, static_cast<uint16_t>(server::pose_flag_moving | server::pose_flag_grounded));
    EXPECT_EQ(poses[0].action_kind, 4u);
    EXPECT_EQ(poses[0].action_phase, 3u);
    EXPECT_EQ(poses[0].hp_current, 75);
    EXPECT_EQ(poses[0].hp_max, 100);

    EXPECT_EQ(poses[1].actor, actor_neg_wrap);
    EXPECT_NEAR(poses[1].position.x, 12.0f, 1e-4f);
    EXPECT_NEAR(poses[1].position.y, 22.0f, 1e-4f);
    EXPECT_NEAR(poses[1].position.z, 5.0f, 1e-4f);
    EXPECT_NEAR(std::abs(poses[1].yaw), k_pi, 1e-4f);
    EXPECT_EQ(poses[1].hp_current, 40);
    EXPECT_EQ(poses[1].hp_max, 50);

    // Clamping below previous_time_s (t = 0) and above current_time_s (t = 1).
    ASSERT_EQ(sample_interpolated_live_poses(session, 9.0, poses), 2u);
    EXPECT_NEAR(poses[0].position.x, 0.0f, 1e-4f);
    EXPECT_NEAR(poses[0].yaw, 3.0f, 1e-4f);

    ASSERT_EQ(sample_interpolated_live_poses(session, 12.0, poses), 2u);
    EXPECT_NEAR(poses[0].position.x, 10.0f, 1e-4f);
    EXPECT_NEAR(poses[0].yaw, -3.0f, 1e-4f);

    // Non-finite render time is explicitly rejected.
    EXPECT_EQ(sample_interpolated_live_poses(session, std::numeric_limits<double>::quiet_NaN(), poses), 0u);
    EXPECT_EQ(sample_interpolated_live_poses(session, std::numeric_limits<double>::infinity(), poses), 0u);
}

TEST(LivePlaySessionTest, PoseInterpolationSmoothsJittery20HzPacketsAcrossRenderFrames)
{
    LivePlaySession session;
    session.world = 88;
    const ObjectHandle area = make_handle(1, ObjectType::area);
    const ObjectHandle dm = make_handle(10, ObjectType::creature);

    // Feed 6 consecutive 20 Hz DM Fast (11.0 m/s -> 0.55 m/50ms) packets with +-12 ms OS arrival jitter.
    const std::array<double, 6> arrival_jitter_s{0.0, 0.011, -0.010, 0.012, -0.008, 0.006};
    for (size_t i = 0; i < arrival_jitter_s.size(); ++i) {
        server::SimPoseFrame frame{
            .world = 88,
            .tick = 600u + static_cast<uint64_t>(i) * 3u,
            .area = area,
            .flags = (i == 0) ? server::sim_pose_frame_flag_baseline : uint8_t{0},
            .actors = {
                server::SimPoseWireRow{
                    .actor = dm,
                    .position = {static_cast<float>(i) * 0.55f, 0.0f, 0.0f},
                    .yaw = 0.0f,
                    .speed = 11.0f,
                    .locomotion = server::locomotion_walking_forward,
                    .pose_flags = server::pose_flag_moving | server::pose_flag_grounded,
                },
            },
        };
        const double receive_s = 10.0 + static_cast<double>(i) * 0.05 + arrival_jitter_s[i];
        ASSERT_EQ(apply_live_pose_frames(session, std::span{&frame, 1}, receive_s).applied, 1u);
    }

    // Sample at 60 Hz behind the latest arrival using live_interpolation_delay_s (75 ms).
    // Motion must advance smoothly every 16.67 ms with near-constant per-frame displacement (~0.183 m)
    // and zero 20 Hz freezes or 0.55 m snaps.
    std::array<LiveActorRenderPose, 1> poses{};
    float prev_x = -1.0f;
    for (int f = 0; f < 10; ++f) {
        const double now_s = 10.10 + static_cast<double>(f) / 60.0;
        const double render_s = now_s - live_interpolation_delay_s;
        ASSERT_EQ(sample_interpolated_live_poses(session, render_s, poses), 1u);
        if (prev_x >= 0.0f) {
            const float dx = poses[0].position.x - prev_x;
            EXPECT_NEAR(dx, 11.0f / 60.0f, 0.02f) << "frame=" << f;
        }
        prev_x = poses[0].position.x;
    }

    // Same-area teleport (speed == 0, distance > 8 m) snaps cleanly instead of streaking.
    server::SimPoseFrame teleport{
        .world = 88,
        .tick = 618u,
        .area = area,
        .actors = {
            server::SimPoseWireRow{
                .actor = dm,
                .position = {30.0f, 12.0f, 0.0f},
                .yaw = 0.0f,
                .speed = 0.0f,
                .locomotion = server::locomotion_idle,
                .pose_flags = server::pose_flag_grounded,
            },
        },
    };
    ASSERT_EQ(apply_live_pose_frames(session, std::span{&teleport, 1}, 10.30).applied, 1u);
    ASSERT_EQ(sample_interpolated_live_poses(session, 10.275, poses), 1u);
    EXPECT_FLOAT_EQ(poses[0].position.x, 30.0f);
    EXPECT_FLOAT_EQ(poses[0].position.y, 12.0f);
}

TEST(LivePlaySessionTest, PoseBaselineResetsRemovedPrunesAndStaleTicksReject)
{
    LivePlaySession session;
    session.world = 77;
    session.resync_in_progress = true;
    const ObjectHandle area = make_handle(2, ObjectType::area);
    const ObjectHandle a = make_handle(101, ObjectType::creature);
    const ObjectHandle b = make_handle(102, ObjectType::creature);
    const ObjectHandle c = make_handle(103, ObjectType::creature);
    const ObjectHandle d = make_handle(104, ObjectType::creature);

    server::SimPoseFrame baseline{
        .world = 77,
        .tick = 10,
        .area = area,
        .flags = server::sim_pose_frame_flag_baseline,
        .actors = {
            server::SimPoseWireRow{.actor = a, .position = {1.0f, 0.0f, 0.0f}},
            server::SimPoseWireRow{.actor = b, .position = {2.0f, 0.0f, 0.0f}},
            server::SimPoseWireRow{.actor = c, .position = {3.0f, 0.0f, 0.0f}},
        },
    };
    baseline.effect_visuals = {{b, 16}};
    baseline.active_spells = {{102, 91}};
    const auto st0 = apply_live_pose_frames(session, std::span{&baseline, 1}, 1.0);
    EXPECT_EQ(st0.applied, 1u);
    EXPECT_FALSE(session.resync_in_progress);
    EXPECT_EQ(session.actors.size(), 3u);

    // Stale tick (9) and duplicate non-baseline tick (10) are dropped.
    server::SimPoseFrame stale{.world = 77, .tick = 9, .area = area, .actors = {server::SimPoseWireRow{.actor = a, .position = {99.0f, 0.0f, 0.0f}}}};
    server::SimPoseFrame dup{.world = 77, .tick = 10, .area = area, .actors = {server::SimPoseWireRow{.actor = a, .position = {88.0f, 0.0f, 0.0f}}}};
    server::SimPoseFrame wrong_world{.world = 999, .tick = 11, .area = area};
    const std::array<server::SimPoseFrame, 3> bad_batch{stale, dup, wrong_world};
    const auto st_bad = apply_live_pose_frames(session, bad_batch, 1.05);
    EXPECT_EQ(st_bad.applied, 0u);
    EXPECT_EQ(st_bad.dropped_stale, 2u);
    EXPECT_EQ(st_bad.dropped_invalid, 1u);
    EXPECT_EQ(session.effect_visuals, baseline.effect_visuals);
    EXPECT_EQ(session.active_spells, baseline.active_spells);
    ASSERT_NE(find_live_actor(session, a), nullptr);
    EXPECT_FLOAT_EQ(find_live_actor(session, a)->current.position.x, 1.0f);

    // Removed handle pruning preserves dense lookup map for remaining actors.
    server::SimPoseFrame prune{
        .world = 77,
        .tick = 11,
        .area = area,
        .removed = {b},
    };
    const auto st_prune = apply_live_pose_frames(session, std::span{&prune, 1}, 1.1);
    EXPECT_EQ(st_prune.applied, 1u);
    EXPECT_TRUE(session.effect_visuals.empty());
    EXPECT_TRUE(session.active_spells.empty());
    EXPECT_EQ(session.actors.size(), 2u);
    EXPECT_EQ(find_live_actor(session, b), nullptr);
    ASSERT_NE(find_live_actor(session, a), nullptr);
    ASSERT_NE(find_live_actor(session, c), nullptr);
    EXPECT_FLOAT_EQ(find_live_actor(session, c)->current.position.x, 3.0f);

    // New baseline clears previous actors and replaces with fresh set.
    server::SimPoseFrame reset_baseline{
        .world = 77,
        .tick = 12,
        .area = area,
        .flags = server::sim_pose_frame_flag_baseline | server::sim_pose_frame_flag_paused,
        .actors = {server::SimPoseWireRow{.actor = d, .position = {4.0f, 5.0f, 0.0f}}},
    };
    const auto st_reset = apply_live_pose_frames(session, std::span{&reset_baseline, 1}, 1.2);
    EXPECT_EQ(st_reset.applied, 1u);
    EXPECT_TRUE(session.paused);
    EXPECT_EQ(session.actors.size(), 1u);
    EXPECT_EQ(find_live_actor(session, a), nullptr);
    EXPECT_EQ(find_live_actor(session, c), nullptr);
    ASSERT_NE(find_live_actor(session, d), nullptr);
}

TEST(LivePlaySessionTest, ProjectileLaunchIsIndependentOfDamageAndRejectsInvalidRows)
{
    LivePlaySession session;
    session.world = 88;
    session.area_handle = make_handle(5, ObjectType::area);
    const auto caster = make_handle(1, ObjectType::creature);
    const auto target = make_handle(2, ObjectType::creature);
    const server::SimPoseFrame poses{.world = 88, .tick = 1, .area = session.area_handle, .actors = {{.actor = caster}, {.actor = target, .position = {10, 0, 0}, .hp_current = 10, .hp_max = 10}}};
    ASSERT_EQ(apply_live_pose_frames(session, {&poses, 1}, 0.0).applied, 1u);
    server::SimEventRow launch{.source = caster, .target = target, .point = {0, 1, 0}, .value0 = 181, .value1 = 68, .kind = server::SimEventKind::visual_effect};
    server::SimEventBatch events{.world = 88, .tick = 2, .area = session.area_handle, .events = {launch}};
    launch.value1 = -1;
    events.events.push_back(launch);
    launch.value1 = 65536;
    events.events.push_back(launch);
    launch.value1 = 68;
    launch.value0 = -1;
    events.events.push_back(launch);
    launch.value0 = 181;
    launch.value2 = 1;
    events.events.push_back(launch);
    launch.value2 = 0;
    launch.point.x = std::numeric_limits<float>::quiet_NaN();
    events.events.push_back(launch);
    ASSERT_EQ(apply_live_event_batches(session, {&events, 1}).applied, 1u);
    ASSERT_EQ(session.pending_visuals.size(), 1u);
    const auto& shot = session.pending_visuals.front();
    EXPECT_EQ(shot.flight_ticks, 68);
    EXPECT_EQ(shot.visual, 181);
    EXPECT_EQ(shot.source, caster);
    EXPECT_EQ(shot.target, target);
    EXPECT_EQ(shot.origin, glm::vec3(0, 1, 0));
    EXPECT_EQ(shot.destination, glm::vec3(10, 0, 0));
    ASSERT_NE(find_live_actor(session, target), nullptr);
    EXPECT_EQ(find_live_actor(session, target)->damage.front().tick, UINT64_MAX);
    session.pending_visuals.clear();
    events.tick = 70;
    events.events = {{.source = caster, .target = target, .value0 = 4, .kind = server::SimEventKind::ability_damage}};
    ASSERT_EQ(apply_live_event_batches(session, {&events, 1}).applied, 1u);
    EXPECT_TRUE(session.pending_visuals.empty());
    EXPECT_EQ(find_live_actor(session, target)->damage.front().tick, 70u);
    events.tick = 71;
    events.events = {{.source = target, .target = target, .value0 = 76, .kind = server::SimEventKind::visual_effect}};
    ASSERT_EQ(apply_live_event_batches(session, {&events, 1}).applied, 1u);
    ASSERT_EQ(session.pending_visuals.size(), 1u);
    EXPECT_EQ(session.pending_visuals.front().visual, 76);
    EXPECT_EQ(session.pending_visuals.front().flight_ticks, 0);
    EXPECT_EQ(find_live_actor(session, target)->damage.front().tick, 70u);
}

TEST(LivePlaySessionTest, EventBatchesUpdateDoorsActorsResyncAndBoundedHistory)
{
    LivePlaySession session;
    session.world = 88;
    const ObjectHandle area = make_handle(5, ObjectType::area);
    const ObjectHandle door_h = make_handle(500, ObjectType::door);
    const ObjectHandle actor_h = make_handle(600, ObjectType::creature);

    server::SimEventBatch b0{
        .world = 88,
        .tick = 20,
        .area = area,
        .events = {
            server::SimEventRow{
                .source = area,
                .target = door_h,
                .point = {15.0f, 10.0f, 0.0f},
                .value0 = 0,
                .value1 = static_cast<int32_t>(nav::NavDoorState::open1),
                .value2 = 1,
                .kind = server::SimEventKind::door_state_changed,
            },
            server::SimEventRow{
                .source = actor_h,
                .target = area,
                .point = {3.0f, 4.0f, 0.0f},
                .value0 = 42,
                .value1 = 60,
                .value2 = static_cast<int32_t>(server::pose_flag_grounded),
                .kind = server::SimEventKind::actor_entered,
                .flags = server::locomotion_idle,
            },
        },
    };
    const auto st0 = apply_live_event_batches(session, std::span{&b0, 1});
    EXPECT_EQ(st0.applied, 1u);

    const auto* door = find_live_door(session, 0);
    ASSERT_NE(door, nullptr);
    EXPECT_EQ(door->door, door_h);
    EXPECT_EQ(door->state, nav::NavDoorState::open1);
    EXPECT_EQ(door->side, 1u);

    const auto* entered = find_live_actor(session, actor_h);
    ASSERT_NE(entered, nullptr);
    EXPECT_EQ(entered->current.hp_current, 42);
    EXPECT_EQ(entered->current.hp_max, 60);
    EXPECT_FALSE(entered->has_pose_sample);

    // First RNSP pose for an actor_entered actor must snap rather than interpolate from t=0.
    server::SimPoseFrame first_pose{
        .world = 88,
        .tick = 21,
        .area = area,
        .actors = {server::SimPoseWireRow{.actor = actor_h, .position = {3.5f, 4.5f, 0.0f}, .hp_current = 42, .hp_max = 60}},
    };
    apply_live_pose_frames(session, std::span{&first_pose, 1}, 50.0);
    ASSERT_NE(find_live_actor(session, actor_h), nullptr);
    EXPECT_FALSE(find_live_actor(session, actor_h)->has_previous);
    EXPECT_TRUE(find_live_actor(session, actor_h)->has_pose_sample);

    // actor_left removes the actor; resync_required clears replicated state & flags resync_in_progress.
    server::SimEventBatch b1{
        .world = 88,
        .tick = 22,
        .area = area,
        .events = {
            server::SimEventRow{.source = actor_h, .target = area, .kind = server::SimEventKind::actor_left},
        },
    };
    apply_live_event_batches(session, std::span{&b1, 1});
    EXPECT_EQ(find_live_actor(session, actor_h), nullptr);

    server::SimEventBatch b2{
        .world = 88,
        .tick = 23,
        .area = area,
        .events = {
            server::SimEventRow{.source = actor_h, .target = area, .kind = server::SimEventKind::resync_required},
            server::SimEventRow{
                .source = area,
                .target = door_h,
                .point = {15.0f, 10.0f, 0.0f},
                .value0 = 0,
                .value1 = static_cast<int32_t>(nav::NavDoorState::closed),
                .value2 = 0,
                .kind = server::SimEventKind::door_state_changed,
            },
        },
    };
    apply_live_event_batches(session, std::span{&b2, 1});
    EXPECT_TRUE(session.resync_in_progress);
    ASSERT_NE(find_live_door(session, 0), nullptr);
    EXPECT_EQ(find_live_door(session, 0)->state, nav::NavDoorState::closed);

    // Bounded recent event history stays capped at live_recent_event_limit.
    for (uint64_t t = 24; t < 24 + live_recent_event_limit + 50; ++t) {
        server::SimEventBatch flood{
            .world = 88,
            .tick = t,
            .area = area,
            .events = {server::SimEventRow{.value0 = static_cast<int32_t>(t), .kind = server::SimEventKind::vitals_changed}},
        };
        apply_live_event_batches(session, std::span{&flood, 1});
    }
    EXPECT_EQ(session.recent_events.size(), live_recent_event_limit);
    EXPECT_EQ(session.recent_events.back().tick, 24 + live_recent_event_limit + 49);
}

TEST(LivePlaySessionTest, HistoryKeepsOnlyHeardLinesAcrossTurnsAndDropsOldest)
{
    LivePlaySession session;
    session.world = 1;
    session.controlled_actor = make_handle(10, ObjectType::creature);
    server::SimConversationSnapshot greeting{
        .world = 1,
        .tick = 2,
        .conversation_id = 1,
        .listener = session.controlled_actor,
        .speaker = make_handle(20, ObjectType::creature),
        .entry_text = "暗号是什么？",
        .speaker_tag = "Scout",
        .replies = {{.reply_index = 0, .text = "Hidden", .locked_reason = "Locked"},
            {.reply_index = 2, .text = "علّمني الإشارة."}},
    };
    auto refresh = greeting;
    ++refresh.tick;
    auto end = refresh;
    ++end.tick;
    end.status = uint8_t(gameplay::ConversationStatus::ended);
    end.entry_text = "Two short whistles and one long.";
    end.selected_reply = 2;
    end.replies.clear();
    const std::array turns{greeting, refresh, end, end, greeting};
    const auto result = apply_live_conversation_snapshots(session, turns);
    EXPECT_EQ(result.dropped_stale, 1u);
    const auto& lines = session.dialogue_history;
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0].speaker, "Scout");
    EXPECT_EQ(lines[0].text, greeting.entry_text);
    EXPECT_EQ(lines[1].speaker, "You");
    EXPECT_EQ(lines[1].text, greeting.replies.back().text);
    EXPECT_TRUE(lines[1].reply);
    EXPECT_EQ(lines[2].text, end.entry_text);
    EXPECT_TRUE(session.observed_reply.empty());

    // Joining halfway through cannot reveal a choice from another conversation.
    auto joined = greeting;
    joined.role = uint8_t(server::SimConversationRole::observer);
    joined.conversation_id = 2;
    joined.tick = 5;
    joined.selected_reply = 2;
    auto advance = joined;
    ++advance.tick;
    advance.entry_text = "Look east.";
    advance.selected_reply = 0; // Locked, never a spoken line.
    const std::array observed{joined, advance};
    (void)apply_live_conversation_snapshots(session, observed);
    ASSERT_EQ(lines.size(), 5u);
    EXPECT_TRUE(session.observed_reply.empty());
    advance.selected_reply = 2;
    ++advance.tick;
    advance.entry_text = "At the wall.";
    (void)apply_live_conversation_snapshots(session, {&advance, 1});
    ASSERT_EQ(lines.size(), 7u);
    EXPECT_EQ(lines[5].speaker, "Player");
    EXPECT_EQ(lines[5].text, session.observed_reply);

    for (size_t i = 0; i < live_dialogue_history_limit + 1; ++i) {
        ++advance.tick;
        advance.selected_reply = UINT32_MAX;
        advance.entry_text = std::to_string(i);
        (void)apply_live_conversation_snapshots(session, {&advance, 1});
    }
    ASSERT_EQ(lines.size(), live_dialogue_history_limit);
    EXPECT_EQ(lines.front().text, "1");
    reset_live_session(session);
    EXPECT_TRUE(lines.empty());
}

TEST(LivePlaySessionTest, ConversationAndJournalSnapshotsApplyAndRejectStale)
{
    LivePlaySession session;
    session.world = 321;
    const ObjectHandle listener = make_handle(10, ObjectType::creature);
    const ObjectHandle speaker = make_handle(20, ObjectType::creature);

    server::SimConversationSnapshot conv1{
        .world = 321,
        .tick = 50,
        .conversation_id = 1,
        .listener = listener,
        .speaker = speaker,
        .status = static_cast<uint8_t>(gameplay::ConversationStatus::active),
        .entry_text = "Greetings traveler.",
        .replies = {server::SimConversationReplyRow{.reply_index = 0, .text = "Tell me more."}},
    };
    const auto cs1 = apply_live_conversation_snapshots(session, std::span{&conv1, 1});
    EXPECT_EQ(cs1.applied, 1u);
    ASSERT_TRUE(session.active_conversation.has_value());
    EXPECT_EQ(session.active_conversation->entry_text, "Greetings traveler.");
    ASSERT_EQ(session.active_conversation->replies.size(), 1u);

    server::SimConversationSnapshot conv_stale = conv1;
    conv_stale.tick = 49;
    conv_stale.entry_text = "Stale";
    const auto cs_stale = apply_live_conversation_snapshots(session, std::span{&conv_stale, 1});
    EXPECT_EQ(cs_stale.dropped_stale, 1u);
    EXPECT_EQ(session.active_conversation->entry_text, "Greetings traveler.");

    server::SimJournalSnapshot j1{
        .world = 321,
        .tick = 60,
        .actor = listener,
        .flags = server::sim_journal_flag_baseline,
        .entries = {
            server::SimJournalEntryRow{.quest_tag = "q_main", .entry_id = 10, .xp_awarded = 100, .completed = false},
        },
    };
    const auto js1 = apply_live_journal_snapshots(session, std::span{&j1, 1});
    EXPECT_EQ(js1.applied, 1u);
    ASSERT_TRUE(session.active_journal.has_value());
    ASSERT_EQ(session.active_journal->entries.size(), 1u);
    EXPECT_EQ(session.active_journal->entries[0].quest_tag, "q_main");
    EXPECT_EQ(session.active_journal->entries[0].entry_id, 10u);

    server::SimJournalSnapshot j_stale = j1;
    j_stale.tick = 59;
    EXPECT_EQ(apply_live_journal_snapshots(session, std::span{&j_stale, 1}).dropped_stale, 1u);
}

TEST(LivePlaySessionTest, CommandBuilderTranslatesPreviewInputsActionsAndCoalescesMoveAxis)
{
    LivePlaySession session;
    session.world = 4242;
    session.controlled_actor = make_handle(77, ObjectType::creature);

    // Idle zero sample produces zero commands.
    PreviewInputSample idle{};
    const auto idle_stats = enqueue_live_preview_inputs(session, std::span{&idle, 1});
    EXPECT_EQ(idle_stats.enqueued, 0u);
    std::array<server::SimCommandPacket, 4> packets{};
    EXPECT_EQ(drain_live_command_packets(session, packets), 0u);

    // Multiple move_axis samples coalesce latest-wins; non-finite is rejected.
    PreviewInputSample move1{};
    move1.move_axis = {0.0f, 1.0f};
    move1.turn_axis = 0.25f;

    PreviewInputSample bad{};
    bad.move_axis = {std::numeric_limits<float>::quiet_NaN(), 0.0f};

    PreviewInputSample move2{};
    move2.move_axis = {2.0f, 0.0f}; // Clamped to unit circle -> {1.0, 0.0}
    move2.turn_axis = -2.0f;        // Clamped to [-1, 1] -> -1.0
    ASSERT_TRUE(set_preview_click_target(move2, {12.0f, 14.0f, 0.0f}));

    PreviewInputSample door_click{};
    door_click.move_axis = {0.0f, 0.5f};
    ASSERT_TRUE(set_preview_click_door(door_click, 2, {1.0f, 1.0f, 0.0f}, {2.0f, 2.0f, 2.0f}));

    const ObjectHandle item_h = make_handle(301, ObjectType::item);
    PreviewInputSample item_sample{};
    item_sample.move_axis = {0.0f, 0.5f};
    ASSERT_TRUE(set_preview_item_action(item_sample, PreviewItemRequest{
                                                         .item = item_h,
                                                         .slot = 4,
                                                         .action = gameplay::ActionKind::equip,
                                                     }));

    const std::array<PreviewInputSample, 5> batch{move1, bad, move2, door_click, item_sample};
    const auto preview_stats = enqueue_live_preview_inputs(session, batch);
    EXPECT_EQ(preview_stats.rejected_invalid, 1u);
    EXPECT_EQ(preview_stats.coalesced_moves, 3u); // move2, door_click, item_sample coalesced onto move1

    // Discrete gameplay actions cover the remaining live command kinds.
    const ObjectHandle plc_h = make_handle(401, ObjectType::placeable);
    const ObjectHandle npc_h = make_handle(402, ObjectType::creature);
    const std::array<LiveActionRequest, 11> actions{
        LiveActionRequest{.kind = server::SimCommandKind::interact_placeable, .target = plc_h},
        LiveActionRequest{.kind = server::SimCommandKind::pickup_item, .target = item_h},
        LiveActionRequest{.kind = server::SimCommandKind::drop_item, .target = item_h},
        LiveActionRequest{.kind = server::SimCommandKind::unequip_item, .target = item_h, .param0 = 4, .param1 = -1},
        LiveActionRequest{.kind = server::SimCommandKind::attack_target, .target = npc_h},
        LiveActionRequest{.kind = server::SimCommandKind::stop_attack},
        LiveActionRequest{.kind = server::SimCommandKind::use_ability, .target = npc_h, .point = {5.0f, 5.0f, 0.0f}, .param0 = 1, .param1 = 701, .param2 = 0, .flags = server::sim_command_flag_has_point | server::sim_command_flag_hostile},
        LiveActionRequest{.kind = server::SimCommandKind::start_conversation, .target = npc_h},
        LiveActionRequest{.kind = server::SimCommandKind::select_conversation_reply, .param0 = 0},
        LiveActionRequest{.kind = server::SimCommandKind::abort_conversation},
        LiveActionRequest{.kind = server::SimCommandKind::move_to, .point = {8.0f, 9.0f, 0.0f}},
    };
    const auto action_stats = enqueue_live_actions(session, actions);
    EXPECT_EQ(action_stats.enqueued, actions.size());
    EXPECT_EQ(action_stats.rejected_invalid, 0u);

    // 1 coalesced move_axis + 3 preview discrete + 11 live actions = 15 commands -> 1 RNSC packet.
    const size_t pkt_count = drain_live_command_packets(session, packets);
    ASSERT_EQ(pkt_count, 1u);
    EXPECT_EQ(packets[0].world, 4242u);
    ASSERT_EQ(packets[0].commands.size(), 15u);
    EXPECT_EQ(packets[0].commands[0].kind, server::SimCommandKind::move_axis);
    EXPECT_NEAR(packets[0].commands[0].point.x, 0.0f, 1e-4f);
    EXPECT_NEAR(packets[0].commands[0].point.y, 0.5f, 1e-4f);
    EXPECT_EQ(packets[0].commands[1].kind, server::SimCommandKind::move_to);
    EXPECT_EQ(packets[0].commands[2].kind, server::SimCommandKind::interact_door);
    EXPECT_EQ(packets[0].commands[2].param0, 2);
    EXPECT_EQ(packets[0].commands[3].kind, server::SimCommandKind::equip_item);
    EXPECT_EQ(packets[0].commands[3].target, item_h);
    EXPECT_EQ(packets[0].commands[3].param0, 4);

    // Monotonic sequences starting at 1 and valid RNSC v1 wire round-trip.
    for (size_t i = 0; i < packets[0].commands.size(); ++i) {
        EXPECT_EQ(packets[0].commands[i].sequence, i + 1);
        EXPECT_EQ(packets[0].commands[i].actor, session.controlled_actor);
    }

    std::string wire;
    std::string error;
    ASSERT_TRUE(server::encode_sim_commands(std::span{packets.data(), 1}, std::span{&wire, 1}, error)) << error;
    server::SimCommandPacket decoded;
    const std::string_view sv = wire;
    ASSERT_TRUE(server::decode_sim_commands(std::span{&sv, 1}, std::span{&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, packets[0]);

    // Camera-relative world movement sets sim_command_flag_world_move and survives RNSC v1 round-trip.
    PreviewInputSample stick_sample{};
    stick_sample.move_axis = {0.0f, 1.0f};
    stick_sample.flags = preview_input_camera_relative_move;
    const auto stick_stats = enqueue_live_preview_inputs(session, std::span{&stick_sample, 1});
    EXPECT_EQ(stick_stats.enqueued, 1u);
    const size_t stick_packed = drain_live_command_packets(session, packets);
    ASSERT_EQ(stick_packed, 1u);
    ASSERT_EQ(packets[0].commands.size(), 1u);
    EXPECT_EQ(packets[0].commands[0].kind, server::SimCommandKind::move_axis);
    EXPECT_EQ(packets[0].commands[0].flags, server::sim_command_flag_world_move);
    ASSERT_TRUE(server::encode_sim_commands(std::span{packets.data(), 1}, std::span{&wire, 1}, error)) << error;
    const std::string_view stick_sv = wire;
    ASSERT_TRUE(server::decode_sim_commands(std::span{&stick_sv, 1}, std::span{&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded.commands[0].flags, server::sim_command_flag_world_move);
}

TEST(LivePlaySessionTest, DmSessionReadyAreaChangedControlChangedAndCommands)
{
    LivePlaySession session;
    session.dependencies.world = 555666ULL;

    const ObjectHandle dm_avatar = make_handle(100, ObjectType::creature);
    const ObjectHandle npc_target = make_handle(200, ObjectType::creature);
    const ObjectHandle area0 = make_handle(10, ObjectType::area);
    const ObjectHandle area1 = make_handle(11, ObjectType::area);

    const std::string dm_ready_json = std::string{"{\"version\":"}
        + std::to_string(server::protocol_version)
        + ",\"kind\":\"session_ready\",\"world\":\"555666\",\"run_mode\":\"live\",\"role\":\"dm\""
        + ",\"actor\":\"" + std::to_string(dm_avatar.to_ull())
        + "\",\"area\":\"" + std::to_string(area0.to_ull())
        + "\",\"area_resref\":\"start_area\",\"area_document_id\":3,\"catalog_generation\":9"
        + ",\"areas\":["
        + "{\"area_slot\":0,\"area_handle\":" + std::to_string(area0.to_ull())
        + ",\"area_resref\":\"start_area\",\"area_document_id\":3},"
        + "{\"area_slot\":1,\"area_handle\":" + std::to_string(area1.to_ull())
        + ",\"area_resref\":\"dungeon_01\",\"area_document_id\":4}"
        + "]}";

    std::string error;
    ASSERT_TRUE(apply_live_session_ready_json(session, dm_ready_json, error)) << error;
    EXPECT_EQ(session.role, server::SimSessionRole::dm);
    EXPECT_EQ(session.current_area_slot, 0u);
    EXPECT_FALSE(session.possessing);
    EXPECT_EQ(session.area_switch_generation, 0u);
    EXPECT_FALSE(session.pending_area_view_reload);
    ASSERT_EQ(session.dm_areas.size(), 2u);
    EXPECT_EQ(session.dm_areas[0].area_slot, 0u);
    EXPECT_EQ(session.dm_areas[0].area_handle, area0);
    EXPECT_EQ(session.dm_areas[0].area_resref, "start_area");
    EXPECT_EQ(session.dm_areas[0].area_document_id, 3u);
    EXPECT_EQ(session.dm_areas[1].area_slot, 1u);
    EXPECT_EQ(session.dm_areas[1].area_handle, area1);
    EXPECT_EQ(session.dm_areas[1].area_resref, "dungeon_01");
    EXPECT_EQ(session.dm_areas[1].area_document_id, 4u);

    // Invalid role and malformed areas list must be rejected.
    LivePlaySession bad_session;
    const std::string bad_role = std::string{"{\"version\":"}
        + std::to_string(server::protocol_version)
        + ",\"kind\":\"session_ready\",\"world\":\"1\",\"run_mode\":\"live\",\"role\":\"admin\"}";
    EXPECT_FALSE(apply_live_session_ready_json(bad_session, bad_role, error));
    const std::string bad_areas = std::string{"{\"version\":"}
        + std::to_string(server::protocol_version)
        + ",\"kind\":\"session_ready\",\"world\":\"1\",\"run_mode\":\"live\",\"role\":\"dm\",\"areas\":\"nope\"}";
    EXPECT_FALSE(apply_live_session_ready_json(bad_session, bad_areas, error));

    // Populate replicated area_view, actor, and door before simulating area_changed.
    session.area_view.emplace();
    session.area_view_ready = true;
    server::SimPoseFrame pose0{
        .world = 555666ULL,
        .tick = 10,
        .area = area0,
        .flags = server::sim_pose_frame_flag_baseline,
        .actors = {server::SimPoseWireRow{.actor = dm_avatar, .position = {1.0f, 2.0f, 0.0f}}},
    };
    (void)apply_live_pose_frames(session, std::span{&pose0, 1}, 1.0);
    server::SimEventBatch door_batch{
        .world = 555666ULL,
        .tick = 10,
        .area = area0,
        .events = {server::SimEventRow{
            .source = area0,
            .target = make_handle(300, ObjectType::door),
            .point = {5.0f, 5.0f, 0.0f},
            .value0 = 0,
            .value1 = static_cast<int32_t>(nav::NavDoorState::open1),
            .value2 = 0,
            .kind = server::SimEventKind::door_state_changed,
        }},
    };
    (void)apply_live_event_batches(session, std::span{&door_batch, 1});
    ASSERT_EQ(session.actors.size(), 1u);
    ASSERT_EQ(session.doors.size(), 1u);

    // area_changed clears replicated actors/doors/area_view, updates metadata, bumps generation,
    // and requests view reload.
    server::SimEventBatch switch_batch{
        .world = 555666ULL,
        .tick = 12,
        .area = area1,
        .events = {server::SimEventRow{
            .source = dm_avatar,
            .target = area1,
            .point = {2.0f, 3.0f, 0.0f},
            .value0 = 1,
            .value1 = 4,
            .value2 = 0,
            .kind = server::SimEventKind::area_changed,
        }},
    };
    const auto switch_stats = apply_live_event_batches(session, std::span{&switch_batch, 1});
    EXPECT_EQ(switch_stats.applied, 1u);
    EXPECT_EQ(session.area_handle, area1);
    EXPECT_EQ(session.current_area_slot, 1u);
    EXPECT_EQ(session.area_document_id, 4u);
    EXPECT_EQ(session.area_resref, "dungeon_01");
    EXPECT_TRUE(session.actors.empty());
    EXPECT_TRUE(session.actor_index_by_handle.empty());
    EXPECT_TRUE(session.doors.empty());
    EXPECT_TRUE(session.door_slot_by_index.empty());
    EXPECT_FALSE(session.area_view.has_value());
    EXPECT_FALSE(session.area_view_ready);
    EXPECT_EQ(session.area_switch_generation, 1u);
    EXPECT_TRUE(session.pending_area_view_reload);

    // Non-baseline in-flight RNSP frame from old area must be dropped as stale.
    server::SimPoseFrame stale_old_area{
        .world = 555666ULL,
        .tick = 13,
        .area = area0,
        .flags = 0,
        .actors = {server::SimPoseWireRow{.actor = npc_target, .position = {9.0f, 9.0f, 0.0f}}},
    };
    const auto stale_stats = apply_live_pose_frames(session, std::span{&stale_old_area, 1}, 1.2);
    EXPECT_EQ(stale_stats.dropped_stale, 1u);
    EXPECT_TRUE(session.actors.empty());

    // control_changed updates controlled_actor and possessing flag (possess then unpossess).
    server::SimEventBatch possess_batch{
        .world = 555666ULL,
        .tick = 14,
        .area = area1,
        .events = {server::SimEventRow{
            .source = dm_avatar,
            .target = npc_target,
            .value0 = 1,
            .kind = server::SimEventKind::control_changed,
        }},
    };
    const server::SimConversationSnapshot old_turn{.world = session.world, .tick = 13, .listener = dm_avatar, .entry_text = "Private"};
    const server::SimJournalSnapshot old_quests{.world = session.world, .tick = 13, .actor = dm_avatar};
    EXPECT_EQ(apply_live_conversation_snapshots(session, {&old_turn, 1}).applied, 1u);
    ASSERT_EQ(session.dialogue_history.size(), 1u);
    EXPECT_EQ(apply_live_journal_snapshots(session, {&old_quests, 1}).applied, 1u);
    (void)apply_live_event_batches(session, std::span{&possess_batch, 1});
    EXPECT_EQ(session.controlled_actor, npc_target);
    EXPECT_FALSE(session.active_conversation);
    EXPECT_TRUE(session.dialogue_history.empty());
    EXPECT_FALSE(session.active_journal);
    EXPECT_EQ(apply_live_conversation_snapshots(session, {&old_turn, 1}).dropped_invalid, 1u);
    EXPECT_EQ(apply_live_journal_snapshots(session, {&old_quests, 1}).dropped_invalid, 1u);
    EXPECT_TRUE(session.possessing);

    server::SimEventBatch unpossess_batch{
        .world = 555666ULL,
        .tick = 15,
        .area = area1,
        .events = {server::SimEventRow{
            .source = npc_target,
            .target = dm_avatar,
            .value0 = 0,
            .kind = server::SimEventKind::control_changed,
        }},
    };
    (void)apply_live_event_batches(session, std::span{&unpossess_batch, 1});
    EXPECT_EQ(session.controlled_actor, dm_avatar);
    EXPECT_FALSE(session.possessing);

    // DM command builders enqueue valid commands and reject invalid / player-role calls.
    EXPECT_EQ(enqueue_live_dm_jump_area(session, ObjectHandle{}, 1, {10.0f, 12.0f, 0.5f}, 1570).enqueued, 1u);
    EXPECT_EQ(enqueue_live_dm_set_paused(session, true).enqueued, 1u);
    EXPECT_EQ(enqueue_live_dm_possess(session, npc_target).enqueued, 1u);
    EXPECT_EQ(enqueue_live_dm_possess(session, ObjectHandle{}).enqueued, 1u);
    EXPECT_EQ(enqueue_live_dm_set_vitals(session, npc_target, -1).enqueued, 1u);
    EXPECT_EQ(enqueue_live_dm_set_vitals(session, npc_target, 0).enqueued, 1u);

    // Out-of-range inputs rejected cleanly.
    EXPECT_EQ(enqueue_live_dm_jump_area(session, ObjectHandle{}, -2, {0.0f, 0.0f, 0.0f}).rejected_invalid, 1u);
    EXPECT_EQ(enqueue_live_dm_jump_area(session, ObjectHandle{}, -1, {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f}).rejected_invalid, 1u);
    EXPECT_EQ(enqueue_live_dm_set_vitals(session, npc_target, -2).rejected_invalid, 1u);
    EXPECT_EQ(enqueue_live_dm_set_vitals(session, ObjectHandle{}, 10).rejected_invalid, 1u);

    // Player session must reject DM commands.
    LivePlaySession player_session;
    player_session.world = 555666ULL;
    player_session.controlled_actor = dm_avatar;
    player_session.role = server::SimSessionRole::player;
    EXPECT_EQ(enqueue_live_dm_set_paused(player_session, true).rejected_invalid, 1u);

    // Verify drained packet wire round-trip.
    std::array<server::SimCommandPacket, 2> packets{};
    ASSERT_EQ(drain_live_command_packets(session, packets), 1u);
    ASSERT_EQ(packets[0].commands.size(), 6u);
    EXPECT_EQ(packets[0].commands[0].kind, server::SimCommandKind::dm_jump_area);
    EXPECT_EQ(packets[0].commands[0].param0, 1);
    EXPECT_EQ(packets[0].commands[0].param1, 1570);
    EXPECT_EQ(packets[0].commands[0].flags, server::sim_command_flag_has_point);
    EXPECT_EQ(packets[0].commands[1].kind, server::SimCommandKind::dm_set_paused);
    EXPECT_EQ(packets[0].commands[1].param0, 1);
    EXPECT_EQ(packets[0].commands[2].kind, server::SimCommandKind::dm_possess);
    EXPECT_EQ(packets[0].commands[2].target, npc_target);
    EXPECT_EQ(packets[0].commands[3].kind, server::SimCommandKind::dm_possess);
    EXPECT_EQ(packets[0].commands[3].target, ObjectHandle{});
    EXPECT_EQ(packets[0].commands[4].kind, server::SimCommandKind::dm_set_vitals);
    EXPECT_EQ(packets[0].commands[4].param0, -1);
    EXPECT_EQ(packets[0].commands[5].kind, server::SimCommandKind::dm_set_vitals);
    EXPECT_EQ(packets[0].commands[5].param0, 0);

    std::string wire;
    ASSERT_TRUE(server::encode_sim_commands(std::span{packets.data(), 1}, std::span{&wire, 1}, error)) << error;
    server::SimCommandPacket decoded;
    const std::string_view sv = wire;
    ASSERT_TRUE(server::decode_sim_commands(std::span{&sv, 1}, std::span{&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, packets[0]);
}

TEST(LivePlaySessionTest, IngestsChunkedDmAreasBeyondSingleMessageCap)
{
    LivePlaySession session;
    const ObjectHandle dm_avatar = make_handle(20, ObjectType::creature);
    const ObjectHandle active_area = make_handle(650, ObjectType::area);

    const std::string ver = std::to_string(server::protocol_version);
    std::string ready_json = "{\"version\":" + ver + ",\"kind\":\"session_ready\",\"world\":\"777888\","
                                                     "\"run_mode\":\"live\",\"role\":\"dm\",\"actor\":\""
        + std::to_string(dm_avatar.to_ull()) + "\",\"area\":\"" + std::to_string(active_area.to_ull())
        + "\",\"area_resref\":\"pw_area_649\",\"area_document_id\":749,\"catalog_generation\":3,"
          "\"areas\":[";
    for (uint32_t i = 0; i < 128; ++i) {
        if (i > 0) {
            ready_json += ',';
        }
        ready_json += "{\"area_slot\":" + std::to_string(i)
            + ",\"area_handle\":" + std::to_string(make_handle(i + 1, ObjectType::area).to_ull())
            + ",\"area_resref\":\"pw_area_" + std::to_string(i)
            + "\",\"area_document_id\":" + std::to_string(i + 100) + "}";
    }
    ready_json += "]}";

    std::string error;
    ASSERT_TRUE(apply_live_session_ready_json(session, ready_json, error)) << error;
    EXPECT_EQ(session.dm_areas.size(), 128u);
    EXPECT_EQ(session.current_area_slot, UINT32_MAX);

    for (uint32_t offset = 128; offset < 650; offset += 128) {
        const uint32_t end = std::min<uint32_t>(offset + 128, 650);
        std::string chunk = "{\"version\":" + ver + ",\"kind\":\"dm_areas_chunk\",\"world\":\"777888\","
                                                    "\"offset\":"
            + std::to_string(offset) + ",\"total\":650,\"areas\":[";
        for (uint32_t i = offset; i < end; ++i) {
            if (i > offset) {
                chunk += ',';
            }
            const ObjectHandle h = (i == 649) ? active_area : make_handle(i + 1, ObjectType::area);
            chunk += "{\"area_slot\":" + std::to_string(i)
                + ",\"area_handle\":" + std::to_string(h.to_ull())
                + ",\"area_resref\":\"pw_area_" + std::to_string(i)
                + "\",\"area_document_id\":" + std::to_string(i + 100) + "}";
        }
        chunk += "]}";
        ASSERT_TRUE(apply_live_dm_areas_chunk_json(session, chunk, error)) << error;
    }

    EXPECT_EQ(session.dm_areas.size(), 650u);
    EXPECT_EQ(session.current_area_slot, 649u);

    // Wrong world or non-DM session rejects chunk cleanly.
    const std::string bad_world = "{\"version\":" + ver + ",\"kind\":\"dm_areas_chunk\",\"world\":\"999999\","
                                                          "\"offset\":0,\"total\":1,\"areas\":[]}";
    EXPECT_FALSE(apply_live_dm_areas_chunk_json(session, bad_world, error));

    LivePlaySession player_session;
    player_session.phase = LiveSessionPhase::ready;
    player_session.world = 777888ULL;
    player_session.role = server::SimSessionRole::player;
    const std::string valid_empty = "{\"version\":" + ver + ",\"kind\":\"dm_areas_chunk\",\"world\":\"777888\","
                                                            "\"offset\":0,\"total\":0,\"areas\":[]}";
    EXPECT_FALSE(apply_live_dm_areas_chunk_json(player_session, valid_empty, error));
}

TEST(LivePlaySessionTest, SessionReadyParsesModuleTimeConfigWithDefaultsAndValidation)
{
    const std::string ver = std::to_string(server::protocol_version);
    std::string error;

    // Omitted module time fields fall back to standard NWN defaults.
    LivePlaySession default_session;
    const std::string default_json = "{\"version\":" + ver
        + ",\"kind\":\"session_ready\",\"world\":\"42\",\"run_mode\":\"live\"}";
    ASSERT_TRUE(apply_live_session_ready_json(default_session, default_json, error)) << error;
    EXPECT_EQ(default_session.module_time.start_hour, 13u);
    EXPECT_EQ(default_session.module_time.dawn_hour, 6u);
    EXPECT_EQ(default_session.module_time.dusk_hour, 18u);
    EXPECT_EQ(default_session.module_time.minutes_per_hour, 2u);
    EXPECT_EQ(default_session.module_time.ticks_per_second, 60u);

    // Explicit module_time inside a full 12-field DM session_ready payload parses verbatim.
    LivePlaySession custom_session;
    const ObjectHandle dm_actor = make_handle(77, ObjectType::creature);
    const ObjectHandle dm_area = make_handle(88, ObjectType::area);
    const std::string custom_json = "{\"version\":" + ver
        + ",\"kind\":\"session_ready\",\"world\":\"42\",\"run_mode\":\"live\",\"role\":\"dm\""
          ",\"catalog_generation\":3,\"actor\":\""
        + std::to_string(dm_actor.to_ull()) + "\",\"area\":\"" + std::to_string(dm_area.to_ull())
        + "\",\"area_resref\":\"area001\",\"area_document_id\":1,\"areas\":[]"
          ",\"module_time\":{\"start_hour\":8,\"dawn_hour\":5,\"dusk_hour\":20,"
          "\"minutes_per_hour\":4,\"ticks_per_second\":30}}";
    ASSERT_TRUE(apply_live_session_ready_json(custom_session, custom_json, error)) << error;
    EXPECT_EQ(custom_session.module_time.start_hour, 8u);
    EXPECT_EQ(custom_session.module_time.dawn_hour, 5u);
    EXPECT_EQ(custom_session.module_time.dusk_hour, 20u);
    EXPECT_EQ(custom_session.module_time.minutes_per_hour, 4u);
    EXPECT_EQ(custom_session.module_time.ticks_per_second, 30u);

    // Invalid types or out-of-range ticks_per_second are rejected explicitly.
    LivePlaySession bad_session;
    const std::string bad_tps = "{\"version\":" + ver
        + ",\"kind\":\"session_ready\",\"world\":\"42\",\"run_mode\":\"live\","
          "\"module_time\":{\"ticks_per_second\":0}}";
    EXPECT_FALSE(apply_live_session_ready_json(bad_session, bad_tps, error));

    const std::string bad_hour_type = "{\"version\":" + ver
        + ",\"kind\":\"session_ready\",\"world\":\"42\",\"run_mode\":\"live\","
          "\"module_time\":{\"start_hour\":\"noon\"}}";
    EXPECT_FALSE(apply_live_session_ready_json(bad_session, bad_hour_type, error));

    const std::string bad_obj_type = "{\"version\":" + ver
        + ",\"kind\":\"session_ready\",\"world\":\"42\",\"run_mode\":\"live\","
          "\"module_time\":123}";
    EXPECT_FALSE(apply_live_session_ready_json(bad_session, bad_obj_type, error));
}

#if defined(ROLLNW_WITH_SERVER) && defined(ROLLNW_TEST_SERVER_EXECUTABLE) && defined(ROLLNW_TEST_HAS_LOCAL_SERVER)

class LiveClientIntegrationTest : public ::testing::Test {
protected:
    std::filesystem::path root;
    std::filesystem::path project_dir;
    const std::filesystem::path server_exe{ROLLNW_TEST_SERVER_EXECUTABLE};

    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        root = std::filesystem::canonical(nw::create_unique_tmp_path());
        project_dir = root / "demo_project";
        const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project_dir);
        ASSERT_TRUE(imported.ok) << imported.message;
    }

    void TearDown() override
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }

    static double steady_seconds() noexcept
    {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return std::chrono::duration<double>(now).count();
    }

    static std::optional<LocalServerEvent> wait_server_ready(LocalServer& server)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (std::chrono::steady_clock::now() < deadline) {
            if (auto ev = server.poll()) {
                return ev;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return std::nullopt;
    }
};

TEST_F(LiveClientIntegrationTest, LocalServerRejectsInvalidModeOptions)
{
    LocalServer server;
    std::string error;

    // Seed is invalid in edit_workspace mode.
    EXPECT_FALSE(server.start(server_exe, project_dir, root / "sessions_bad1", error,
        LocalServerOptions{.mode = server::RunMode::edit_workspace, .seed = 7ULL}));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(server.active());

    // max_players above edit/preview session limit (8) is rejected.
    EXPECT_FALSE(server.start(server_exe, project_dir, root / "sessions_bad2", error,
        LocalServerOptions{.mode = server::RunMode::preview_game, .max_players = 64}));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(server.active());

    // Malformed endpoints are rejected without opening a GNS connection.
    LivePlaySession session;
    LiveConnection conn;
    EXPECT_FALSE(connect_live_endpoint(conn, session, "", server::AccessToken{}, error));
    EXPECT_FALSE(connect_live_endpoint(conn, session, "127.0.0.1", server::AccessToken{}, error));
    EXPECT_FALSE(connect_live_endpoint(conn, session, "127.0.0.1:0", server::AccessToken{}, error));
    EXPECT_FALSE(connect_live_endpoint(conn, session, "999.0.0.1:5121", server::AccessToken{}, error));
    EXPECT_EQ(conn.sockets, nullptr);
}

TEST_F(LiveClientIntegrationTest, PreviewModeLocalServerConnectsOverLocalhostEndpoint)
{
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(server_exe, project_dir, root / "sessions_preview", error,
        LocalServerOptions{
            .mode = server::RunMode::preview_game,
            .seed = 99ULL,
            .max_players = 2,
        }))
        << error;

    const auto ready = wait_server_ready(server);
    ASSERT_TRUE(ready.has_value());
    ASSERT_NE(ready->port, 0u) << ready->message;

    LivePlaySession session;
    LiveConnection conn;
    const std::string endpoint = "localhost:" + std::to_string(ready->port);
    ASSERT_TRUE(connect_live_endpoint(conn, session, endpoint, server::AccessToken{}, error)) << error;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
    while (std::chrono::steady_clock::now() < deadline) {
        ASSERT_TRUE(pump_live_connection(conn, session, steady_seconds())) << conn.diagnostic;
        if (conn.phase == LiveConnectionPhase::ready
            && conn.area_view_phase == LiveAreaViewPhase::ready) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }

    ASSERT_EQ(conn.phase, LiveConnectionPhase::ready) << conn.diagnostic;
    ASSERT_EQ(conn.area_view_phase, LiveAreaViewPhase::ready) << conn.diagnostic;
    EXPECT_EQ(session.run_mode, server::RunMode::preview_game);
    ASSERT_TRUE(session.area_view.has_value());
    EXPECT_EQ(session.area_view->view.area, session.area_handle);

    disconnect_live(conn, &session);
    server.stop();
    EXPECT_FALSE(server.active());

    std::ifstream log_in{server.log_path()};
    const std::string log_text((std::istreambuf_iterator<char>(log_in)), std::istreambuf_iterator<char>());
    EXPECT_NE(log_text.find("Simulation host (preview)"), std::string::npos) << log_text;
    EXPECT_NE(log_text.find("seed 99"), std::string::npos) << log_text;
}

#ifdef ROLLNW_TEST_HAS_SCENE
TEST_F(LiveClientIntegrationTest, BackpackAndHandChangesWhileInventoryStaysOpen)
{
    using Action = PreviewItemAction;
    using Kind = server::SimCommandKind;
    const auto path = root / "patrol";
    ASSERT_NO_FATAL_FAILURE(write_missing_patrol(path, false));
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(server_exe, path, root / "sessions", error, {.mode = server::RunMode::preview_game})) << error;
    const auto ready = wait_server_ready(server);
    ASSERT_TRUE(ready);
    ASSERT_NE(ready->port, 0u) << ready->message;
    LivePlaySession session;
    LiveConnection conn;
    ASSERT_TRUE(connect_live(conn, session, ready->port, server::AccessToken{}, error)) << error;
    LivePlaySession observer;
    LiveConnection second;
    bool connected = false;
    const auto rejected = [](const LivePlaySession& peer) {
        return std::ranges::any_of(peer.recent_events, [&](const auto& row) {
            return row.event.kind == server::SimEventKind::command_rejected && row.event.source == peer.controlled_actor;
        });
    };
    const auto until = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        do {
            ASSERT_TRUE(pump_live_connection(conn, session, steady_seconds())) << conn.diagnostic;
            if (connected) {
                ASSERT_TRUE(pump_live_connection(second, observer, steady_seconds())) << second.diagnostic;
            }
            ASSERT_FALSE(rejected(session));
            if (done()) { return; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        } while (std::chrono::steady_clock::now() < deadline);
        for (const auto* peer : {&session, &observer}) {
            if (const auto* actor = find_live_actor(*peer, peer->controlled_actor)) {
                const auto pos = actor->current.position;
                ADD_FAILURE() << "Last position " << pos.x << ", " << pos.y << ", " << pos.z << " loot seq " << peer->loot_sequence;
            }
        }
        FAIL() << "Timed out waiting for inventory, phase " << static_cast<int>(session.phase)
               << ", sequence " << (session.inventory ? session.inventory->grid.context.sequence : 0)
               << ", area loaded " << session.area_view.has_value() << " " << conn.diagnostic;
    };
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.area_view && session.phase == LiveSessionPhase::ready; }));
    ObjectHandle scout{};
    for (const auto& obj : session.area_view->view.objects) {
        if (obj.object.type == ObjectType::creature && obj.object != session.controlled_actor && obj.position.y > 17.2f) {
            scout = obj.object;
        }
    }
    ASSERT_NE(scout, ObjectHandle{});
    const auto send = [&](LiveActionRequest request) {
        ASSERT_EQ(enqueue_live_actions(session, {&request, 1}).enqueued, 1u);
    };
    // The quickbar requests the owner's shortcuts before the scout conversation.
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::inventory_page, .param0 = 0}));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.inventory.has_value(); }));
    const auto& spells = session.inventory->quick_abilities;
    ASSERT_EQ(spells.size(), 4u);
    EXPECT_EQ(spells[0].name, "Magic Missile");
    EXPECT_EQ(spells[0].uses, 3);
    EXPECT_TRUE(spells[0].hostile);
    EXPECT_EQ(spells[1].name, "Cure Light Wounds");
    EXPECT_EQ(spells[1].uses, 2);
    EXPECT_FALSE(spells[1].hostile);
    EXPECT_FLOAT_EQ(spells[0].ground_radius, 0.f);
    EXPECT_FLOAT_EQ(spells[1].ground_radius, 0.f);
    EXPECT_EQ(spells[2].name, "Fireball");
    EXPECT_TRUE(spells[2].hostile);
    EXPECT_EQ(spells[2].uses, 6);
    EXPECT_FLOAT_EQ(spells[2].ground_radius, 5.f);
    EXPECT_EQ(spells[3].name, "Mage Armor");
    EXPECT_EQ(spells[3].uses, 3);
    EXPECT_FALSE(spells[3].hostile);
    ASSERT_NO_FATAL_FAILURE(send({Kind::start_conversation, scout}));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.active_conversation && session.active_conversation->replies.size() == 2; }));
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::select_conversation_reply, .param0 = 1}));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.active_conversation && session.active_conversation->replies.size() == 1; }));
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::select_conversation_reply, .param0 = 0}));
    ASSERT_NO_FATAL_FAILURE(until([&] { return !session.active_conversation || session.active_conversation->status != 0; }));
    const auto previous = session.inventory ? session.inventory->grid.context.sequence : 0;
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::inventory_page, .param0 = 0}));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.inventory && session.inventory->grid.context.sequence > previous; }));
    const auto item = session.inventory->grid.pages.front().equipment[4];
    ASSERT_NE(item, ObjectHandle{});
    const auto key = session.controlled_actor.to_ull();
    const auto observe_hand = [&](bool shown) {
        ASSERT_NO_FATAL_FAILURE(until([&] {
            return observer.pending_equipment_visuals.contains(key);
        }));
        EXPECT_NE(observer.controlled_actor, session.controlled_actor);
        EXPECT_FALSE(observer.inventory); // No private page requested by this peer.
        const auto& snapshot = observer.pending_equipment_visuals.at(key);
        EXPECT_EQ(snapshot.scope, observer.area_handle);
        ASSERT_EQ(snapshot.view.objects.size(), 1u);
        EXPECT_EQ(snapshot.view.objects.front().object, session.controlled_actor);
        EXPECT_EQ(std::ranges::any_of(snapshot.view.models, [](const auto& model) {
            return model.slot == 4;
        }),
            shown);
        observer.pending_equipment_visuals.erase(key);
    };
    const auto set_hidden = [&](bool hide) {
        ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::equipment_visibility, .target = item, .param0 = 4, .param1 = int(hide)}));
        ASSERT_NO_FATAL_FAILURE(until([&] { return session.inventory->hidden_slots == (hide ? 1u << 4 : 0u); }));
        EXPECT_EQ(session.inventory->grid.pages.front().equipment[4], item);
    };
    // A late join must see the current hidden state before any later edit.
    ASSERT_NO_FATAL_FAILURE(set_hidden(true));
    ASSERT_TRUE(connect_live(second, observer, ready->port, server::AccessToken{}, error)) << error;
    connected = true;
    ASSERT_NO_FATAL_FAILURE(observe_hand(false));
    // A cosmetic update is public. The description is private even if
    // another player knows the exact handle and slot.
    const LiveActionRequest inspect{.kind = Kind::inspect_item, .target = item, .param0 = 4, .param1 = 1};
    ASSERT_NO_FATAL_FAILURE(send(inspect));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.item_inspection.request == 1; }));
    ASSERT_GE(session.item_inspection.details.rows.size(), 3u);
    EXPECT_NE(session.item_inspection.details.rows[2].value.find("scout's dagger"), std::string::npos);
    EXPECT_EQ(observer.item_inspection.request, 0);
    ASSERT_EQ(enqueue_live_actions(observer, {&inspect, 1}).enqueued, 1u);
    ASSERT_NO_FATAL_FAILURE(until([&] { return observer.item_inspection.request == 1; }));
    EXPECT_TRUE(observer.item_inspection.details.rows.empty());
    EXPECT_FALSE(observer.inventory);
    const LiveActionRequest bind{.kind = Kind::bind_quickslot, .target = item, .param0 = 11, .param1 = 1};
    ASSERT_NO_FATAL_FAILURE(send(bind));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.inventory->quickbar_request == 1; }));
    EXPECT_EQ(session.inventory->quick_items[11].item, item);
    EXPECT_EQ(session.inventory->quick_items[11].worn_slot, 4);
    EXPECT_FALSE(observer.inventory);
    for (bool hide : {false, true, false}) {
        ASSERT_NO_FATAL_FAILURE(set_hidden(hide));
        ASSERT_NO_FATAL_FAILURE(observe_hand(!hide));
    }
    const auto perform = [&](PreviewItemRequest request) {
        SCOPED_TRACE(static_cast<int>(request.action));
        PreviewInputSample sample{};
        ASSERT_TRUE(set_preview_item_action(sample, request));
        const auto last = session.inventory->grid.context.sequence;
        ASSERT_EQ(enqueue_live_preview_inputs(session, {&sample, 1}).enqueued, 1u);
        bool animated = false;
        ASSERT_NO_FATAL_FAILURE(until([&] {
            const auto* actor = find_live_actor(session, session.controlled_actor);
            if (!actor || !session.inventory) { return false; }
            animated |= actor->current.item_pose != 0;
            return session.inventory->grid.context.sequence > last && actor->current.item_pose == 0;
        }));
        if (test::has_full_game_assets() && request.action != Action::move_inventory) {
            EXPECT_TRUE(animated) << static_cast<int>(request.action);
        }
        if (request.action == Action::equip || request.action == Action::unequip || request.action == Action::drop) {
            ASSERT_NO_FATAL_FAILURE(observe_hand(request.action == Action::equip));
        }
        const auto& page = session.inventory->grid.pages.front();
        if (request.action == Action::equip) {
            EXPECT_EQ(page.equipment[4], item);
            EXPECT_TRUE(page.items.empty());
            EXPECT_GT(session.inventory->equipment_sizes[4].height, 0);
        } else if (request.action == Action::drop) {
            EXPECT_EQ(page.equipment[4], ObjectHandle{});
            EXPECT_TRUE(page.items.empty());
            ASSERT_TRUE(session.item_transfers.contains(item.to_ull()));
            ASSERT_TRUE(session.item_transfers.at(item.to_ull()));
            EXPECT_EQ(session.item_transfers.at(item.to_ull())->position, *request.drop_position);
        } else {
            EXPECT_EQ(page.equipment[4], ObjectHandle{});
            ASSERT_EQ(page.items.size(), 1u);
            EXPECT_EQ(page.items.front().item, item);
            if (request.inventory_cell.page >= 0) {
                EXPECT_EQ(page.selection.page, request.inventory_cell.page);
                EXPECT_EQ(page.items.front().row, request.inventory_cell.row);
                EXPECT_EQ(page.items.front().column, request.inventory_cell.col);
            }
        }
    };
    ASSERT_NO_FATAL_FAILURE(perform({item, 4, Action::unequip, {0, 4, 2}}));
    ASSERT_NO_FATAL_FAILURE(perform({item, -1, Action::move_inventory, {0, 3, 5}}));
    for (int page : {1, 0}) {
        ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::inventory_page, .param0 = page}));
        ASSERT_NO_FATAL_FAILURE(until([&] { return session.inventory->grid.pages.front().selection.page == page; }));
        EXPECT_TRUE(session.inventory->grid.pages.front().items.empty());
        EXPECT_EQ(session.inventory->quick_items[11].item, item);
        EXPECT_EQ(session.inventory->quick_items[11].actions, 1u << 4);
        ASSERT_NO_FATAL_FAILURE(perform({item, -1, Action::move_inventory, {page, 2, 4}}));
    }
    ASSERT_NO_FATAL_FAILURE(perform({item, 4, Action::equip}));
    const auto* player = find_live_actor(session, session.controlled_actor);
    ASSERT_NE(player, nullptr);
    // Obtain the actual height of a walkable point on the road from a
    // server pose. This client has no renderer to pick a surface.
    const auto start = player->current.position;
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::move_to, .point = start + glm::vec3{0, -2.5f, 0}}));
    ASSERT_NO_FATAL_FAILURE(until([&] {
        const auto* self = find_live_actor(session, session.controlled_actor);
        return self && glm::distance(self->current.position, start) > 2.0f;
    }));
    const auto ground = find_live_actor(session, session.controlled_actor)->current.position;
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::move_to, .point = start}));
    ASSERT_NO_FATAL_FAILURE(until([&] {
        const auto* self = find_live_actor(session, session.controlled_actor);
        return self && glm::distance(self->current.position, start) < 0.25f;
    }));
    ASSERT_NO_FATAL_FAILURE(perform({item, 4, Action::drop, {}, ground}));
    EXPECT_EQ(session.inventory->quick_items[11].item, ObjectHandle{});
    ASSERT_NO_FATAL_FAILURE(perform({item, -1, Action::pickup}));
    EXPECT_EQ(session.inventory->quick_items[11].item, ObjectHandle{});
    ASSERT_NO_FATAL_FAILURE(perform({item, 4, Action::equip}));
    ObjectHandle chest{};
    for (const auto& obj : session.area_view->view.objects) {
        if (obj.object.type == ObjectType::placeable) { chest = obj.object; }
    }
    ASSERT_NE(chest, ObjectHandle{});
    const LiveActionRequest open{Kind::interact_placeable, chest};
    ASSERT_NO_FATAL_FAILURE(send(open));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && session.inventory; }));
    ASSERT_NO_FATAL_FAILURE(until([&] { return std::ranges::find(observer.open_containers, chest) != observer.open_containers.end(); }));
    EXPECT_FALSE(observer.loot);
    EXPECT_EQ(session.open_containers, observer.open_containers);
    ASSERT_EQ(session.loot->grid.scope, chest);
    ASSERT_EQ(session.loot->grid.pages.front().items.size(), 3u);
    ASSERT_EQ(enqueue_live_actions(observer, {&open, 1}).enqueued, 1u);
    ASSERT_NO_FATAL_FAILURE(until([&] { return observer.loot && observer.inventory; }));
    EXPECT_EQ(session.loot->grid.pages, observer.loot->grid.pages);
    // Knowing the other actor's item handle grants no shortcut or stack data.
    ASSERT_EQ(enqueue_live_actions(observer, {&bind, 1}).enqueued, 1u);
    ASSERT_NO_FATAL_FAILURE(until([&] { return observer.inventory->quickbar_request == 1; }));
    EXPECT_EQ(observer.inventory->quick_items[11], server::QuickItem{});
    const auto spare = session.loot->grid.pages.front().items.front().item;
    using Op = server::LootOperation;
    auto transfer = [&](Op op, int cell = -1) {
        return LiveActionRequest{.kind = Kind::loot, .target = chest, .param0 = static_cast<int32_t>(spare.to_ull()), .param1 = static_cast<int32_t>(spare.to_ull() >> 32), .param2 = cell, .flags = static_cast<uint8_t>(op)};
    };
    const auto take = transfer(Op::take, server::pack_sim_inventory_cell(0, 4, 2));
    ASSERT_NO_FATAL_FAILURE(send(take));
    ASSERT_NO_FATAL_FAILURE(until([&] {
        return session.loot && session.loot->grid.pages.front().items.size() == 2
            && session.inventory->grid.pages.front().items.size() == 1;
    }));
    const auto cell = session.inventory->grid.pages.front().items.front();
    EXPECT_EQ(cell.item, spare);
    EXPECT_EQ(cell.row, 4);
    EXPECT_EQ(cell.column, 2);
    // A second take carrying a stale handle must fail without duplicating it.
    ASSERT_EQ(enqueue_live_actions(observer, {&take, 1}).enqueued, 1u);
    ASSERT_NO_FATAL_FAILURE(until([&] { return rejected(observer); }));
    ASSERT_TRUE(observer.loot);
    EXPECT_EQ(session.loot->grid.pages, observer.loot->grid.pages);
    EXPECT_TRUE(observer.inventory->grid.pages.front().items.empty());
    observer.recent_events.clear();
    const auto stale_move = transfer(Op::move, server::pack_sim_inventory_cell(0, 4, 5));
    ASSERT_EQ(enqueue_live_actions(observer, {&stale_move, 1}).enqueued, 1u);
    ASSERT_NO_FATAL_FAILURE(until([&] { return rejected(observer); }));
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::page, 1)));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && session.loot->grid.pages.front().selection.page == 1; }));
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::store, server::pack_sim_inventory_cell(1, 4, 5))));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && session.loot->grid.pages.front().items.size() == 1
                                            && session.inventory->grid.pages.front().items.empty(); }));
    const auto stored = session.loot->grid.pages.front().items.front();
    EXPECT_EQ(stored.item, spare);
    EXPECT_EQ(stored.column, 5);
    EXPECT_EQ(stored.row, 4);

    // Reorganize the chest without changing either player's backpack. The
    // observer stays on page zero and must see the dagger arrive and leave.
    const auto before_move = session.inventory->grid.context.sequence;
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::page, 0)));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && session.loot->grid.pages.front().selection.page == 0; }));
    const auto to_first = server::pack_loot_drag_cell(1, server::pack_sim_inventory_cell(0, 4, 5));
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::move, to_first)));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && observer.loot && session.loot->grid.pages.front().items.size() == 3
                                            && session.loot->grid.pages == observer.loot->grid.pages; }));
    const auto& items = observer.loot->grid.pages.front().items;
    const auto moved = std::ranges::find_if(items, [&](const auto& row) { return row.item == spare; });
    ASSERT_NE(moved, items.end());
    EXPECT_EQ(moved->column, 5);
    EXPECT_EQ(moved->row, 4);
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::page, 1)));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && session.loot->grid.pages.front().selection.page == 1; }));
    const auto to_second = server::pack_loot_drag_cell(0, server::pack_sim_inventory_cell(1, 4, 5));
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::move, to_second)));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && observer.loot && session.loot->grid.pages.front().items.size() == 1
                                            && observer.loot->grid.pages.front().items.size() == 2; }));
    EXPECT_EQ(session.inventory->grid.context.sequence, before_move);
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::take_all)));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.loot && observer.loot && observer.loot->grid.pages.front().items.empty()
                                            && session.loot->grid.pages.front().items.empty() && session.inventory->grid.pages.front().items.size() == 3; }));
    const auto& pack = session.inventory->summaries;
    const auto stack = std::ranges::find_if(pack, [](const auto& entry) { return entry.rows.back().value == "3"; });
    ASSERT_NE(stack, pack.end());
    const auto potion = stack->selection.object;
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::inspect_item, .target = potion, .param0 = -1, .param1 = 2}));
    ASSERT_NO_FATAL_FAILURE(until([&] { return session.item_inspection.request == 2; }));
    EXPECT_EQ(session.item_inspection.actions, server::item_action_use);
    const auto full_health = [&](const LivePlaySession& peer) {
        return std::ranges::any_of(peer.recent_events, [&](const auto& row) {
            return row.event.kind == server::SimEventKind::item_used && row.event.source == session.controlled_actor
                && row.event.value0 == 0;
        });
    };
    const auto before_use = session.inventory->grid.context.sequence;
    ASSERT_NO_FATAL_FAILURE(send({.kind = Kind::use_item, .target = potion}));
    ASSERT_NO_FATAL_FAILURE(until([&] { return full_health(session); }));
    EXPECT_FALSE(full_health(observer));
    EXPECT_EQ(session.inventory->grid.context.sequence, before_use);
    // A second Take All on the now-empty chest must produce neither a
    // rejection nor a replacement backpack. Wait for the subsequent close.
    const auto backpack_sequence = session.inventory->grid.context.sequence;
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::take_all)));
    ASSERT_NO_FATAL_FAILURE(send(transfer(Op::close)));
    ASSERT_NO_FATAL_FAILURE(until([&] { return !session.loot; }));
    EXPECT_EQ(session.inventory->grid.context.sequence, backpack_sequence);
    ASSERT_TRUE(observer.loot);
    ASSERT_EQ(session.open_containers.size(), 1u);
    EXPECT_EQ(session.open_containers.front(), chest);
    const LiveActionRequest leave{.kind = Kind::move_to, .point = ground};
    ASSERT_EQ(enqueue_live_actions(observer, {&leave, 1}).enqueued, 1u);
    ASSERT_NO_FATAL_FAILURE(until([&] { return !observer.loot && session.open_containers.empty() && observer.open_containers.empty(); }));
    disconnect_live(second, &observer);
    disconnect_live(conn, &session);
    server.stop();
}
#endif

TEST_F(LiveClientIntegrationTest, SingleAndTwoClientCoopOverLiveLocalServer)
{
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(server_exe, project_dir, root / "sessions", error,
        LocalServerOptions{
            .mode = server::RunMode::live_game,
            .seed = 42ULL,
            .max_players = 4,
        }))
        << error;

    const auto ready = wait_server_ready(server);
    ASSERT_TRUE(ready.has_value());
    ASSERT_NE(ready->port, 0u) << ready->message;

    // The entry area is ready before the server accepts players. Both joins
    // and subsequent movement must work with its on-disk bake unavailable.
    const auto entry_nav = project_dir / ".rollnw/cache/navigation/area-start.rnav";
    ASSERT_TRUE(std::filesystem::is_regular_file(entry_nav));
    std::filesystem::rename(entry_nav, root / "held-start.rnav");

    // Client 1 connects via host:port endpoint string.
    LivePlaySession session1;
    LiveConnection conn1;
    const std::string endpoint = "127.0.0.1:" + std::to_string(ready->port);
    ASSERT_TRUE(connect_live_endpoint(conn1, session1, endpoint, server::AccessToken{}, error)) << error;

    const auto c1_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
    while (std::chrono::steady_clock::now() < c1_deadline) {
        ASSERT_TRUE(pump_live_connection(conn1, session1, steady_seconds())) << conn1.diagnostic;
        if (conn1.phase == LiveConnectionPhase::ready
            && conn1.area_view_phase == LiveAreaViewPhase::ready
            && session1.active_journal.has_value()
            && find_live_actor(session1, session1.controlled_actor) != nullptr) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }

    ASSERT_EQ(conn1.phase, LiveConnectionPhase::ready) << conn1.diagnostic;
    ASSERT_EQ(conn1.area_view_phase, LiveAreaViewPhase::ready) << conn1.diagnostic;
    ASSERT_TRUE(session1.area_view.has_value());
    ASSERT_TRUE(session1.active_journal.has_value());
    EXPECT_EQ(session1.run_mode, server::RunMode::live_game);
    EXPECT_NE(session1.controlled_actor, ObjectHandle{});
    EXPECT_EQ(session1.area_view->view.area, session1.area_handle);
    EXPECT_EQ(session1.active_journal->actor, session1.controlled_actor);

    // Verify exact ObjectHandle parity between AreaViewSnapshot and RNSP actors.
    std::unordered_set<uint64_t> area_view_handles;
    area_view_handles.reserve(session1.area_view->view.objects.size());
    for (const auto& obj : session1.area_view->view.objects) {
        area_view_handles.insert(obj.object.to_ull());
    }
    EXPECT_TRUE(area_view_handles.contains(session1.controlled_actor.to_ull()));
    for (const auto& actor : session1.actors) {
        EXPECT_TRUE(area_view_handles.contains(actor.actor.to_ull()));
    }

    // Client 2 joins the same live server for 2-client co-op!
    LivePlaySession session2;
    LiveConnection conn2;
    ASSERT_TRUE(connect_live(conn2, session2, ready->port, server::AccessToken{}, error)) << error;

    const auto c2_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
    while (std::chrono::steady_clock::now() < c2_deadline) {
        ASSERT_TRUE(pump_live_connection(conn1, session1, steady_seconds())) << conn1.diagnostic;
        ASSERT_TRUE(pump_live_connection(conn2, session2, steady_seconds())) << conn2.diagnostic;
        if (conn2.phase == LiveConnectionPhase::ready
            && conn2.area_view_phase == LiveAreaViewPhase::ready
            && session2.active_journal.has_value()
            && find_live_actor(session2, session1.controlled_actor) != nullptr
            && find_live_actor(session2, session2.controlled_actor) != nullptr) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }

    ASSERT_EQ(conn2.phase, LiveConnectionPhase::ready) << conn2.diagnostic;
    ASSERT_EQ(conn2.area_view_phase, LiveAreaViewPhase::ready) << conn2.diagnostic;
    ASSERT_TRUE(session2.area_view.has_value());
    ASSERT_TRUE(session2.active_journal.has_value());
    EXPECT_NE(session2.controlled_actor, ObjectHandle{});
    EXPECT_NE(session2.controlled_actor, session1.controlled_actor);
    EXPECT_EQ(session2.area_view->view.area, session1.area_handle);

    const auto* c1_initial_on_c2 = find_live_actor(session2, session1.controlled_actor);
    ASSERT_NE(c1_initial_on_c2, nullptr);
    const glm::vec3 c1_start_pos = c1_initial_on_c2->current.position;

    // Client 1 drives movement via PreviewInputSample; Client 2 observes interpolated motion via RNSP.
    bool observed_motion = false;
    glm::vec3 c1_observed_pos = c1_start_pos;
    const auto move_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (std::chrono::steady_clock::now() < move_deadline) {
        PreviewInputSample input{};
        input.move_axis = {0.0f, 1.0f};
        enqueue_live_preview_inputs(session1, std::span{&input, 1});

        const double now_s = steady_seconds();
        ASSERT_TRUE(pump_live_connection(conn1, session1, now_s)) << conn1.diagnostic;
        ASSERT_TRUE(pump_live_connection(conn2, session2, now_s)) << conn2.diagnostic;

        const auto* c1_on_c2 = find_live_actor(session2, session1.controlled_actor);
        if (c1_on_c2 && c1_on_c2->has_previous) {
            std::vector<LiveActorRenderPose> poses(session2.actors.size());
            const double sample_time = 0.5 * (c1_on_c2->previous_time_s + c1_on_c2->current_time_s);
            const size_t count = sample_interpolated_live_poses(session2, sample_time, poses);
            for (size_t i = 0; i < count; ++i) {
                if (poses[i].actor == session1.controlled_actor) {
                    const glm::vec3 delta = poses[i].position - c1_start_pos;
                    const float dist_sq = delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
                    if (dist_sq > 0.05f * 0.05f) {
                        c1_observed_pos = poses[i].position;
                        observed_motion = true;
                        break;
                    }
                }
            }
        }
        if (observed_motion) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{15});
    }

    EXPECT_TRUE(observed_motion)
        << "Client 2 did not observe Client 1 interpolated movement (start="
        << c1_start_pos.x << "," << c1_start_pos.y << " last="
        << c1_observed_pos.x << "," << c1_observed_pos.y << ")";

    // Clean disconnect with zero hangs.
    disconnect_live(conn1, &session1);
    disconnect_live(conn2, &session2);
    EXPECT_EQ(conn1.phase, LiveConnectionPhase::disconnected);
    EXPECT_EQ(conn2.phase, LiveConnectionPhase::disconnected);
    EXPECT_EQ(session1.phase, LiveSessionPhase::disconnected);
    EXPECT_EQ(session2.phase, LiveSessionPhase::disconnected);

    server.stop();
    EXPECT_FALSE(server.active());

    std::ifstream log_in{server.log_path()};
    const std::string log_text((std::istreambuf_iterator<char>(log_in)), std::istreambuf_iterator<char>());
    EXPECT_FALSE(std::filesystem::exists(entry_nav));
    EXPECT_NE(log_text.find("Simulation host (live)"), std::string::npos) << log_text;
    EXPECT_NE(log_text.find("seed 42"), std::string::npos) << log_text;
}

TEST_F(LiveClientIntegrationTest, DmSessionHandshakePauseAndSameAreaTeleport)
{
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(server_exe, project_dir, root / "sessions_dm", error,
        LocalServerOptions{
            .mode = server::RunMode::live_game,
            .seed = 77ULL,
            .max_players = 4,
        }))
        << error;

    const auto ready = wait_server_ready(server);
    ASSERT_TRUE(ready.has_value());
    ASSERT_NE(ready->port, 0u) << ready->message;

    LivePlaySession session;
    LiveConnection conn;
    ASSERT_TRUE(connect_live(conn, session, ready->port, server::AccessToken{}, error,
        server::SimSessionRole::dm))
        << error;

    const auto ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
    while (std::chrono::steady_clock::now() < ready_deadline) {
        ASSERT_TRUE(pump_live_connection(conn, session, steady_seconds())) << conn.diagnostic;
        if (conn.phase == LiveConnectionPhase::ready
            && conn.area_view_phase == LiveAreaViewPhase::ready
            && session.area_view_ready
            && find_live_actor(session, session.controlled_actor) != nullptr) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }

    ASSERT_EQ(conn.phase, LiveConnectionPhase::ready) << conn.diagnostic;
    ASSERT_EQ(conn.area_view_phase, LiveAreaViewPhase::ready) << conn.diagnostic;
    ASSERT_TRUE(session.area_view_ready);
    EXPECT_EQ(session.role, server::SimSessionRole::dm);
    ASSERT_FALSE(session.dm_areas.empty());
    EXPECT_NE(session.current_area_slot, UINT32_MAX);
    EXPECT_FALSE(session.paused);

    // 1. Toggle pause on over live GNS and confirm session.paused flips true.
    ASSERT_EQ(enqueue_live_dm_set_paused(session, true).enqueued, 1u);
    const auto pause_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (std::chrono::steady_clock::now() < pause_deadline && !session.paused) {
        ASSERT_TRUE(pump_live_connection(conn, session, steady_seconds())) << conn.diagnostic;
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    ASSERT_TRUE(session.paused);

    // 2. Toggle pause off over live GNS and confirm session.paused flips false.
    ASSERT_EQ(enqueue_live_dm_set_paused(session, false).enqueued, 1u);
    const auto unpause_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (std::chrono::steady_clock::now() < unpause_deadline && session.paused) {
        ASSERT_TRUE(pump_live_connection(conn, session, steady_seconds())) << conn.diagnostic;
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    ASSERT_FALSE(session.paused);

    // 3. Same-area DM teleport (param0 = -1) and confirm interpolated position updates cleanly.
    const auto* initial_actor = find_live_actor(session, session.controlled_actor);
    ASSERT_NE(initial_actor, nullptr);
    const glm::vec3 start_pos = initial_actor->current.position;
    glm::vec3 target_pos = start_pos + glm::vec3{3.0f, 3.0f, 0.0f};
    if (session.area_view.has_value()) {
        for (const auto& obj : session.area_view->view.objects) {
            if (obj.object != session.controlled_actor) {
                const glm::vec3 diff = obj.position - start_pos;
                if (diff.x * diff.x + diff.y * diff.y > 4.0f) {
                    target_pos = obj.position;
                    break;
                }
            }
        }
    }

    ASSERT_EQ(enqueue_live_dm_jump_area(session, ObjectHandle{}, -1, target_pos, 0).enqueued, 1u);
    bool observed_teleport = false;
    glm::vec3 last_pos = start_pos;
    const auto tp_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (std::chrono::steady_clock::now() < tp_deadline) {
        const double now_s = steady_seconds();
        ASSERT_TRUE(pump_live_connection(conn, session, now_s)) << conn.diagnostic;
        std::vector<LiveActorRenderPose> poses(session.actors.size());
        const size_t count = sample_interpolated_live_poses(session, now_s, poses);
        for (size_t i = 0; i < count; ++i) {
            if (poses[i].actor == session.controlled_actor) {
                last_pos = poses[i].position;
                const glm::vec3 delta = last_pos - start_pos;
                if (delta.x * delta.x + delta.y * delta.y > 0.25f) {
                    observed_teleport = true;
                    break;
                }
            }
        }
        if (observed_teleport) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    EXPECT_TRUE(observed_teleport)
        << "DM same-area teleport did not update position (start="
        << start_pos.x << "," << start_pos.y << " target="
        << target_pos.x << "," << target_pos.y << " last="
        << last_pos.x << "," << last_pos.y << ")";

    // Direct uses the same player request over GNS, after the DM command
    // has produced a dead pose on the unreliable channel.
    const auto avatar = session.controlled_actor;
    const auto await_death_state = [&](bool dead) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        while (std::chrono::steady_clock::now() < deadline) {
            if (!pump_live_connection(conn, session, steady_seconds())) { return false; }
            if (find_live_actor(session, avatar) && live_controlled_actor_dead(session) == dead) { return true; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return false;
    };
    ASSERT_EQ(enqueue_live_dm_set_vitals(session, avatar, 0).enqueued, 1u);
    ASSERT_TRUE(await_death_state(true)) << conn.diagnostic;
    const LiveActionRequest respawn{.kind = server::SimCommandKind::respawn};
    ASSERT_EQ(enqueue_live_actions(session, {&respawn, 1}).enqueued, 1u);
    ASSERT_TRUE(await_death_state(false)) << conn.diagnostic;
    EXPECT_EQ(session.controlled_actor, avatar);
    const auto& restored = find_live_actor(session, avatar)->current;
    EXPECT_GT(restored.hp_current, 0);
    EXPECT_EQ(restored.hp_current, restored.hp_max);
    EXPECT_EQ(session.respawn, LiveRespawnState::ready);

    disconnect_live(conn, &session);
    server.stop();
    EXPECT_FALSE(server.active());
}

#endif

} // namespace
} // namespace nw::toolset
