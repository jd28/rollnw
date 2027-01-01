#include "test_kernel_restore.hpp"

#include <gtest/gtest.h>

#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/rules/combat_scheduler.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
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
    EXPECT_EQ(wire_frame[4], 1);
    const size_t unscaled_bytes = wire_frame.size();
    frame.actors[0].scale = {0.75f, 2.0f, 1.25f};
    ASSERT_TRUE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error)) << error;
    EXPECT_EQ(wire_frame[4], 2);
    EXPECT_EQ(wire_frame.size(), unscaled_bytes + 12);
    frame_view = wire_frame;
    ASSERT_TRUE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error)) << error;
    EXPECT_EQ(decoded_frame, frame);
    frame.actors[0].item_pose = nw::gameplay::drink_pose_start + 17;
    ASSERT_TRUE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error)) << error;
    EXPECT_EQ(wire_frame[4], 4);
    frame_view = wire_frame;
    ASSERT_TRUE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error)) << error;
    EXPECT_EQ(decoded_frame, frame);
    wire_frame[4] = 3;
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    frame.actors[0].item_pose = (1u << 14) | 17;
    ASSERT_TRUE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error)) << error;
    EXPECT_EQ(wire_frame[4], 3);
    frame_view = wire_frame;
    ASSERT_TRUE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error)) << error;
    EXPECT_EQ(decoded_frame, frame);
    wire_frame[4] = 2; // A legacy frame must keep the reserved field zero.
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    EXPECT_EQ(decoded_frame, frame);
    wire_frame[4] = 3;
    // Zero the Z scale before the final removed handle. Reject atomically.
    std::fill_n(wire_frame.end() - 12, 4, char{});
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    EXPECT_EQ(decoded_frame, frame);
    auto& cast = frame.actors[0];
    cast.item_pose = 0;
    cast.action_kind = static_cast<uint8_t>(nw::gameplay::ActionKind::use_ability);
    cast.action_phase = static_cast<uint8_t>(nw::gameplay::ActionPhase::casting);
    cast.cast = {.ability = 107, .elapsed_ticks = 97, .duration_ticks = 150};
    ASSERT_TRUE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error)) << error;
    EXPECT_EQ(wire_frame[4], 5);
    EXPECT_EQ(wire_frame.size(), unscaled_bytes + 12 + 13);
    frame_view = wire_frame;
    ASSERT_TRUE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error)) << error;
    EXPECT_EQ(decoded_frame, frame);
    wire_frame[wire_frame.size() - 8 - 13] = 4; // Invalid ability domain.
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    EXPECT_EQ(decoded_frame, frame);
    cast.cast.elapsed_ticks = 150;
    EXPECT_FALSE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error));
    cast.cast.elapsed_ticks = 97;
    frame.effect_visuals = {{cast.actor, 16}, {make_handle(20, nw::ObjectType::creature), 42}};
    ASSERT_TRUE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error)) << error;
    EXPECT_EQ(wire_frame[4], 6);
    EXPECT_EQ(wire_frame.size(), unscaled_bytes + 12 + 13 + 2 + 2 * 12);
    frame_view = wire_frame;
    ASSERT_TRUE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error)) << error;
    EXPECT_EQ(decoded_frame, frame);
    frame_view.remove_suffix(1);
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    frame_view = wire_frame;
    std::fill_n(wire_frame.end() - 4, 4, char(0xff));
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    EXPECT_EQ(decoded_frame, frame);
    frame.effect_visuals[1] = frame.effect_visuals[0];
    EXPECT_FALSE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error));
    frame.effect_visuals.resize(nw::effect_visual_limit + 1);
    EXPECT_FALSE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error));
    frame.effect_visuals.clear();
    frame.active_spells = {{102, 99}, {58, 1}};
    ASSERT_TRUE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error)) << error;
    EXPECT_EQ(wire_frame[4], 7);
    EXPECT_EQ(wire_frame.size(), unscaled_bytes + 12 + 13 + 2 + 1 + 2 * 5);
    frame_view = wire_frame;
    ASSERT_TRUE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error)) << error;
    EXPECT_EQ(decoded_frame, frame);
    frame_view.remove_suffix(1);
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    frame_view = wire_frame;
    wire_frame.back() = 0;
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    wire_frame.back() = 101;
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    wire_frame.back() = 1;
    wire_frame[wire_frame.size() - 5] = 102;
    EXPECT_FALSE(decode_sim_pose_frames({&frame_view, 1}, {&decoded_frame, 1}, error));
    EXPECT_EQ(decoded_frame, frame);
    frame.active_spells.back().spell = -1;
    EXPECT_FALSE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error));
    frame.active_spells.back().spell = 102;
    EXPECT_FALSE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error));
    frame.active_spells.resize(nw::active_spell_limit + 1);
    EXPECT_FALSE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error));
    frame.active_spells.clear();
    frame.actors[0].scale.x = -1;
    EXPECT_FALSE(encode_sim_pose_frames({&frame, 1}, {&wire_frame, 1}, error));

    // Event batch round-trip
    SimEventBatch batch;
    batch.world = 777;
    batch.tick = 181;
    batch.area = make_handle(5, nw::ObjectType::area, 1);
    batch.events = {
        SimEventRow{
            .source = make_handle(10, nw::ObjectType::creature, 2),
            .target = make_handle(20, nw::ObjectType::creature, 1),
            .value0 = 30,
            .kind = SimEventKind::attack_windup,
        },
        SimEventRow{
            .source = make_handle(10, nw::ObjectType::creature, 2),
            .kind = SimEventKind::attack_windup,
        },
        SimEventRow{
            .source = make_handle(10, nw::ObjectType::creature, 2),
            .target = make_handle(20, nw::ObjectType::creature, 1),
            .point = {1.0f, 2.0f, 0.0f},
            .value0 = 14,
            .value1 = 1,
            .value2 = 0,
            .kind = SimEventKind::attack_resolved,
            .status = 0,
            .flags = 30u << 8,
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

    frames[0].actors[0].scale = glm::vec3{2};
    ASSERT_TRUE(encode_sim_pose_frames(frames, wires, error)) << error;
    EXPECT_EQ(wires[0].size(), first_frame_bytes + 12 * actor_count);
    EXPECT_LT(wires[0].size() * frames_per_second, max_bytes_per_peer_per_sec);
    frames[0].actors[0].scale = glm::vec3{1};
    frames[0].active_spells = {{102, 100}};
    ASSERT_TRUE(encode_sim_pose_frames(frames, wires, error)) << error;
    EXPECT_EQ(wires[0].size(), first_frame_bytes + 12 * actor_count + 8);
    EXPECT_LT(wires[0].size() * frames_per_second, max_bytes_per_peer_per_sec);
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

TEST(SimBootstrap, PopulatesModuleAreasNavActorsAndBindsReleasesSessions)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);

    // Also append a synthetic area with zero tiles to verify explicit graceful no-nav handling.
    auto* empty_area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(empty_area, nullptr);
    empty_area->width = 0;
    empty_area->height = 0;
    ASSERT_TRUE(mod->instantiate());
    ASSERT_TRUE(mod->areas.is<nw::Vector<nw::Area*>>());
    mod->areas.as<nw::Vector<nw::Area*>>().push_back(empty_area);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 901, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x3333ULL, 0));

    std::string diagnostic;
    SimModuleBootstrapStats stats{};
    ASSERT_TRUE(populate_sim_runtime_from_module(rt, *mod, diagnostic, &stats)) << diagnostic;
    EXPECT_GE(stats.areas_registered, 2u);
    EXPECT_GE(stats.areas_with_nav, 1u);
    EXPECT_LT(stats.areas_with_nav, stats.areas_registered);
    EXPECT_NE(rt.entry_area.slot, sim_invalid_slot);

    // Verify the zero-tile area registered cleanly without navmesh initialization.
    uint32_t empty_area_slot = sim_invalid_slot;
    for (uint32_t slot = 0; slot < rt.world.areas.size(); ++slot) {
        if (rt.world.areas[slot].occupied && rt.world.areas[slot].area_handle == empty_area->handle()) {
            empty_area_slot = slot;
            break;
        }
    }
    ASSERT_NE(empty_area_slot, sim_invalid_slot);
    EXPECT_FALSE(rt.area_nav[empty_area_slot].initialized);

    auto* entry_sim_area = find_sim_area(rt.world, rt.entry_area);
    ASSERT_NE(entry_sim_area, nullptr);
    const size_t authored_count = entry_sim_area->actor_handles.size();

    // Join binds session 0 to a freshly spawned player-controllable actor in entry_area.
    nw::ObjectHandle bound_actor{};
    AreaInstanceId bound_area{};
    ASSERT_TRUE(bind_sim_session_on_join(rt, 0, bound_actor, bound_area, diagnostic)) << diagnostic;
    EXPECT_NE(bound_actor.id, nw::object_invalid);
    EXPECT_EQ(bound_area, rt.entry_area);
    EXPECT_TRUE(rt.sessions[0].owns_spawned_actor);
    EXPECT_TRUE(rt.sessions[0].needs_pose_baseline);
    EXPECT_EQ(entry_sim_area->actor_handles.size(), authored_count + 1u);

    // Admitting a gameplay command from the joined session succeeds (no longer unbound-rejected).
    SimCommand move_cmd{
        .sequence = 1,
        .actor = bound_actor,
        .point = {0.0f, 1.0f, 0.0f},
        .kind = SimCommandKind::move_axis,
    };
    Status cmd_status{};
    SimCommandAdmissionStats admit_stats{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&move_cmd, 1}, {&cmd_status, 1}, &admit_stats));
    EXPECT_EQ(cmd_status, Status::ok);
    EXPECT_EQ(admit_stats.admitted, 1u);

    ++rt.world.clock.current_tick;
    SimTickStats tick_stats{};
    ASSERT_TRUE(step_sim_world(rt, tick_stats));

    // Disconnect cleanly despawns & destroys the session-owned actor while preserving authored actors.
    release_sim_session_on_disconnect(rt, 0);
    EXPECT_FALSE(rt.sessions[0].owns_spawned_actor);
    EXPECT_EQ(rt.world.session_controls[0].actor.id, nw::object_invalid);
    EXPECT_EQ(entry_sim_area->actor_handles.size(), authored_count);
    EXPECT_FALSE(nw::kernel::objects().valid(bound_actor));
}

