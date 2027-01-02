#include <gtest/gtest.h>

#include "project.hpp"

#include <nlohmann/json.hpp>
#include <nw/formats/Dialog.hpp>
#include <nw/formats/Journal.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/browser_protocol.hpp>
#include <nw/server/network_gns.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/server/view_interest.hpp>
#include <nw/server/view_transfer.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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

    Json connect_peer_ready(size_t client)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, transport.port);
        clients[client] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        EXPECT_NE(clients[client], k_HSteamNetConnection_Invalid);
        send_json(client, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, client == 0 ? '1' : '2')}});
        const auto deps = receive_json(client);
        EXPECT_EQ(deps["kind"], "module_dependencies");
        send_json(client, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", deps["world"]}});
        const auto ready = receive_json(client);
        EXPECT_EQ(ready["kind"], "session_ready");
        return ready;
    }

    void connect_peer(size_t client)
    {
        const auto ready = connect_peer_ready(client);
        ASSERT_EQ(ready["kind"], "session_ready");
    }

    struct ReceivedPackets {
        std::vector<SimPoseFrame> poses;
        std::vector<SimEventBatch> events;
        std::vector<SimConversationSnapshot> conversations;
        std::vector<SimJournalSnapshot> journals;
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
            } else if (payload.size() >= 4 && payload.substr(0, 4) == "RNCV") {
                SimConversationSnapshot snap;
                if (decode_sim_conversation_snapshots({&payload, 1}, {&snap, 1}, error)) {
                    out.conversations.push_back(std::move(snap));
                }
            } else if (payload.size() >= 4 && payload.substr(0, 4) == "RNJV") {
                SimJournalSnapshot snap;
                if (decode_sim_journal_snapshots({&payload, 1}, {&snap, 1}, error)) {
                    out.journals.push_back(std::move(snap));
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

    template <typename Predicate>
    bool step_and_publish_until(std::array<ReceivedPackets, 2>& received,
        Predicate&& predicate,
        bool poll_peer1 = true,
        std::chrono::milliseconds timeout = std::chrono::seconds(5))
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        do {
            step_and_publish(1, received, poll_peer1);
            if (HasFatalFailure()) {
                return false;
            }
            if (predicate()) {
                return true;
            }
        } while (std::chrono::steady_clock::now() < deadline);
        return predicate();
    }
};

TEST_F(SimLoopback, TwoPeersMovePickupEquipDoorAttackAndCastAbilities)
{
    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);
    ASSERT_NO_FATAL_FAILURE(start_host());

    // Load test Smalls ability handlers (single-target + AoE using AreaSpatialIndex via execute_ability_use).
    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.sim_loopback_abilities", R"(
import core.creature as CCre;
import core.effects as Eff;
import nwn1.ability as Ability;
import nwn1.hitpoints as HP;
import nwn1.propsets as Props;
from nwn1.ability import { AbilityUse, AbilityUseResult };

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
    Ability.push_effect(r, use.target, _make_test_effect(1));
    return r;
}

fn _aoe_burst(use: AbilityUse): AbilityUseResult {
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = false;
    for (var victim in use.affected) {
        if (victim != (use.caster as object)) {
            HP.apply_damage(victim, 5);
            Ability.push_effect(r, victim, _make_test_effect(2));
        }
    }
    return r;
}

