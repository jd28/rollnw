#include <gtest/gtest.h>

#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using namespace nw::server;
using Json = nlohmann::json;

nw::ObjectHandle make_handle(uint32_t id, nw::ObjectType type, uint16_t version = 1) noexcept
{
    nw::ObjectHandle h{};
    h.id = static_cast<nw::ObjectID>(id);
    h.type = type;
    h.version = version;
    return h;
}

nw::nav::NavAreaBuildSource make_tiled_floor(uint32_t width, uint32_t height)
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

void append_vertical_wall(nw::nav::NavAreaBuildSource& source, float x,
    float min_y, float max_y, uint32_t obstacle_state)
{
    const uint32_t v = static_cast<uint32_t>(source.obstacle_vertices.size());
    source.obstacle_vertices.insert(source.obstacle_vertices.end(), {
                                                                        {x, min_y, 0.0f},
                                                                        {x, max_y, 0.0f},
                                                                        {x, min_y, 2.0f},
                                                                        {x, max_y, 2.0f},
                                                                    });
    source.obstacle_indices.insert(source.obstacle_indices.end(), {
                                                                      v,
                                                                      v + 1,
                                                                      v + 2,
                                                                      v + 2,
                                                                      v + 1,
                                                                      v + 3,
                                                                  });
    source.obstacle_surface_ids.insert(source.obstacle_surface_ids.end(), 2, 2u);
    source.obstacle_owner.insert(source.obstacle_owner.end(), 2, obstacle_state);
    source.obstacle_state_count = std::max(source.obstacle_state_count, obstacle_state + 1u);
}

struct TwoRoomNavFixture {
    nw::nav::NavAreaBuildSource source;
    nw::Vector<uint8_t> obstacle_active;
    std::array<AreaNavDoorSpec, 1> doors;
};

TwoRoomNavFixture make_two_room_fixture()
{
    TwoRoomNavFixture f;
    f.source = make_tiled_floor(3, 2);
    append_vertical_wall(f.source, 15.0f, 0.0f, 8.0f, 0u);
    append_vertical_wall(f.source, 15.0f, 12.0f, 20.0f, 0u);
    append_vertical_wall(f.source, 15.0f, 8.0f, 12.0f, 1u);
    f.source.door_links = {
        nw::nav::NavDoorLink{
            .start = {13.5f, 10.0f, 0.0f},
            .end = {16.5f, 10.0f, 0.0f},
            .radius = 0.6f,
            .door_index = 0u,
            .side = 0u,
        },
        nw::nav::NavDoorLink{
            .start = {16.5f, 10.0f, 0.0f},
            .end = {13.5f, 10.0f, 0.0f},
            .radius = 0.6f,
            .door_index = 0u,
            .side = 1u,
        },
    };
    f.obstacle_active = {1u, 1u};
    f.doors[0] = AreaNavDoorSpec{
        .door = make_handle(9001, nw::ObjectType::door),
        .position = {15.0f, 10.0f, 0.0f},
        .normal = {1.0f, 0.0f, 0.0f},
        .bounds_min = {14.6f, 8.0f, -0.5f},
        .bounds_max = {15.4f, 12.0f, 2.5f},
        .approach_positions = {glm::vec3{13.5f, 10.0f, 0.0f}, glm::vec3{16.5f, 10.0f, 0.0f}},
        .approach_valid = {1u, 1u},
        .closed_obstacle_state = 1u,
        .open1_obstacle_state = UINT32_MAX,
        .open2_obstacle_state = UINT32_MAX,
        .initial_state = nw::nav::NavDoorState::closed,
    };
    return f;
}

class SimLoopback : public ::testing::Test {
protected:
    World world;
    Transport transport;
    SimRuntime sim_rt;
    std::array<HSteamNetConnection, 2> clients{};
    std::array<AccessToken, 2> credentials{};
    std::array<uint64_t, 2> next_seq{1, 1};

    void SetUp() override
    {
        nw::kernel::services().shutdown();
        nw::kernel::services().start();
    }

