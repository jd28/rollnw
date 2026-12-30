#include <gtest/gtest.h>

#include <nlohmann/json.hpp>
#include <nw/formats/Dialog.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/network_gns.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/smalls/runtime.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace nw::server;
using Json = nlohmann::json;

void reset_kernel()
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();
}

nw::nav::NavAreaBuildSource make_flat_floor(uint32_t width, uint32_t height)
{
    nw::nav::NavAreaBuildSource source;
    source.surface_walkable = {0u, 1u, 0u};
    source.width = width;
    source.height = height;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t v = static_cast<uint32_t>(source.surface_vertices.size());
            const float mx = static_cast<float>(x) * 10.0f;
            const float my = static_cast<float>(y) * 10.0f;
            source.surface_vertices.insert(source.surface_vertices.end(), {
                                                                              {mx, my, 0.0f},
                                                                              {mx + 10.0f, my, 0.0f},
                                                                              {mx, my + 10.0f, 0.0f},
                                                                              {mx + 10.0f, my + 10.0f, 0.0f},
                                                                          });
            source.surface_indices.insert(source.surface_indices.end(), {
                                                                            v,
                                                                            v + 2,
                                                                            v + 1,
                                                                            v + 1,
                                                                            v + 2,
                                                                            v + 3,
                                                                        });
            source.surface_ids.insert(source.surface_ids.end(), {1u, 1u});
        }
    }
    return source;
}

int32_t read_script_int(nw::smalls::Runtime& rt, std::string_view module, std::string_view fn)
{
    const auto res = rt.execute_script(module, fn, {});
    EXPECT_TRUE(res.ok()) << res.error_message;
    return res.ok() ? res.value.data.ival : -1;
}

TEST(SimDmProtocol, WireCodecsRoundTripAndRejectInvalidDmKindsAndRoles)
{
    // RNSC v1: round-trip all 4 DM commands.
    SimCommandPacket pkt;
    pkt.world = 0x123456789ABCDEF0ULL;
    pkt.commands = {
        SimCommand{
            .sequence = 1,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .target = nw::ObjectHandle::from_ull(0x202),
            .point = {12.5f, 14.25f, 1.0f},
            .param0 = 2,
            .param1 = 1570,
            .param2 = 0,
            .kind = SimCommandKind::dm_jump_area,
        },
        SimCommand{
            .sequence = 2,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .param0 = 1,
            .kind = SimCommandKind::dm_set_paused,
        },
        SimCommand{
            .sequence = 3,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .target = nw::ObjectHandle::from_ull(0x303),
            .kind = SimCommandKind::dm_possess,
        },
        SimCommand{
            .sequence = 4,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .target = nw::ObjectHandle::from_ull(0x303),
            .param0 = -1,
            .kind = SimCommandKind::dm_set_vitals,
        },
        SimCommand{
            .sequence = 5,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .param0 = 1,
            .kind = SimCommandKind::inventory_page,
        },
        SimCommand{
            .sequence = 6,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .kind = SimCommandKind::respawn,
        },
        SimCommand{
            .sequence = 7,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .target = nw::ObjectHandle::from_ull(0x102),
            .param0 = 4,
            .param1 = 1,
            .kind = SimCommandKind::equipment_visibility,
        },
        SimCommand{
            .sequence = 8,
            .actor = nw::ObjectHandle::from_ull(0x101),
            .target = nw::ObjectHandle::from_ull(0x303),
            .param0 = 7,
            .param1 = 6,
            .param2 = pack_loot_drag_cell(3, pack_sim_inventory_cell(1, 4, 5)),
            .kind = SimCommandKind::stack_item,
            .flags = uint8_t(LootOperation::take),
            .stack = {nw::ObjectHandle{nw::ObjectID{0x7fc00001}, nw::ObjectType::item, 9}, 65535, 1},
        },
    };
    EXPECT_FALSE(is_dm_command_kind(SimCommandKind::inventory_page));
    EXPECT_FALSE(is_dm_command_kind(SimCommandKind::respawn));
    EXPECT_FALSE(is_dm_command_kind(SimCommandKind::equipment_visibility));

    std::string wire;
    std::string error;
    ASSERT_TRUE(encode_sim_commands({&pkt, 1}, {&wire, 1}, error)) << error;

    SimCommandPacket decoded;
    const std::string_view wire_view{wire};
    ASSERT_TRUE(decode_sim_commands({&wire_view, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, pkt);

    // Player requests follow the DM commands in the wire format.
    constexpr auto invalid_kind = static_cast<uint8_t>(SimCommandKind::stack_item) + 1;
    SimCommandPacket bad_cmd = pkt;
    bad_cmd.commands.resize(1);
    bad_cmd.commands[0].kind = static_cast<SimCommandKind>(invalid_kind);
    std::string bad_wire;
    EXPECT_FALSE(encode_sim_commands({&bad_cmd, 1}, {&bad_wire, 1}, error));

    // Reject the same out-of-range kind on decode.
    std::string mutated_cmd_wire = wire;
    // Header is 20 bytes; row 0 kind is at offset 20 + 48 = 68.
    mutated_cmd_wire[68] = static_cast<char>(invalid_kind);
    const std::string_view mutated_cmd_view{mutated_cmd_wire};
    EXPECT_FALSE(decode_sim_commands({&mutated_cmd_view, 1}, {&decoded, 1}, error));

    // RNSE v1: round-trip area_changed and control_changed events.
    SimEventBatch batch;
    batch.world = pkt.world;
    batch.tick = 42;
    batch.area = nw::ObjectHandle::from_ull(0xA01);
    batch.events = {
        SimEventRow{
            .source = nw::ObjectHandle::from_ull(0x101),
            .target = nw::ObjectHandle::from_ull(0xA02),
            .point = {5.0f, 6.0f, 0.0f},
            .value0 = 1,
            .value1 = 77,
            .value2 = 0,
            .kind = SimEventKind::area_changed,
            .status = static_cast<uint8_t>(Status::ok),
        },
        SimEventRow{
            .source = nw::ObjectHandle::from_ull(0x101),
            .target = nw::ObjectHandle::from_ull(0x303),
            .point = {7.0f, 8.0f, 0.0f},
            .value0 = 1,
            .kind = SimEventKind::control_changed,
            .status = static_cast<uint8_t>(Status::ok),
        },
    };
    std::string ev_wire;
    ASSERT_TRUE(encode_sim_event_batches({&batch, 1}, {&ev_wire, 1}, error)) << error;
    SimEventBatch ev_decoded;
    const std::string_view ev_view{ev_wire};
    ASSERT_TRUE(decode_sim_event_batches({&ev_view, 1}, {&ev_decoded, 1}, error)) << error;
    EXPECT_EQ(ev_decoded, batch);

    // Reject the first event kind beyond the supported range in both directions.
    constexpr auto invalid_event = static_cast<uint8_t>(SimEventKind::visual_effect) + 1;
    SimEventBatch bad_ev = batch;
    bad_ev.events.resize(1);
    bad_ev.events[0].kind = static_cast<SimEventKind>(invalid_event);
    EXPECT_FALSE(encode_sim_event_batches({&bad_ev, 1}, {&bad_wire, 1}, error));
    ev_wire[ev_wire.size() - 4] = static_cast<char>(invalid_event); // Last row ends with kind, status and u16 flags.
    EXPECT_FALSE(decode_sim_event_batches({&ev_view, 1}, {&ev_decoded, 1}, error));
    EXPECT_EQ(ev_decoded, batch);

    // Hello JSON role parsing: accepts optional "player" / "dm" and rejects unknown/invalid roles.
    const std::string token_hex(64, 'a');
    const std::array<std::string, 5> hello_inputs{
        R"({"version":2,"kind":"hello","role":"dm"})",
        R"({"version":2,"kind":"hello","role":"player"})",
        Json{{"version", protocol_version}, {"kind", "hello"}, {"token", token_hex}, {"role", "dm"}}.dump(),
        R"({"version":2,"kind":"hello","role":"admin"})",
        R"({"version":2,"kind":"hello","role":1})",
    };
    std::array<std::string_view, 5> hello_views{};
    for (size_t i = 0; i < hello_inputs.size(); ++i) {
        hello_views[i] = hello_inputs[i];
    }
    std::array<ClientMessage, 5> hello_msgs{};
    std::array<Status, 5> hello_statuses{};
    ASSERT_TRUE(decode_client_messages(hello_views, hello_msgs, hello_statuses));
    EXPECT_EQ(hello_statuses[0], Status::ok);
    EXPECT_TRUE(hello_msgs[0].requested_dm_role);
    EXPECT_EQ(hello_statuses[1], Status::ok);
    EXPECT_FALSE(hello_msgs[1].requested_dm_role);
    EXPECT_EQ(hello_statuses[2], Status::ok);
    EXPECT_TRUE(hello_msgs[2].requested_dm_role);
    EXPECT_EQ(hello_statuses[3], Status::invalid_input);
    EXPECT_EQ(hello_statuses[4], Status::invalid_input);
}

TEST(SimDmRuntime, PlayerRoleRejectedForAllDmCommandsWithoutStateChange)
{
    reset_kernel();
    auto& objects = nw::kernel::objects();
    auto* area0 = objects.make<nw::Area>();
    auto* area1 = objects.make<nw::Area>();
    auto* player = objects.make<nw::Creature>();
    auto* npc = objects.make<nw::Creature>();
    ASSERT_NE(area0, nullptr);
    ASSERT_NE(area1, nullptr);
    ASSERT_NE(player, nullptr);
    ASSERT_NE(npc, nullptr);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 501, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD101ULL, 0, 8));

    const std::array<SimAreaRegistration, 2> regs{{
        {.area_handle = area0->handle(), .template_resref = nw::Resref{"dm_area0"}},
        {.area_handle = area1->handle(), .template_resref = nw::Resref{"dm_area1"}},
    }};
    std::array<AreaInstanceId, 2> area_ids{};
    std::array<Status, 2> reg_statuses{};
    ASSERT_TRUE(register_sim_areas(rt.world, regs, area_ids, reg_statuses));
    ASSERT_EQ(reg_statuses[0], Status::ok);
    ASSERT_EQ(reg_statuses[1], Status::ok);

    const std::array<SimActorSpawn, 2> spawns{{
        {.area = area_ids[0], .actor = player->handle(), .position = {2.0f, 2.0f, 0.0f}},
        {.area = area_ids[0], .actor = npc->handle(), .position = {6.0f, 2.0f, 0.0f}},
    }};
    std::array<uint32_t, 2> actor_indices{};
    std::array<Status, 2> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, actor_indices, spawn_statuses));
    ASSERT_EQ(spawn_statuses[0], Status::ok);
    ASSERT_EQ(spawn_statuses[1], Status::ok);

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_ids[0], .actor = player->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));
    ASSERT_EQ(bind_status, Status::ok);
    EXPECT_EQ(rt.sessions[0].role, SimSessionRole::player);

    const uint64_t hash_before = compute_sim_world_hash(rt.world);
    const std::array<SimCommand, 4> dm_cmds{{
        {.sequence = 1, .actor = player->handle(), .point = {5.0f, 5.0f, 0.0f}, .param0 = 1, .kind = SimCommandKind::dm_jump_area},
        {.sequence = 2, .actor = player->handle(), .param0 = 1, .kind = SimCommandKind::dm_set_paused},
        {.sequence = 3, .actor = player->handle(), .target = npc->handle(), .kind = SimCommandKind::dm_possess},
        {.sequence = 4, .actor = player->handle(), .target = npc->handle(), .param0 = 0, .kind = SimCommandKind::dm_set_vitals},
    }};
    std::array<Status, 4> statuses{};
    SimCommandAdmissionStats admit_stats{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, dm_cmds, statuses, &admit_stats));

    for (size_t i = 0; i < statuses.size(); ++i) {
        EXPECT_EQ(statuses[i], Status::forbidden) << "cmd index " << i;
    }
    EXPECT_EQ(admit_stats.admitted, 0u);
    EXPECT_EQ(admit_stats.rejected_unauthorized, 4u);
    EXPECT_FALSE(rt.world.clock.paused);
    EXPECT_EQ(compute_sim_world_hash(rt.world), hash_before);
    ASSERT_EQ(rt.peer_events[0].size(), 4u);
    for (const auto& ev : rt.peer_events[0]) {
        EXPECT_EQ(ev.kind, SimEventKind::command_rejected);
        EXPECT_EQ(ev.status, static_cast<uint8_t>(Status::forbidden));
    }
}