fn register_test_abilities(): bool {
    Ability.clear_handlers();
    Ability.clear_ability_policies();
    Ability.register_handler("loopback_single", Ability.domain_feat, 701, _single_target_strike);
    Ability.register_ability_policy(Ability.domain_feat, 701, 12.0, 0.0, 0);
    Ability.register_handler("loopback_aoe", Ability.domain_feat, 702, _aoe_burst);
    Ability.register_ability_policy(Ability.domain_feat, 702, 12.0, 5.0, 0);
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
    // The grab commits on the animation timeline, which varies with the loaded model.
    ASSERT_TRUE(step_and_publish_until(rx, [&] { return p0->inventory().has_item(sword); }));
    EXPECT_TRUE(live_area->items.empty());

    // Both peers need the ground appearance, even if only the owner sees
    // the inventory update. Use the real reliable connection and decoder.
    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .target = sword->handle(),
                            .kind = SimCommandKind::drop_item,
                        });
    const auto received_drop = [&](const ReceivedPackets& peer) {
        return std::ranges::any_of(peer.events, [&](const auto& batch) {
            const auto& dropped = batch.dropped_items;
            return dropped.objects.size() == 1 && dropped.objects[0].object == sword->handle()
                && !dropped.models.empty() && batch.drop_names.size() == 1 && !batch.drop_names.front().empty();
        });
    };
    ASSERT_TRUE(step_and_publish_until(rx, [&] { return received_drop(rx[0]) && received_drop(rx[1]); }));
    ASSERT_EQ(live_area->items.size(), 1u);
    EXPECT_EQ(live_area->items.front(), sword);
    EXPECT_FALSE(p0->inventory().has_item(sword));
    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .target = sword->handle(),
                            .kind = SimCommandKind::pickup_item,
                        });
    ASSERT_TRUE(step_and_publish_until(rx, [&] { return p0->inventory().has_item(sword); }));
    EXPECT_TRUE(live_area->items.empty());

    send_sim_command(0, SimCommand{
                            .actor = p0->handle(),
                            .target = sword->handle(),
                            .param0 = static_cast<int32_t>(nw::EquipIndex::righthand),
                            .param1 = -1,
                            .kind = SimCommandKind::equip_item,
                        });
    ASSERT_TRUE(step_and_publish_until(rx, [&] {
        const auto& rh = p0->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)];
        return rh.is<nw::ObjectHandle>() && rh.as<nw::ObjectHandle>() == sword->handle();
    }));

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
    EXPECT_TRUE(has_event(rx[0], SimEventKind::attack_windup));
    EXPECT_TRUE(has_event(rx[1], SimEventKind::attack_windup));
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
    const auto npc_effects_before_cast = npc->effects().size();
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
    EXPECT_EQ(npc->effects().size(), npc_effects_before_cast + 1);

    // 6. Peer 1 casts AoE ability (domain_feat=1, id=702; server policy owns 5.0m radius) centered on NPC.
    // Both p0 (near x~6.5) and npc (x=7.0) are within 5m, while p1 (x~13) is outside.
    const auto p0_effects_before_aoe = p0->effects().size();
    const int32_t p0_hp_before_aoe = current_hp(p0);
    const int32_t npc_hp_before_aoe = current_hp(npc);
    send_sim_command(1, SimCommand{
                            .actor = p1->handle(),
                            .target = npc->handle(),
                            .point = sim_area->poses[2].position,
                            .param0 = 1,   // domain_feat
                            .param1 = 702, // _aoe_burst (server policy radius = 5.0m)
                            .param2 = 0,   // source=0; client supplies no AoE radius
                            .kind = SimCommandKind::use_ability,
                            .flags = sim_command_flag_has_point | sim_command_flag_hostile,
                        });
    step_and_publish(30, rx);

    EXPECT_EQ(current_hp(p0), p0_hp_before_aoe - 5);
    EXPECT_EQ(current_hp(npc), npc_hp_before_aoe - 5);
    EXPECT_EQ(p0->effects().size(), p0_effects_before_aoe + 1);
    EXPECT_EQ(npc->effects().size(), npc_effects_before_cast + 2);

    // Both peers see one applied effect per affected creature for these abilities.
    for (const auto& peer : rx) {
        EXPECT_TRUE(has_event(peer, SimEventKind::propset_dirty));
        int32_t strike_effects = 0;
        int32_t burst_effects = 0;
        for (const auto& batch : peer.events) {
            for (const auto& ev : batch.events) {
                if (ev.kind != SimEventKind::ability_resolved) { continue; }
                EXPECT_EQ(ev.flags, ev.value2) << ev.value1;
                if (ev.value1 == 701) { strike_effects += ev.value2; }
                if (ev.value1 == 702) { burst_effects += ev.value2; }
            }
        }
        EXPECT_EQ(strike_effects, 1);
        EXPECT_EQ(burst_effects, 2);
    }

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
    ASSERT_NO_FATAL_FAILURE(start_host());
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
        // Keep Peer 1's send queues above the Lane A / Lane B backpressure limits
        // while it remains unpolled so fast loopback (e.g. macOS) cannot drain the
        // pre-filled burst and auto-recover resync_required before the loop ends.
        SteamNetConnectionRealTimeStatus_t peer1_status{};
        if (transport.sockets->GetConnectionRealTimeStatus(peer1_conn, &peer1_status, 0, nullptr) == k_EResultOK) {
            if (static_cast<uint32_t>(peer1_status.m_cbPendingReliable) <= transport.sim_lane_b_pending_limit) {
                transport.sockets->SendMessageToConnection(peer1_conn, filler.data(),
                    static_cast<uint32_t>(filler.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
            }
            if (sim_rt.world.clock.current_tick % sim_rt.pose_publish_stride == 0 && total_lane_a_dropped == 0
                && static_cast<uint32_t>(peer1_status.m_cbPendingUnreliable) <= transport.sim_lane_a_pending_limit) {
                for (int u = 0; u < 4; ++u) {
                    transport.sockets->SendMessageToConnection(peer1_conn, unreliable_filler.data(),
                        static_cast<uint32_t>(unreliable_filler.size()), k_nSteamNetworkingSend_Unreliable, nullptr);
                }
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

TEST_F(SimLoopback, ModuleBootstrapJoinBindCommandAdmissionAndDisconnectCleanup)
{
    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);
    ASSERT_NO_FATAL_FAILURE(start_host());

    std::string diagnostic;
    SimModuleBootstrapStats bootstrap{};
    ASSERT_TRUE(populate_sim_runtime_from_module(sim_rt, *mod, diagnostic, &bootstrap)) << diagnostic;
    ASSERT_GE(bootstrap.areas_registered, 1u);
    ASSERT_NE(sim_rt.entry_area.slot, sim_invalid_slot);

    auto* entry_area = find_sim_area(sim_rt.world, sim_rt.entry_area);
    ASSERT_NE(entry_area, nullptr);
    const size_t authored_actors = entry_area->actor_handles.size();

    // Connect Peer 0 WITHOUT manually binding sessions: dependencies_ready must bind a playable actor!
    const auto ready = connect_peer_ready(0);
    ASSERT_TRUE(ready.contains("actor")) << ready.dump();
    ASSERT_TRUE(ready.contains("area")) << ready.dump();
    const uint64_t actor_ull = std::stoull(ready["actor"].get_ref<const std::string&>());
    const uint64_t area_ull = std::stoull(ready["area"].get_ref<const std::string&>());
    const auto bound_actor = nw::ObjectHandle::from_ull(actor_ull);
    EXPECT_EQ(bound_actor, sim_rt.world.session_controls[0].actor);
    EXPECT_EQ(area_ull, entry_area->area_handle.to_ull());
    EXPECT_TRUE(sim_rt.sessions[0].owns_spawned_actor);
    EXPECT_EQ(entry_area->actor_handles.size(), authored_actors + 1u);

    // Send a gameplay command for the server-assigned actor and verify admission + RNSP baseline!
    std::array<ReceivedPackets, 2> rx{};
    send_sim_command(0, SimCommand{
                            .actor = bound_actor,
                            .point = {0.0f, 1.0f, 0.0f},
                            .kind = SimCommandKind::move_axis,
                        });
    step_and_publish(12, rx, false);

    ASSERT_FALSE(rx[0].poses.empty());
    bool saw_baseline_with_bound_actor = false;
    for (const auto& frame : rx[0].poses) {
        if ((frame.flags & sim_pose_frame_flag_baseline) != 0) {
            for (const auto& row : frame.actors) {
                if (row.actor == bound_actor) { saw_baseline_with_bound_actor = true; }
            }
        }
    }
    EXPECT_TRUE(saw_baseline_with_bound_actor);
    for (const auto& batch : rx[0].events) {
        for (const auto& ev : batch.events) {
            EXPECT_NE(ev.kind, SimEventKind::command_rejected);
        }
    }

    // Disconnect Peer 0 and verify session-owned actor is cleaned up while authored actors remain.
    transport.sockets->CloseConnection(clients[0], 0, "Client disconnect", false);
    clients[0] = k_HSteamNetConnection_Invalid;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (sim_rt.sessions[0].owns_spawned_actor && std::chrono::steady_clock::now() < deadline) {
        pump();
    }
    EXPECT_FALSE(sim_rt.sessions[0].owns_spawned_actor);
    EXPECT_EQ(sim_rt.world.session_controls[0].actor.id, nw::object_invalid);
    EXPECT_EQ(entry_area->actor_handles.size(), authored_actors);
    EXPECT_FALSE(nw::kernel::objects().valid(bound_actor));
}

TEST_F(SimLoopback, LaneBCongestionResyncRecoversAndConvergesAfterDrain)
{
    ASSERT_NO_FATAL_FAILURE(start_host());
    const SimAreaRegistration area_reg{.area_handle = make_handle(2, nw::ObjectType::area)};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(sim_rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    constexpr size_t actor_count = 48;
    std::vector<SimActorSpawn> spawns(actor_count);
    std::vector<uint32_t> indices(actor_count);
    std::vector<Status> statuses(actor_count);
    for (size_t i = 0; i < actor_count; ++i) {
        spawns[i] = SimActorSpawn{
            .area = area_id,
            .actor = make_handle(static_cast<uint32_t>(700 + i), nw::ObjectType::creature),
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

    auto* sim_area = find_sim_area(sim_rt.world, area_id);
    ASSERT_NE(sim_area, nullptr);

    connect_peer(0);
    connect_peer(1);

    transport.sim_lane_a_pending_limit = 8192;
    transport.sim_lane_b_pending_limit = 8192;

    // Pre-fill Peer 1's outbound queue while NOT polling Peer 1 so Lane B congestion marks resync_required.
    std::string filler(16384, 'R');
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

    std::array<ReceivedPackets, 2> rx{};
    uint64_t tick = 0;
    for (int t = 0; t < 15; ++t) {
        for (uint32_t i = 0; i < actor_count; ++i) {
            sim_area->poses[i].position.x += 0.01f;
            mark_sim_actor_pose_dirty(*sim_area, i);
        }
        sim_rt.area_events[area_id.slot].push_back(SimEventRow{
            .source = spawns[0].actor,
            .value0 = t,
            .kind = SimEventKind::door_state_changed,
        });
        sim_rt.world.clock.current_tick = ++tick;
        TransportStats tstats{};
        ASSERT_TRUE(pump_transport(transport, tstats));
        // Keep Peer 1's reliable send queue above sim_lane_b_pending_limit while
        // congested so fast loopback (e.g. macOS) cannot drain the pre-filled
        // burst and auto-recover resync_required before the drain phase begins.
        SteamNetConnectionRealTimeStatus_t peer1_status{};
        if (transport.sockets->GetConnectionRealTimeStatus(peer1_conn, &peer1_status, 0, nullptr) == k_EResultOK
            && static_cast<uint32_t>(peer1_status.m_cbPendingReliable) <= transport.sim_lane_b_pending_limit) {
            transport.sockets->SendMessageToConnection(peer1_conn, filler.data(),
                static_cast<uint32_t>(filler.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr);
        }
        SimPublishStats pub{};
        ASSERT_TRUE(publish_sim_views(transport, sim_rt, pub));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        drain_client_packets(0, rx[0]);
    }
    ASSERT_TRUE(sim_rt.sessions[1].resync_required);

    // Mutate actor 5 to an authoritative post-congestion position and keep it stationary.
    const glm::vec3 target_pos{14.25f, 7.75f, 0.0f};
    sim_area->poses[5].position = target_pos;
    mark_sim_actor_pose_dirty(*sim_area, 5);

    // Drain Peer 1 so congestion clears, then continue stepping/publishing until resync completes.
    ReceivedPackets peer1_recovery{};
    size_t total_resync_sent = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((sim_rt.sessions[1].resync_required || total_resync_sent == 0u || peer1_recovery.poses.empty())
        && std::chrono::steady_clock::now() < deadline) {
        drain_client_packets(1, peer1_recovery);
        drain_client_packets(0, rx[0]);
        sim_rt.world.clock.current_tick = ++tick;
        TransportStats tstats{};
        ASSERT_TRUE(pump_transport(transport, tstats));
        SimPublishStats pub{};
        ASSERT_TRUE(publish_sim_views(transport, sim_rt, pub));
        total_resync_sent += pub.lane_b_resync_sent;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        drain_client_packets(1, peer1_recovery);
    }

    EXPECT_GE(total_resync_sent, 1u);
    EXPECT_FALSE(sim_rt.sessions[1].resync_required);

    // Verify Peer 1 received explicit resync_required begin marker + actor_entered snapshot for all 48 actors.
    bool saw_resync_marker = false;
    std::unordered_set<uint64_t> entered_actors;
    for (const auto& batch : peer1_recovery.events) {
        for (const auto& ev : batch.events) {
            if (ev.kind == SimEventKind::resync_required) {
                saw_resync_marker = true;
            } else if (saw_resync_marker && ev.kind == SimEventKind::actor_entered) {
                entered_actors.insert(ev.source.to_ull());
            }
        }
    }
    EXPECT_TRUE(saw_resync_marker);
    EXPECT_EQ(entered_actors.size(), actor_count);

    // Verify Peer 1 received a fresh RNSP baseline frame converging actor 5 to target_pos.
    bool converged_pose = false;
    for (const auto& frame : peer1_recovery.poses) {
        if ((frame.flags & sim_pose_frame_flag_baseline) == 0) { continue; }
        for (const auto& row : frame.actors) {
            if (row.actor == spawns[5].actor
                && std::abs(row.position.x - target_pos.x) < 1e-3f
                && std::abs(row.position.y - target_pos.y) < 1e-3f) {
                converged_pose = true;
            }
        }
    }
    EXPECT_TRUE(converged_pose);
}

TEST_F(SimLoopback, EventBurstOver64AndOverflowResyncRecoverOverGNS)
{
    ASSERT_NO_FATAL_FAILURE(start_host());
    auto* live_area = nw::kernel::objects().make<nw::Area>();
    auto* hero = nw::kernel::objects().make<nw::Creature>();
    auto* inv_item = nw::kernel::objects().make<nw::Item>();
    auto* eq_item = nw::kernel::objects().make<nw::Item>();
    auto* ground_item = nw::kernel::objects().make<nw::Item>();
    ASSERT_TRUE(live_area && hero && inv_item && eq_item && ground_item);

    auto& comps = nw::kernel::objects().components();
    ASSERT_TRUE(comps.set_area(hero->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_area(ground_item->handle(), live_area->handle().id));
    ASSERT_TRUE(comps.set_position(ground_item->handle(), {3.0f, 3.0f, 0.0f}));
    ASSERT_TRUE(comps.set_item_layout(inv_item->handle(), 1, 1));
    ASSERT_TRUE(comps.set_item_layout(eq_item->handle(), 1, 1));
    hero->inventory() = nw::Inventory{6, 10, 6, hero};
    ASSERT_TRUE(hero->inventory().add_item(inv_item));
    hero->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)] = eq_item->handle();
    live_area->items.push_back(ground_item);

    const SimAreaRegistration area_reg{.area_handle = live_area->handle()};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(sim_rt.world, {&area_reg, 1}, {&area_id, 1}, {&area_status, 1}));

    const SimActorSpawn spawn{.area = area_id, .actor = hero->handle(), .position = {2.0f, 2.0f, 0.0f}};
    uint32_t idx{};
    Status sp_status{};
    ASSERT_TRUE(spawn_sim_actors(sim_rt.world, {&spawn, 1}, {&idx, 1}, {&sp_status, 1}));

    const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = hero->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(sim_rt.world, {&bind_req, 1}, {&bind_status, 1}));

    connect_peer(0);

    // 1. Burst 64 peer rejections + 1 item_transferred area event in one tick over GNS:
    // multi-chunk publish_sim_views MUST deliver all 65 events across 2 RNSE chunks without resync.
    for (int i = 0; i < 64; ++i) {
        sim_rt.peer_events[0].push_back(SimEventRow{
            .source = hero->handle(),
            .value0 = i,
            .kind = SimEventKind::command_rejected,
        });
    }
    sim_rt.area_events[area_id.slot].push_back(SimEventRow{
        .source = hero->handle(),
        .target = inv_item->handle(),
        .kind = SimEventKind::item_transferred,
        .status = static_cast<uint8_t>(Status::ok),
    });

    sim_rt.world.clock.current_tick = 1;
    SimPublishStats pub{};
    ASSERT_TRUE(publish_sim_views(transport, sim_rt, pub));
    EXPECT_EQ(pub.lane_b_batches_sent, 2u);
    EXPECT_EQ(pub.lane_b_resync_marked, 0u);
    EXPECT_FALSE(sim_rt.sessions[0].resync_required);

    ReceivedPackets burst_rx{};
    const auto burst_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    bool saw_burst_transfer = false;
    while (!saw_burst_transfer && std::chrono::steady_clock::now() < burst_deadline) {
        pump();
        drain_client_packets(0, burst_rx);
        for (const auto& b : burst_rx.events) {
            for (const auto& ev : b.events) {
                if (ev.kind == SimEventKind::item_transferred && ev.target == inv_item->handle()) {
                    saw_burst_transfer = true;
                }
            }
        }
    }
    EXPECT_TRUE(saw_burst_transfer);

    // 2. Deliberately overflow Peer 0's reliable queue (>512 events in one tick):
    // publish_sim_views MUST mark resync_required (never drop silently), and the next publish
    // MUST send the full recovery snapshot restoring actor + inventory + ground + equipment state!
    for (size_t k = 0; k < sim_peer_reliable_event_queue_limit + 5u; ++k) {
        sim_rt.area_events[area_id.slot].push_back(SimEventRow{
            .source = hero->handle(),
            .value0 = static_cast<int32_t>(k),
            .kind = SimEventKind::propset_dirty,
        });
    }
    sim_rt.world.clock.current_tick = 2;
    SimPublishStats overflow_pub{};
    ASSERT_TRUE(publish_sim_views(transport, sim_rt, overflow_pub));
    EXPECT_GE(overflow_pub.lane_b_resync_marked, 1u);
    EXPECT_TRUE(sim_rt.sessions[0].resync_required);

    // Next tick recovers via Phase 1 reliable snapshot.
    sim_rt.world.clock.current_tick = 3;
    SimPublishStats recover_pub{};
    ASSERT_TRUE(publish_sim_views(transport, sim_rt, recover_pub));
    EXPECT_EQ(recover_pub.lane_b_resync_sent, 1u);
    EXPECT_FALSE(sim_rt.sessions[0].resync_required);

    ReceivedPackets rec_rx{};
    bool saw_resync = false;
    bool saw_inv = false;
    bool saw_ground = false;
    bool saw_eq = false;
    const auto rec_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while ((!saw_resync || !saw_inv || !saw_ground || !saw_eq) && std::chrono::steady_clock::now() < rec_deadline) {
        pump();
        drain_client_packets(0, rec_rx);
        for (const auto& b : rec_rx.events) {
            for (const auto& ev : b.events) {
                if (ev.kind == SimEventKind::resync_required) { saw_resync = true; }
                if (saw_resync && ev.kind == SimEventKind::item_transferred && ev.target == inv_item->handle()) { saw_inv = true; }
                if (saw_resync && ev.kind == SimEventKind::item_transferred && ev.target == ground_item->handle()) { saw_ground = true; }
                if (saw_resync && ev.kind == SimEventKind::equipment_changed && ev.target == eq_item->handle()) { saw_eq = true; }
            }
        }
    }
    EXPECT_TRUE(saw_resync);
    EXPECT_TRUE(saw_inv);
    EXPECT_TRUE(saw_ground);
    EXPECT_TRUE(saw_eq);
}

TEST(SimProtocolCodecs, ConversationAndJournalRoundTripAndRejectMalformed)
{
    // RNCV sends v2 for annotated choices and v1 for plain turns.
    std::array<SimConversationSnapshot, 2> conv_in{};
    conv_in[0].world = 0x123456789ABCDEF0ULL;
    conv_in[0].tick = 420;
    conv_in[0].conversation_id = 77;
    conv_in[0].listener = make_handle(101, nw::ObjectType::creature);
    conv_in[0].speaker = make_handle(202, nw::ObjectType::creature);
    conv_in[0].status = static_cast<uint8_t>(nw::gameplay::ConversationStatus::active);
    conv_in[0].role = static_cast<uint8_t>(SimConversationRole::controller);
    conv_in[0].flags = 0x03;
    conv_in[0].entry_node_index = 4;
    conv_in[0].animation = static_cast<uint16_t>(nw::DialogAnimation::greeting);
    conv_in[0].delay = 1500;
    conv_in[0].entry_text = "Hail, traveler! Will you aid our village?";
    conv_in[0].speaker_tag = "elder_marcus";
    conv_in[0].sound = "vs_elder_hail";
    conv_in[0].replies = {
        SimConversationReplyRow{.reply_index = 0, .text = "Yes, tell me what happened.", .speaker_tag = ""},
        SimConversationReplyRow{.reply_index = 1, .text = "Not right now.", .speaker_tag = "pc"},
    };

    conv_in[0].replies[1].tag = "Scout";
    conv_in[0].replies[1].check = "Insight 12";
    conv_in[0].replies[1].locked_reason = "No map";
    conv_in[1].world = conv_in[0].world;
    conv_in[1].tick = 421;
    conv_in[1].conversation_id = 77;
    conv_in[1].listener = make_handle(102, nw::ObjectType::creature);
    conv_in[1].speaker = make_handle(202, nw::ObjectType::creature);
    conv_in[1].status = static_cast<uint8_t>(nw::gameplay::ConversationStatus::ended);
    conv_in[1].role = static_cast<uint8_t>(SimConversationRole::observer);
    conv_in[1].entry_node_index = 5;
    conv_in[1].entry_text = "Farewell.";

    std::array<std::string, 2> conv_wires;
    std::string err;
    ASSERT_TRUE(encode_sim_conversation_snapshots(conv_in, conv_wires, err)) << err;
    std::array<std::string_view, 2> conv_views{conv_wires[0], conv_wires[1]};
    std::array<SimConversationSnapshot, 2> conv_out{};
    ASSERT_TRUE(decode_sim_conversation_snapshots(conv_views, conv_out, err)) << err;
    EXPECT_EQ(conv_out[0], conv_in[0]);
    EXPECT_EQ(conv_out[1], conv_in[1]);

    EXPECT_EQ(conv_wires[0][4], 2);
    EXPECT_EQ(conv_wires[1][4], 1);
    // A confirmed selection also reaches the controller, including on the
    // terminal turn. The reserved field must remain zero on v1.
    auto confirmed = conv_in[1];
    confirmed.role = static_cast<uint8_t>(SimConversationRole::controller);
    confirmed.selected_reply = sim_conversation_reply_limit - 1;
    std::string confirmed_wire;
    ASSERT_TRUE(encode_sim_conversation_snapshots({&confirmed, 1}, {&confirmed_wire, 1}, err));
    std::string_view confirmed_view = confirmed_wire;
    SimConversationSnapshot received;
    ASSERT_TRUE(decode_sim_conversation_snapshots({&confirmed_view, 1}, {&received, 1}, err));
    EXPECT_EQ(received, confirmed);
    confirmed_wire[4] = 1;
    EXPECT_FALSE(decode_sim_conversation_snapshots({&confirmed_view, 1}, {&received, 1}, err));
    confirmed.selected_reply = sim_conversation_reply_limit;
    EXPECT_FALSE(encode_sim_conversation_snapshots({&confirmed, 1}, {&confirmed_wire, 1}, err));

    // Malformed RNCV rejections preserve output atomically.
    SimConversationSnapshot sentinel = conv_out[0];
    SimConversationSnapshot decode_target = sentinel;
    std::string bad_wire = conv_wires[0];
    bad_wire.push_back('\x00'); // trailing byte
    std::string_view bad_view = bad_wire;
    EXPECT_FALSE(decode_sim_conversation_snapshots({&bad_view, 1}, {&decode_target, 1}, err));
    EXPECT_EQ(decode_target, sentinel);

    bad_wire = conv_wires[0];
    bad_wire.resize(bad_wire.size() - 3); // truncated
    bad_view = bad_wire;
    EXPECT_FALSE(decode_sim_conversation_snapshots({&bad_view, 1}, {&decode_target, 1}, err));
    EXPECT_EQ(decode_target, sentinel);

    bad_wire = conv_wires[0];
    bad_wire[7] = 2; // invalid role (> 1)
    bad_view = bad_wire;
    EXPECT_FALSE(decode_sim_conversation_snapshots({&bad_view, 1}, {&decode_target, 1}, err));
    EXPECT_EQ(decode_target, sentinel);

    SimConversationSnapshot oversized = conv_in[0];
    oversized.entry_text.assign(sim_conversation_text_limit + 1, 'x');
    std::string untouched = "keep";
    EXPECT_FALSE(encode_sim_conversation_snapshots({&oversized, 1}, {&untouched, 1}, err));
    EXPECT_EQ(untouched, "keep");

    SimConversationSnapshot too_many_replies = conv_in[0];
    too_many_replies.replies.resize(sim_conversation_reply_limit + 1);
    EXPECT_FALSE(encode_sim_conversation_snapshots({&too_many_replies, 1}, {&untouched, 1}, err));
    EXPECT_EQ(untouched, "keep");

    oversized = conv_in[0];
    oversized.replies[0].check.assign(sim_conversation_tag_limit + 1, 'x');
    EXPECT_FALSE(encode_sim_conversation_snapshots({&oversized, 1}, {&untouched, 1}, err));
    EXPECT_EQ(untouched, "keep");
    // Mixed RNJV versions, empty baseline and legacy stages alongside objectives.
    std::array<SimJournalSnapshot, 2> j_in{};
    j_in[0].world = 999;
    j_in[0].tick = 10;
    j_in[0].actor = make_handle(55, nw::ObjectType::creature);
    j_in[0].flags = sim_journal_flag_baseline;

    j_in[1].world = 999;
    j_in[1].tick = 88;
    j_in[1].actor = make_handle(55, nw::ObjectType::creature);
    j_in[1].flags = 0;
    j_in[1].entries = {
        SimJournalEntryRow{.quest_tag = "q_bandits", .entry_id = 10, .xp_awarded = 0, .completed = false},
        SimJournalEntryRow{.quest_tag = "q_rescue", .entry_id = 20, .xp_awarded = 250, .completed = true},
    };

    j_in[1].entries.push_back({.quest_tag = "q_rescue",
        .objective = {.name = "Beacons", .scope = nw::gameplay::JournalScope::party, .party = 2, .progress = 2, .target = 3, .optional = true}});
    std::array<std::string, 2> j_wires;
    ASSERT_TRUE(encode_sim_journal_snapshots(j_in, j_wires, err)) << err;
    std::array<std::string_view, 2> j_views{j_wires[0], j_wires[1]};
    std::array<SimJournalSnapshot, 2> j_out{};
    ASSERT_TRUE(decode_sim_journal_snapshots(j_views, j_out, err)) << err;
    EXPECT_EQ(j_out[0], j_in[0]);
    EXPECT_EQ(j_out[1], j_in[1]);

    EXPECT_EQ(j_wires[0][4], 1);
    EXPECT_EQ(j_wires[1][4], 2);
    // Malformed RNJV rejections preserve output atomically.
    SimJournalSnapshot j_sentinel = j_out[1];
    SimJournalSnapshot j_target = j_sentinel;
    bad_wire = j_wires[1];
    bad_wire.push_back('Z');
    bad_view = bad_wire;
    EXPECT_FALSE(decode_sim_journal_snapshots({&bad_view, 1}, {&j_target, 1}, err));
    EXPECT_EQ(j_target, j_sentinel);

    bad_wire = j_wires[1];
    bad_wire.resize(bad_wire.size() - 1);
    bad_view = bad_wire;
    EXPECT_FALSE(decode_sim_journal_snapshots({&bad_view, 1}, {&j_target, 1}, err));
    EXPECT_EQ(j_target, j_sentinel);
    auto invalid_progress = j_in[1];
    invalid_progress.entries.back().objective.progress = 4;
    EXPECT_FALSE(encode_sim_journal_snapshots({&invalid_progress, 1}, {&untouched, 1}, err));
    SimJournalSnapshot empty_tag = j_in[1];
    empty_tag.entries[0].quest_tag.clear();
    EXPECT_FALSE(encode_sim_journal_snapshots({&empty_tag, 1}, {&untouched, 1}, err));
    EXPECT_EQ(untouched, "keep");

    SimJournalSnapshot too_many_entries = j_in[0];
    too_many_entries.entries.resize(sim_journal_entry_limit + 1,
        SimJournalEntryRow{.quest_tag = "q", .entry_id = 1, .xp_awarded = 0, .completed = false});
    EXPECT_FALSE(encode_sim_journal_snapshots({&too_many_entries, 1}, {&untouched, 1}, err));
    EXPECT_EQ(untouched, "keep");
}

TEST_F(SimLoopback, ConversationAndJournalSnapshotsDeliveredOverLoopback)
{
    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);
    ASSERT_NO_FATAL_FAILURE(start_host());

    std::string diag;
    SimModuleBootstrapStats bstats{};
    ASSERT_TRUE(populate_sim_runtime_from_module(sim_rt, *mod, diag, &bstats)) << diag;
    auto* entry_area = find_sim_area(sim_rt.world, sim_rt.entry_area);
    ASSERT_NE(entry_area, nullptr);

    // Spawn an NPC speaker in the entry area and assign a dialog blueprint.
    auto* npc = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
    ASSERT_NE(npc, nullptr);
    nw::kernel::objects().components().set_area(npc->handle(), entry_area->area_handle.id);
    nw::kernel::objects().components().set_position(npc->handle(), sim_rt.entry_position + glm::vec3{1.0f, 0.0f, 0.0f});
    {
        const SimActorSpawn spawn{.area = sim_rt.entry_area, .actor = npc->handle(), .position = sim_rt.entry_position + glm::vec3{1.0f, 0.0f, 0.0f}};
        uint32_t idx = sim_invalid_slot;
        Status st = Status::invalid_input;
        ASSERT_TRUE(spawn_sim_actors(sim_rt.world, {&spawn, 1}, {&idx, 1}, {&st, 1}));
        ASSERT_EQ(st, Status::ok);
    }

    // Configure quest journal catalog with completion + XP.
    nw::Journal jcat;
    nw::JournalCategory cat;
    cat.tag = "q_rescue";
    cat.xp = 250;
    nw::JournalEntry e10;
    e10.id = 10;
    e10.end = 0;
    nw::JournalEntry e20;
    e20.id = 20;
    e20.end = 1;
    cat.entries.push_back(e10);
    cat.entries.push_back(e20);
    jcat.categories.push_back(std::move(cat));
    nw::gameplay::set_journal_catalog(sim_rt.journal, std::move(jcat));

    // Build a 2-turn conversation with entry text, sound, animation, delay, 2 replies, and quest completion.
    auto dlg = std::make_shared<nw::Dialog>();
    auto* entry0 = dlg->add_string("Welcome! Can you rescue the scout?", nw::LanguageID::english);
    ASSERT_NE(entry0, nullptr);
    entry0->node->speaker = "npc_guide";
    entry0->node->sound = nw::Resref{"vs_guide_01"};
    entry0->node->animation = nw::DialogAnimation::greeting;
    entry0->node->delay = 500;
    entry0->node->quest = "q_rescue";
    entry0->node->quest_entry = 10;

    auto* reply0 = entry0->add_string("I found the scout already!", nw::LanguageID::english);
    reply0->node->speaker = "pc";
    reply0->set_condition_param("rollnw.tag", "Scout");
    auto* reply1 = entry0->add_string("I need more time.", nw::LanguageID::english);
    reply1->node->speaker = "pc";

    auto* entry1 = reply0->add_string("Splendid work! Take this reward.", nw::LanguageID::english);
    entry1->node->speaker = "npc_guide";
    entry1->node->quest = "q_rescue";
    entry1->node->quest_entry = 20;

    ASSERT_TRUE(nw::gameplay::register_conversation_dialog(sim_rt.conversations, nw::Resref{"dlg_guide"}, dlg));

    // Bind speaker's conversation resref via CreatureDescriptor propset.
    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.sim_conv_helper", R"(
import core.types as T;
import nwn1.propsets as Props;
fn set_conv(c: Creature, dlg: string): bool {
    var cd = get_propset!(Props.CreatureDescriptor)(c);
    cd.conversation = T.resref(dlg);
    return true;
}
)"),
        nullptr);
    {
        auto npc_arg = nw::smalls::Value::make_object(npc->handle());
        npc_arg.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::creature);
        auto res = smalls_rt.execute_script("test.sim_conv_helper", "set_conv", {
                                                                                    npc_arg,
                                                                                    nw::smalls::Value::make_string(smalls_rt.alloc_string("dlg_guide")),
                                                                                });
        ASSERT_TRUE(res.ok()) << res.error_message;
    }

    // Connect peer 0 and inspect enriched session_ready.
    const auto ready = connect_peer_ready(0);
    EXPECT_EQ(ready["run_mode"], "live");
    ASSERT_TRUE(ready.contains("actor"));
    ASSERT_TRUE(ready.contains("area"));
    ASSERT_TRUE(ready.contains("area_resref"));
    EXPECT_EQ(ready["area_resref"], std::string{entry_area->template_resref.view()});
    const auto player = nw::ObjectHandle::from_ull(std::stoull(ready["actor"].get_ref<const std::string&>()));

    // First publish delivers baseline RNJV v1 journal snapshot on join.
    std::array<ReceivedPackets, 2> rx;
    ASSERT_TRUE(step_and_publish_until(
        rx, [&] { return !rx[0].journals.empty(); }, false));
    ASSERT_FALSE(rx[0].journals.empty());
    EXPECT_EQ(rx[0].journals.front().actor, player);
    EXPECT_NE((rx[0].journals.front().flags & sim_journal_flag_baseline), 0u);
    EXPECT_TRUE(rx[0].journals.front().entries.empty());

    // Start conversation over GNS loopback.
    rx[0] = {};
    send_sim_command(0, SimCommand{
                            .actor = player,
                            .target = npc->handle(),
                            .kind = SimCommandKind::start_conversation,
                        });
    ASSERT_TRUE(step_and_publish_until(
        rx, [&] { return !rx[0].conversations.empty() && !rx[0].journals.empty(); }, false));

    ASSERT_FALSE(rx[0].conversations.empty());
    const auto& start_snap = rx[0].conversations.front();
    const uint64_t first_conv_id = start_snap.conversation_id;
    EXPECT_GT(first_conv_id, 0u);
    EXPECT_EQ(start_snap.listener, player);
    EXPECT_EQ(start_snap.speaker, npc->handle());
    EXPECT_EQ(start_snap.status, static_cast<uint8_t>(nw::gameplay::ConversationStatus::active));
    EXPECT_EQ(start_snap.role, static_cast<uint8_t>(SimConversationRole::controller));
    EXPECT_EQ(start_snap.entry_text, "Welcome! Can you rescue the scout?");
    EXPECT_EQ(start_snap.speaker_tag, "npc_guide");
    EXPECT_EQ(start_snap.sound, "vs_guide_01");
    EXPECT_EQ(start_snap.animation, static_cast<uint16_t>(nw::DialogAnimation::greeting));
    EXPECT_EQ(start_snap.delay, 500u);
    ASSERT_EQ(start_snap.replies.size(), 2u);
    EXPECT_EQ(start_snap.replies[0].reply_index, 0u);
    EXPECT_EQ(start_snap.replies[0].text, "I found the scout already!");
    EXPECT_EQ(start_snap.replies[1].reply_index, 1u);
    EXPECT_EQ(start_snap.replies[1].text, "I need more time.");

    // Entry 0 also assigned quest stage 10 -> RNJV snapshot delivered.
    ASSERT_FALSE(rx[0].journals.empty());
    ASSERT_EQ(rx[0].journals.back().entries.size(), 1u);
    EXPECT_EQ(rx[0].journals.back().entries[0].quest_tag, "q_rescue");
    EXPECT_EQ(rx[0].journals.back().entries[0].entry_id, 10u);
    EXPECT_FALSE(rx[0].journals.back().entries[0].completed);
    EXPECT_EQ(rx[0].journals.back().entries[0].xp_awarded, 0u);

    ASSERT_EQ(start_snap.replies[0].tag, "Scout");
    const auto ready_guest = connect_peer_ready(1);
    ASSERT_TRUE(ready_guest.contains("actor"));
    const auto guest = nw::ObjectHandle::from_ull(std::stoull(ready_guest["actor"].get_ref<const std::string&>()));
    // A later listener must not turn the speaker away from the controller.
    const auto speaker_idx = entry_area->actor_index_by_handle.at(npc->handle().to_ull());
    entry_area->poses[speaker_idx].yaw = 0.75f;
    const SimCommand listen{.actor = guest, .target = npc->handle(), .kind = SimCommandKind::start_conversation};
    send_sim_command(1, listen);
    ASSERT_TRUE(step_and_publish_until(rx, [&] { return !rx[1].conversations.empty() && !rx[1].journals.empty(); }));
    EXPECT_EQ(rx[1].conversations.back().conversation_id, first_conv_id);
    EXPECT_EQ(rx[1].conversations.back().role, static_cast<uint8_t>(SimConversationRole::observer));
    EXPECT_EQ(rx[1].conversations.back().replies, rx[0].conversations.front().replies);
    EXPECT_TRUE(rx[1].journals.back().entries.empty());
    EXPECT_FLOAT_EQ(entry_area->poses[speaker_idx].yaw, 0.75f);

    // The observer cannot advance the quest or abort the controller. Leaving is independent.
    rx[1] = {};
    send_sim_command(1, {.actor = guest, .param0 = 0, .kind = SimCommandKind::select_conversation_reply});
    send_sim_command(1, {.actor = guest, .kind = SimCommandKind::abort_conversation});
    send_sim_command(1, {.actor = guest, .param0 = 1, .kind = SimCommandKind::abort_conversation});
    ASSERT_TRUE(step_and_publish_until(rx, [&] { return !rx[1].conversations.empty(); }));
    EXPECT_EQ(rx[1].conversations.back().status, static_cast<uint8_t>(nw::gameplay::ConversationStatus::aborted));
    ASSERT_EQ(sim_rt.conversations.active.size(), 1u);
    EXPECT_TRUE(sim_rt.conversations.active.front().observers.empty());
    EXPECT_TRUE(rx[1].journals.empty());

    rx[1] = {};
    send_sim_command(1, listen);
    ASSERT_TRUE(step_and_publish_until(rx, [&] { return !rx[1].conversations.empty(); }));
    EXPECT_EQ(rx[1].conversations.back().conversation_id, first_conv_id);
    rx[1] = {};
    // Select reply 0 -> advances to terminal entry1 (ended) + completes quest with 250 XP.
    rx[0] = {};
    send_sim_command(0, SimCommand{
                            .actor = player,
                            .target = npc->handle(),
                            .param0 = 0,
                            .kind = SimCommandKind::select_conversation_reply,
                        });
    ASSERT_TRUE(step_and_publish_until(
        rx, [&] { return !rx[0].conversations.empty() && !rx[0].journals.empty() && !rx[1].conversations.empty(); }));
    EXPECT_EQ(rx[1].conversations.back().conversation_id, first_conv_id);
    EXPECT_EQ(rx[1].conversations.back().role, static_cast<uint8_t>(SimConversationRole::observer));
    EXPECT_EQ(rx[1].conversations.back().status, static_cast<uint8_t>(nw::gameplay::ConversationStatus::ended));
    EXPECT_EQ(rx[1].conversations.back().selected_reply, 0u);
    EXPECT_TRUE(rx[1].journals.empty());
    ASSERT_FALSE(rx[0].conversations.empty());
    const auto& end_snap = rx[0].conversations.back();
    EXPECT_EQ(end_snap.conversation_id, first_conv_id);
    EXPECT_EQ(end_snap.listener, player);
    EXPECT_EQ(end_snap.speaker, npc->handle());
    EXPECT_EQ(end_snap.selected_reply, 0u);
    EXPECT_EQ(end_snap.status, static_cast<uint8_t>(nw::gameplay::ConversationStatus::ended));
    EXPECT_EQ(end_snap.entry_text, "Splendid work! Take this reward.");
    EXPECT_TRUE(end_snap.replies.empty());

    ASSERT_FALSE(rx[0].journals.empty());
    ASSERT_EQ(rx[0].journals.back().entries.size(), 1u);
    EXPECT_EQ(rx[0].journals.back().entries[0].quest_tag, "q_rescue");
    EXPECT_EQ(rx[0].journals.back().entries[0].entry_id, 20u);
    EXPECT_TRUE(rx[0].journals.back().entries[0].completed);
    EXPECT_EQ(rx[0].journals.back().entries[0].xp_awarded, 250u);

    // Only explicitly shared progress reaches both players.
    const nw::gameplay::JournalObjectiveUpdate shared{player, "q_rescue", {.name = "Report back", .scope = nw::gameplay::JournalScope::party, .party = 1, .target = 1}};
    nw::gameplay::JournalStatus update{};
    ASSERT_TRUE(nw::gameplay::update_journal_objectives(sim_rt.journal, {&shared, 1},
        sim_rt.world.clock.current_tick, {&update, 1}));
    ASSERT_EQ(update, nw::gameplay::JournalStatus::ok);
    rx = {};
    ASSERT_TRUE(step_and_publish_until(rx, [&] { return !rx[0].journals.empty() && !rx[1].journals.empty(); }));
    EXPECT_EQ(rx[0].journals.back().entries.size(), 2u);
    ASSERT_EQ(rx[1].journals.back().entries.size(), 1u);
    EXPECT_EQ(rx[1].journals.back().entries.front().objective, shared.objective);
    EXPECT_EQ(rx[1].journals.back().entries.front().xp_awarded, 0u);

    // Start again and abort -> delivers terminal aborted RNCV snapshot.
    rx[0] = {};
    send_sim_command(0, SimCommand{
                            .actor = player,
                            .target = npc->handle(),
                            .kind = SimCommandKind::start_conversation,
                        });
    ASSERT_TRUE(step_and_publish_until(
        rx, [&] { return !rx[0].conversations.empty(); }, false));
    ASSERT_FALSE(rx[0].conversations.empty());
    const uint64_t second_conv_id = rx[0].conversations.back().conversation_id;

    rx[0] = {};
    send_sim_command(0, SimCommand{
                            .actor = player,
                            .target = npc->handle(),
                            .kind = SimCommandKind::abort_conversation,
                        });
    ASSERT_TRUE(step_and_publish_until(
        rx, [&] { return !rx[0].conversations.empty(); }, false));
    ASSERT_FALSE(rx[0].conversations.empty());
    EXPECT_EQ(rx[0].conversations.back().conversation_id, second_conv_id);
    EXPECT_EQ(rx[0].conversations.back().status, static_cast<uint8_t>(nw::gameplay::ConversationStatus::aborted));
    EXPECT_EQ(rx[0].conversations.back().speaker, npc->handle());
}

TEST_F(SimLoopback, PlayerTemplateResrefInstantiatesBlueprintOrFallsBack)
{
    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);
    ASSERT_TRUE(initialize_world(world, 778, 2));
    ASSERT_TRUE(initialize_sim_runtime(sim_rt, world, RunMode::live_game, 0x1234ULL, 0));

    std::string diag;
    ASSERT_TRUE(populate_sim_runtime_from_module(sim_rt, *mod, diag)) << diag;

    // 1. Valid creature blueprint ResRef instantiates blueprint with its authored tag.
    sim_rt.player_template_resref = nw::Resref{"nw_chicken"};
    nw::ObjectHandle actor0{};
    AreaInstanceId area0{};
    ASSERT_TRUE(bind_sim_session_on_join(sim_rt, 0, actor0, area0, diag)) << diag;
    const auto* cre0 = nw::kernel::objects().get<nw::Creature>(actor0);
    ASSERT_NE(cre0, nullptr);
    EXPECT_FALSE(cre0->tag.view().empty());

    // 2. Nonexistent blueprint ResRef falls back cleanly to make<Creature>().
    sim_rt.player_template_resref = nw::Resref{"nonexistent_pc"};
    nw::ObjectHandle actor1{};
    AreaInstanceId area1{};
    ASSERT_TRUE(bind_sim_session_on_join(sim_rt, 1, actor1, area1, diag)) << diag;
    const auto* cre1 = nw::kernel::objects().get<nw::Creature>(actor1);
    ASSERT_NE(cre1, nullptr);
    EXPECT_NE(actor1, actor0);
}