TEST(SimReplication, ForceBaselineForcesBaselineFlagAndFullActorSet)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 902, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x4444ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    const std::array<SimActorSpawn, 4> spawns{
        SimActorSpawn{.area = area_id, .actor = make_handle(100, nw::ObjectType::creature), .position = {1.0f, 1.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = make_handle(101, nw::ObjectType::creature), .position = {2.0f, 1.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = make_handle(102, nw::ObjectType::creature), .position = {3.0f, 1.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = make_handle(103, nw::ObjectType::creature), .position = {4.0f, 1.0f, 0.0f}},
    };
    std::array<uint32_t, 4> indices{};
    std::array<Status, 4> statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = spawns[0].actor};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    const std::array<uint32_t, 1> sessions{0};
    std::array<SimPoseFrame, 1> frames{};
    std::array<uint8_t, 1> has_frame{};

    // Tick 1: initial baseline delivered.
    rt.world.clock.current_tick = 1;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
    ASSERT_EQ(has_frame[0], 1u);
    EXPECT_NE(frames[0].flags & sim_pose_frame_flag_baseline, 0u);
    EXPECT_EQ(frames[0].actors.size(), 4u);
    EXPECT_FALSE(rt.sessions[0].needs_pose_baseline);

    // Tick 2 (non-cadence): force_all=false emits nothing; force_all=true MUST force baseline flag + full actor set.
    rt.world.clock.current_tick = 2;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
    EXPECT_EQ(has_frame[0], 0u);

    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, true));
    ASSERT_EQ(has_frame[0], 1u);
    EXPECT_NE(frames[0].flags & sim_pose_frame_flag_baseline, 0u);
    EXPECT_EQ(frames[0].actors.size(), 4u);
}

TEST(SimReplication, StationaryAttachmentsReachLatePeersAndLeaveWithTheActor)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();
    auto& objects = nw::kernel::objects();
    auto* caster = objects.make<nw::Creature>();
    auto* observer = objects.make<nw::Creature>();
    ASSERT_TRUE(caster && observer);
    World world;
    ASSERT_TRUE(initialize_world(world, 903, 2));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world, RunMode::live_game, 1, 0));
    rt.pose_keyframe_slice = 0;
    rt.pose_publish_stride = 1;
    rt.aoi_radius = 10.f;
    const SimAreaRegistration registration{.area_handle = make_handle(2, nw::ObjectType::area)};
    AreaInstanceId area{};
    Status status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&registration, 1}, {&area, 1}, {&status, 1}));
    const std::array spawns{
        SimActorSpawn{.area = area, .actor = caster->handle(), .position = {1, 1, 0}},
        SimActorSpawn{.area = area, .actor = observer->handle(), .position = {2, 1, 0}},
    };
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));
    const std::array binds{
        SimSessionControlRequest{.session_index = 0, .area = area, .actor = caster->handle()},
        SimSessionControlRequest{.session_index = 1, .area = area, .actor = observer->handle()},
    };
    ASSERT_TRUE(bind_sim_sessions(rt.world, binds, statuses));
    const std::array<uint32_t, 2> peers{0, 1};
    std::array<SimPoseFrame, 2> frames;
    std::array<uint8_t, 2> sent{};
    ASSERT_TRUE(collect_sim_pose_frames(rt, std::span{peers}.first(1), std::span{frames}.first(1), std::span{sent}.first(1)));
    auto& effects = nw::kernel::effects();
    auto* first = effects.create(nw::EffectType::make(48));
    auto* second = effects.create(nw::EffectType::make(48));
    ASSERT_TRUE(first && second);
    first->handle().spell_id = nw::Spell::make(102);
    first->duration = 18.f;
    for (auto* effect : {first, second}) {
        effect->handle().visual = 16;
        ASSERT_TRUE(effects.apply_to(caster, effect));
    }
    const auto publish = [&] {
        ++rt.world.clock.current_tick;
        ASSERT_TRUE(collect_sim_pose_frames(rt, peers, frames, sent));
        EXPECT_TRUE(sent[0] && sent[1]);
    };
    const std::vector<nw::EffectVisual> expected{{caster->handle(), 16}};
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_TRUE(frames[0].actors.empty());
    EXPECT_NE(frames[1].flags & sim_pose_frame_flag_baseline, 0u);
    for (const auto& frame : frames) {
        EXPECT_EQ(frame.effect_visuals, expected);
    }
    EXPECT_EQ(frames[0].active_spells, (std::vector<nw::ActiveSpell>{{102, 100}}));
    EXPECT_TRUE(frames[1].active_spells.empty());
    nw::kernel::events().advance(540);
    ASSERT_TRUE(collect_sim_pose_frames(rt, peers, frames, sent, true));
    EXPECT_EQ(frames[0].active_spells, (std::vector<nw::ActiveSpell>{{102, 50}}));
    EXPECT_TRUE(frames[1].active_spells.empty());
    ASSERT_TRUE(effects.remove_from(caster, first));
    effects.destroy(first);
    auto* shard = find_sim_area(rt.world, area);
    ASSERT_TRUE(shard);
    shard->poses[indices[1]].position.x = 30;
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_EQ(frames[0].effect_visuals, expected);
    EXPECT_TRUE(frames[0].active_spells.empty());
    EXPECT_TRUE(frames[1].effect_visuals.empty());
    shard->poses[indices[1]].position.x = 2;
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_EQ(frames[1].effect_visuals, expected);
    ASSERT_TRUE(effects.remove_from(caster, second));
    effects.destroy(second);
    ASSERT_NO_FATAL_FAILURE(publish());
    for (const auto& frame : frames) {
        EXPECT_TRUE(frame.effect_visuals.empty());
    }
    // An icon with no attachment also publishes, including a final empty frame.
    auto* timed = effects.create(nw::EffectType::make(48));
    ASSERT_TRUE(timed);
    timed->duration = 8.f;
    timed->handle().spell_id = nw::Spell::make(102);
    ASSERT_TRUE(effects.apply_to(caster, timed));
    nw::kernel::events().advance(240);
    ++rt.world.clock.current_tick;
    ASSERT_TRUE(collect_sim_pose_frames(rt, peers, frames, sent));
    EXPECT_TRUE(sent[0]);
    EXPECT_FALSE(sent[1]);
    EXPECT_EQ(frames[0].active_spells, (std::vector<nw::ActiveSpell>{{102, 50}}));
    auto* shorter = effects.create(nw::EffectType::make(48));
    ASSERT_TRUE(shorter);
    shorter->duration = 1.f;
    shorter->handle().spell_id = timed->handle().spell_id;
    ASSERT_TRUE(effects.apply_to(caster, shorter));
    EXPECT_EQ(nw::project_active_spells(caster->handle()), frames[0].active_spells);
    nw::kernel::events().advance(240);
    nw::kernel::events().process();
    ++rt.world.clock.current_tick;
    ASSERT_TRUE(collect_sim_pose_frames(rt, peers, frames, sent));
    EXPECT_TRUE(sent[0]);
    EXPECT_TRUE(frames[0].active_spells.empty());
    ++rt.world.clock.current_tick;
    ASSERT_TRUE(collect_sim_pose_frames(rt, peers, frames, sent));
    EXPECT_FALSE(sent[0]);
    objects.destroy(caster->handle());
    objects.destroy(observer->handle());
}