TEST(SimDmRuntime, MultiAreaJumpTeleportTargetNpcAndHooks)
{
    reset_kernel();
    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.dm_area_hooks", R"(
import core.object as O;

var a0_exit: int = 0;
var a1_enter: int = 0;

fn on_a0_exit(area: object, actor: object) { a0_exit += 1; }
fn on_a1_enter(area: object, actor: object) { a1_enter += 1; }
fn get_a0_exit(): int { return a0_exit; }
fn get_a1_enter(): int { return a1_enter; }
)"),
        nullptr);

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto* area0 = objects.make<nw::Area>();
    auto* area1 = objects.make<nw::Area>();
    auto* dm_actor = objects.make<nw::Creature>();
    auto* npc = objects.make<nw::Creature>();
    ASSERT_NE(area0, nullptr);
    ASSERT_NE(area1, nullptr);
    ASSERT_NE(dm_actor, nullptr);
    ASSERT_NE(npc, nullptr);
    area0->resref = nw::Resref{"dm_start"};
    area1->resref = nw::Resref{"dm_dest"};
    area0->creatures.push_back(dm_actor);
    area0->creatures.push_back(npc);
    components.get_or_create_visual(dm_actor->handle())->appearance = 6;
    components.get_or_create_visual(npc->handle())->appearance = 181;
    components.set_area(dm_actor->handle(), area0->handle().id);
    components.set_position(dm_actor->handle(), {3.0f, 3.0f, 0.0f});
    components.set_area(npc->handle(), area0->handle().id);
    components.set_position(npc->handle(), {6.0f, 3.0f, 0.0f});

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 502, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD102ULL, 0, 8));

    const std::array<SimAreaRegistration, 2> regs{{
        {.area_handle = area0->handle(), .template_resref = area0->resref},
        {.area_handle = area1->handle(), .template_resref = area1->resref},
    }};
    std::array<AreaInstanceId, 2> area_ids{};
    std::array<Status, 2> reg_statuses{};
    ASSERT_TRUE(register_sim_areas(rt.world, regs, area_ids, reg_statuses));
    ASSERT_EQ(reg_statuses[0], Status::ok);
    ASSERT_EQ(reg_statuses[1], Status::ok);

    rt.area_document_ids[area_ids[0].slot] = 101u;
    rt.area_document_ids[area_ids[1].slot] = 202u;
    rt.script_overrides[area0->handle().to_ull()] = SimObjectScripts{.on_exit = "test.dm_area_hooks:on_a0_exit"};
    rt.script_overrides[area1->handle().to_ull()] = SimObjectScripts{.on_enter = "test.dm_area_hooks:on_a1_enter"};

    // Initialize Detour nav on both areas so nav release/register is exercised too.
    nw::nav::NavTileBuildConfig nav_cfg{};
    nav_cfg.erosion_cells = 1;
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_ids[0].slot], make_flat_floor(2, 2), {}, nav_cfg, {}, 0.35f));
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_ids[1].slot], make_flat_floor(2, 2), {}, nav_cfg, {}, 0.35f));

    const std::array<SimActorSpawn, 2> spawns{{
        {.area = area_ids[0], .actor = dm_actor->handle(), .position = {3.0f, 3.0f, 0.0f}},
        {.area = area_ids[0], .actor = npc->handle(), .position = {6.0f, 3.0f, 0.0f}},
    }};
    std::array<uint32_t, 2> actor_indices{};
    std::array<Status, 2> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, actor_indices, spawn_statuses));
    ASSERT_EQ(spawn_statuses[0], Status::ok);
    ASSERT_EQ(spawn_statuses[1], Status::ok);
    std::array<nw::nav::NavStatus, 2> nav_reg{};
    ASSERT_TRUE(register_area_nav_actors(*find_sim_area(rt.world, area_ids[0]),
        rt.area_nav[area_ids[0].slot], actor_indices, nav_reg));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_ids[0], .actor = dm_actor->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));
    ASSERT_EQ(bind_status, Status::ok);
    rt.sessions[0].role = SimSessionRole::dm;
    rt.sessions[0].own_avatar = dm_actor->handle();
    rt.sessions[0].own_avatar_area = area_ids[0];

    // Establish initial Area 0 pose baseline so we can verify Area 1 forces a fresh baseline.
    {
        const uint32_t s = 0;
        SimPoseFrame initial_frame{};
        uint8_t has_frame = 0;
        ASSERT_TRUE(collect_sim_pose_frames(rt, {&s, 1}, {&initial_frame, 1}, {&has_frame, 1}));
        ASSERT_EQ(has_frame, 1u);
        EXPECT_EQ(initial_frame.area, area0->handle());
        EXPECT_FALSE(rt.sessions[0].needs_pose_baseline);
    }

    // An unreachable destination leaves the old pose, agent, binding and hooks intact.
    {
        const auto* area = find_sim_area(rt.world, area_ids[0]);
        const auto old_agent = area->routes[0].nav_agent;
        const auto old_position = area->poses[0].position;
        const std::array attempts{
            SimActorAreaTransfer{dm_actor->handle(), area_ids[0], {100, 100, 0}},
            SimActorAreaTransfer{dm_actor->handle(), area_ids[1], {100, 100, 0}}};
        std::array<Status, 2> statuses{};
        ASSERT_TRUE(transfer_sim_actors_between_areas(rt, attempts, statuses));
        EXPECT_EQ(statuses[0], Status::rejected);
        EXPECT_EQ(statuses[1], Status::rejected);
        EXPECT_EQ(rt.world.session_controls[0].area, area_ids[0]);
        EXPECT_EQ(area->routes[0].nav_agent, old_agent);
        EXPECT_EQ(area->poses[0].position, old_position);
        EXPECT_EQ(components.find_spatial(dm_actor->handle())->position, old_position);
        EXPECT_TRUE(area1->creatures.empty());
    }

    // 1. Same-area teleport (param0 = -1) moves DM within Area 0 without firing area_exit/enter.
    {
        const SimCommand tp_cmd{
            .sequence = 1,
            .actor = dm_actor->handle(),
            .point = {12.0f, 14.0f, 0.0f},
            .param0 = -1,
            .param1 = 1570,
            .kind = SimCommandKind::dm_jump_area,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&tp_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);

        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        EXPECT_EQ(rt.world.session_controls[0].area, area_ids[0]);
        const auto* a0 = find_sim_area(rt.world, area_ids[0]);
        ASSERT_NE(a0, nullptr);
        const auto& pose = a0->poses[rt.world.session_controls[0].actor_index];
        EXPECT_NEAR(pose.position.x, 12.0f, 0.25f);
        EXPECT_NEAR(pose.position.y, 14.0f, 0.25f);
        EXPECT_NEAR(pose.yaw, 1.57f, 1e-3f);
        EXPECT_EQ(read_script_int(smalls_rt, "test.dm_area_hooks", "get_a0_exit"), 0);
        EXPECT_EQ(read_script_int(smalls_rt, "test.dm_area_hooks", "get_a1_enter"), 0);
    }

    // 2. Cross-area DM jump from Area 0 -> Area 1.
    {
        const SimCommand jump_cmd{
            .sequence = 2,
            .actor = dm_actor->handle(),
            .point = {8.0f, 9.0f, 0.0f},
            .param0 = static_cast<int32_t>(area_ids[1].slot),
            .param1 = 0,
            .kind = SimCommandKind::dm_jump_area,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&jump_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);

        ++rt.world.clock.current_tick; // Off-cadence tick (1 % 3 != 0) to prove baseline forces frame!
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));

        EXPECT_EQ(rt.world.session_controls[0].area, area_ids[1]);
        EXPECT_EQ(rt.world.session_controls[0].actor, dm_actor->handle());
        EXPECT_EQ(rt.sessions[0].own_avatar_area, area_ids[1]);
        EXPECT_EQ(read_script_int(smalls_rt, "test.dm_area_hooks", "get_a0_exit"), 1);
        EXPECT_EQ(read_script_int(smalls_rt, "test.dm_area_hooks", "get_a1_enter"), 1);

        // Area::creatures and ObjectComponentSystem synced.
        EXPECT_EQ(std::count(area0->creatures.begin(), area0->creatures.end(), dm_actor), 0);
        EXPECT_EQ(std::count(area1->creatures.begin(), area1->creatures.end(), dm_actor), 1);
        const auto* sp = components.find_spatial(dm_actor->handle());
        ASSERT_NE(sp, nullptr);
        EXPECT_EQ(sp->area, area1->handle().id);
        EXPECT_NEAR(sp->position.x, 8.0f, 0.25f);
        EXPECT_NEAR(sp->position.y, 9.0f, 0.25f);

        // Fresh Area 1 baseline pose frame emitted even on off-cadence tick.
        const uint32_t s = 0;
        SimPoseFrame frame{};
        uint8_t has_frame = 0;
        ASSERT_TRUE(collect_sim_pose_frames(rt, {&s, 1}, {&frame, 1}, {&has_frame, 1}));
        ASSERT_EQ(has_frame, 1u);
        EXPECT_EQ(frame.area, area1->handle());
        EXPECT_NE(frame.flags & sim_pose_frame_flag_baseline, 0u);
        ASSERT_EQ(frame.actors.size(), 1u);
        EXPECT_EQ(frame.actors[0].actor, dm_actor->handle());

        // Reliable area_changed event carries Area 1 handle, slot, and document ID.
        SimEventBatch ev_batch{};
        uint8_t has_batch = 0;
        ASSERT_TRUE(collect_sim_event_batches(rt, {&s, 1}, {&ev_batch, 1}, {&has_batch, 1}));
        ASSERT_EQ(has_batch, 1u);
        bool saw_area_changed = false;
        for (const auto& ev : ev_batch.events) {
            if (ev.kind == SimEventKind::area_changed) {
                saw_area_changed = true;
                EXPECT_EQ(ev.source, dm_actor->handle());
                EXPECT_EQ(ev.target, area1->handle());
                EXPECT_EQ(ev.value0, static_cast<int32_t>(area_ids[1].slot));
                EXPECT_EQ(ev.value1, 202);
                EXPECT_EQ(ev.value2, 0);
            }
        }
        EXPECT_TRUE(saw_area_changed);
    }

    // 3. Resize and jump a wolf onto the DM's occupied point in the same tick.
    {
        ASSERT_TRUE(components.set_scale(npc->handle(), {2, 2, 2}));
        const SimCommand jump_npc{
            .sequence = 3,
            .actor = dm_actor->handle(),
            .target = npc->handle(),
            .point = {8.0f, 9.0f, 0.0f},
            .param0 = static_cast<int32_t>(area_ids[1].slot),
            .param1 = 0,
            .kind = SimCommandKind::dm_jump_area,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&jump_npc, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);

        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));

        const auto* a0 = find_sim_area(rt.world, area_ids[0]);
        const auto* a1 = find_sim_area(rt.world, area_ids[1]);
        ASSERT_NE(a0, nullptr);
        ASSERT_NE(a1, nullptr);
        EXPECT_FALSE(a0->actor_index_by_handle.contains(npc->handle().to_ull()));
        EXPECT_TRUE(a1->actor_index_by_handle.contains(npc->handle().to_ull()));
        const auto& landing = a1->poses[a1->actor_index_by_handle.at(npc->handle().to_ull())];
        const auto& dm = a1->poses[rt.world.session_controls[0].actor_index];
        EXPECT_FLOAT_EQ(landing.collision_radius, 1.4f);
        EXPECT_NEAR(glm::distance(landing.position, dm.position), 1.9f, 0.01f);
        EXPECT_EQ(components.find_spatial(npc->handle())->position, landing.position);
        EXPECT_EQ(read_script_int(smalls_rt, "test.dm_area_hooks", "get_a0_exit"), 2);
        EXPECT_EQ(read_script_int(smalls_rt, "test.dm_area_hooks", "get_a1_enter"), 2);
    }

    // 4. DM auto-position area jump lands near the target area center (not corner 0,0,0).
    {
        area0->width = 2;
        area0->height = 2;
        const SimCommand jump_center{
            .sequence = 4,
            .actor = dm_actor->handle(),
            .point = {0.0f, 0.0f, 0.0f},
            .param0 = static_cast<int32_t>(area_ids[0].slot),
            .param1 = 0,
            .kind = SimCommandKind::dm_jump_area,
            .flags = sim_command_flag_auto_position,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&jump_center, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);

        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));

        EXPECT_EQ(rt.world.session_controls[0].area, area_ids[0]);
        const auto* a0 = find_sim_area(rt.world, area_ids[0]);
        ASSERT_NE(a0, nullptr);
        const auto& pose = a0->poses[rt.world.session_controls[0].actor_index];
        EXPECT_NEAR(pose.position.x, 10.0f, 0.5f);
        EXPECT_NEAR(pose.position.y, 10.0f, 0.5f);
    }

    // A failed landing must leave the avatar dead in the source area.
    const auto actor = dm_actor->handle();
    smalls_rt.profile_object_instantiated(actor);
    ASSERT_TRUE(components.set_vitals(actor, 9, 9));
    rt.entry_area = area_ids[1];
    rt.entry_position = {100, 100, 0};
    const SimCommand kill{.sequence = 5, .actor = actor, .target = actor, .param0 = 0, .kind = SimCommandKind::dm_set_vitals};
    Status result{};
    SimTickStats stats{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&kill, 1}, {&result, 1}));
    ASSERT_EQ(result, Status::ok);
    ASSERT_TRUE(step_sim_world(rt, stats));
    ASSERT_EQ(components.find_vitals(actor)->hp_current, 0);
    const SimCommand blocked{.sequence = 6, .actor = actor, .kind = SimCommandKind::respawn};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&blocked, 1}, {&result, 1}));
    ASSERT_EQ(result, Status::ok);
    ASSERT_TRUE(step_sim_world(rt, stats));
    EXPECT_EQ(components.find_vitals(actor)->hp_current, 0);
    EXPECT_EQ(rt.world.session_controls[0].area, area_ids[0]);

    // Only one valid request can commit. Ignore client placement, stale
    // movement and a second button press in the same batch.
    rt.entry_position = {3, 3, 0};
    const std::array attempts{
        SimCommand{.sequence = 7, .actor = npc->handle(), .kind = SimCommandKind::respawn},
        SimCommand{.sequence = 8, .actor = actor, .point = {9, 9, 0}, .kind = SimCommandKind::respawn},
        SimCommand{.sequence = 9, .actor = actor, .point = {11, 11, 0}, .kind = SimCommandKind::move_to},
        SimCommand{.sequence = 10, .actor = actor, .kind = SimCommandKind::respawn},
        SimCommand{.sequence = 11, .actor = actor, .kind = SimCommandKind::respawn}};
    std::array<Status, attempts.size()> results{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, attempts, results));
    EXPECT_EQ(results[0], Status::forbidden);
    ASSERT_TRUE(step_sim_world(rt, stats));
    EXPECT_EQ(stats.admission.rejected_invalid, 3u);
    EXPECT_EQ(stats.admission.admitted, 1u);
    const auto& binding = rt.world.session_controls[0];
    ASSERT_EQ(binding.area, rt.entry_area);
    EXPECT_EQ(binding.actor, actor);
    EXPECT_EQ(rt.sessions[0].own_avatar_area, rt.entry_area);
    EXPECT_EQ(components.find_vitals(actor)->hp_current, 9);
    const auto& pose = find_sim_area(rt.world, binding.area)->poses[binding.actor_index];
    EXPECT_FALSE(pose.flags & pose_flag_dead);
    EXPECT_NEAR(pose.position.x, 3.0f, 0.1f);
    EXPECT_NEAR(pose.position.y, 3.0f, 0.1f);
}

