#include <gtest/gtest.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/runtime.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {
using namespace nw::server;

nw::ObjectHandle make_handle(uint32_t id, nw::ObjectType type, uint16_t version = 1) noexcept
{
    nw::ObjectHandle h{};
    h.id = static_cast<nw::ObjectID>(id);
    h.type = type;
    h.version = version;
    return h;
}

TEST(SimProtocol, RoundTripsCommandsPoseFramesAndEvents)
{
    SimCommandPacket pkt;
    pkt.world = 777;
    pkt.commands = {
        SimCommand{
            .sequence = 42,
            .actor = make_handle(10, nw::ObjectType::creature, 2),
            .target = {},
            .point = {0.5f, -0.25f, 0.75f},
            .param0 = 0,
            .param1 = 0,
            .param2 = 0,
            .kind = SimCommandKind::move_axis,
            .flags = 0,
        },
        SimCommand{
            .sequence = 43,
            .actor = make_handle(10, nw::ObjectType::creature, 2),
            .target = make_handle(20, nw::ObjectType::creature, 1),
            .point = {12.5f, 9.25f, 0.0f},
            .param0 = 1,                // domain_spell
            .param1 = 97,               // magic missile
            .param2 = (300 << 16) | 10, // source=10, aoe=300cm
            .kind = SimCommandKind::use_ability,
            .flags = sim_command_flag_has_point | sim_command_flag_hostile,
        },
    };

    std::string wire_pkt;
    std::string error;
    ASSERT_TRUE(encode_sim_commands({&pkt, 1}, {&wire_pkt, 1}, error)) << error;

    std::string_view pkt_view{wire_pkt};
    SimCommandPacket decoded_pkt{};
    ASSERT_TRUE(decode_sim_commands({&pkt_view, 1}, {&decoded_pkt, 1}, error)) << error;
    EXPECT_EQ(decoded_pkt.world, pkt.world);
    ASSERT_EQ(decoded_pkt.commands.size(), pkt.commands.size());
    for (size_t i = 0; i < pkt.commands.size(); ++i) {
        EXPECT_EQ(decoded_pkt.commands[i], pkt.commands[i]);
    }

    // Pose frame round-trip
    SimPoseFrame frame;
    frame.world = 777;
    frame.tick = 180;
    frame.area = make_handle(5, nw::ObjectType::area, 1);
    frame.flags = sim_pose_frame_flag_baseline;
    frame.actors = {
        SimPoseWireRow{
            .actor = make_handle(10, nw::ObjectType::creature, 2),
            .position = {3.5f, 4.25f, 0.125f},
            .yaw = 1.25f,
            .speed = 4.0f,
            .locomotion = 1,
            .pose_flags = pose_flag_grounded | pose_flag_moving,
            .action_kind = 1,
            .action_phase = 2,
            .hp_current = 24,
            .hp_max = 30,
        },
    };
    frame.removed = {make_handle(99, nw::ObjectType::creature, 1)};

    std::string wire_frame;
    ASSERT_TRUE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error)) << error;
    SimPoseFrame decoded_frame;
    std::string_view frame_view{wire_frame};
    ASSERT_TRUE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error)) << error;
    EXPECT_EQ(decoded_frame, frame);

    // Event batch round-trip
    SimEventBatch batch;
    batch.world = 777;
    batch.tick = 181;
    batch.area = make_handle(5, nw::ObjectType::area, 1);
    batch.events = {
        SimEventRow{
            .source = make_handle(10, nw::ObjectType::creature, 2),
            .target = make_handle(20, nw::ObjectType::creature, 1),
            .point = {1.0f, 2.0f, 0.0f},
            .value0 = 14,
            .value1 = 1,
            .value2 = 0,
            .kind = SimEventKind::attack_resolved,
            .status = 0,
            .flags = 1,
        },
        SimEventRow{
            .source = make_handle(20, nw::ObjectType::creature, 1),
            .target = {},
            .point = {},
            .value0 = 7,
            .value1 = 3,
            .value2 = 0,
            .kind = SimEventKind::propset_dirty,
            .status = 0,
            .flags = 0,
        },
    };
    std::string wire_events;
    ASSERT_TRUE(encode_sim_event_batches({&batch, 1}, {&wire_events, 1}, error)) << error;
    SimEventBatch decoded_events;
    std::string_view events_view{wire_events};
    ASSERT_TRUE(decode_sim_event_batches({&events_view, 1}, {&decoded_events, 1}, error)) << error;
    EXPECT_EQ(decoded_events, batch);

    // Inventory cell pack/unpack round-trip
    const int32_t packed = pack_sim_inventory_cell(2, 4, 7);
    int32_t page = 0, row = 0, col = 0;
    unpack_sim_inventory_cell(packed, page, row, col);
    EXPECT_EQ(page, 2);
    EXPECT_EQ(row, 4);
    EXPECT_EQ(col, 7);
    unpack_sim_inventory_cell(-1, page, row, col);
    EXPECT_EQ(page, -1);
    EXPECT_EQ(row, -1);
    EXPECT_EQ(col, -1);
}