TEST(SimReplication, DroppedFinalMovementPoseConvergesViaBoundedKeyframeRefresh)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 903, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x5555ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    constexpr size_t actor_count = 12; // > pose_keyframe_slice (8) to exercise round-robin wraparound
    std::vector<SimActorSpawn> spawns(actor_count);
    std::vector<uint32_t> indices(actor_count);
    std::vector<Status> statuses(actor_count);
    for (size_t i = 0; i < actor_count; ++i) {
        spawns[i] = SimActorSpawn{
            .area = area_id,
            .actor = make_handle(static_cast<uint32_t>(200 + i), nw::ObjectType::creature),
            .position = {static_cast<float>(i), 1.0f, 0.0f},
        };
    }
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = spawns[0].actor};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    auto* sim_area = find_sim_area(rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);

    std::unordered_map<uint64_t, glm::vec3> client_positions;
    auto apply_frame = [&](const SimPoseFrame& f) {
        for (const auto& row : f.actors) {
            client_positions[row.actor.to_ull()] = row.position;
        }
    };

    const std::array<uint32_t, 1> sessions{0};
    std::array<SimPoseFrame, 1> frames{};
    std::array<uint8_t, 1> has_frame{};

    // Deliver initial baseline.
    rt.world.clock.current_tick = 1;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
    ASSERT_EQ(has_frame[0], 1u);
    apply_frame(frames[0]);

    // Move actor 9 to its final resting position, mark dirty, and adversarially DROP that RNSP packet.
    const uint32_t target_idx = 9;
    const nw::ObjectHandle target_actor = spawns[target_idx].actor;
    const glm::vec3 final_pos{9.75f, 4.25f, 0.0f};
    sim_area->poses[target_idx].position = final_pos;
    mark_sim_actor_pose_dirty(*sim_area, target_idx);

    rt.world.clock.current_tick = rt.pose_publish_stride;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
    ASSERT_EQ(has_frame[0], 1u);
    // Intentionally DROP frames[0]! dirty_poses is now cleared on the server.
    EXPECT_FLOAT_EQ(client_positions[target_actor.to_ull()].x, 9.0f);
    EXPECT_FLOAT_EQ(client_positions[target_actor.to_ull()].y, 1.0f);

    // Actor 9 never moves again. Bounded round-robin keyframe refresh must converge client within
    // ceil(actor_count / pose_keyframe_slice) * pose_publish_stride ticks.
    const uint32_t slice = std::max<uint32_t>(1u, rt.pose_keyframe_slice);
    const uint64_t max_window_ticks = ((actor_count + slice - 1u) / slice) * rt.pose_publish_stride;
    bool converged = false;
    for (uint64_t dt = 1; dt <= max_window_ticks; ++dt) {
        rt.world.clock.current_tick = rt.pose_publish_stride + dt;
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
        if (has_frame[0]) {
            apply_frame(frames[0]);
        }
        const auto pos = client_positions[target_actor.to_ull()];
        if (std::abs(pos.x - final_pos.x) < 1e-4f && std::abs(pos.y - final_pos.y) < 1e-4f) {
            converged = true;
            break;
        }
    }
    EXPECT_TRUE(converged) << "Client failed to converge to final stationary pose within " << max_window_ticks << " ticks";
}

TEST(SimReplication, DroppedActorRemovalPosePacketStillConvergesReliablyOnLaneB)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 904, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x6666ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    const std::array<SimActorSpawn, 2> initial_spawns{
        SimActorSpawn{.area = area_id, .actor = make_handle(300, nw::ObjectType::creature), .position = {2.0f, 2.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = make_handle(301, nw::ObjectType::creature), .position = {4.0f, 2.0f, 0.0f}},
    };
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, initial_spawns, indices, statuses));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = initial_spawns[0].actor};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    const std::array<uint32_t, 1> sessions{0};
    std::array<SimPoseFrame, 1> pose_frames{};
    std::array<uint8_t, 1> has_pose{};
    std::array<SimEventBatch, 1> ev_batches{};
    std::array<uint8_t, 1> has_batch{};

    // Tick 1: baseline establishes initial AOI {300, 301}.
    rt.world.clock.current_tick = 1;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, pose_frames, has_pose, false));
    clear_sim_tick_events(rt);

    // Spawn actor 302 into AOI, drop Lane A RNSP frame, verify reliable Lane B delivers actor_entered.
    const SimActorSpawn late_spawn{.area = area_id, .actor = make_handle(302, nw::ObjectType::creature), .position = {5.0f, 2.0f, 0.0f}};
    uint32_t late_idx{};
    Status late_status{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, {&late_spawn, 1}, {&late_idx, 1}, {&late_status, 1}));

    rt.world.clock.current_tick = rt.pose_publish_stride;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, pose_frames, has_pose, false));
    // Adversarially drop pose_frames!
    ASSERT_TRUE(collect_sim_event_batches(rt, sessions, ev_batches, has_batch));
    ASSERT_EQ(has_batch[0], 1u);
    bool saw_entered = false;
    for (const auto& ev : ev_batches[0].events) {
        if (ev.kind == SimEventKind::actor_entered && ev.source == late_spawn.actor) {
            saw_entered = true;
        }
    }
    EXPECT_TRUE(saw_entered);
    clear_sim_tick_events(rt);

    // Despawn actor 301, drop Lane A RNSP frame containing removed=[301], verify reliable Lane B delivers actor_left.
    const SimActorDespawn despawn{.area = area_id, .actor = initial_spawns[1].actor};
    Status despawn_status{};
    ASSERT_TRUE(despawn_sim_actors(rt.world, {&despawn, 1}, {&despawn_status, 1}));
    ASSERT_EQ(despawn_status, Status::ok);

    rt.world.clock.current_tick = rt.pose_publish_stride * 2u;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, pose_frames, has_pose, false));
    ASSERT_EQ(has_pose[0], 1u);
    ASSERT_FALSE(pose_frames[0].removed.empty());
    // Adversarially drop pose_frames!
    ASSERT_TRUE(collect_sim_event_batches(rt, sessions, ev_batches, has_batch));
    ASSERT_EQ(has_batch[0], 1u);
    bool saw_left = false;
    for (const auto& ev : ev_batches[0].events) {
        if (ev.kind == SimEventKind::actor_left && ev.source == initial_spawns[1].actor) {
            saw_left = true;
        }
    }
    EXPECT_TRUE(saw_left);
}