TEST(SimDmRuntime, PauseAndUnpauseWorkWhileClockIsPaused)
{
    reset_kernel();
    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* dm_actor = objects.make<nw::Creature>();
    auto* player_actor = objects.make<nw::Creature>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(dm_actor, nullptr);
    ASSERT_NE(player_actor, nullptr);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 503, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD103ULL, 0, 8));

    const SimAreaRegistration reg{.area_handle = area->handle(), .template_resref = nw::Resref{"pause_area"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);

    const std::array<SimActorSpawn, 2> spawns{{
        {.area = area_id, .actor = dm_actor->handle(), .position = {2.0f, 2.0f, 0.0f}},
        {.area = area_id, .actor = player_actor->handle(), .position = {5.0f, 2.0f, 0.0f}},
    }};
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, spawn_statuses));

    const std::array<SimSessionControlRequest, 2> binds{{
        {.session_index = 0, .area = area_id, .actor = dm_actor->handle()},
        {.session_index = 1, .area = area_id, .actor = player_actor->handle()},
    }};
    std::array<Status, 2> bind_statuses{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, binds, bind_statuses));
    rt.sessions[0].role = SimSessionRole::dm;
    rt.sessions[1].role = SimSessionRole::player;

    // Clear initial baselines.
    {
        const std::array<uint32_t, 2> sessions{0, 1};
        std::array<SimPoseFrame, 2> frames{};
        std::array<uint8_t, 2> has{};
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has));
        EXPECT_EQ(frames[0].flags & sim_pose_frame_flag_paused, 0u);
        EXPECT_EQ(frames[1].flags & sim_pose_frame_flag_paused, 0u);
    }

    // Invalid pause param0 rejects cleanly without pausing.
    {
        const SimCommand bad_pause{
            .sequence = 1,
            .actor = dm_actor->handle(),
            .param0 = 2,
            .kind = SimCommandKind::dm_set_paused,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&bad_pause, 1}, {&res, 1}));
        EXPECT_EQ(res, Status::invalid_input);
        EXPECT_FALSE(rt.world.clock.paused);
    }

    // DM pauses the world.
    {
        const SimCommand pause_cmd{
            .sequence = 1,
            .actor = dm_actor->handle(),
            .param0 = 1,
            .kind = SimCommandKind::dm_set_paused,
        };
        Status res{};
        SimCommandAdmissionStats stats{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&pause_cmd, 1}, {&res, 1}, &stats));
        EXPECT_EQ(res, Status::ok);
        EXPECT_EQ(stats.admitted, 1u);
        EXPECT_TRUE(rt.world.clock.paused);
    }

    // step_sim_world returns false while paused; pose frame carries sim_pose_frame_flag_paused.
    {
        SimTickStats tick_stats{};
        EXPECT_FALSE(step_sim_world(rt, tick_stats));

        const std::array<uint32_t, 2> sessions{0, 1};
        std::array<SimPoseFrame, 2> frames{};
        std::array<uint8_t, 2> has{};
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has));
        EXPECT_EQ(has[0], 1u);
        EXPECT_EQ(has[1], 1u);
        EXPECT_NE(frames[0].flags & sim_pose_frame_flag_paused, 0u);
        EXPECT_NE(frames[1].flags & sim_pose_frame_flag_paused, 0u);

        // Subsequent paused poll emits no duplicate pose frames until state changes.
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has));
        EXPECT_EQ(has[0], 0u);
        EXPECT_EQ(has[1], 0u);
    }

    // Player gameplay command rejects with rejected_paused; player unpause attempt rejects with forbidden.
    {
        const std::array<SimCommand, 2> player_cmds{{
            {.sequence = 1, .actor = player_actor->handle(), .point = {8.0f, 8.0f, 0.0f}, .kind = SimCommandKind::move_to},
            {.sequence = 2, .actor = player_actor->handle(), .param0 = 0, .kind = SimCommandKind::dm_set_paused},
        }};
        std::array<Status, 2> res{};
        SimCommandAdmissionStats stats{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 1, player_cmds, res, &stats));
        EXPECT_EQ(res[0], Status::rejected);
        EXPECT_EQ(res[1], Status::forbidden);
        EXPECT_EQ(stats.rejected_paused, 1u);
        EXPECT_EQ(stats.rejected_unauthorized, 1u);
        EXPECT_TRUE(rt.world.clock.paused);
    }

    // DM unpauses while paused -> accepted immediately, simulation steps cleanly again.
    {
        const SimCommand unpause_cmd{
            .sequence = 2,
            .actor = dm_actor->handle(),
            .param0 = 0,
            .kind = SimCommandKind::dm_set_paused,
        };
        Status res{};
        SimCommandAdmissionStats stats{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&unpause_cmd, 1}, {&res, 1}, &stats));
        EXPECT_EQ(res, Status::ok);
        EXPECT_EQ(stats.admitted, 1u);
        EXPECT_FALSE(rt.world.clock.paused);

        SimTickStats tick_stats{};
        EXPECT_TRUE(step_sim_world(rt, tick_stats));

        const std::array<uint32_t, 2> sessions{0, 1};
        std::array<SimPoseFrame, 2> frames{};
        std::array<uint8_t, 2> has{};
        ASSERT_TRUE(collect_sim_pose_frames(rt, sessions, frames, has));
        EXPECT_EQ(has[0], 1u);
        EXPECT_EQ(frames[0].flags & sim_pose_frame_flag_paused, 0u);
    }
}