    void start_host()
    {
        ASSERT_TRUE(initialize_world(world, 777, 2));
        ASSERT_TRUE(initialize_sim_runtime(sim_rt, world, RunMode::live_game, 0x51a12026ULL, 0));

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
        ASSERT_TRUE(configure_transport_run_mode(transport, RunMode::live_game, diagnostic)) << diagnostic;
        ASSERT_TRUE(attach_sim_runtime(transport, sim_rt, diagnostic)) << diagnostic;
    }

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

    void pump()
    {
        TransportStats stats{};
        EXPECT_TRUE(pump_transport(transport, stats));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    void send_json(size_t client, const Json& message)
    {
        const auto text = message.dump();
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[client], text.data(),
                      static_cast<uint32_t>(text.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }

    void send_sim_command(size_t client, SimCommand cmd)
    {
        cmd.sequence = next_seq[client]++;
        SimCommandPacket pkt;
        pkt.world = world.incarnation;
        pkt.commands = {cmd};
        std::string wire;
        std::string error;
        ASSERT_TRUE(encode_sim_commands({&pkt, 1}, {&wire, 1}, error)) << error;
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[client], wire.data(),
                      static_cast<uint32_t>(wire.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }

    Json receive_json(size_t client)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            SteamNetworkingMessage_t* msg = nullptr;
            if (transport.sockets->ReceiveMessagesOnConnection(clients[client], &msg, 1) == 1) {
                const std::string text(static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
                msg->Release();
                return Json::parse(text, nullptr, false);
            }
        } while (std::chrono::steady_clock::now() < deadline);
        ADD_FAILURE() << "Timed out waiting for JSON message on client " << client;
        return {};
    }

    void connect_peer(size_t client)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, transport.port);
        clients[client] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        ASSERT_NE(clients[client], k_HSteamNetConnection_Invalid);
        send_json(client, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, client == 0 ? '1' : '2')}});
        const auto deps = receive_json(client);
        ASSERT_EQ(deps["kind"], "module_dependencies");
        send_json(client, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", deps["world"]}});
        const auto ready = receive_json(client);
        ASSERT_EQ(ready["kind"], "session_ready");
    }

    struct ReceivedPackets {
        std::vector<SimPoseFrame> poses;
        std::vector<SimEventBatch> events;
    };

    void drain_client_packets(size_t client, ReceivedPackets& out)
    {
        std::string error;
        for (;;) {
            SteamNetworkingMessage_t* msg = nullptr;
            if (transport.sockets->ReceiveMessagesOnConnection(clients[client], &msg, 1) != 1) {
                break;
            }
            const std::string_view payload(static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
            if (payload.size() >= 4 && payload.substr(0, 4) == "RNSP") {
                SimPoseFrame frame;
                if (decode_sim_pose_frames({&payload, 1}, {&frame, 1}, error)) {
                    out.poses.push_back(std::move(frame));
                }
            } else if (payload.size() >= 4 && payload.substr(0, 4) == "RNSE") {
                SimEventBatch batch;
                if (decode_sim_event_batches({&payload, 1}, {&batch, 1}, error)) {
                    out.events.push_back(std::move(batch));
                }
            }
            msg->Release();
        }
    }

    void step_and_publish(int ticks, std::array<ReceivedPackets, 2>& received, bool poll_peer1 = true)
    {
        for (int t = 0; t < ticks; ++t) {
            ++sim_rt.world.clock.current_tick;
            TransportStats tstats{};
            ASSERT_TRUE(pump_transport(transport, tstats));
            SimTickStats sim_stats{};
            ASSERT_TRUE(step_sim_world(sim_rt, sim_stats));
            SimPublishStats pub_stats{};
            ASSERT_TRUE(publish_sim_views(transport, sim_rt, pub_stats));
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            drain_client_packets(0, received[0]);
            if (poll_peer1) {
                drain_client_packets(1, received[1]);
            }
        }
    }
};