TEST(SimReplication, CrowdedAreaOver256GuaranteesControlledActorAndFairDelivery)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 908, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xAAAAULL, 0));

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    constexpr size_t actor_count = 270; // > sim_pose_frame_actor_limit (256)
    std::vector<SimActorSpawn> spawns(actor_count);
    std::vector<uint32_t> indices(actor_count);
    std::vector<Status> statuses(actor_count);
    for (size_t i = 0; i < actor_count; ++i) {
        spawns[i] = SimActorSpawn{
            .area = area_id,
            .actor = make_handle(static_cast<uint32_t>(1000 + i), nw::ObjectType::creature),
            .position = {static_cast<float>(i % 16) * 1.0f, static_cast<float>(i / 16) * 1.0f, 0.0f},
        };
    }
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));

    // Bind session 0 to the LAST actor (index 269, past the 256 single-packet cap!).
    const nw::ObjectHandle controlled = spawns.back().actor;
    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = controlled};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));
    ASSERT_EQ(bind_status, Status::ok);

    auto* sim_area = find_sim_area(rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);

    const std::array<uint32_t, 1> sessions{0};
    std::array<SimPoseFrame, 1> frames{};
    std::array<uint8_t, 1> has_frame{};

    // 1. Initial baseline: controlled actor MUST be emitted at slot 0 despite index 269,
    // packet size MUST stay <= 256, and visible_actors MUST retain all 270 AOI actors.
    rt.world.clock.current_tick = 1;
    ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
    ASSERT_EQ(has_frame[0], 1u);
    ASSERT_EQ(frames[0].actors.size(), sim_pose_frame_actor_limit);
    EXPECT_EQ(frames[0].actors[0].actor, controlled);
    EXPECT_EQ(rt.sessions[0].visible_actors.size(), actor_count);

    // 2. Stationary convergence for overflow actors (indices 255..268) via bounded keyframe refresh.
    std::unordered_set<uint64_t> seen_stationary;
    for (const auto& row : frames[0].actors) {
        seen_stationary.insert(row.actor.to_ull());
    }
    const uint64_t overflow_count = actor_count - sim_pose_frame_actor_limit;
    const uint32_t slice = std::max<uint32_t>(1u, rt.pose_keyframe_slice);
    const uint64_t keyframe_window = ((overflow_count + slice - 1u) / slice) * rt.pose_publish_stride;
    for (uint64_t dt = 1; dt <= keyframe_window; ++dt) {
        rt.world.clock.current_tick = rt.pose_publish_stride + dt;
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
        if (has_frame[0]) {
            for (const auto& row : frames[0].actors) {
                seen_stationary.insert(row.actor.to_ull());
            }
        }
    }
    EXPECT_EQ(seen_stationary.size(), actor_count);

    // 3. Steady-state crowded movement: mark ALL 270 actors dirty every cadence tick.
    // Controlled actor MUST appear at slot 0 EVERY tick, and ALL 270 actors MUST rotate fairly within 2 cadence ticks.
    std::unordered_set<uint64_t> seen_dirty;
    for (uint64_t step = 0; step < 2; ++step) {
        for (uint32_t a = 0; a < actor_count; ++a) {
            sim_area->poses[a].position.x += 0.05f;
            mark_sim_actor_pose_dirty(*sim_area, a);
        }
        rt.world.clock.current_tick = (10u + step) * rt.pose_publish_stride;
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has_frame, false));
        ASSERT_EQ(has_frame[0], 1u);
        ASSERT_EQ(frames[0].actors.size(), sim_pose_frame_actor_limit);
        EXPECT_EQ(frames[0].actors[0].actor, controlled);
        for (const auto& row : frames[0].actors) {
            seen_dirty.insert(row.actor.to_ull());
        }
    }
    EXPECT_EQ(seen_dirty.size(), actor_count);

    // 4. Recovery snapshot MUST put controlled actor FIRST and include ALL 270 actors across 64-row chunks!
    std::vector<SimEventBatch> resync_batches;
    absl::flat_hash_set<uint64_t> snap_visible;
    ASSERT_TRUE(build_sim_resync_event_batches(rt, 0, resync_batches, snap_visible));
    EXPECT_EQ(snap_visible.size(), actor_count);
    ASSERT_GE(resync_batches.size(), 5u);
    ASSERT_GE(resync_batches[0].events.size(), 2u);
    EXPECT_EQ(resync_batches[0].events[0].kind, SimEventKind::resync_required);
    EXPECT_EQ(resync_batches[0].events[0].value0, static_cast<int32_t>(actor_count));
    EXPECT_EQ(resync_batches[0].events[1].kind, SimEventKind::actor_entered);
    EXPECT_EQ(resync_batches[0].events[1].source, controlled);

    std::unordered_set<uint64_t> resync_actors;
    for (const auto& b : resync_batches) {
        EXPECT_LE(b.events.size(), sim_event_batch_limit);
        for (const auto& ev : b.events) {
            if (ev.kind == SimEventKind::actor_entered) {
                resync_actors.insert(ev.source.to_ull());
            }
        }
    }
    EXPECT_EQ(resync_actors.size(), actor_count);
}

TEST(SimReplication, EventBurstOver64RetainsAreaEventsWithoutSilentDrop)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 909, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xBBBBULL, 0));

    const SimAreaRegistration area_reg{.area_handle = make_handle(1, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    const SimActorSpawn spawn{.area = area_id, .actor = make_handle(400, nw::ObjectType::creature)};
    uint32_t idx{};
    Status sp_status{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, {&spawn, 1}, {&idx, 1}, {&sp_status, 1}));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = spawn.actor};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    const nw::ObjectHandle loot = make_handle(499, nw::ObjectType::item);

    // Sub-test A: 64 peer events + item_transferred + equipment_changed in one tick with single-batch
    // collect_sim_event_batches + clear_sim_tick_events MUST retain overflow events across ticks.
    rt.world.clock.current_tick = 1;
    for (int i = 0; i < 64; ++i) {
        rt.peer_events[0].push_back(SimEventRow{
            .source = spawn.actor,
            .value0 = i,
            .kind = SimEventKind::command_rejected,
            .status = static_cast<uint8_t>(Status::invalid_input),
        });
    }
    rt.area_events[area_id.slot].push_back(SimEventRow{
        .source = spawn.actor,
        .target = loot,
        .kind = SimEventKind::item_transferred,
        .status = static_cast<uint8_t>(Status::ok),
    });
    rt.area_events[area_id.slot].push_back(SimEventRow{
        .source = spawn.actor,
        .target = loot,
        .value1 = static_cast<int32_t>(nw::EquipIndex::righthand),
        .value2 = 1,
        .kind = SimEventKind::equipment_changed,
        .status = static_cast<uint8_t>(Status::ok),
    });

    const std::array<uint32_t, 1> sessions{0};
    std::array<SimEventBatch, 1> batches{};
    std::array<uint8_t, 1> has_batch{};
    ASSERT_TRUE(collect_sim_event_batches(rt, sessions, batches, has_batch));
    ASSERT_EQ(has_batch[0], 1u);
    EXPECT_EQ(batches[0].events.size(), sim_event_batch_limit);
    clear_sim_tick_events(rt);
    EXPECT_FALSE(rt.sessions[0].resync_required);
    EXPECT_EQ(rt.sessions[0].pending_reliable_events.size(), 2u);

    // Next tick drains the 2 retained area events without loss!
    rt.world.clock.current_tick = 2;
    ASSERT_TRUE(collect_sim_event_batches(rt, sessions, batches, has_batch));
    ASSERT_EQ(has_batch[0], 1u);
    ASSERT_EQ(batches[0].events.size(), 2u);
    EXPECT_EQ(batches[0].events[0].kind, SimEventKind::item_transferred);
    EXPECT_EQ(batches[0].events[0].target, loot);
    EXPECT_EQ(batches[0].events[1].kind, SimEventKind::equipment_changed);
    EXPECT_EQ(batches[0].events[1].target, loot);

    // Sub-test B: multi-chunk drain delivers all 64 peer events + 5 area events in the SAME tick.
    rt.world.clock.current_tick = 3;
    for (int i = 0; i < 64; ++i) {
        rt.peer_events[0].push_back(SimEventRow{
            .source = spawn.actor,
            .value0 = i,
            .kind = SimEventKind::command_rejected,
        });
    }
    for (int i = 0; i < 5; ++i) {
        rt.area_events[area_id.slot].push_back(SimEventRow{
            .source = spawn.actor,
            .target = loot,
            .value0 = i,
            .kind = SimEventKind::item_transferred,
        });
    }
    std::vector<uint32_t> chunk_sessions;
    std::vector<SimEventBatch> chunk_batches;
    ASSERT_TRUE(collect_sim_event_batch_chunks(rt, sessions, chunk_sessions, chunk_batches));
    ASSERT_EQ(chunk_batches.size(), 2u);
    EXPECT_EQ(chunk_batches[0].events.size(), 64u);
    EXPECT_EQ(chunk_batches[1].events.size(), 5u);
    for (const auto& ev : chunk_batches[1].events) {
        EXPECT_EQ(ev.kind, SimEventKind::item_transferred);
        EXPECT_EQ(ev.target, loot);
    }
    EXPECT_FALSE(rt.sessions[0].resync_required);
}