TEST(SimDmRuntime, PossessUnpossessAndDisconnectWhilePossessing)
{
    reset_kernel();
    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto* area0 = objects.make<nw::Area>();
    auto* area1 = objects.make<nw::Area>();
    auto* npc = objects.make<nw::Creature>();
    auto* other_player = objects.make<nw::Creature>();
    ASSERT_NE(area0, nullptr);
    ASSERT_NE(area1, nullptr);
    ASSERT_NE(npc, nullptr);
    ASSERT_NE(other_player, nullptr);

    area0->resref = nw::Resref{"pos_area0"};
    area1->resref = nw::Resref{"pos_area1"};
    area0->creatures.push_back(npc);
    area0->creatures.push_back(other_player);
    components.set_area(npc->handle(), area0->handle().id);
    components.set_position(npc->handle(), {6.0f, 6.0f, 0.0f});
    components.set_area(other_player->handle(), area0->handle().id);
    components.set_position(other_player->handle(), {9.0f, 6.0f, 0.0f});

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 504, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD104ULL, 0, 8));

    const std::array<SimAreaRegistration, 2> regs{{
        {.area_handle = area0->handle(), .template_resref = area0->resref},
        {.area_handle = area1->handle(), .template_resref = area1->resref},
    }};
    std::array<AreaInstanceId, 2> area_ids{};
    std::array<Status, 2> reg_statuses{};
    ASSERT_TRUE(register_sim_areas(rt.world, regs, area_ids, reg_statuses));
    rt.entry_area = area_ids[0];
    rt.entry_position = {2.0f, 2.0f, 0.0f};
    rt.area_document_ids[area_ids[0].slot] = 55u;

    nw::nav::NavTileBuildConfig nav_cfg{};
    nav_cfg.erosion_cells = 1;
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_ids[0].slot], make_flat_floor(2, 2), {}, nav_cfg, {}, 0.35f));
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_ids[1].slot], make_flat_floor(2, 2), {}, nav_cfg, {}, 0.35f));

    const std::array<SimActorSpawn, 2> spawns{{
        {.area = area_ids[0], .actor = npc->handle(), .position = {6.0f, 6.0f, 0.0f}},
        {.area = area_ids[0], .actor = other_player->handle(), .position = {9.0f, 6.0f, 0.0f}},
    }};
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, spawn_statuses));
    std::array<nw::nav::NavStatus, 2> nav_reg{};
    ASSERT_TRUE(register_area_nav_actors(*find_sim_area(rt.world, area_ids[0]),
        rt.area_nav[area_ids[0].slot], indices, nav_reg));

    // Bind session 1 to other_player, and join session 0 as DM with a join-spawned own_avatar.
    const SimSessionControlRequest bind_p1{.session_index = 1, .area = area_ids[0], .actor = other_player->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_p1, 1}, {&bind_status, 1}));

    rt.sessions[0].role = SimSessionRole::dm;
    nw::ObjectHandle dm_avatar{};
    AreaInstanceId dm_area{};
    std::string diag;
    ASSERT_TRUE(bind_sim_session_on_join(rt, 0, dm_avatar, dm_area, diag)) << diag;
    ASSERT_TRUE(rt.sessions[0].owns_spawned_actor);
    EXPECT_EQ(rt.sessions[0].own_avatar, dm_avatar);

    // Reject possessing another session's controlled actor.
    {
        const SimCommand bad_pos{
            .sequence = 1,
            .actor = dm_avatar,
            .target = other_player->handle(),
            .kind = SimCommandKind::dm_possess,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&bad_pos, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        EXPECT_EQ(rt.world.session_controls[0].actor, dm_avatar);
        EXPECT_EQ(tick_stats.admission.rejected_invalid, 1u);
        clear_sim_tick_events(rt);
    }

    // Possess NPC -> control_changed(value0=1), then move NPC with move_axis.
    {
        const SimCommand pos_cmd{
            .sequence = 2,
            .actor = dm_avatar,
            .target = npc->handle(),
            .kind = SimCommandKind::dm_possess,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&pos_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        EXPECT_EQ(rt.world.session_controls[0].actor, npc->handle());
        EXPECT_EQ(rt.sessions[0].own_avatar, dm_avatar);

        const uint32_t s = 0;
        SimEventBatch ev_batch{};
        uint8_t has_batch = 0;
        ASSERT_TRUE(collect_sim_event_batches(rt, {&s, 1}, {&ev_batch, 1}, {&has_batch, 1}));
        ASSERT_EQ(has_batch, 1u);
        bool saw_control = false;
        for (const auto& ev : ev_batch.events) {
            if (ev.kind == SimEventKind::control_changed) {
                saw_control = true;
                EXPECT_EQ(ev.source, dm_avatar);
                EXPECT_EQ(ev.target, npc->handle());
                EXPECT_EQ(ev.value0, 1);
            }
        }
        EXPECT_TRUE(saw_control);

        // Move possessed NPC forward for several ticks.
        const glm::vec3 start_pos = find_sim_area(rt.world, area_ids[0])
                                        ->poses[rt.world.session_controls[0].actor_index]
                                        .position;
        for (uint64_t seq = 3; seq < 13; ++seq) {
            const SimCommand move_cmd{
                .sequence = seq,
                .actor = npc->handle(),
                .point = {0.0f, 1.0f, 0.0f},
                .kind = SimCommandKind::move_axis,
            };
            ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&move_cmd, 1}, {&res, 1}));
            ASSERT_EQ(res, Status::ok);
            ASSERT_TRUE(step_sim_world(rt, tick_stats));
        }
        const glm::vec3 moved_pos = find_sim_area(rt.world, area_ids[0])
                                        ->poses[rt.world.session_controls[0].actor_index]
                                        .position;
        EXPECT_GT(glm::distance(start_pos, moved_pos), 0.1f);
    }

    // Jump possessed NPC to Area 1, then unpossess back to own_avatar in Area 0 -> emits BOTH area_changed and control_changed!
    {
        const SimCommand jump_npc_a1{
            .sequence = 20,
            .actor = npc->handle(),
            .point = {7.0f, 7.0f, 0.0f},
            .param0 = static_cast<int32_t>(area_ids[1].slot),
            .param1 = 0,
            .kind = SimCommandKind::dm_jump_area,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&jump_npc_a1, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        EXPECT_EQ(rt.world.session_controls[0].area, area_ids[1]);
        EXPECT_EQ(rt.world.session_controls[0].actor, npc->handle());
        clear_sim_tick_events(rt);

        const SimCommand unpossess_cmd{
            .sequence = 21,
            .actor = npc->handle(),
            .target = nw::ObjectHandle{},
            .kind = SimCommandKind::dm_possess,
        };
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&unpossess_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        ASSERT_TRUE(step_sim_world(rt, tick_stats));

        EXPECT_EQ(rt.world.session_controls[0].actor, dm_avatar);
        EXPECT_EQ(rt.world.session_controls[0].area, area_ids[0]);

        const uint32_t s = 0;
        SimEventBatch ev_batch{};
        uint8_t has_batch = 0;
        ASSERT_TRUE(collect_sim_event_batches(rt, {&s, 1}, {&ev_batch, 1}, {&has_batch, 1}));
        ASSERT_EQ(has_batch, 1u);
        bool saw_area_changed = false;
        bool saw_control_changed = false;
        for (const auto& ev : ev_batch.events) {
            if (ev.kind == SimEventKind::area_changed) {
                saw_area_changed = true;
                EXPECT_EQ(ev.source, dm_avatar);
                EXPECT_EQ(ev.target, area0->handle());
                EXPECT_EQ(ev.value0, static_cast<int32_t>(area_ids[0].slot));
                EXPECT_EQ(ev.value1, 55);
            } else if (ev.kind == SimEventKind::control_changed) {
                saw_control_changed = true;
                EXPECT_EQ(ev.source, npc->handle());
                EXPECT_EQ(ev.target, dm_avatar);
                EXPECT_EQ(ev.value0, 0);
            }
        }
        EXPECT_TRUE(saw_area_changed);
        EXPECT_TRUE(saw_control_changed);
    }

    // Move NPC back to Area 0, possess NPC again, then disconnect while possessing:
    // MUST destroy ONLY dm_avatar (own_avatar) and leave NPC alive in Area 0!
    {
        const SimActorAreaTransfer bring_back{
            .actor = npc->handle(),
            .target_area = area_ids[0],
            .position = {6.0f, 6.0f, 0.0f},
        };
        Status tr_status{};
        ASSERT_TRUE(transfer_sim_actors_between_areas(rt, {&bring_back, 1}, {&tr_status, 1}));
        ASSERT_EQ(tr_status, Status::ok);

        const SimCommand possess_again{
            .sequence = 22,
            .actor = dm_avatar,
            .target = npc->handle(),
            .kind = SimCommandKind::dm_possess,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&possess_again, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        ASSERT_EQ(rt.world.session_controls[0].actor, npc->handle());

        release_sim_session_on_disconnect(rt, 0);

        EXPECT_FALSE(rt.world.session_controls[0].bound());
        EXPECT_FALSE(objects.valid(dm_avatar));
        EXPECT_TRUE(objects.valid(npc->handle()));
        const auto* a0 = find_sim_area(rt.world, area_ids[0]);
        ASSERT_NE(a0, nullptr);
        EXPECT_FALSE(a0->actor_index_by_handle.contains(dm_avatar.to_ull()));
        EXPECT_TRUE(a0->actor_index_by_handle.contains(npc->handle().to_ull()));
        EXPECT_EQ(std::count(area0->creatures.begin(), area0->creatures.end(), npc), 1);
    }
}

TEST(SimDmRuntime, SetVitalsKillsWithDeathHookHealsAndClamps)
{
    reset_kernel();
    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.dm_vitals_hooks", R"(
import core.object as O;

var death_count: int = 0;

fn on_cre_death(cre: object, other: object) { death_count += 1; }
fn get_death_count(): int { return death_count; }
)"),
        nullptr);
    ASSERT_NE(smalls_rt.load_module_from_source("test.dm_vitals_setup", R"(
import nwn1.propsets as Props;
import core.types as T;

fn set_cre_death(cre: Creature, script: string) {
    var cs = get_propset!(Props.CreatureDescriptor)(cre);
    cs.on_death = T.resref(script);
}
)"),
        nullptr);

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto* area = objects.make<nw::Area>();
    auto* dm_actor = objects.make<nw::Creature>();
    auto* victim = objects.make<nw::Creature>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(dm_actor, nullptr);
    ASSERT_NE(victim, nullptr);

    smalls_rt.profile_object_instantiated(victim->handle());
    auto victim_arg = nw::smalls::Value::make_object(victim->handle());
    victim_arg.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::creature);
    const auto set_res = smalls_rt.execute_script("test.dm_vitals_setup", "set_cre_death", {
                                                                                               victim_arg,
                                                                                               nw::smalls::Value::make_string(smalls_rt.alloc_string("test.dm_vitals_hooks:on_cre_death")),
                                                                                           });
    ASSERT_TRUE(set_res.ok()) << set_res.error_message;

    auto* vitals = components.get_or_create_vitals(victim->handle());
    ASSERT_NE(vitals, nullptr);
    vitals->hp_max = 40;
    vitals->hp_current = 40;

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 505, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD105ULL, 0, 8));

    const SimAreaRegistration reg{.area_handle = area->handle(), .template_resref = nw::Resref{"vitals_area"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&reg, 1}, {&area_id, 1}, {&reg_status, 1}));

    const std::array<SimActorSpawn, 2> spawns{{
        {.area = area_id, .actor = dm_actor->handle(), .position = {2.0f, 2.0f, 0.0f}},
        {.area = area_id, .actor = victim->handle(), .position = {4.0f, 2.0f, 0.0f}},
    }};
    std::array<uint32_t, 2> indices{};
    std::array<Status, 2> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, spawns, indices, spawn_statuses));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = dm_actor->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(rt.world, {&bind_req, 1}, {&bind_status, 1}));
    rt.sessions[0].role = SimSessionRole::dm;

    // 1. Out-of-range param0 (< -1) rejects cleanly without modifying vitals.
    {
        const SimCommand bad_cmd{
            .sequence = 1,
            .actor = dm_actor->handle(),
            .target = victim->handle(),
            .param0 = -2,
            .kind = SimCommandKind::dm_set_vitals,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&bad_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        EXPECT_EQ(tick_stats.admission.rejected_invalid, 1u);
        EXPECT_EQ(vitals->hp_current, 40);
    }

    // 2. Kill creature (param0 = 0) -> sets hp=0, pose_flag_dead, emits vitals_changed, fires creature_death!
    {
        const SimCommand kill_cmd{
            .sequence = 2,
            .actor = dm_actor->handle(),
            .target = victim->handle(),
            .param0 = 0,
            .kind = SimCommandKind::dm_set_vitals,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&kill_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));

        EXPECT_EQ(vitals->hp_current, 0);
        const auto* sim_area = find_sim_area(rt.world, area_id);
        ASSERT_NE(sim_area, nullptr);
        EXPECT_NE(sim_area->poses[indices[1]].flags & pose_flag_dead, 0u);
        EXPECT_EQ(read_script_int(smalls_rt, "test.dm_vitals_hooks", "get_death_count"), 1);

        const uint32_t s = 0;
        SimEventBatch ev_batch{};
        uint8_t has_batch = 0;
        ASSERT_TRUE(collect_sim_event_batches(rt, {&s, 1}, {&ev_batch, 1}, {&has_batch, 1}));
        ASSERT_EQ(has_batch, 1u);
        bool saw_vitals = false;
        for (const auto& ev : ev_batch.events) {
            if (ev.kind == SimEventKind::vitals_changed && ev.target == victim->handle()) {
                saw_vitals = true;
                EXPECT_EQ(ev.value0, 0);
                EXPECT_EQ(ev.value1, 40);
            }
        }
        EXPECT_TRUE(saw_vitals);
    }

    // 3. Full heal (param0 = -1) -> restores hp_max (40) and clears pose_flag_dead.
    {
        const SimCommand heal_cmd{
            .sequence = 3,
            .actor = dm_actor->handle(),
            .target = victim->handle(),
            .param0 = -1,
            .kind = SimCommandKind::dm_set_vitals,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&heal_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));

        EXPECT_EQ(vitals->hp_current, 40);
        const auto* sim_area = find_sim_area(rt.world, area_id);
        ASSERT_NE(sim_area, nullptr);
        EXPECT_EQ(sim_area->poses[indices[1]].flags & pose_flag_dead, 0u);
    }

    // 4. Value above hp_max clamps to hp_max.
    {
        const SimCommand overheal_cmd{
            .sequence = 4,
            .actor = dm_actor->handle(),
            .target = victim->handle(),
            .param0 = 999,
            .kind = SimCommandKind::dm_set_vitals,
        };
        Status res{};
        ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&overheal_cmd, 1}, {&res, 1}));
        ASSERT_EQ(res, Status::ok);
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        EXPECT_EQ(vitals->hp_current, 40);
    }
}