TEST(SimProtocol, RejectsMalformedOutOfRangeAndTrailingBytesAtomically)
{
    SimCommandPacket valid;
    valid.world = 1;
    valid.commands = {
        SimCommand{
            .sequence = 1,
            .actor = make_handle(1, nw::ObjectType::creature),
            .point = {1.0f, 2.0f, 0.0f},
            .kind = SimCommandKind::move_to,
        },
    };
    std::string wire;
    std::string error;
    ASSERT_TRUE(encode_sim_commands({&valid, 1}, {&wire, 1}, error)) << error;

    // NaN command fails encode atomically without mutating output.
    SimCommandPacket nan_pkt = valid;
    nan_pkt.commands[0].point.x = std::numeric_limits<float>::quiet_NaN();
    std::string untouched = "keep";
    EXPECT_FALSE(encode_sim_commands({&nan_pkt, 1}, {&untouched, 1}, error));
    EXPECT_EQ(untouched, "keep");

    // Empty command batch rejected.
    SimCommandPacket empty_pkt{.world = 1};
    EXPECT_FALSE(encode_sim_commands({&empty_pkt, 1}, {&untouched, 1}, error));
    EXPECT_EQ(untouched, "keep");

    // Trailing byte rejected without mutating output.
    std::string trailing = wire;
    trailing.push_back('\x00');
    SimCommandPacket out_pkt{};
    out_pkt.world = 999;
    std::string_view bad_view{trailing};
    EXPECT_FALSE(decode_sim_commands({&bad_view, 1}, {&out_pkt, 1}, error));
    EXPECT_EQ(out_pkt.world, 999u);

    // Wrong magic rejected.
    std::string bad_magic = wire;
    bad_magic[0] = 'X';
    bad_view = bad_magic;
    EXPECT_FALSE(decode_sim_commands({&bad_view, 1}, {&out_pkt, 1}, error));
    EXPECT_EQ(out_pkt.world, 999u);

    // Wrong version rejected.
    std::string bad_ver = wire;
    bad_ver[4] = 99;
    bad_view = bad_ver;
    EXPECT_FALSE(decode_sim_commands({&bad_view, 1}, {&out_pkt, 1}, error));

    // Pose frame exceeding sim_pose_frame_actor_limit rejected.
    SimPoseFrame huge;
    huge.world = 1;
    huge.actors.resize(sim_pose_frame_actor_limit + 1);
    std::string pose_wire = "untouched";
    EXPECT_FALSE(encode_sim_pose_frames({&huge, 1}, {&pose_wire, 1}, error));
    EXPECT_EQ(pose_wire, "untouched");

    // Event batch exceeding sim_event_batch_limit rejected.
    SimEventBatch huge_ev;
    huge_ev.world = 1;
    huge_ev.events.resize(sim_event_batch_limit + 1);
    std::string ev_wire = "untouched";
    EXPECT_FALSE(encode_sim_event_batches({&huge_ev, 1}, {&ev_wire, 1}, error));
    EXPECT_EQ(ev_wire, "untouched");
}