TEST(SimReplication, EventQueueOverflowTriggersResyncAndRecoversActorsDoorsInventoryEquipment)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 910, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xCCCCULL, 0));

    auto* live_area = nw::kernel::objects().make<nw::Area>();
    auto* hero = nw::kernel::objects().make<nw::Creature>();
    auto* ally = nw::kernel::objects().make<nw::Creature>();
    auto* inv_item = nw::kernel::objects().make<nw::Item>();
    auto* eq_item = nw::kernel::objects().make<nw::Item>();
    auto* ground_item = nw::kernel::objects().make<nw::Item>();
    ASSERT_TRUE(live_area && hero && ally && inv_item && eq_item && ground_item);

    auto& comps = nw::kernel::objects().components();
    ASSERT_TRUE(comps.set_area(hero->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_area(ally->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_area(ground_item->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_position(ground_item->handle(), {4.0f, 3.0f, 0.0f}));
    ASSERT_TRUE(comps.set_item_layout(inv_item->handle(), 1, 1));
    ASSERT_TRUE(comps.set_item_layout(eq_item->handle(), 1, 1));
    hero->inventory() = nw::Inventory{6, 10, 6, hero};
    ASSERT_TRUE(hero->inventory().add_item(inv_item));
    hero->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)] = eq_item->handle();
    live_area->items.push_back(ground_item);

    const SimAreaRegistration area_reg{.area_handle = live_area->handle()};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    // Install a tracked door state on area_nav.
    rt.area_nav[area_id.slot].initialized = true;
    rt.area_nav[area_id.slot].doors.push_back(AreaNavDoorState{
        .door = make_handle(7777, nw::ObjectType::door),
        .position = {10.0f, 5.0f, 0.0f},
        .state = nw::nav::NavDoorState::open1,
        .side = 0u,
    });

    const std::array<SimActorSpawn, 2> spawns{
        SimActorSpawn{.area = area_id, .actor = hero->handle(), .position = {2.0f, 2.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = ally->handle(), .position = {5.0f, 2.0f, 0.0f}},
    };
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = hero->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    // Deliberately overflow session 0's bounded reliable event queue (>512 events in one tick).
    rt.world.clock.current_tick = 1;
    for (size_t k = 0; k < sim_peer_reliable_event_queue_limit + 10u; ++k) {
        rt.area_events[area_id.slot].push_back(SimEventRow{
            .source = hero->handle(),
            .value0 = static_cast<int32_t>(k),
            .kind = SimEventKind::propset_dirty,
        });
    }

    const std::array<uint32_t, 1> sessions{0};
    std::vector<uint32_t> chunk_sessions;
    std::vector<SimEventBatch> chunk_batches;
    ASSERT_TRUE(collect_sim_event_batch_chunks(rt, sessions, chunk_sessions, chunk_batches));
    EXPECT_TRUE(rt.sessions[0].resync_required);
    EXPECT_TRUE(rt.sessions[0].needs_pose_baseline);
    EXPECT_TRUE(chunk_batches.empty());

    // Build authoritative recovery snapshot and verify actors, doors, inventory, ground items, and equipment.
    std::vector<SimEventBatch> resync_batches;
    absl::flat_hash_set<uint64_t> snap_visible;
    ASSERT_TRUE(build_sim_resync_event_batches(rt, 0, resync_batches, snap_visible));
    EXPECT_EQ(snap_visible.size(), 2u);
    ASSERT_FALSE(resync_batches.empty());
    ASSERT_FALSE(resync_batches[0].events.empty());
    EXPECT_EQ(resync_batches[0].events[0].kind, SimEventKind::resync_required);
    EXPECT_EQ(resync_batches[0].events[0].value0, 2);
    EXPECT_EQ(resync_batches[0].events[0].value1, 1);
    EXPECT_EQ(resync_batches[0].events[0].value2, 3);

    bool saw_hero = false;
    bool saw_ally = false;
    bool saw_door_open = false;
    bool saw_inv_item = false;
    bool saw_ground_item = false;
    bool saw_eq_item = false;
    for (const auto& b : resync_batches) {
        for (const auto& ev : b.events) {
            if (ev.kind == SimEventKind::actor_entered && ev.source == hero->handle()) { saw_hero = true; }
            if (ev.kind == SimEventKind::actor_entered && ev.source == ally->handle()) { saw_ally = true; }
            if (ev.kind == SimEventKind::door_state_changed
                && ev.value0 == 0 && ev.value1 == static_cast<int32_t>(nw::nav::NavDoorState::open1)) {
                saw_door_open = true;
            }
            if (ev.kind == SimEventKind::item_transferred && ev.source == hero->handle()
                && ev.target == inv_item->handle() && ev.value1 >= 0) {
                saw_inv_item = true;
            }
            if (ev.kind == SimEventKind::item_transferred && ev.source == live_area->handle()
                && ev.target == ground_item->handle()) {
                saw_ground_item = true;
            }
            if (ev.kind == SimEventKind::equipment_changed && ev.source == hero->handle()
                && ev.target == eq_item->handle()
                && ev.value1 == static_cast<int32_t>(nw::EquipIndex::righthand)) {
                saw_eq_item = true;
            }
        }
    }
    EXPECT_TRUE(saw_hero);
    EXPECT_TRUE(saw_ally);
    EXPECT_TRUE(saw_door_open);
    EXPECT_TRUE(saw_inv_item);
    EXPECT_TRUE(saw_ground_item);
    EXPECT_TRUE(saw_eq_item);
}

TEST(SimPolicy, ForgedClientAttackRangeParam0CannotWidenReach)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 905, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x7777ULL, 0));

    auto* live_area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(live_area, nullptr);
    live_area->width = 4;
    live_area->height = 4;

    const SimAreaRegistration area_reg{.area_handle = live_area->handle()};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* target = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(target, nullptr);
    ASSERT_TRUE(attacker->instantiate());
    ASSERT_TRUE(target->instantiate());
    // Unarmed / melee reach (~2.0-2.5m).
    attacker->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)] = {};

    auto& comps = nw::kernel::objects().components();
    live_area->creatures.push_back(attacker);
    live_area->creatures.push_back(target);
    ASSERT_TRUE(comps.set_area(attacker->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_area(target->handle(), live_area->handle().id));

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.sim_policy_hp", R"(
import core.creature as CCre;
import nwn1.propsets as Props;
fn set_hp(c: Creature, hp: int): bool {
    var h = get_propset!(Props.CreatureHealth)(c);
    h.hp_max = hp;
    h.hp_current = hp;
    h.hp_temp = 0;
    return CCre.set_vitals(c, hp, hp);
}
)"),
        nullptr);
    auto set_hp = [&](nw::Creature* c, int32_t hp) {
        nw::Vector<nw::smalls::Value> args{nw::smalls::Value::make_object(c->handle()), nw::smalls::Value::make_int(hp)};
        auto r = smalls_rt.execute_script("test.sim_policy_hp", "set_hp", args);
        ASSERT_TRUE(r.ok()) << r.error_message;
    };
    set_hp(attacker, 100);
    set_hp(target, 500);

    // Place target 10.0m away (well outside melee reach; no navmesh so attacker cannot auto-close).
    const std::array<SimActorSpawn, 2> spawns{
        SimActorSpawn{.area = area_id, .actor = attacker->handle(), .position = {2.0f, 2.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = target->handle(), .position = {12.0f, 2.0f, 0.0f}},
    };
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));
    for (const auto& sp : spawns) {
        ASSERT_TRUE(comps.set_position(sp.actor, sp.position));
    }

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = attacker->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    // Client forges param0 = 50000 (pretending 50.0m reach!).
    SimCommand forged_attack{
        .sequence = 1,
        .actor = attacker->handle(),
        .target = target->handle(),
        .param0 = 50000,
        .kind = SimCommandKind::attack_target,
    };
    Status res{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&forged_attack, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);

    bool saw_attack_resolved = false;
    for (int t = 0; t < 120; ++t) {
        ++rt.world.clock.current_tick;
        SimTickStats stats{};
        ASSERT_TRUE(step_sim_world(rt, stats));
        for (const auto& ev : rt.area_events[area_id.slot]) {
            if (ev.kind == SimEventKind::attack_resolved) { saw_attack_resolved = true; }
        }
        clear_sim_tick_events(rt);
    }

    EXPECT_FALSE(saw_attack_resolved);
    ASSERT_NE(comps.find_vitals(target->handle()), nullptr);
    EXPECT_EQ(comps.find_vitals(target->handle())->hp_current, 500);

    // Move target within genuine melee reach (1.2m) and verify server-resolved reach hits cleanly.
    auto* sim_area = find_sim_area(rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);
    sim_area->poses[1].position = {3.2f, 2.0f, 0.0f};
    ASSERT_TRUE(comps.set_position(target->handle(), sim_area->poses[1].position));

    SimCommand valid_attack{
        .sequence = 2,
        .actor = attacker->handle(),
        .target = target->handle(),
        .param0 = 0,
        .kind = SimCommandKind::attack_target,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&valid_attack, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);

    // Break off one tick before contact. No stale scheduled callback may
    // damage the target, even when a fresh attack starts on the same pair.
    const auto step = [&] {
        ++rt.world.clock.current_tick;
        SimTickStats stats{};
        ASSERT_TRUE(step_sim_world(rt, stats));
    };
    const auto& events = rt.area_events[area_id.slot];
    ASSERT_NO_FATAL_FAILURE(step());
    const auto start = std::ranges::find(events, SimEventKind::attack_windup, &SimEventRow::kind);
    ASSERT_NE(start, events.end());
    EXPECT_EQ(start->value0, 30);
    EXPECT_EQ(start->target, target->handle());
    for (int t = 1; t < 29; ++t) {
        ASSERT_NO_FATAL_FAILURE(step());
        EXPECT_EQ(std::ranges::count(events, SimEventKind::attack_windup, &SimEventRow::kind), 0);
        EXPECT_EQ(std::ranges::count(events, SimEventKind::attack_resolved, &SimEventRow::kind), 0);
    }
    SimCommand stop{.sequence = 3, .actor = attacker->handle(), .kind = SimCommandKind::stop_attack};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&stop, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    ASSERT_NO_FATAL_FAILURE(step());
    const auto cancel = std::ranges::find(events, SimEventKind::attack_windup, &SimEventRow::kind);
    ASSERT_NE(cancel, events.end());
    EXPECT_EQ(cancel->value0, 0);
    EXPECT_EQ(cancel->target, nw::ObjectHandle{});
    EXPECT_EQ(comps.find_vitals(target->handle())->hp_current, 500);

    valid_attack.sequence = 4;
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&valid_attack, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    ASSERT_NO_FATAL_FAILURE(step());
    ASSERT_EQ(std::ranges::count(events, SimEventKind::attack_windup, &SimEventRow::kind), 1);
    // Reissuing attack resets the action phase. If the target is now
    // beyond reach, pursuit must still invalidate that scheduled callback.
    sim_area->poses[1].position = {12.0f, 2.0f, 0.0f};
    ASSERT_TRUE(comps.set_position(target->handle(), sim_area->poses[1].position));
    valid_attack.sequence = 5;
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&valid_attack, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    ASSERT_NO_FATAL_FAILURE(step());
    EXPECT_EQ(rt.world.combat_scheduler.find(attacker->handle()), nullptr);
    const auto pursuit = std::ranges::find(events, SimEventKind::attack_windup, &SimEventRow::kind);
    ASSERT_NE(pursuit, events.end());
    EXPECT_EQ(pursuit->value0, 0);
    sim_area->poses[1].position = {3.2f, 2.0f, 0.0f};
    ASSERT_TRUE(comps.set_position(target->handle(), sim_area->poses[1].position));
    valid_attack.sequence = 6;
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&valid_attack, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    int swings = 0;
    int last_start = -1;
    for (int t = 0; t <= 390 && swings < 2; ++t) {
        ASSERT_NO_FATAL_FAILURE(step());
        for (const auto& ev : rt.area_events[area_id.slot]) {
            if (ev.kind == SimEventKind::attack_windup) {
                EXPECT_EQ(last_start, -1);
                EXPECT_EQ(ev.value0, 30);
                last_start = t;
            } else if (ev.kind == SimEventKind::attack_resolved) {
                ASSERT_GE(last_start, 0);
                EXPECT_EQ(t - last_start, 30);
                EXPECT_EQ(ev.flags >> 8, 30);
                ++swings;
                last_start = -1;
            }
        }
        if (t < 30) { EXPECT_EQ(comps.find_vitals(target->handle())->hp_current, 500); }
    }
    EXPECT_EQ(swings, 2);
    EXPECT_LT(comps.find_vitals(target->handle())->hp_current, 500);
}