#ifdef ROLLNW_TEST_SERVER_EXECUTABLE
struct ScopedServerChild {
#ifdef _WIN32
    PROCESS_INFORMATION pi{};
    bool active = false;
    bool start(const std::vector<std::string>& args, const std::filesystem::path& log_path)
    {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE log_file = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log_file == INVALID_HANDLE_VALUE) { return false; }
        std::wstring cmd;
        for (size_t i = 0; i < args.size(); ++i) {
            if (i != 0) { cmd.push_back(L' '); }
            cmd.push_back(L'"');
            size_t backslashes = 0;
            for (char c : args[i]) {
                if (c == '\\') {
                    ++backslashes;
                } else if (c == '"') {
                    cmd.append(backslashes * 2 + 1, L'\\');
                    cmd.push_back(L'"');
                    backslashes = 0;
                } else {
                    cmd.append(backslashes, L'\\');
                    cmd.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
                    backslashes = 0;
                }
            }
            cmd.append(backslashes * 2, L'\\');
            cmd.push_back(L'"');
        }
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = log_file;
        si.hStdError = log_file;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        CloseHandle(log_file);
        active = (ok != 0);
        return active;
    }
    void stop()
    {
        if (!active) { return; }
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        active = false;
    }
#else
    pid_t pid = -1;
    bool start(const std::vector<std::string>& args, const std::filesystem::path& log_path)
    {
        const int fd = ::open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { return false; }
        pid = ::fork();
        if (pid == 0) {
            ::dup2(fd, STDOUT_FILENO);
            ::dup2(fd, STDERR_FILENO);
            ::close(fd);
            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (const auto& s : args) {
                argv.push_back(const_cast<char*>(s.c_str()));
            }
            argv.push_back(nullptr);
            ::execv(argv[0], argv.data());
            ::_exit(127);
        }
        ::close(fd);
        return pid > 0;
    }
    void stop()
    {
        if (pid <= 0) { return; }
        ::kill(pid, SIGTERM);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        int status = 0;
        while (::waitpid(pid, &status, WNOHANG) == 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (::waitpid(pid, &status, WNOHANG) == 0) {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
        }
        pid = -1;
    }
#endif
    ~ScopedServerChild() { stop(); }
};