TEST(SimProtocol, MeasureSixtyFourActorsTwentyHzLaneABandwidth)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 505, 4));

    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x6464ULL, 0));
    rt.aoi_radius = 60.0f;

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));
    ASSERT_EQ(area_status, Status::ok);

    constexpr size_t actor_count = 64;
    std::vector<SimActorSpawn> spawns(actor_count);
    std::vector<uint32_t> indices(actor_count);
    std::vector<Status> statuses(actor_count);
    for (size_t i = 0; i < actor_count; ++i) {
        spawns[i] = SimActorSpawn{
            .area = area_id,
            .actor = make_handle(static_cast<uint32_t>(100 + i), nw::ObjectType::creature),
            .position = {static_cast<float>(i % 8) * 2.0f, static_cast<float>(i / 8) * 2.0f, 0.0f},
            .yaw = 0.0f,
        };
    }
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));
    for (const auto s : statuses) {
        ASSERT_EQ(s, Status::ok);
    }

    const SimSessionControlRequest bind_req{
        .session_index = 0,
        .area = area_id,
        .actor = spawns[0].actor,
    };
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));
    ASSERT_EQ(bind_status, Status::ok);

    auto* area = find_sim_area(rt.world, area_id);
    ASSERT_NE(area, nullptr);

    constexpr size_t frames_per_second = 20;
    size_t total_bytes = 0;
    size_t first_frame_bytes = 0;
    std::array<uint32_t, 1> sessions{0};
    std::array<SimPoseFrame, 1> frames{};
    std::array<uint8_t, 1> has_frame{};
    std::array<std::string, 1> wires{};
    std::string error;

    const auto start = std::chrono::steady_clock::now();
    for (size_t f = 0; f < frames_per_second; ++f) {
        rt.world.clock.current_tick = (f + 1) * sim_pose_replication_stride;
        for (uint32_t i = 0; i < actor_count; ++i) {
            area->poses[i].position.x += 0.05f;
            area->poses[i].speed = 3.0f;
            area->poses[i].flags |= pose_flag_moving;
            mark_sim_actor_pose_dirty(*area, i);
        }
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
        ASSERT_EQ(has_frame[0], 1u);
        ASSERT_EQ(frames[0].actors.size(), actor_count);
        ASSERT_TRUE(encode_sim_pose_frames(frames, wires, error)) << error;
        if (f == 0) {
            first_frame_bytes = wires[0].size();
        }
        total_bytes += wires[0].size();
    }
    const auto end = std::chrono::steady_clock::now();
    const double total_us = std::chrono::duration<double, std::micro>(end - start).count();
    const double us_per_frame = total_us / static_cast<double>(frames_per_second);

    // Falsification criterion from server-simulation-plan.md: <= 256 KiB/peer/s.
    constexpr size_t max_bytes_per_peer_per_sec = 256u * 1024u;
    EXPECT_LT(total_bytes, max_bytes_per_peer_per_sec);

    std::cout << "[MEASURE] Lane A 64 moving actors @ 20 Hz: "
              << first_frame_bytes << " B/frame, "
              << total_bytes << " B/s/peer ("
              << (static_cast<double>(total_bytes) / 1024.0) << " KiB/s), "
              << us_per_frame << " us/frame collect+encode\n";
}