class SimDmLoopback : public ::testing::Test {
protected:
    World world;
    Transport transport;
    SimRuntime sim_rt;
    std::array<HSteamNetConnection, 2> clients{k_HSteamNetConnection_Invalid, k_HSteamNetConnection_Invalid};
    std::array<AccessToken, 2> credentials{};
    std::array<uint64_t, 2> next_seq{1, 1};

    void SetUp() override { reset_kernel(); }

    void TearDown() override
    {
        if (transport.sockets) {
            for (auto& conn : clients) {
                if (conn != k_HSteamNetConnection_Invalid) {
                    transport.sockets->CloseConnection(conn, 0, "Test complete", false);
                    conn = k_HSteamNetConnection_Invalid;
                }
            }
        }
        close_transport(transport);
    }

    void start_host(RunMode mode, uint32_t area_capacity = 8)
    {
        ASSERT_TRUE(initialize_world(world, 888, 2));
        if (mode != RunMode::edit_workspace) {
            ASSERT_TRUE(initialize_sim_runtime(sim_rt, world, mode, 0xD201ULL, 0, area_capacity));
        }

        credentials[0].fill(0x11);
        credentials[1].fill(0x22);
        std::string diagnostic;
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t i = 0; i < 64; ++i) {
            const auto port = static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000);
            if (open_transport(transport, world, credentials, port, diagnostic, {}, {})) {
                break;
            }
        }
        ASSERT_NE(transport.sockets, nullptr) << diagnostic;
        ASSERT_TRUE(configure_transport_run_mode(transport, mode, diagnostic)) << diagnostic;
        if (mode != RunMode::edit_workspace) {
            ASSERT_TRUE(attach_sim_runtime(transport, sim_rt, diagnostic)) << diagnostic;
        }
    }

    void pump()
    {
        TransportStats stats{};
        EXPECT_TRUE(pump_transport(transport, stats));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    void connect_raw(size_t idx)
    {
        SteamNetworkingIPAddr address{};
        address.SetIPv4(0x7F000001u, transport.port);
        clients[idx] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        ASSERT_NE(clients[idx], k_HSteamNetConnection_Invalid);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            pump();
            SteamNetConnectionInfo_t info{};
            if (transport.sockets->GetConnectionInfo(clients[idx], &info)
                && info.m_eState == k_ESteamNetworkingConnectionState_Connected) {
                return;
            }
        }
        FAIL() << "Client " << idx << " failed to connect";
    }

    void send_json(size_t idx, const Json& msg)
    {
        const std::string text = msg.dump();
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[idx], text.data(),
                      static_cast<uint32_t>(text.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }

    void send_sim_command(size_t idx, SimCommand cmd)
    {
        cmd.sequence = next_seq[idx]++;
        SimCommandPacket pkt;
        pkt.world = world.incarnation;
        pkt.commands = {cmd};
        std::string wire;
        std::string error;
        ASSERT_TRUE(encode_sim_commands({&pkt, 1}, {&wire, 1}, error)) << error;
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[idx], wire.data(),
                      static_cast<uint32_t>(wire.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }

    Json receive_json(size_t idx)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            pump();
            SteamNetworkingMessage_t* msg = nullptr;
            if (transport.sockets->ReceiveMessagesOnConnection(clients[idx], &msg, 1) == 1) {
                std::string payload(static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
                msg->Release();
                return Json::parse(payload);
            }
        }
        return Json{};
    }

    struct ReceivedSim {
        std::vector<SimPoseFrame> poses;
        std::vector<SimEventBatch> events;
    };

    void drain_sim(size_t idx, ReceivedSim& out)
    {
        SteamNetworkingMessage_t* msgs[32]{};
        const int count = transport.sockets->ReceiveMessagesOnConnection(clients[idx], msgs, 32);
        for (int i = 0; i < count; ++i) {
            const std::string_view sv(static_cast<const char*>(msgs[i]->m_pData),
                static_cast<size_t>(msgs[i]->m_cbSize));
            std::string error;
            if (sv.starts_with("RNSP")) {
                SimPoseFrame frame{};
                if (decode_sim_pose_frames({&sv, 1}, {&frame, 1}, error)) {
                    out.poses.push_back(std::move(frame));
                }
            } else if (sv.starts_with("RNSE")) {
                SimEventBatch batch{};
                if (decode_sim_event_batches({&sv, 1}, {&batch, 1}, error)) {
                    out.events.push_back(std::move(batch));
                }
            }
            msgs[i]->Release();
        }
    }
};

TEST_F(SimDmLoopback, DmRoleRejectedInEditWorkspaceMode)
{
    ASSERT_NO_FATAL_FAILURE(start_host(RunMode::edit_workspace));
    connect_raw(0);
    send_json(0, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '1')}, {"role", "dm"}});
    const Json reply = receive_json(0);
    ASSERT_TRUE(reply.is_object());
    EXPECT_EQ(reply["kind"], "error");
    EXPECT_EQ(reply["status"], "forbidden");
}