TEST_F(SimLoopback, ServerExecutableStartsPlayableLiveAndPreviewModes)
{
    const std::filesystem::path root = std::filesystem::canonical(nw::create_unique_tmp_path());
    struct DirCleanup {
        std::filesystem::path path;
        ~DirCleanup()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};

    const std::filesystem::path project_dir = root / "demo_project";
    const auto imported = nw::toolset::import_module_project("test_data/user/modules/DockerDemo.mod", project_dir);
    ASSERT_TRUE(imported.ok) << imported.message;

    const std::filesystem::path server_exe{ROLLNW_TEST_SERVER_EXECUTABLE};
    const std::filesystem::path stdlib_dir = std::filesystem::canonical("stdlib");
    const std::string install_dir = nw::path_to_string(nw::kernel::config().install_path());
    const std::string user_dir = nw::path_to_string(nw::kernel::config().user_path());

    std::string net_diag;
    ISteamNetworkingSockets* sockets = nw::server::detail::acquire_network(net_diag);
    ASSERT_NE(sockets, nullptr) << net_diag;
    struct NetGuard {
        ~NetGuard() { nw::server::detail::release_network(); }
    } net_guard;

    for (const char* mode : {"live", "preview"}) {
        SCOPED_TRACE(mode);
        const std::filesystem::path ready_file = root / (std::string{"ready_"} + mode + ".json");
        const std::filesystem::path log_file = root / (std::string{"server_"} + mode + ".log");
        std::vector<std::string> args{
            nw::path_to_string(server_exe),
            "--module",
            nw::path_to_string(project_dir),
            "--mode",
            mode,
            "--port",
            "auto",
            "--ready-file",
            nw::path_to_string(ready_file),
            "--bypass-authentication",
            "--seed",
            "42",
            "--stdlib",
            nw::path_to_string(stdlib_dir),
        };
        if (!install_dir.empty()) {
            args.push_back("--install");
            args.push_back(install_dir);
        }
        if (!user_dir.empty()) {
            args.push_back("--user");
            args.push_back(user_dir);
        }

        ScopedServerChild child;
        ASSERT_TRUE(child.start(args, log_file));

        const auto ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!std::filesystem::exists(ready_file) && std::chrono::steady_clock::now() < ready_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ASSERT_TRUE(std::filesystem::exists(ready_file)) << "Server failed to become ready in mode=" << mode;
        const auto ready_json = Json::parse(std::ifstream{ready_file}, nullptr, false);
        ASSERT_FALSE(ready_json.is_discarded());
        const uint16_t port = ready_json["port"].get<uint16_t>();
        ASSERT_NE(port, 0u);

        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, port);
        HSteamNetConnection conn = sockets->ConnectByIPAddress(address, 0, nullptr);
        ASSERT_NE(conn, k_HSteamNetConnection_Invalid);

        auto read_server_log = [&]() {
            std::ifstream log_in{log_file};
            std::string out((std::istreambuf_iterator<char>(log_in)), std::istreambuf_iterator<char>());
            SteamNetConnectionInfo_t info{};
            if (sockets->GetConnectionInfo(conn, &info)) {
                out += "\n[conn_state=" + std::to_string(static_cast<int>(info.m_eState))
                    + " end_reason=" + std::to_string(info.m_eEndReason)
                    + " debug=" + std::string(info.m_szEndDebug) + "]";
            }
#ifndef _WIN32
            if (child.pid > 0) {
                int st = 0;
                const pid_t r = ::waitpid(child.pid, &st, WNOHANG);
                if (r == child.pid) {
                    out += "\n[child_exited status=" + std::to_string(st)
                        + " signaled=" + std::to_string(WIFSIGNALED(st) ? WTERMSIG(st) : 0)
                        + " exit=" + std::to_string(WIFEXITED(st) ? WEXITSTATUS(st) : -1) + "]";
                    child.pid = -1;
                }
            }
#endif
            return out;
        };
        auto send_text = [&](const Json& msg) {
            const auto dump = msg.dump();
            ASSERT_EQ(sockets->SendMessageToConnection(conn, dump.data(),
                          static_cast<uint32_t>(dump.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
                k_EResultOK)
                << read_server_log();
        };
        auto recv_json = [&]() -> Json {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (std::chrono::steady_clock::now() < deadline) {
                sockets->RunCallbacks();
                SteamNetworkingMessage_t* msg = nullptr;
                while (sockets->ReceiveMessagesOnConnection(conn, &msg, 1) == 1) {
                    const std::string text(static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
                    msg->Release();
                    if (text.size() >= 4
                        && (text.compare(0, 4, "RNSP") == 0 || text.compare(0, 4, "RNSE") == 0
                            || text.compare(0, 4, "RNCV") == 0 || text.compare(0, 4, "RNJV") == 0)) {
                        continue;
                    }
                    auto parsed = Json::parse(text, nullptr, false);
                    if (parsed.is_object()) { return parsed; }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return {};
        };

        send_text({{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, 'a')}});
        const auto deps = recv_json();
        ASSERT_TRUE(deps.is_object()) << "Timed out waiting for module_dependencies:\n"
                                      << read_server_log();
        ASSERT_EQ(deps["kind"], "module_dependencies") << deps.dump();
        const uint64_t world_id = std::stoull(deps["world"].get_ref<const std::string&>());

        send_text({{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", deps["world"]}});
        const auto ready = recv_json();
        ASSERT_TRUE(ready.is_object()) << "Timed out waiting for session_ready:\n"
                                       << read_server_log();
        ASSERT_EQ(ready["kind"], "session_ready") << ready.dump();
        EXPECT_EQ(ready["run_mode"], mode) << ready.dump();
        ASSERT_TRUE(ready.contains("actor")) << ready.dump();
        ASSERT_TRUE(ready.contains("area")) << ready.dump();
        ASSERT_TRUE(ready.contains("area_resref")) << ready.dump();
        EXPECT_FALSE(ready["area_resref"].get_ref<const std::string&>().empty()) << ready.dump();
        ASSERT_TRUE(ready.contains("area_document_id")) << ready.dump();
        ASSERT_TRUE(ready.contains("catalog_generation")) << ready.dump();
        const auto actor = nw::ObjectHandle::from_ull(std::stoull(ready["actor"].get_ref<const std::string&>()));
        const auto ready_area = nw::ObjectHandle::from_ull(std::stoull(ready["area"].get_ref<const std::string&>()));
        const uint32_t area_doc_id = ready["area_document_id"].get<uint32_t>();
        const uint64_t catalog_gen = ready["catalog_generation"].get<uint64_t>();
        EXPECT_NE(actor.id, nw::object_invalid);
        EXPECT_NE(ready_area.id, nw::object_invalid);
        EXPECT_GT(area_doc_id, 0u);
        EXPECT_GT(catalog_gen, 0u);

        // Request view capabilities and open the live area document over RNVI/RNWT.
        auto send_raw = [&](std::string_view wire) {
            ASSERT_EQ(sockets->SendMessageToConnection(conn, wire.data(),
                          static_cast<uint32_t>(wire.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
                k_EResultOK)
                << read_server_log();
        };
        SimPoseFrame captured_pose{};
        bool saw_pose_baseline = false;
        bool saw_journal_baseline = false;
        auto recv_matching = [&](auto&& predicate) -> std::string {
            std::string dec_err;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (std::chrono::steady_clock::now() < deadline) {
                sockets->RunCallbacks();
                SteamNetworkingMessage_t* msg = nullptr;
                while (sockets->ReceiveMessagesOnConnection(conn, &msg, 1) == 1) {
                    std::string payload(static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
                    msg->Release();
                    const std::string_view sv = payload;
                    if (sv.size() >= 4 && sv.substr(0, 4) == "RNSP") {
                        SimPoseFrame frame;
                        if (decode_sim_pose_frames({&sv, 1}, {&frame, 1}, dec_err)) {
                            for (const auto& row : frame.actors) {
                                if (row.actor == actor) {
                                    captured_pose = std::move(frame);
                                    saw_pose_baseline = true;
                                    break;
                                }
                            }
                        }
                        continue;
                    }
                    if (sv.size() >= 4 && sv.substr(0, 4) == "RNJV") {
                        SimJournalSnapshot jsnap;
                        if (decode_sim_journal_snapshots({&sv, 1}, {&jsnap, 1}, dec_err)
                            && jsnap.actor == actor) {
                            saw_journal_baseline = true;
                        }
                        continue;
                    }
                    if (sv.size() >= 4 && (sv.substr(0, 4) == "RNSE" || sv.substr(0, 4) == "RNCV")) {
                        continue;
                    }
                    if (predicate(sv)) {
                        return payload;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return {};
        };

        std::string wire, err;
        BrowserMessage cap_req{
            .kind = BrowserMessageKind::view_capabilities_request,
            .world = world_id,
            .generation = catalog_gen,
            .request = 1,
        };
        ASSERT_TRUE(encode_browser_messages(std::span{&cap_req, 1}, std::span{&wire, 1}));
        send_raw(wire);
        const std::string cap_reply = recv_matching([](std::string_view sv) {
            auto parsed = Json::parse(sv, nullptr, false);
            return parsed.is_object() && parsed.value("kind", "") == "browse_view_capabilities";
        });
        ASSERT_FALSE(cap_reply.empty()) << "Timed out waiting for view_capabilities:\n"
                                        << read_server_log();
        const auto cap_json = Json::parse(cap_reply, nullptr, false);
        ASSERT_NE((cap_json["capabilities"].get<uint32_t>() & read_area_views), 0u) << cap_json.dump();

        BrowserMessage area_open{
            .kind = BrowserMessageKind::area_open,
            .world = world_id,
            .generation = catalog_gen,
            .request = 2,
            .resource = area_doc_id,
        };
        ASSERT_TRUE(encode_browser_messages(std::span{&area_open, 1}, std::span{&wire, 1}));
        send_raw(wire);
        const std::string rnvi_wire = recv_matching([](std::string_view sv) {
            return sv.size() >= 4 && sv.substr(0, 4) == "RNVI";
        });
        ASSERT_FALSE(rnvi_wire.empty()) << "Timed out waiting for RNVI accepted:\n"
                                        << read_server_log();
        ViewInterestMessage accepted{};
        std::string_view rnvi_sv = rnvi_wire;
        ASSERT_TRUE(decode_view_interests(std::span{&rnvi_sv, 1}, std::span{&accepted, 1}, err)) << err;
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted) << "status=" << static_cast<int>(accepted.status);

        ViewReceiveState receiver;
        ASSERT_TRUE(expect_view_receives(std::span{&accepted.key, 1}, std::span{&receiver, 1}, 100, err)) << err;
        ViewSnapshot view_snapshot;
        ViewTransferStatus transfer_status = ViewTransferStatus::invalid;
        uint64_t rx_ms = 101;
        while (receiver.phase == ViewTransferPhase::active) {
            const std::string rnwt_wire = recv_matching([](std::string_view sv) {
                return sv.size() >= 4 && sv.substr(0, 4) == "RNWT";
            });
            ASSERT_FALSE(rnwt_wire.empty()) << "Timed out waiting for RNWT chunk:\n"
                                            << read_server_log();
            std::string_view rnwt_sv = rnwt_wire;
            ViewTransferMessage part;
            ASSERT_TRUE(decode_view_transfers(std::span{&rnwt_sv, 1}, std::span{&part, 1}, err)) << err;
            ASSERT_TRUE(receive_view_parts(std::span{&receiver, 1}, std::span{&part, 1},
                std::span{&view_snapshot, 1}, std::span{&transfer_status, 1}, rx_ms++));
            ViewTransferMessage next_req;
            ASSERT_TRUE(next_view_requests(std::span{&receiver, 1}, std::span{&next_req, 1},
                std::span{&transfer_status, 1}, rx_ms++));
            ASSERT_TRUE(encode_view_transfers(std::span{&next_req, 1}, std::span{&wire, 1}, err)) << err;
            send_raw(wire);
        }
        ASSERT_EQ(receiver.phase, ViewTransferPhase::complete);
        ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(view_snapshot));
        const auto& area_view = std::get<AreaViewSnapshot>(view_snapshot);

        // Live area ObjectHandle in AreaViewSnapshot MUST match session_ready["area"] identically!
        EXPECT_EQ(area_view.view.area, ready_area);

        // Send a valid RNSC gameplay command and verify we receive an RNSP baseline pose frame containing our actor!
        SimCommandPacket pkt;
        pkt.world = world_id;
        pkt.commands = {SimCommand{
            .sequence = 1,
            .actor = actor,
            .point = {0.0f, 1.0f, 0.0f},
            .kind = SimCommandKind::move_axis,
        }};
        ASSERT_TRUE(encode_sim_commands({&pkt, 1}, {&wire, 1}, err)) << err;
        send_raw(wire);

        const auto pose_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while ((!saw_pose_baseline || !saw_journal_baseline) && std::chrono::steady_clock::now() < pose_deadline) {
            sockets->RunCallbacks();
            SteamNetworkingMessage_t* msg = nullptr;
            while (sockets->ReceiveMessagesOnConnection(conn, &msg, 1) == 1) {
                const std::string_view payload(static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
                if (payload.size() >= 4 && payload.substr(0, 4) == "RNSP") {
                    SimPoseFrame frame;
                    if (decode_sim_pose_frames({&payload, 1}, {&frame, 1}, err)) {
                        for (const auto& row : frame.actors) {
                            if (row.actor == actor) {
                                captured_pose = std::move(frame);
                                saw_pose_baseline = true;
                                break;
                            }
                        }
                    }
                } else if (payload.size() >= 4 && payload.substr(0, 4) == "RNJV") {
                    SimJournalSnapshot jsnap;
                    if (decode_sim_journal_snapshots({&payload, 1}, {&jsnap, 1}, err)
                        && jsnap.actor == actor) {
                        saw_journal_baseline = true;
                    }
                }
                msg->Release();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        EXPECT_TRUE(saw_pose_baseline) << "Never received RNSP pose containing bound actor in mode=" << mode;
        EXPECT_TRUE(saw_journal_baseline) << "Never received baseline RNJV journal snapshot in mode=" << mode;

        // Verify 100% ObjectHandle parity between AreaViewSnapshot and RNSP!
        EXPECT_EQ(captured_pose.area, area_view.view.area);
        std::unordered_set<uint64_t> area_object_handles;
        area_object_handles.reserve(area_view.view.objects.size());
        for (const auto& obj : area_view.view.objects) {
            area_object_handles.insert(obj.object.to_ull());
        }
        EXPECT_TRUE(area_object_handles.contains(actor.to_ull()))
            << "Bound player actor handle missing from AreaViewSnapshot in mode=" << mode;
        for (const auto& pose_row : captured_pose.actors) {
            EXPECT_TRUE(area_object_handles.contains(pose_row.actor.to_ull()))
                << "RNSP actor handle " << pose_row.actor.to_ull()
                << " missing from AreaViewSnapshot in mode=" << mode;
        }

        sockets->CloseConnection(conn, 0, "Test done", false);
        child.stop();

        std::ifstream log_in{log_file};
        const std::string log_text((std::istreambuf_iterator<char>(log_in)), std::istreambuf_iterator<char>());
        EXPECT_NE(log_text.find(std::string{"Simulation host ("} + mode + ")"), std::string::npos) << log_text;
    }
}
#endif

} // namespace