TEST(SimPropsetDirty, TracksScalarHeapAndInlineValueTypeStructMutations)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    auto& runtime = nw::kernel::runtime();
    ASSERT_NE(runtime.propsets_, nullptr);

    ASSERT_NE(runtime.load_module_from_source("test.propset_dirty_audit", R"(
import core.array as Arr;

[[value_type]]
type InlineStats {
    a: int;
    b: int;
};

[[propset(Creature)]]
type AuditProps {
    scalar_val: int;
    inline_val: InlineStats;
    items: array!(int);
};

fn mutate_scalar(c: Creature): int {
    var p = get_propset!(AuditProps)(c);
    p.scalar_val = 42;
    return p.scalar_val;
}

fn mutate_inline_struct(c: Creature): int {
    var p = get_propset!(AuditProps)(c);
    p.inline_val = InlineStats { a = 7, b = 9 };
    return 16;
}

fn mutate_array_field(c: Creature): int {
    var p = get_propset!(AuditProps)(c);
    Arr.push(p.items, 10);
    Arr.push(p.items, 20);
    return Arr.len(p.items);
}
)"),
        nullptr);

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    runtime.propsets_->clear_dirty_propsets();
    std::vector<nw::smalls::PropsetDirtyEntry> drained;

    // 1. Scalar write sets bit 0 and drains once.
    {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_object(creature->handle()));
        auto res = runtime.execute_script("test.propset_dirty_audit", "mutate_scalar", args);
        ASSERT_TRUE(res.ok()) << res.error_message;
        EXPECT_EQ(res.value.data.ival, 42);

        runtime.propsets_->drain_dirty_propsets(drained);
        ASSERT_EQ(drained.size(), 1u);
        EXPECT_EQ(drained[0].owner, creature->handle());
        EXPECT_NE(drained[0].dirty_bits & 1ULL, 0ULL);

        // Second drain is empty.
        runtime.propsets_->drain_dirty_propsets(drained);
        EXPECT_TRUE(drained.empty());
    }

    // 2. Inline [[value_type]] whole-struct assignment (FIELDSETH_OFF_R) sets bit 1.
    {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_object(creature->handle()));
        auto res = runtime.execute_script("test.propset_dirty_audit", "mutate_inline_struct", args);
        ASSERT_TRUE(res.ok()) << res.error_message;
        EXPECT_EQ(res.value.data.ival, 16);

        runtime.propsets_->drain_dirty_propsets(drained);
        ASSERT_EQ(drained.size(), 1u);
        EXPECT_EQ(drained[0].owner, creature->handle());
        EXPECT_NE(drained[0].dirty_bits & (1ULL << 1), 0ULL);
    }

    // 3. Heap array field write sets bit 2.
    {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_object(creature->handle()));
        auto res = runtime.execute_script("test.propset_dirty_audit", "mutate_array_field", args);
        ASSERT_TRUE(res.ok()) << res.error_message;
        EXPECT_EQ(res.value.data.ival, 2);

        runtime.propsets_->drain_dirty_propsets(drained);
        ASSERT_EQ(drained.size(), 1u);
        EXPECT_EQ(drained[0].owner, creature->handle());
        EXPECT_NE(drained[0].dirty_bits & (1ULL << 2), 0ULL);
    }
}