TEST_F(SimDmLoopback, DmHandshakeListsAreasAndJumpDeliversAreaChangedAndBaseline)
{
    ASSERT_NO_FATAL_FAILURE(start_host(RunMode::live_game));
    auto& objects = nw::kernel::objects();
    auto* area0 = objects.make<nw::Area>();
    auto* area1 = objects.make<nw::Area>();
    ASSERT_NE(area0, nullptr);
    ASSERT_NE(area1, nullptr);
    area0->resref = nw::Resref{"gns_area0"};
    area1->resref = nw::Resref{"gns_area1"};

    const std::array<SimAreaRegistration, 2> regs{{
        {.area_handle = area0->handle(), .template_resref = area0->resref},
        {.area_handle = area1->handle(), .template_resref = area1->resref},
    }};
    std::array<AreaInstanceId, 2> area_ids{};
    std::array<Status, 2> reg_statuses{};
    ASSERT_TRUE(register_sim_areas(sim_rt.world, regs, area_ids, reg_statuses));
    ASSERT_EQ(reg_statuses[0], Status::ok);
    ASSERT_EQ(reg_statuses[1], Status::ok);
    sim_rt.entry_area = area_ids[0];
    sim_rt.entry_position = {2.0f, 2.0f, 0.0f};
    sim_rt.area_document_ids[area_ids[0].slot] = 11u;
    sim_rt.area_document_ids[area_ids[1].slot] = 22u;

    // Peer 0 connects as DM; Peer 1 connects as default player.
    connect_raw(0);
    send_json(0, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '1')}, {"role", "dm"}});
    const Json dep0 = receive_json(0);
    ASSERT_EQ(dep0["kind"], "module_dependencies");
    send_json(0, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", std::to_string(world.incarnation)}});
    const Json ready0 = receive_json(0);
    ASSERT_EQ(ready0["kind"], "session_ready");
    EXPECT_EQ(ready0["role"], "dm");
    ASSERT_TRUE(ready0.contains("areas"));
    ASSERT_TRUE(ready0["areas"].is_array());
    ASSERT_EQ(ready0["areas"].size(), 2u);
    EXPECT_EQ(ready0["areas"][0]["area_slot"], area_ids[0].slot);
    EXPECT_EQ(ready0["areas"][0]["area_handle"], area0->handle().to_ull());
    EXPECT_EQ(ready0["areas"][0]["area_resref"], "gns_area0");
    EXPECT_EQ(ready0["areas"][0]["area_document_id"], 11u);
    EXPECT_EQ(ready0["areas"][1]["area_slot"], area_ids[1].slot);
    EXPECT_EQ(ready0["areas"][1]["area_handle"], area1->handle().to_ull());
    EXPECT_EQ(ready0["areas"][1]["area_resref"], "gns_area1");
    EXPECT_EQ(ready0["areas"][1]["area_document_id"], 22u);

    const nw::ObjectHandle dm_actor = nw::ObjectHandle::from_ull(std::stoull(ready0["actor"].get<std::string>()));

    connect_raw(1);
    send_json(1, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '2')}});
    const Json dep1 = receive_json(1);
    ASSERT_EQ(dep1["kind"], "module_dependencies");
    send_json(1, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", std::to_string(world.incarnation)}});
    const Json ready1 = receive_json(1);
    ASSERT_EQ(ready1["kind"], "session_ready");
    EXPECT_EQ(ready1["role"], "player");
    EXPECT_FALSE(ready1.contains("areas"));

    // Publish initial Area 0 baseline and drain it.
    {
        SimPublishStats pub_stats{};
        ASSERT_TRUE(publish_sim_views(transport, sim_rt, pub_stats));
        ReceivedSim initial_rx;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (initial_rx.poses.empty() && std::chrono::steady_clock::now() < deadline) {
            pump();
            drain_sim(0, initial_rx);
        }
        ASSERT_FALSE(initial_rx.poses.empty());
        EXPECT_EQ(initial_rx.poses.back().area, area0->handle());
    }

    // Send dm_jump_area over GNS from DM peer -> Area 1.
    send_sim_command(0, SimCommand{
                            .actor = dm_actor,
                            .point = {9.0f, 10.0f, 0.0f},
                            .param0 = static_cast<int32_t>(area_ids[1].slot),
                            .param1 = 0,
                            .kind = SimCommandKind::dm_jump_area,
                        });

    ReceivedSim rx0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool saw_area_changed = false;
    bool saw_area1_baseline = false;
    while ((!saw_area_changed || !saw_area1_baseline) && std::chrono::steady_clock::now() < deadline) {
        pump();
        ++sim_rt.world.clock.current_tick;
        SimTickStats tick_stats{};
        ASSERT_TRUE(step_sim_world(sim_rt, tick_stats));
        SimPublishStats pub_stats{};
        ASSERT_TRUE(publish_sim_views(transport, sim_rt, pub_stats));
        drain_sim(0, rx0);

        for (const auto& batch : rx0.events) {
            for (const auto& ev : batch.events) {
                if (ev.kind == SimEventKind::area_changed
                    && ev.source == dm_actor
                    && ev.target == area1->handle()
                    && ev.value0 == static_cast<int32_t>(area_ids[1].slot)
                    && ev.value1 == 22) {
                    saw_area_changed = true;
                }
            }
        }
        for (const auto& pose : rx0.poses) {
            if (pose.area == area1->handle()
                && (pose.flags & sim_pose_frame_flag_baseline) != 0u) {
                saw_area1_baseline = true;
            }
        }
    }

    EXPECT_TRUE(saw_area_changed);
    EXPECT_TRUE(saw_area1_baseline);
}

TEST_F(SimDmLoopback, LargeWorld650AreasStreamsChunkedDmCatalogUnderWireLimit)
{
    constexpr uint32_t k_area_count = 650;
    ASSERT_NO_FATAL_FAILURE(start_host(RunMode::live_game, k_area_count));
    auto& objects = nw::kernel::objects();

    std::vector<nw::Area*> areas;
    std::vector<SimAreaRegistration> regs;
    areas.reserve(k_area_count);
    regs.reserve(k_area_count);
    for (uint32_t i = 0; i < k_area_count; ++i) {
        auto* area = objects.make<nw::Area>();
        ASSERT_NE(area, nullptr);
        area->resref = nw::Resref{fmt::format("pw_area_{:03}", i)};
        areas.push_back(area);
        regs.push_back(SimAreaRegistration{
            .area_handle = area->handle(),
            .template_resref = area->resref,
        });
    }

    std::vector<AreaInstanceId> area_ids(k_area_count);
    std::vector<Status> reg_statuses(k_area_count, Status::invalid_input);
    ASSERT_TRUE(register_sim_areas(sim_rt.world, regs, area_ids, reg_statuses));
    for (uint32_t i = 0; i < k_area_count; ++i) {
        ASSERT_EQ(reg_statuses[i], Status::ok);
        sim_rt.area_document_ids[area_ids[i].slot] = i + 100u;
    }
    sim_rt.entry_area = area_ids[0];
    sim_rt.entry_position = {1.0f, 1.0f, 0.0f};

    connect_raw(0);
    send_json(0, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '1')}, {"role", "dm"}});
    const Json dep0 = receive_json(0);
    ASSERT_EQ(dep0["kind"], "module_dependencies");
    send_json(0, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", std::to_string(world.incarnation)}});

    const Json ready0 = receive_json(0);
    ASSERT_EQ(ready0["kind"], "session_ready");
    EXPECT_EQ(ready0["role"], "dm");
    ASSERT_TRUE(ready0["areas"].is_array());
    EXPECT_LE(ready0["areas"].size(), 64u);
    EXPECT_LT(ready0.dump().size(), max_message_bytes);

    std::vector<uint32_t> received_slots;
    received_slots.reserve(k_area_count);
    for (const auto& entry : ready0["areas"]) {
        received_slots.push_back(entry["area_slot"].get<uint32_t>());
    }

    size_t chunk_count = 0;
    while (received_slots.size() < k_area_count) {
        const Json chunk = receive_json(0);
        ASSERT_TRUE(chunk.is_object()) << "Missing dm_areas_chunk at count=" << received_slots.size();
        ASSERT_EQ(chunk["kind"], "dm_areas_chunk");
        EXPECT_EQ(chunk["total"], k_area_count);
        EXPECT_EQ(chunk["offset"], received_slots.size());
        EXPECT_LT(chunk.dump().size(), max_message_bytes);
        ASSERT_TRUE(chunk["areas"].is_array());
        ASSERT_FALSE(chunk["areas"].empty());
        for (const auto& entry : chunk["areas"]) {
            received_slots.push_back(entry["area_slot"].get<uint32_t>());
        }
        ++chunk_count;
    }

    EXPECT_EQ(received_slots.size(), k_area_count);
    EXPECT_GE(chunk_count, 4u);
    EXPECT_EQ(received_slots.front(), area_ids.front().slot);
    EXPECT_EQ(received_slots.back(), area_ids.back().slot);

    // Jump DM avatar from slot 0 directly to slot 649 and verify transfer + lazy nav attempt.
    const nw::ObjectHandle dm_actor = nw::ObjectHandle::from_ull(std::stoull(ready0["actor"].get<std::string>()));
    const SimActorAreaTransfer xfer{
        .actor = dm_actor,
        .target_area = area_ids.back(),
        .position = {4.0f, 5.0f, 0.0f},
        .yaw = 0.0f,
    };
    Status xfer_status = Status::invalid_input;
    ASSERT_TRUE(transfer_sim_actors_between_areas(sim_rt, std::span{&xfer, 1}, std::span{&xfer_status, 1}));
    EXPECT_EQ(xfer_status, Status::ok);
    EXPECT_EQ(sim_rt.area_nav_attempted[area_ids.back().slot], 1u);
}