TEST(SimPolicy, ForgedClientAbilityParam2CannotEnlargeAoERadiusOrBypassRange)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.sim_policy_abilities", R"(
import core.creature as CCre;
import nwn1.ability as Ability;
import nwn1.hitpoints as HP;
import nwn1.propsets as Props;
from nwn1.ability import { AbilityUse, AbilityUseResult };

fn set_hp(c: Creature, hp: int): bool {
    var h = get_propset!(Props.CreatureHealth)(c);
    h.hp_max = hp;
    h.hp_current = hp;
    h.hp_temp = 0;
    return CCre.set_vitals(c, hp, hp);
}

fn _single_hit(use: AbilityUse): AbilityUseResult {
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = false;
    for (var victim in use.affected) {
        if (victim != (use.caster as object)) {
            HP.apply_damage(victim, 10);
        }
    }
    return r;
}

fn _aoe_hit(use: AbilityUse): AbilityUseResult {
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = false;
    for (var victim in use.affected) {
        if (victim != (use.caster as object)) {
            HP.apply_damage(victim, 12);
        }
    }
    return r;
}

fn register_policies(): bool {
    Ability.clear_handlers();
    Ability.clear_ability_policies();
    Ability.register_handler("policy_single", Ability.domain_feat, 801, _single_hit);
    Ability.register_ability_policy(Ability.domain_feat, 801, 6.0, 0.0, 0);
    Ability.register_handler("policy_aoe", Ability.domain_feat, 802, _aoe_hit);
    Ability.register_ability_policy(Ability.domain_feat, 802, 8.0, 3.0, 3);
    return true;
}
)"),
        nullptr);
    ASSERT_TRUE(smalls_rt.execute_script("test.sim_policy_abilities", "register_policies").ok());

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 906, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x8888ULL, 0));

    auto* live_area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(live_area, nullptr);
    live_area->width = 4;
    live_area->height = 4;

    const SimAreaRegistration area_reg{.area_handle = live_area->handle()};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    auto make_creature = [&]() {
        auto* c = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
        EXPECT_NE(c, nullptr);
        if (c) {
            EXPECT_TRUE(c->instantiate());
            live_area->creatures.push_back(c);
            EXPECT_TRUE(nw::kernel::objects().components().set_area(c->handle(), live_area->handle().id));
            nw::Vector<nw::smalls::Value> args{nw::smalls::Value::make_object(c->handle()), nw::smalls::Value::make_int(100)};
            EXPECT_TRUE(smalls_rt.execute_script("test.sim_policy_abilities", "set_hp", args).ok());
        }
        return c;
    };

    auto* caster = make_creature();
    auto* target1 = make_creature();
    auto* bystander_near = make_creature();
    auto* bystander_far = make_creature();
    auto* far_target = make_creature();
    ASSERT_TRUE(caster && target1 && bystander_near && bystander_far && far_target);

    const std::array<SimActorSpawn, 5> spawns{
        SimActorSpawn{.area = area_id, .actor = caster->handle(), .position = {2.0f, 2.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = target1->handle(), .position = {6.0f, 2.0f, 0.0f}},        // 4.0m from caster
        SimActorSpawn{.area = area_id, .actor = bystander_near->handle(), .position = {7.5f, 2.0f, 0.0f}}, // 1.5m from target1
        SimActorSpawn{.area = area_id, .actor = bystander_far->handle(), .position = {11.0f, 2.0f, 0.0f}}, // 5.0m from target1
        SimActorSpawn{.area = area_id, .actor = far_target->handle(), .position = {18.0f, 2.0f, 0.0f}},    // 16.0m from caster
    };
    std::array<uint32_t, 5> indices{};
    std::array<Status, 5> statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));
    for (const auto& sp : spawns) {
        ASSERT_TRUE(nw::kernel::objects().components().set_position(sp.actor, sp.position));
    }
    const nw::ObjectID live_area_id = live_area->handle().id;
    nw::reindex_area_spatials(nw::kernel::objects().components(), std::span{&live_area_id, 1});

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = caster->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    auto hp_of = [&](nw::Creature* c) -> int32_t {
        const auto* v = nw::kernel::objects().components().find_vitals(c->handle());
        return v ? v->hp_current : -9999;
    };
    auto step_n = [&](int ticks) {
        for (int t = 0; t < ticks; ++t) {
            ++rt.world.clock.current_tick;
            SimTickStats stats{};
            ASSERT_TRUE(step_sim_world(rt, stats));
            clear_sim_tick_events(rt);
        }
    };

    // Case A: Single-target ability (server aoe=0, range=6m) with forged 20m AoE in param2 upper bits.
    Status res{};
    SimCommand forged_single{
        .sequence = 1,
        .actor = caster->handle(),
        .target = target1->handle(),
        .param0 = 1,           // domain_feat
        .param1 = 801,         // policy_single (server aoe=0.0)
        .param2 = 20000 << 16, // forged 20.0m AoE radius!
        .kind = SimCommandKind::use_ability,
        .flags = sim_command_flag_hostile,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&forged_single, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    step_n(6);
    EXPECT_EQ(hp_of(target1), 90);
    EXPECT_EQ(hp_of(bystander_near), 100);
    EXPECT_EQ(hp_of(bystander_far), 100);

    // Case B: Out-of-range target (16m > 6m) cannot be hit even with forged param2.
    SimCommand forged_range{
        .sequence = 2,
        .actor = caster->handle(),
        .target = far_target->handle(),
        .param0 = 1,
        .param1 = 801,
        .param2 = 30000 << 16,
        .kind = SimCommandKind::use_ability,
        .flags = sim_command_flag_hostile,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&forged_range, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    step_n(10);
    EXPECT_EQ(hp_of(far_target), 100);

    // Case C: Bounded AoE ability (server range=8m, aoe=3m, cast_ticks=3) with forged 30m AoE.
    // Must honor cast_ticks=3 and 3m radius (hits target1 + bystander_near, NOT bystander_far).
    SimCommand forged_aoe{
        .sequence = 3,
        .actor = caster->handle(),
        .target = target1->handle(),
        .point = {6.0f, 2.0f, 0.0f},
        .param0 = 1,
        .param1 = 802,
        .param2 = 30000 << 16, // forged 30.0m AoE radius (positive int32)!
        .kind = SimCommandKind::use_ability,
        .flags = sim_command_flag_has_point | sim_command_flag_hostile,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&forged_aoe, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);

    // After 1 tick (< cast_ticks = 3), impact must NOT have executed yet.
    step_n(1);
    EXPECT_EQ(hp_of(target1), 90);
    EXPECT_EQ(hp_of(bystander_near), 100);

    // After completing cast_ticks, target1 and bystander_near (1.5m <= 3m) are hit; bystander_far (5m > 3m) is untouched.
    step_n(6);
    EXPECT_EQ(hp_of(target1), 78);
    EXPECT_EQ(hp_of(bystander_near), 88);
    EXPECT_EQ(hp_of(bystander_far), 100);
}

TEST(SimProfileIsolation, AlternateProfileDrivesActionsHeartbeatsAndSimRuntimeWithoutNwn1)
{
    nw::test::defer_game_services_restore();
    const auto original = nw::kernel::config().options();
    const std::filesystem::path stdlib_root = nw::create_unique_tmp_path();
    const std::filesystem::path package = stdlib_root / "sim_alt_test";

    struct Cleanup {
        std::filesystem::path root;
        nw::ConfigOptions orig;
        ~Cleanup()
        {
            nw::kernel::services().shutdown();
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
            nw::kernel::config().initialize(orig);
        }
    } cleanup{stdlib_root, original};

    nw::kernel::services().shutdown();
    std::filesystem::copy("stdlib/core", stdlib_root / "core", std::filesystem::copy_options::recursive);
    std::filesystem::create_directories(package / "data_specs");
    std::ofstream{package / "resources.json"} << "[]";
    std::ofstream{package / "package.json"} << R"({"name":"sim-alt-test","version":"1.0.0"})";
    std::ofstream{package / "propsets.smalls"} << R"(
from core.types import { ResRef };

[[propset(Creature)]]
type AltCreatureScripts {
    on_heartbeat: ResRef;
};

[[propset(Trigger)]]
type AltTriggerScripts {
    on_enter: ResRef;
    on_exit: ResRef;
    on_heartbeat: ResRef;
};

[[propset(Creature)]]
type AltCounters {
    attack_count: int;
    ability_count: int;
    equip_count: int;
    heartbeat_count: int;
};
)";
    std::ofstream{package / "combat.smalls"} << R"(
import core.effects as E;
import sim_alt_test.propsets as Props;

[[value_type]]
type Attack {
    attack_type: int;
    attack_result: int;
    attack_roll: int;
    attack_bonus: int;
    armor_class: int;
    nth_attack: int;
    damage_total: int;
    critical_multiplier: int;
    critical_threat: int;
    concealment: int;
    iteration_penalty: int;
    is_ranged: bool;
    target_is_creature: bool;
    effects_to_apply: array!(E.Effect);
    effects_to_remove: array!(E.Effect);
};

fn resolve_attack(attacker: Creature, _target: object): Attack {
    var c = get_propset!(Props.AltCounters)(attacker);
    c.attack_count = c.attack_count + 1;
    var r: Attack;
    r.attack_result = 1;
    r.damage_total = 11;
    r.target_is_creature = true;
    return r;
}

fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int {
    return 2;
}

fn resolve_attack_range(_attacker: Creature): float {
    return 3.75;
}
)";
    std::ofstream{package / "alt_hb.smalls"} << R"(