TEST(SimAdmission, RejectsUnauthorizedForgedStaleMalformedOverflowAndPausedCommands)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 888, 2));

    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x1111ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    const std::array<SimActorSpawn, 2> spawns{
        SimActorSpawn{.area = area_id, .actor = make_handle(10, nw::ObjectType::creature), .position = {2.0f, 2.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = make_handle(11, nw::ObjectType::creature), .position = {5.0f, 2.0f, 0.0f}},
    };
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, spawn_statuses));

    // Bind session 0 to actor 10; leave session 1 unbound!
    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = spawns[0].actor};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));
    ASSERT_EQ(bind_status, Status::ok);

    const auto hash_before = compute_sim_world_hash(rt.world);

    // 1. Unauthorized (session 1 has no controlled actor)
    {
        SimCommand cmd{
            .sequence = 1,
            .actor = spawns[1].actor,
            .point = {6.0f, 2.0f, 0.0f},
            .kind = SimCommandKind::move_to,
        };
        Status res{};
        SimCommandAdmissionStats stats{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 1, {&cmd, 1}, {&res, 1}, &stats));
        EXPECT_EQ(res, Status::forbidden);
        EXPECT_EQ(stats.rejected_unauthorized, 1u);
    }

    // 2. Forged actor (session 0 tries to control actor 11)
    {
        SimCommand cmd{
            .sequence = 1,
            .actor = spawns[1].actor,
            .point = {6.0f, 2.0f, 0.0f},
            .kind = SimCommandKind::move_to,
        };
        Status res{};
        SimCommandAdmissionStats stats{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&cmd, 1}, {&res, 1}, &stats));
        EXPECT_EQ(res, Status::forbidden);
        EXPECT_EQ(stats.rejected_unauthorized, 1u);
    }

    // 3. Malformed (NaN destination)
    {
        SimCommand cmd{
            .sequence = 1,
            .actor = spawns[0].actor,
            .point = {std::numeric_limits<float>::quiet_NaN(), 2.0f, 0.0f},
            .kind = SimCommandKind::move_to,
        };
        Status res{};
        SimCommandAdmissionStats stats{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&cmd, 1}, {&res, 1}, &stats));
        EXPECT_EQ(res, Status::invalid_input);
        EXPECT_EQ(stats.rejected_invalid, 1u);
    }

    // 4. Paused world rejects gameplay commands and step_sim_world returns false without mutation
    {
        ASSERT_TRUE(set_sim_clock_paused(rt.world.clock, true, 1000));
        SimCommand cmd{
            .sequence = 1,
            .actor = spawns[0].actor,
            .point = {3.0f, 2.0f, 0.0f},
            .kind = SimCommandKind::move_to,
        };
        Status res{};
        SimCommandAdmissionStats stats{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&cmd, 1}, {&res, 1}, &stats));
        EXPECT_EQ(res, Status::rejected);
        EXPECT_EQ(stats.rejected_paused, 1u);

        SimTickStats tick_stats{};
        EXPECT_FALSE(step_sim_world(rt, tick_stats));
        ASSERT_TRUE(set_sim_clock_paused(rt.world.clock, false, 2000));
    }

    // Verify zero simulation mutation across all rejections and explicit rejection events emitted.
    EXPECT_EQ(compute_sim_world_hash(rt.world), hash_before);
    EXPECT_GE(rt.peer_events[0].size(), 3u);
    EXPECT_GE(rt.peer_events[1].size(), 1u);
    for (const auto& ev : rt.peer_events[0]) {
        EXPECT_EQ(ev.kind, SimEventKind::command_rejected);
    }
    clear_sim_tick_events(rt);

    // 5. Stale sequence & queue overflow (> sim_peer_command_queue_limit = 16)
    std::vector<SimCommand> burst;
    for (uint32_t seq = 1; seq <= sim_peer_command_queue_limit + 2; ++seq) {
        burst.push_back(SimCommand{
            .sequence = seq,
            .actor = spawns[0].actor,
            .kind = SimCommandKind::cancel_action,
        });
    }
    std::vector<Status> burst_res(burst.size());
    SimCommandAdmissionStats burst_stats{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, burst, burst_res, &burst_stats));
    EXPECT_EQ(burst_stats.admitted, sim_peer_command_queue_limit);
    EXPECT_EQ(burst_stats.rejected_overflow, 2u);
    EXPECT_EQ(burst_res[sim_peer_command_queue_limit], Status::capacity);

    // Replaying sequence 1 is rejected as stale.
    SimCommand stale{
        .sequence = 1,
        .actor = spawns[0].actor,
        .kind = SimCommandKind::cancel_action,
    };
    Status stale_res{};
    SimCommandAdmissionStats stale_stats{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&stale, 1}, {&stale_res, 1}, &stale_stats));
    EXPECT_EQ(stale_res, Status::expired_sequence);
    EXPECT_EQ(stale_stats.rejected_stale, 1u);
}

TEST(SimAdmission, CoalescesMoveAxisToLatestWithoutBacklog)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 889, 1));

    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x2222ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    const SimActorSpawn spawn{.area = area_id, .actor = make_handle(10, nw::ObjectType::creature)};
    uint32_t idx{};
    Status sp_status{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, {&spawn, 1}, {&idx, 1}, {&sp_status, 1}));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = spawn.actor};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    std::vector<SimCommand> moves;
    for (uint32_t i = 1; i <= 10; ++i) {
        moves.push_back(SimCommand{
            .sequence = i,
            .actor = spawn.actor,
            .point = {0.0f, static_cast<float>(i) * 0.1f, 0.0f},
            .kind = SimCommandKind::move_axis,
        });
    }
    std::vector<Status> results(moves.size());
    SimCommandAdmissionStats stats{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, moves, results, &stats));
    EXPECT_EQ(stats.admitted, 10u);
    EXPECT_EQ(stats.coalesced_moves, 9u);
    EXPECT_TRUE(rt.sessions[0].pending_commands.empty());
    EXPECT_TRUE(rt.sessions[0].has_coalesced_move_axis);
    EXPECT_FLOAT_EQ(rt.sessions[0].coalesced_move_axis.point.y, 1.0f);
    EXPECT_EQ(rt.sessions[0].coalesced_move_axis.sequence, 10u);
}

} // namespace