TEST(SimDm, DmAvatarSpawnsAndMovesAtDmFastSpeed)
{
    auto& objects = nw::kernel::objects();
    auto* area_a = objects.make<nw::Area>();
    auto* area_b = objects.make<nw::Area>();
    auto* npc = objects.make<nw::Creature>();
    ASSERT_NE(area_a, nullptr);
    ASSERT_NE(area_b, nullptr);
    ASSERT_NE(npc, nullptr);
    area_a->width = 4;
    area_a->height = 4;
    area_b->width = 4;
    area_b->height = 4;
    struct Cleanup {
        nw::Area* a;
        nw::Area* b;
        nw::Creature* c;
        ~Cleanup()
        {
            auto& obj = nw::kernel::objects();
            if (c) { obj.destroy(c->handle()); }
            if (b) { obj.destroy(b->handle()); }
            if (a) { obj.destroy(a->handle()); }
        }
    } cleanup{area_a, area_b, npc};

    auto& components = objects.components();
    components.set_movement_rate(npc->handle(), 2.0f);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 707, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD107ULL, 0, 8));

    const std::array<SimAreaRegistration, 2> regs{{
        {.area_handle = area_a->handle(), .template_resref = nw::Resref{"dm_spd_a"}},
        {.area_handle = area_b->handle(), .template_resref = nw::Resref{"dm_spd_b"}},
    }};
    std::array<AreaInstanceId, 2> area_ids{};
    std::array<Status, 2> reg_statuses{};
    ASSERT_TRUE(register_sim_areas(rt.world, regs, area_ids, reg_statuses));
    ASSERT_EQ(reg_statuses[0], Status::ok);
    ASSERT_EQ(reg_statuses[1], Status::ok);

    // Build flat walkable navmeshes for both areas.
    nw::nav::NavTileBuildConfig nav_cfg{};
    nav_cfg.erosion_cells = 1;
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_ids[0].slot], make_flat_floor(4, 4), {}, nav_cfg, {}, 0.35f));
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_ids[1].slot], make_flat_floor(4, 4), {}, nav_cfg, {}, 0.35f));

    rt.entry_area = area_ids[0];
    rt.entry_position = {5.0f, 5.0f, 0.0f};
    rt.entry_yaw = 0.0f;

    // Spawn DM session 0 and Player session 1.
    rt.sessions[0].role = SimSessionRole::dm;
    rt.sessions[1].role = SimSessionRole::player;
    nw::ObjectHandle dm_actor{};
    nw::ObjectHandle pc_actor{};
    AreaInstanceId dm_area{};
    AreaInstanceId pc_area{};
    std::string diag;
    ASSERT_TRUE(bind_sim_session_on_join(rt, 0, dm_actor, dm_area, diag)) << diag;
    ASSERT_TRUE(bind_sim_session_on_join(rt, 1, pc_actor, pc_area, diag)) << diag;
    // A failed join must leave no invisible actor or session in the area.
    rt.entry_position = {500, 500, 0};
    nw::ObjectHandle rejected{};
    AreaInstanceId rejected_area{};
    ASSERT_FALSE(bind_sim_session_on_join(rt, 2, rejected, rejected_area, diag));
    EXPECT_NE(diag.find("safe location"), std::string::npos);
    EXPECT_FALSE(rt.world.session_controls[2].bound());
    EXPECT_EQ(rt.world.active_actor_count, 2u);
    EXPECT_EQ(area_a->creatures.size(), 2u);
    struct SessionCleanup {
        SimRuntime& runtime;
        ~SessionCleanup()
        {
            release_sim_session_on_disconnect(runtime, 1);
            release_sim_session_on_disconnect(runtime, 0);
        }
    } session_cleanup{rt};

    ASSERT_NE(dm_actor, nw::ObjectHandle{});
    ASSERT_NE(pc_actor, nw::ObjectHandle{});

    const auto* dm_sp = components.find_spatial(dm_actor);
    ASSERT_NE(dm_sp, nullptr);
    EXPECT_FLOAT_EQ(dm_sp->movement_rate, sim_default_dm_walk_rate);

    const auto* pc_sp = components.find_spatial(pc_actor);
    if (pc_sp && pc_sp->movement_rate > 0.0f) {
        EXPECT_LT(pc_sp->movement_rate, sim_default_dm_walk_rate);
    }

    // Spawn NPC at (10, 5) so we can verify possess preserves NPC speed.
    const SimActorSpawn npc_spawn{.area = area_ids[0], .actor = npc->handle(), .position = {10.0f, 5.0f, 0.0f}};
    uint32_t npc_idx = sim_invalid_slot;
    Status npc_status{};
    ASSERT_TRUE(spawn_sim_actors(rt.world, {&npc_spawn, 1}, {&npc_idx, 1}, {&npc_status, 1}));
    ASSERT_EQ(npc_status, Status::ok);
    nw::nav::NavStatus npc_nav_res{};
    ASSERT_TRUE(register_area_nav_actors(*find_sim_area(rt.world, area_ids[0]), rt.area_nav[0],
        {&npc_idx, 1}, {&npc_nav_res, 1}));

    // 1. Direct move_axis on DM avatar moves at sim_default_dm_walk_rate (11.0 m/s).
    const SimCommand dm_move{
        .sequence = 1,
        .actor = dm_actor,
        .point = {0.0f, 1.0f, 0.0f},
        .kind = SimCommandKind::move_axis,
    };
    Status res{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&dm_move, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    SimTickStats tick_stats{};
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    const auto* sim_a = find_sim_area(rt.world, area_ids[0]);
    ASSERT_NE(sim_a, nullptr);
    const uint32_t dm_idx = rt.world.session_controls[0].actor_index;
    EXPECT_NEAR(sim_a->poses[dm_idx].speed, sim_default_dm_walk_rate, 0.25f);

    // 2. Possessing the NPC uses NPC's normal speed (2.0 m/s), not DM Fast.
    const SimCommand possess{
        .sequence = 2,
        .actor = dm_actor,
        .target = npc->handle(),
        .kind = SimCommandKind::dm_possess,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&possess, 1}, {&res, 1}));
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    ASSERT_EQ(rt.world.session_controls[0].actor, npc->handle());

    const SimCommand npc_move{
        .sequence = 3,
        .actor = npc->handle(),
        .point = {0.0f, 1.0f, 0.0f},
        .kind = SimCommandKind::move_axis,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&npc_move, 1}, {&res, 1}));
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    EXPECT_NEAR(sim_a->poses[npc_idx].speed, 2.0f, 0.25f);

    // 3. Unpossess and jump DM avatar to area B -> DM Fast speed persists across area jump.
    const SimCommand unpossess{
        .sequence = 4,
        .actor = npc->handle(),
        .target = nw::ObjectHandle{},
        .kind = SimCommandKind::dm_possess,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&unpossess, 1}, {&res, 1}));
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    ASSERT_EQ(rt.world.session_controls[0].actor, dm_actor);

    const SimCommand jump_b{
        .sequence = 5,
        .actor = dm_actor,
        .point = {5.0f, 5.0f, 0.0f},
        .param0 = static_cast<int32_t>(area_ids[1].slot),
        .kind = SimCommandKind::dm_jump_area,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&jump_b, 1}, {&res, 1}));
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    ASSERT_EQ(rt.world.session_controls[0].area, area_ids[1]);

    const SimCommand dm_move_b{
        .sequence = 6,
        .actor = dm_actor,
        .point = {0.0f, 1.0f, 0.0f},
        .kind = SimCommandKind::move_axis,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&dm_move_b, 1}, {&res, 1}));
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    const auto* sim_b = find_sim_area(rt.world, area_ids[1]);
    ASSERT_NE(sim_b, nullptr);
    EXPECT_NEAR(sim_b->poses[rt.world.session_controls[0].actor_index].speed, sim_default_dm_walk_rate, 0.25f);
}

TEST(SimDm, InteractDoorResolvesByHandleAndSwingsAwayFromActor)
{
    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* door_a = objects.make<nw::Door>();
    auto* door_b = objects.make<nw::Door>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(door_a, nullptr);
    ASSERT_NE(door_b, nullptr);
    area->width = 4;
    area->height = 4;
    struct Cleanup {
        nw::Area* a;
        nw::Door* d0;
        nw::Door* d1;
        ~Cleanup()
        {
            auto& obj = nw::kernel::objects();
            if (d1) { obj.destroy(d1->handle()); }
            if (d0) { obj.destroy(d0->handle()); }
            if (a) { obj.destroy(a->handle()); }
        }
    } cleanup{area, door_a, door_b};

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 708, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD108ULL, 0, 8));

    const SimAreaRegistration reg{.area_handle = area->handle(), .template_resref = nw::Resref{"dm_door_a"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);

    auto nav_source = make_flat_floor(4, 4);
    nav_source.obstacle_state_count = 2;
    nw::Vector<uint8_t> obstacle_active{1u, 1u};
    const std::array<AreaNavDoorSpec, 2> door_specs{{
        {
            .door = door_a->handle(),
            .position = {10.0f, 10.0f, 0.0f},
            .normal = {1.0f, 0.0f, 0.0f},
            .bounds_min = {9.6f, 8.5f, -0.5f},
            .bounds_max = {10.4f, 11.5f, 2.5f},
            .approach_positions = {glm::vec3{11.5f, 10.0f, 0.0f}, glm::vec3{8.5f, 10.0f, 0.0f}},
            .approach_valid = {1u, 1u},
            .closed_obstacle_state = 0u,
        },
        {
            .door = door_b->handle(),
            .position = {20.0f, 10.0f, 0.0f},
            .normal = {1.0f, 0.0f, 0.0f},
            .bounds_min = {19.6f, 8.5f, -0.5f},
            .bounds_max = {20.4f, 11.5f, 2.5f},
            .approach_positions = {glm::vec3{21.5f, 10.0f, 0.0f}, glm::vec3{18.5f, 10.0f, 0.0f}},
            .approach_valid = {1u, 1u},
            .closed_obstacle_state = 1u,
        },
    }};
    nw::nav::NavTileBuildConfig nav_cfg{};
    nav_cfg.erosion_cells = 1;
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_id.slot], std::move(nav_source),
        std::move(obstacle_active), nav_cfg, door_specs, 0.35f));

    rt.entry_area = area_id;
    rt.entry_position = {18.0f, 10.0f, 0.0f}; // On the -normal side of door_b (20, 10).
    rt.sessions[0].role = SimSessionRole::dm;
    nw::ObjectHandle dm_actor{};
    AreaInstanceId dm_area{};
    std::string diag;
    ASSERT_TRUE(bind_sim_session_on_join(rt, 0, dm_actor, dm_area, diag)) << diag;
    struct SessionCleanup {
        SimRuntime& runtime;
        ~SessionCleanup() { release_sim_session_on_disconnect(runtime, 0); }
    } session_cleanup{rt};

    // Send interact_door targeting door_b with deliberately mismatched param0 = 0 and auto side (-1).
    // Server must resolve door_b (index 1) by handle and open to open2 (side 1, away from actor at x=18).
    const SimCommand open_b{
        .sequence = 1,
        .actor = dm_actor,
        .target = door_b->handle(),
        .param0 = 0,
        .param1 = -1,
        .param2 = -1,
        .kind = SimCommandKind::interact_door,
    };
    Status res{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&open_b, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    SimTickStats tick_stats{};
    ASSERT_TRUE(step_sim_world(rt, tick_stats));

    const auto& doors = rt.area_nav[area_id.slot].doors;
    ASSERT_EQ(doors.size(), 2u);
    EXPECT_EQ(doors[0].state, nw::nav::NavDoorState::closed);
    EXPECT_EQ(doors[1].state, nw::nav::NavDoorState::open2);
    EXPECT_EQ(doors[1].side, 1u);
}