import sim_alt_test.propsets as Props;

fn main(self: object) {
    var c = get_propset!(Props.AltCounters)(self as Creature);
    c.heartbeat_count = c.heartbeat_count + 1;
}
)";
    std::ofstream{package / "profile.smalls"} << R"(
import core.combat as Combat;
import core.actions as Action;
import core.item as CItem;
import core.types as Types;
import sim_alt_test.propsets as Props;
from core.combat import { AbilityPolicy, AbilityBeginResult, AbilityImpactResult };

fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }

// A different profile can keep an attack through a targeted cast and
// decline a potion, or use the old destination to decide about a move.
fn should_resume_action(_actor: Creature, previous: int, target: object, point: vec3,
                        incoming: int, next_target: object): bool {
    if (incoming != Action.use_ability) { return false; }
    if (previous == Action.move_to) { return point.x > 3.0; }
    return previous == Action.attack && target == next_target;
}

fn creature_heartbeat_propset(): string {
    return "sim_alt_test.propsets.AltCreatureScripts";
}

fn trigger_scripts_propset(): string {
    return "sim_alt_test.propsets.AltTriggerScripts";
}

fn equip_item(creature: Creature, item: Item, slot: int): bool {
    var c = get_propset!(Props.AltCounters)(creature);
    c.equip_count = c.equip_count + 1;
    return CItem.equip_item_in_slot(creature, item, CItem.EquipIndex(slot));
}

fn unequip_item(creature: Creature, slot: int): object {
    return CItem.unequip_item_in_slot(creature, CItem.EquipIndex(slot)) as object;
}

fn publish_equipment_changes(_creature: Creature, _changes: array!(CItem.EquipmentChange), _authoring: bool) {}

fn resolve_ability_policy(_caster: Creature, _domain: int, _id: int, _source: int, _modifier: int): AbilityPolicy {
    return AbilityPolicy {
        range = 9.0,
        aoe_radius = 0.0,
        cast_ticks = 1,
        valid = true,
    };
}

fn begin_ability(
    _area: Area,
    _actor: Creature,
    _domain: int,
    _id: int,
    _source: int,
    _modifier: int,
    _flags: int): AbilityBeginResult {
    return AbilityBeginResult {
        status = 1,
        context0 = 0,
        context1 = 0,
        context2 = 0,
        context3 = 0,
    };
}