TEST_F(SimLoopback, TwoPeersMovePickupEquipDoorAttackAndCastAbilities)
{
    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);
    start_host();

    // Load test Smalls ability handlers (single-target + AoE using AreaSpatialIndex via execute_ability_use).
    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.sim_loopback_abilities", R"(
import core.array as Arr;
import core.creature as CCre;
import core.effects as Eff;
import core.object as O;
import nwn1.ability as Ability;
import nwn1.hitpoints as HP;
import nwn1.propsets as Props;
from nwn1.ability import { AbilityUse, AbilityUseResult, EffectApplication };

fn set_creature_hp(c: Creature, hp: int): bool {
    var h = get_propset!(Props.CreatureHealth)(c);
    h.hp_max = hp;
    h.hp_current = hp;
    h.hp_temp = 0;
    return CCre.set_vitals(c, hp, hp);
}

fn _make_test_effect(kind: int): Eff.Effect {
    var e = Eff.create();
    Eff.set_type(e, kind);
    Eff.set_duration(e, 6.0);
    return e;
}

fn _single_target_strike(use: AbilityUse): AbilityUseResult {
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = false;
    HP.apply_damage(use.target, 7);
    var app = EffectApplication {
        target = use.target,
        effect = _make_test_effect(1),
    };
    Arr.push(r.effects, app);
    return r;
}

fn _aoe_burst(use: AbilityUse): AbilityUseResult {
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = false;
    for (var victim in use.affected) {
        if (victim != (use.caster as object)) {
            HP.apply_damage(victim, 5);
            var app = EffectApplication {
                target = victim,
                effect = _make_test_effect(2),
            };
            Arr.push(r.effects, app);
        }
    }
    return r;
}

fn register_test_abilities(): bool {
    Ability.clear_handlers();
    Ability.register_handler("loopback_single", Ability.domain_feat, 701, _single_target_strike);
    Ability.register_handler("loopback_aoe", Ability.domain_feat, 702, _aoe_burst);
    return true;
}
)"),
        nullptr);

    auto reg_ab = smalls_rt.execute_script("test.sim_loopback_abilities", "register_test_abilities");
    ASSERT_TRUE(reg_ab.ok()) << reg_ab.error_message;

    // Create live area + 2-room navmesh with a closed door at x=15.
    auto* live_area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(live_area, nullptr);
    live_area->width = 3;
    live_area->height = 2;

    const nw::ObjectHandle area_h = live_area->handle();
    const SimAreaRegistration area_reg{.area_handle = area_h};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(sim_rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));
    ASSERT_EQ(area_status, Status::ok);

    auto fixture = make_two_room_fixture();
    nw::nav::NavTileBuildConfig nav_cfg{};
    nav_cfg.erosion_cells = 1;
    ASSERT_LT(area_id.slot, sim_rt.area_nav.size());
    auto& area_nav = sim_rt.area_nav[area_id.slot];
    ASSERT_TRUE(initialize_area_navigation(area_nav, std::move(fixture.source),
        std::move(fixture.obstacle_active), nav_cfg, fixture.doors, 0.25f));
    area_nav.default_walk_rate = 6.0f;

    // Spawn 2 player creatures (p0, p1), 1 NPC target (npc), and 1 ground equippable item.
    auto* p0 = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* p1 = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* npc = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
    auto* sword = nw::kernel::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(p0, nullptr);
    ASSERT_NE(p1, nullptr);
    ASSERT_NE(npc, nullptr);
    ASSERT_NE(sword, nullptr);

    ASSERT_TRUE(p0->instantiate());
    ASSERT_TRUE(p1->instantiate());
    ASSERT_TRUE(npc->instantiate());
    p0->inventory().set_growable(false);
    // Ensure p0 has an empty righthand slot for deterministic equip verification.
    p0->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)] = {};

    auto& comps = nw::kernel::objects().components();
    live_area->creatures.push_back(p0);
    live_area->creatures.push_back(p1);
    live_area->creatures.push_back(npc);
    live_area->items.push_back(sword);

    ASSERT_TRUE(comps.set_area(p0->handle(), area_h.id));
    ASSERT_TRUE(comps.set_area(p1->handle(), area_h.id));
    ASSERT_TRUE(comps.set_area(npc->handle(), area_h.id));
    ASSERT_TRUE(comps.set_area(sword->handle(), area_h.id));
    ASSERT_TRUE(comps.set_position(sword->handle(), {6.0f, 8.0f, 0.0f}));

    // Set deterministic starting HP on all 3 creatures via CreatureHealth + vitals.
    const auto set_hp = [&](nw::Creature* c, int32_t hp) {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_object(c->handle()));
        args.push_back(nw::smalls::Value::make_int(hp));
        auto r = smalls_rt.execute_script("test.sim_loopback_abilities", "set_creature_hp", args);
        ASSERT_TRUE(r.ok()) << r.error_message;
    };
    set_hp(p0, 100);
    set_hp(p1, 100);
    set_hp(npc, 500);

    const std::array<SimActorSpawn, 3> spawn_reqs{
        SimActorSpawn{.area = area_id, .actor = p0->handle(), .position = {5.5f, 8.0f, 0.0f}, .yaw = 0.0f},
        SimActorSpawn{.area = area_id, .actor = p1->handle(), .position = {12.5f, 9.5f, 0.0f}, .yaw = 0.0f},
        SimActorSpawn{.area = area_id, .actor = npc->handle(), .position = {7.0f, 8.0f, 0.0f}, .yaw = 3.14f},
    };
    std::array<uint32_t, 3> actor_indices{};
    std::array<Status, 3> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(sim_rt.world, spawn_reqs, actor_indices, spawn_statuses));
    for (const auto st : spawn_statuses) {
        ASSERT_EQ(st, Status::ok);
    }

    auto* sim_area = find_sim_area(sim_rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);
    std::array<nw::nav::NavStatus, 3> nav_reg{};
    ASSERT_TRUE(register_area_nav_actors(*sim_area, area_nav, actor_indices, nav_reg));
    for (const auto ns : nav_reg) {
        ASSERT_TRUE(ns == nw::nav::NavStatus::ok || ns == nw::nav::NavStatus::clamped);
    }
    // Snap ground sword Z to the exact admitted walkable navmesh surface height.
    ASSERT_TRUE(comps.set_position(sword->handle(), {6.0f, 8.0f, sim_area->poses[0].position.z}));

    // Bind peers to actors (Session 0 -> p0, Session 1 -> p1).
    const std::array<SimSessionControlRequest, 2> binds{
        SimSessionControlRequest{.session_index = 0, .area = area_id, .actor = p0->handle()},
        SimSessionControlRequest{.session_index = 1, .area = area_id, .actor = p1->handle()},
    };
    std::array<Status, 2> bind_statuses{};
    ASSERT_TRUE(bind_sim_sessions(sim_rt.world, binds, bind_statuses));
    ASSERT_EQ(bind_statuses[0], Status::ok);
    ASSERT_EQ(bind_statuses[1], Status::ok);

    // Connect both real GNS loopback peers!
    connect_peer(0);
    connect_peer(1);

    std::array<ReceivedPackets, 2> rx{};

    // 1. Both peers move: Peer 0 uses move_axis, Peer 1 uses move_to.
    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .point = {0.0f, 1.0f, 0.0f},
                            .kind = SimCommandKind::move_axis,
                        });
    send_sim_command(1, SimCommand{
                            .actor = p1->handle(),
                            .point = {13.2f, 9.5f, 0.0f},
                            .kind = SimCommandKind::move_to,
                        });
    step_and_publish(12, rx);

    EXPECT_GT(sim_area->poses[0].position.x, 5.5f);
    EXPECT_GT(sim_area->poses[1].position.x, 12.5f);
    ASSERT_FALSE(rx[0].poses.empty());
    ASSERT_FALSE(rx[1].poses.empty());
    EXPECT_EQ(rx[0].poses.back().tick, rx[1].poses.back().tick);

    // 2. Peer 0 picks up the ground shortsword and equips it into righthand (slot 4).
    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .target = sword->handle(),
                            .kind = SimCommandKind::pickup_item,
                        });
    step_and_publish(20, rx);
    EXPECT_TRUE(live_area->items.empty());
    EXPECT_TRUE(p0->inventory().has_item(sword));

    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .target = sword->handle(),
                            .param0 = static_cast<int32_t>(nw::EquipIndex::righthand),
                            .param1 = -1,
                            .kind = SimCommandKind::equip_item,
                        });
    step_and_publish(20, rx);
    const auto rh = p0->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)];
    ASSERT_TRUE(rh.is<nw::ObjectHandle>());
    EXPECT_EQ(rh.as<nw::ObjectHandle>(), sword->handle());

    // 3. Peer 1 opens door 0 via interact_door.
    ASSERT_EQ(area_nav.doors[0].state, nw::nav::NavDoorState::closed);
    send_sim_command(1, SimCommand{
                            .actor = p1->handle(),
                            .param0 = 0,  // door_index 0
                            .param1 = -1, // toggle closed -> open1
                            .param2 = 0,  // side 0
                            .kind = SimCommandKind::interact_door,
                        });
    step_and_publish(6, rx);
    EXPECT_NE(area_nav.doors[0].state, nw::nav::NavDoorState::closed);

    const auto current_hp = [&](nw::Creature* c) -> int32_t {
        const auto* v = comps.find_vitals(c->handle());
        return v ? v->hp_current : -9999;
    };

    // 4. Peer 0 attacks the NPC (auto-attack fires on scheduled tick, damages NPC).
    const int32_t npc_hp_before_attack = current_hp(npc);
    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .target = npc->handle(),
                            .param0 = 0,
                            .kind = SimCommandKind::attack_target,
                        });
    step_and_publish(120, rx);

    const auto has_event = [](const ReceivedPackets& pkt, SimEventKind kind) {
        for (const auto& b : pkt.events) {
            for (const auto& ev : b.events) {
                if (ev.kind == kind) {
                    return true;
                }
            }
        }
        return false;
    };

    EXPECT_TRUE(has_event(rx[0], SimEventKind::item_transferred));
    EXPECT_TRUE(has_event(rx[1], SimEventKind::item_transferred));
    EXPECT_TRUE(has_event(rx[0], SimEventKind::equipment_changed));
    EXPECT_TRUE(has_event(rx[1], SimEventKind::equipment_changed));
    EXPECT_TRUE(has_event(rx[0], SimEventKind::door_state_changed));
    EXPECT_TRUE(has_event(rx[1], SimEventKind::door_state_changed));
    EXPECT_TRUE(has_event(rx[0], SimEventKind::attack_resolved));
    EXPECT_TRUE(has_event(rx[1], SimEventKind::attack_resolved));

    // Stop auto-attack cleanly before checking deterministic ability HP deltas.
    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .kind = SimCommandKind::stop_attack,
                        });
    step_and_publish(3, rx);

    const int32_t npc_hp_after_attack = current_hp(npc);
    EXPECT_LT(npc_hp_after_attack, npc_hp_before_attack);

    // 5. Peer 1 casts single-target ability (domain_feat=1, id=701) on NPC (-7 HP + 1 effect).
    send_sim_command(1, SimCommand{
                            .actor = p1->handle(),
                            .target = npc->handle(),
                            .param0 = 1,   // domain_feat
                            .param1 = 701, // _single_target_strike
                            .param2 = 0,   // source=0, aoe=0
                            .kind = SimCommandKind::use_ability,
                            .flags = sim_command_flag_hostile,
                        });
    step_and_publish(30, rx);
    EXPECT_EQ(current_hp(npc), npc_hp_after_attack - 7);

    // 6. Peer 1 casts AoE ability (domain_feat=1, id=702, aoe_radius=5.0m = 500 cm) centered on NPC.
    // Both p0 (near x~6.5) and npc (x=7.0) are within 5m, while p1 (x~13) is outside.
    const int32_t p0_hp_before_aoe = current_hp(p0);
    const int32_t npc_hp_before_aoe = current_hp(npc);
    send_sim_command(1, SimCommand{
                            .actor = p1->handle(),
                            .target = npc->handle(),
                            .point = sim_area->poses[2].position,
                            .param0 = 1,         // domain_feat
                            .param1 = 702,       // _aoe_burst
                            .param2 = 500 << 16, // source=0, aoe_cm=500 (5.0m)
                            .kind = SimCommandKind::use_ability,
                            .flags = sim_command_flag_has_point | sim_command_flag_hostile,
                        });
    step_and_publish(30, rx);

    EXPECT_EQ(current_hp(p0), p0_hp_before_aoe - 5);
    EXPECT_EQ(current_hp(npc), npc_hp_before_aoe - 5);
    EXPECT_TRUE(has_event(rx[0], SimEventKind::ability_resolved));
    EXPECT_TRUE(has_event(rx[1], SimEventKind::ability_resolved));
    EXPECT_TRUE(has_event(rx[0], SimEventKind::propset_dirty));
    EXPECT_TRUE(has_event(rx[1], SimEventKind::propset_dirty));

    // Verify both peers saw matching AoE affected_count >= 2 and matching final NPC HP in RNSP v1.
    auto find_aoe_event = [](const ReceivedPackets& pkt) -> int32_t {
        int32_t max_affected = 0;
        for (const auto& b : pkt.events) {
            for (const auto& ev : b.events) {
                if (ev.kind == SimEventKind::ability_resolved && ev.value2 > max_affected) {
                    max_affected = ev.value2;
                }
            }
        }
        return max_affected;
    };
    EXPECT_GE(find_aoe_event(rx[0]), 2);
    EXPECT_EQ(find_aoe_event(rx[0]), find_aoe_event(rx[1]));

    auto last_pose_hp = [&](const ReceivedPackets& pkt, nw::ObjectHandle target) -> int32_t {
        for (auto it = pkt.poses.rbegin(); it != pkt.poses.rend(); ++it) {
            for (const auto& row : it->actors) {
                if (row.actor == target) {
                    return row.hp_current;
                }
            }
        }
        return -9999;
    };
    EXPECT_EQ(last_pose_hp(rx[0], npc->handle()), current_hp(npc));
    EXPECT_EQ(last_pose_hp(rx[1], npc->handle()), current_hp(npc));
}