TEST(SimDm, InteractDoorWalksToDoorBeforeOpeningWhenOutOfReach)
{
    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* door = objects.make<nw::Door>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(door, nullptr);
    area->width = 4;
    area->height = 4;
    struct Cleanup {
        nw::Area* a;
        nw::Door* d;
        ~Cleanup()
        {
            auto& obj = nw::kernel::objects();
            if (d) { obj.destroy(d->handle()); }
            if (a) { obj.destroy(a->handle()); }
        }
    } cleanup{area, door};

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 709, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD109ULL, 0, 8));

    const SimAreaRegistration reg{.area_handle = area->handle(), .template_resref = nw::Resref{"dm_door_approach"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);

    auto nav_source = make_flat_floor(4, 4);
    nav_source.obstacle_state_count = 1;
    nw::Vector<uint8_t> obstacle_active{1u};
    const std::array<AreaNavDoorSpec, 1> door_specs{{
        {
            .door = door->handle(),
            .position = {20.0f, 10.0f, 0.0f},
            .normal = {1.0f, 0.0f, 0.0f},
            .bounds_min = {19.6f, 8.5f, -0.5f},
            .bounds_max = {20.4f, 11.5f, 2.5f},
            .approach_positions = {glm::vec3{21.5f, 10.0f, 0.0f}, glm::vec3{18.5f, 10.0f, 0.0f}},
            .approach_valid = {1u, 1u},
            .closed_obstacle_state = 0u,
        },
    }};
    nw::nav::NavTileBuildConfig nav_cfg{};
    nav_cfg.erosion_cells = 1;
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_id.slot], std::move(nav_source),
        std::move(obstacle_active), nav_cfg, door_specs, 0.35f));

    // Spawn actor 10 meters away from door (well outside 2.25m reach).
    rt.entry_area = area_id;
    rt.entry_position = {10.0f, 10.0f, 0.0f};
    rt.sessions[0].role = SimSessionRole::player;
    nw::ObjectHandle player_actor{};
    AreaInstanceId player_area{};
    std::string diag;
    ASSERT_TRUE(bind_sim_session_on_join(rt, 0, player_actor, player_area, diag)) << diag;
    struct SessionCleanup {
        SimRuntime& runtime;
        ~SessionCleanup() { release_sim_session_on_disconnect(runtime, 0); }
    } session_cleanup{rt};

    const SimCommand open_cmd{
        .sequence = 1,
        .actor = player_actor,
        .target = door->handle(),
        .param0 = 0,
        .param1 = -1,
        .param2 = -1,
        .kind = SimCommandKind::interact_door,
    };
    Status res{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&open_cmd, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);

    // Tick 1: door must NOT open from across the room!
    SimTickStats tick_stats{};
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    EXPECT_EQ(rt.area_nav[area_id.slot].doors[0].state, nw::nav::NavDoorState::closed);

    // Advance up to 240 ticks (4 seconds at ~4 m/s -> 16m max) until actor approaches and opens the door.
    bool opened = false;
    for (int t = 0; t < 240; ++t) {
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        if (rt.area_nav[area_id.slot].doors[0].state != nw::nav::NavDoorState::closed) {
            opened = true;
            break;
        }
    }
    EXPECT_TRUE(opened);
    EXPECT_EQ(rt.area_nav[area_id.slot].doors[0].state, nw::nav::NavDoorState::open2);
    EXPECT_EQ(rt.area_nav[area_id.slot].doors[0].side, 1u);
    const auto* sim_area = find_sim_area(rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);
    EXPECT_GT(sim_area->poses[0].position.x, 17.0f);
}

TEST(SimDmRuntime, InteractPlaceableWalksAroundPwkHoleBeforeUsingAndCancelsOnMove)
{
    reset_kernel();
    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.plc_approach_hooks", R"(
var use_count: int = 0;

fn on_plc_used(plc: object, user: object) { use_count += 1; }
fn get_use_count(): int { return use_count; }
)"),
        nullptr);
    ASSERT_NE(smalls_rt.load_module_from_source("test.plc_approach_setup", R"(
import nwn1.propsets as Props;
import core.types as T;

fn configure_plc(plc: Placeable, script: string, useable: int, is_static: int) {
    var ps = get_propset!(Props.PlaceableState)(plc);
    ps.on_used = T.resref(script);
    ps.useable = useable;
    ps.static = is_static;
}
)"),
        nullptr);

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto* area = objects.make<nw::Area>();
    auto* plc = objects.make<nw::Placeable>();
    auto* static_plc = objects.make<nw::Placeable>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(plc, nullptr);
    ASSERT_NE(static_plc, nullptr);
    area->width = 4;
    area->height = 4;
    area->placeables.push_back(plc);
    area->placeables.push_back(static_plc);
    components.set_area(plc->handle(), area->handle().id);
    components.set_position(plc->handle(), {20.0f, 10.0f, 0.0f});
    components.set_area(static_plc->handle(), area->handle().id);
    components.set_position(static_plc->handle(), {15.0f, 10.0f, 0.0f});

    smalls_rt.profile_object_instantiated(plc->handle());
    smalls_rt.profile_object_instantiated(static_plc->handle());
    auto configure = [&](nw::Placeable* p, const char* script, int32_t useable, int32_t is_static) {
        auto arg = nw::smalls::Value::make_object(p->handle());
        arg.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::placeable);
        const auto r = smalls_rt.execute_script("test.plc_approach_setup", "configure_plc",
            {
                arg,
                nw::smalls::Value::make_string(smalls_rt.alloc_string(script)),
                nw::smalls::Value::make_int(useable),
                nw::smalls::Value::make_int(is_static),
            });
        ASSERT_TRUE(r.ok()) << r.error_message;
    };
    configure(plc, "test.plc_approach_hooks:on_plc_used", 1, 0);
    configure(static_plc, "test.plc_approach_hooks:on_plc_used", 1, 1);

    // Static placeables must NOT advertise object_interact_usable even if useable==1.
    const std::array<nw::ObjectHandle, 2> flag_objs{plc->handle(), static_plc->handle()};
    std::array<uint8_t, 2> out_flags{};
    ASSERT_TRUE(smalls_rt.profile_object_interaction_flags(flag_objs, out_flags));
    EXPECT_NE(out_flags[0] & nw::object_interact_usable, 0u);
    EXPECT_EQ(out_flags[1] & nw::object_interact_usable, 0u);

    auto read_uses = [&]() -> int32_t {
        const auto r = smalls_rt.execute_script("test.plc_approach_hooks", "get_use_count", {});
        EXPECT_TRUE(r.ok()) << r.error_message;
        return r.value.data.ival;
    };

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 710, 4));
    SimRuntime rt;
    ASSERT_TRUE(initialize_sim_runtime(rt, world_meta, RunMode::live_game, 0xD110ULL, 0, 8));

    const SimAreaRegistration reg{.area_handle = area->handle(), .template_resref = nw::Resref{"plc_approach"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(rt.world, {&reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);

    // Build a flat floor with a carved unwalkable PWK obstacle box centered at the placeable (20, 10).
    auto nav_source = make_flat_floor(4, 4);
    nav_source.obstacle_state_count = 1;
    nw::Vector<uint8_t> obstacle_active{1u};
    nav_source.obstacle_vertices.insert(nav_source.obstacle_vertices.end(), {
                                                                                {19.2f, 9.2f, 0.0f},
                                                                                {20.8f, 9.2f, 0.0f},
                                                                                {20.8f, 10.8f, 0.0f},
                                                                                {19.2f, 10.8f, 0.0f},
                                                                            });
    nav_source.obstacle_indices.insert(nav_source.obstacle_indices.end(), {0u, 1u, 2u, 0u, 2u, 3u});
    nav_source.obstacle_surface_ids.insert(nav_source.obstacle_surface_ids.end(), {0u, 0u});
    nav_source.obstacle_owner.insert(nav_source.obstacle_owner.end(), {0u, 0u});

    nw::nav::NavTileBuildConfig nav_cfg{};
    nav_cfg.erosion_cells = 1;
    ASSERT_TRUE(initialize_area_navigation(rt.area_nav[area_id.slot], std::move(nav_source),
        std::move(obstacle_active), nav_cfg, {}, 0.35f));

    rt.entry_area = area_id;
    rt.entry_position = {10.0f, 10.0f, 0.0f};
    rt.sessions[0].role = SimSessionRole::player;
    nw::ObjectHandle player_actor{};
    AreaInstanceId player_area{};
    std::string diag;
    ASSERT_TRUE(bind_sim_session_on_join(rt, 0, player_actor, player_area, diag)) << diag;

    // 1. Click distant placeable (10m away) -> must walk first and NOT fire on_used on tick 1.
    const SimCommand use_cmd{
        .sequence = 1,
        .actor = player_actor,
        .target = plc->handle(),
        .kind = SimCommandKind::interact_placeable,
    };
    Status res{};
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&use_cmd, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);

    SimTickStats tick_stats{};
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    EXPECT_EQ(read_uses(), 0);
    EXPECT_EQ(rt.area_pending_placeables[area_id.slot].size(), 1u);

    // 2. Interrupt approach with a ground move_to -> cancels pending placeable use cleanly.
    const SimCommand cancel_move{
        .sequence = 2,
        .actor = player_actor,
        .point = {10.0f, 10.0f, 0.0f},
        .kind = SimCommandKind::move_to,
        .flags = sim_command_flag_has_point,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&cancel_move, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);
    ASSERT_TRUE(step_sim_world(rt, tick_stats));
    EXPECT_TRUE(rt.area_pending_placeables[area_id.slot].empty());
    EXPECT_EQ(read_uses(), 0);

    // 3. Re-issue interact_placeable and step until actor walks around/up to the PWK edge and uses it.
    const SimCommand use_again{
        .sequence = 3,
        .actor = player_actor,
        .target = plc->handle(),
        .kind = SimCommandKind::interact_placeable,
    };
    ASSERT_TRUE(enqueue_sim_commands(rt, 0, {&use_again, 1}, {&res, 1}));
    ASSERT_EQ(res, Status::ok);

    bool used = false;
    for (int t = 0; t < 240; ++t) {
        ASSERT_TRUE(step_sim_world(rt, tick_stats));
        if (read_uses() > 0) {
            used = true;
            break;
        }
    }
    EXPECT_TRUE(used);
    EXPECT_EQ(read_uses(), 1);
    EXPECT_TRUE(rt.area_pending_placeables[area_id.slot].empty());
    const auto* sim_area = find_sim_area(rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);
    EXPECT_GT(sim_area->poses[0].position.x, 17.0f);
}

} // namespace