fn complete_ability(
    _area: Area,
    actor: Creature,
    _domain: int,
    _id: int,
    _source: int,
    _modifier: int,
    _target: object,
    _has_point: bool,
    _target_x: float,
    _target_y: float,
    _target_z: float,
    _aoe_radius: float,
    _flags: int,
    _ctx0: int,
    _ctx1: int,
    _ctx2: int,
    _ctx3: int): AbilityImpactResult {
    var c = get_propset!(Props.AltCounters)(actor);
    c.ability_count = c.ability_count + 1;
    return AbilityImpactResult {
        status = 1,
        applied_effects = 0,
        affected_count = 1,
    };
}

fn setup_actor_heartbeat(c: Creature) {
    var s = get_propset!(Props.AltCreatureScripts)(c);
    s.on_heartbeat = Types.resref("alt_hb");
}

fn read_counter(c: Creature, which: int): int {
    var st = get_propset!(Props.AltCounters)(c);
    if (which == 0) { return st.attack_count; }
    if (which == 1) { return st.ability_count; }
    if (which == 2) { return st.equip_count; }
    return st.heartbeat_count;
}
)";

    nw::ConfigOptions options;
    options.profile = "sim_alt_test";
    options.stdlib_path = stdlib_root;
    options.include_install = false;
    options.include_user = false;
    nw::kernel::config().initialize(std::move(options));
    nw::kernel::config().set_init_module("");
    ASSERT_NO_THROW(nw::kernel::services().start());

    auto& smalls_rt = nw::kernel::runtime();
    EXPECT_EQ(smalls_rt.type_id("nwn1.propsets.CreatureDescriptor", false), nw::smalls::invalid_type_id);
    EXPECT_EQ(smalls_rt.get_module("nwn1.ability"), nullptr);
    EXPECT_TRUE(smalls_rt.profile_has_equipment_hooks());
    EXPECT_TRUE(smalls_rt.profile_has_ability_policy_hook());

    auto* live_area = nw::kernel::objects().make<nw::Area>();
    auto* attacker = nw::kernel::objects().make<nw::Creature>();
    auto* target = nw::kernel::objects().make<nw::Creature>();
    auto* blade = nw::kernel::objects().make<nw::Item>();
    ASSERT_TRUE(live_area && attacker && target && blade);
    auto& comps = nw::kernel::objects().components();
    live_area->width = 4;
    live_area->height = 4;
    ASSERT_TRUE(comps.set_item_layout(blade->handle(), 1, 1));
    attacker->inventory() = nw::Inventory{6, 10, 6, attacker};
    attacker->inventory().set_growable(true);
    ASSERT_TRUE(attacker->inventory().add_item(blade));

    live_area->creatures.push_back(attacker);
    live_area->creatures.push_back(target);
    ASSERT_TRUE(comps.set_area(attacker->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_area(target->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_vitals(attacker->handle(), 100, 100));
    ASSERT_TRUE(comps.set_vitals(target->handle(), 100, 100));

    // Verify alternate profile attack reach hook (3.75m, not default 2.5m).
    EXPECT_FLOAT_EQ(nw::combat::resolve_attack_range(attacker), 3.75f);

    // Load alt heartbeat script module (short <=16-char ResRef name) and assign via alt propset.
    ASSERT_NE(smalls_rt.load_module_from_source("alt_hb", R"(
import sim_alt_test.propsets as Props;

fn main(self: object) {
    var c = get_propset!(Props.AltCounters)(self as Creature);
    c.heartbeat_count = c.heartbeat_count + 1;
}
)"),
        nullptr);
    ASSERT_TRUE(smalls_rt.execute_script("sim_alt_test.profile", "setup_actor_heartbeat",
                             {nw::smalls::Value::make_object(attacker->handle())})
            .ok());

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 907, 1));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0x9999ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = live_area->handle()};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    // Place target 3.2m away: OUTSIDE default 2.5m fallback, INSIDE alt profile's 3.75m reach!
    const std::array<SimActorSpawn, 2> spawns{
        SimActorSpawn{.area = area_id, .actor = attacker->handle(), .position = {2.0f, 2.0f, 0.0f}},
        SimActorSpawn{.area = area_id, .actor = target->handle(), .position = {5.2f, 2.0f, 0.0f}},
    };
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, statuses));
    for (const auto& sp : spawns) {
        ASSERT_TRUE(comps.set_position(sp.actor, sp.position));
    }

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = attacker->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));

    auto step_n = [&](int ticks) {
        for (int t = 0; t < ticks; ++t) {
            ++rt.world.clock.current_tick;
            SimTickStats stats{};
            ASSERT_TRUE(step_sim_world(rt, stats));
            clear_sim_tick_events(rt);
        }
    };

    // 1. Equip item via alt profile hook.
    Status res{};
    SimCommand equip_cmd{
        .sequence = 1,
        .actor = attacker->handle(),
        .target = blade->handle(),
        .param0 = static_cast<int32_t>(nw::EquipIndex::righthand),
        .param1 = -1,
        .kind = SimCommandKind::equip_item,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&equip_cmd, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    step_n(20);
    const auto rh = attacker->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)];
    ASSERT_TRUE(rh.is<nw::ObjectHandle>());
    EXPECT_EQ(rh.as<nw::ObjectHandle>(), blade->handle());

    // 2. Attack at 3.2m using alt profile's 3.75m reach and combat.resolve_attack.
    SimCommand atk_cmd{
        .sequence = 2,
        .actor = attacker->handle(),
        .target = target->handle(),
        .kind = SimCommandKind::attack_target,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&atk_cmd, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    step_n(10);

    // 3. Cast ability through alt profile's ability policy/snapshot/impact hooks.
    SimCommand ab_cmd{
        .sequence = 3,
        .actor = attacker->handle(),
        .target = target->handle(),
        .param0 = 1,
        .param1 = 42,
        .kind = SimCommandKind::use_ability,
        .flags = sim_command_flag_hostile,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&ab_cmd, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);

    // Advance past a full heartbeat interval (360 ticks) so alt_hb runs too.
    rt.world.clock.current_tick = 359;
    step_n(6);

    auto read_counter = [&](int32_t which) -> int32_t {
        auto r = smalls_rt.execute_script("sim_alt_test.profile", "read_counter",
            {nw::smalls::Value::make_object(attacker->handle()), nw::smalls::Value::make_int(which)});
        EXPECT_TRUE(r.ok()) << r.error_message;
        return r.ok() ? r.value.data.ival : -1;
    };
    EXPECT_GE(read_counter(0), 1) << "Alt profile attack_count";
    EXPECT_GE(read_counter(1), 1) << "Alt profile ability_count";
    EXPECT_GE(read_counter(2), 1) << "Alt profile equip_count";
    EXPECT_GE(read_counter(3), 1) << "Alt profile heartbeat_count";
    auto* active = find_sim_area(rt.world, area_id);
    ASSERT_NE(active, nullptr);
    const auto& action = active->actions[indices[0]];
    EXPECT_EQ(action.kind, nw::gameplay::ActionKind::attack);
    EXPECT_EQ(action.target, target->handle());
    EXPECT_EQ(action.phase, nw::gameplay::ActionPhase::attacking);

    using namespace nw::gameplay;
    const auto submit = [&](ActorActionRequest request) {
        request.actor_index = indices[0];
        ActorActionResult result;
        ASSERT_TRUE(submit_actor_actions(active->actions, {&request, 1}, {&result, 1}));
        ASSERT_EQ(result.status, ActionStatus::accepted);
    };
    submit({.kind = ActionKind::use_item, .target = blade->handle()});
    EXPECT_EQ(action.previous.kind, ActionKind::cancel);
    const ActorActionRequest cast{.kind = ActionKind::use_ability, .target = target->handle(), .ability_domain = 1, .ability_id = 42};
    submit({.kind = ActionKind::move_to, .destination = {2, 2, 0}});
    submit(cast);
    EXPECT_EQ(action.previous.kind, ActionKind::cancel);
    submit({.kind = ActionKind::move_to, .destination = {4, 2, 0}});
    submit(cast);
    EXPECT_EQ(action.previous.kind, ActionKind::move_to);
}

} // namespace