TEST_F(SimLoopback, SlowConsumerDropsLaneAAndMarksLaneBResyncWithoutStallingHealthyPeer)
{
    start_host();
    const SimAreaRegistration area_reg{.area_handle = make_handle(2, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(sim_rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));
    ASSERT_EQ(area_status, Status::ok);

    // Spawn 48 actors so each RNSP frame is ~2.2 KiB, quickly building pending queue on an unpolled peer.
    constexpr size_t actor_count = 48;
    std::vector<SimActorSpawn> spawns(actor_count);
    std::vector<uint32_t> indices(actor_count);
    std::vector<Status> statuses(actor_count);
    for (size_t i = 0; i < actor_count; ++i) {
        spawns[i] = SimActorSpawn{
            .area = area_id,
            .actor = make_handle(static_cast<uint32_t>(500 + i), nw::ObjectType::creature),
            .position = {static_cast<float>(i % 8) * 1.5f, static_cast<float>(i / 8) * 1.5f, 0.0f},
        };
    }
    ASSERT_TRUE(spawn_sim_actors(sim_rt.world, spawns, indices, statuses));

    const std::array<SimSessionControlRequest, 2> binds{
        SimSessionControlRequest{.session_index = 0, .area = area_id, .actor = spawns[0].actor},
        SimSessionControlRequest{.session_index = 1, .area = area_id, .actor = spawns[1].actor},
    };
    std::array<Status, 2> bind_statuses{};
    ASSERT_TRUE(bind_sim_sessions(sim_rt.world, binds, bind_statuses));
    ASSERT_EQ(bind_statuses[0], Status::ok);
    ASSERT_EQ(bind_statuses[1], Status::ok);

    auto* sim_area = find_sim_area(sim_rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);

    connect_peer(0);
    connect_peer(1);

    // Tighten server per-peer pending thresholds so congestion triggers deterministically
    // on unpolled Peer 1 (pre-filled with 128 KiB) while healthy Peer 0 stays well below.
    transport.sim_lane_a_pending_limit = 8192;
    transport.sim_lane_b_pending_limit = 8192;

    std::array<ReceivedPackets, 2> rx{};
    size_t total_lane_a_dropped = 0;
    size_t total_lane_b_resync = 0;
    size_t total_lane_a_sent = 0;
    size_t total_lane_b_sent = 0;

    // Pre-fill Peer 1's outbound socket buffer by sending a burst of large reliable frames
    // directly while NOT polling clients[1], then run live sim publish ticks!
    std::string filler(16384, 'Z');
    HSteamNetConnection peer1_conn = k_HSteamNetConnection_Invalid;
    for (const auto& c : transport.connections) {
        if (c.session_index == 1) {
            peer1_conn = c.handle;
            break;
        }
    }
    ASSERT_NE(peer1_conn, k_HSteamNetConnection_Invalid);
    for (int i = 0; i < 8; ++i) {
        transport.sockets->SendMessageToConnection(peer1_conn, filler.data(),
            static_cast<uint32_t>(filler.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
    }
    std::string unreliable_filler(4096, 'U');

    for (int t = 0; t < 30; ++t) {
        // Mark all actors dirty and emit a reliable gameplay event every tick.
        for (uint32_t i = 0; i < actor_count; ++i) {
            sim_area->poses[i].position.x += 0.02f;
            mark_sim_actor_pose_dirty(*sim_area, i);
        }
        ASSERT_LT(area_id.slot, sim_rt.area_events.size());
        sim_rt.area_events[area_id.slot].push_back(SimEventRow{
            .source = spawns[0].actor,
            .value0 = t,
            .kind = SimEventKind::door_state_changed,
        });

        sim_rt.world.clock.current_tick = static_cast<uint64_t>(t + 1);
        TransportStats tstats{};
        ASSERT_TRUE(pump_transport(transport, tstats));
        // Keep Peer 1's unreliable send queue above sim_lane_a_pending_limit on
        // cadence ticks so fast loopback (e.g. macOS) still exercises Lane A drop.
        if (sim_rt.world.clock.current_tick % sim_rt.pose_publish_stride == 0 && total_lane_a_dropped == 0) {
            for (int u = 0; u < 4; ++u) {
                transport.sockets->SendMessageToConnection(peer1_conn, unreliable_filler.data(),
                    static_cast<uint32_t>(unreliable_filler.size()), k_nSteamNetworkingSend_Unreliable, nullptr);
            }
        }
        SimPublishStats pub{};
        ASSERT_TRUE(publish_sim_views(transport, sim_rt, pub));
        total_lane_a_sent += pub.lane_a_frames_sent;
        total_lane_a_dropped += pub.lane_a_frames_dropped;
        total_lane_b_sent += pub.lane_b_batches_sent;
        total_lane_b_resync += pub.lane_b_resync_marked;

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        drain_client_packets(0, rx[0]);
        // Deliberately do NOT drain clients[1] (slow consumer).
    }

    // Slow Peer 1 dropped stale Lane A frames and got marked resync_required on Lane B
    // WITHOUT disconnecting or stalling healthy Peer 0!
    EXPECT_GT(total_lane_a_dropped, 0u);
    EXPECT_GT(total_lane_b_resync, 0u);
    EXPECT_TRUE(sim_rt.sessions[1].resync_required);
    EXPECT_FALSE(sim_rt.sessions[0].resync_required);

    // Healthy Peer 0 kept receiving fresh 20 Hz RNSP v1 poses and reliable RNSE v1 events.
    EXPECT_GT(total_lane_a_sent, 0u);
    EXPECT_GT(total_lane_b_sent, 0u);
    EXPECT_GE(rx[0].poses.size(), 5u);
    EXPECT_GE(rx[0].events.size(), 10u);
}

} // namespace
