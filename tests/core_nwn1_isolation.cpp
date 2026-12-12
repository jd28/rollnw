#include <gtest/gtest.h>

#include <nw/gameplay/actions.hpp>
#include <nw/gameplay/conversation.hpp>
#include <nw/gameplay/events.hpp>
#include <nw/gameplay/journal.hpp>
#include <nw/kernel/Config.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ProfileNativeSupport.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/physics/PhysicsWorld.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/world.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <span>

// This test binary intentionally links ONLY nw-core, nw-nav, nw-gameplay, and
// nw-server (NEVER nw-compat-nwn1 or nw). If any core library regains a link
// dependency on NWN1 compatibility code, linking this target will fail.

namespace {

struct CoreIsolationFixture : public ::testing::Test {
    std::filesystem::path stdlib_root;
    std::filesystem::path temp_files;

    void SetUp() override
    {
        stdlib_root = nw::create_unique_tmp_path();
        temp_files = nw::create_unique_tmp_path();
        const auto package = stdlib_root / "core_iso_test";
        std::filesystem::copy(
            std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "lib/nw/smalls/scripts/core",
            stdlib_root / "core",
            std::filesystem::copy_options::recursive);
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"core-iso-test","version":"1.0.0"})";
        std::ofstream{package / "propsets.smalls"} << R"(
from core.types import { ResRef };

[[propset(Door)]]
type DoorState {
    open_state: int;
};

[[propset(Item)]]
type ItemTag {
    prepared_count: int;
};

[[propset(Creature)]]
type CreatureScripts {
    on_heartbeat: ResRef;
    on_spawn: ResRef;
    on_death: ResRef;
    on_conversation: ResRef;
    conversation: ResRef;
};

[[propset(Placeable)]]
type PlaceableScripts {
    on_used: ResRef;
};
)";
        std::ofstream{package / "combat.smalls"} << R"(
import core.effects as E;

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

fn resolve_attack(_attacker: Creature, _target: object): Attack {
    var r: Attack;
    r.attack_result = 1;
    r.damage_total = 5;
    r.target_is_creature = true;
    return r;
}

fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 2; }
fn resolve_attack_range(_attacker: Creature): float { return 2.5; }
)";
        std::ofstream{package / "profile.smalls"} << R"(
import core.array as A;
import core.types as T;
import core_iso_test.propsets as Props;

fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }

fn prepare_items(objects: array!(object)): bool {
    var count = A.len(objects);
    for (var i = 0; i < count; i += 1) {
        var obj = objects[i];
        if (!(obj is Item)) { return false; }
        var tag = get_propset!(Props.ItemTag)(obj as Item);
        tag.prepared_count = tag.prepared_count + 1;
    }
    return true;
}

fn door_state_propset(): string {
    return "core_iso_test.propsets.DoorState";
}

fn creature_heartbeat_propset(): string {
    return "core_iso_test.propsets.CreatureScripts";
}

fn placeable_scripts_propset(): string {
    return "core_iso_test.propsets.PlaceableScripts";
}

fn set_creature_scripts(cre: Creature, on_spawn: string, on_death: string, conv: string) {
    var cs = get_propset!(Props.CreatureScripts)(cre);
    cs.on_spawn = T.resref(on_spawn);
    cs.on_death = T.resref(on_death);
    cs.conversation = T.resref(conv);
}

fn set_door_open_state(door: Door, state: int) {
    var ds = get_propset!(Props.DoorState)(door);
    ds.open_state = state;
}

fn read_item_prepared_count(item: Item): int {
    var tag = get_propset!(Props.ItemTag)(item);
    return tag.prepared_count;
}
)";

        nw::ConfigOptions options;
        options.profile = "core_iso_test";
        options.stdlib_path = stdlib_root;
        options.include_install = false;
        options.include_user = false;
        nw::kernel::config().initialize(std::move(options));
        nw::kernel::config().set_init_module("");
        nw::kernel::services().start();
    }

    void TearDown() override
    {
        nw::kernel::services().shutdown();
        std::error_code ec;
        std::filesystem::remove_all(stdlib_root, ec);
        std::filesystem::remove_all(temp_files, ec);
    }
};

} // namespace

TEST_F(CoreIsolationFixture, CoreBootsAndRunsWithoutNwn1Linked)
{
    EXPECT_EQ(nw::active_profile_native_support(), nullptr);
    EXPECT_EQ(nw::active_legacy_gff_hooks(), nullptr);

    auto& rt = nw::kernel::runtime();
    EXPECT_EQ(rt.get_module("nwn1.profile"), nullptr);
    EXPECT_EQ(rt.get_module("nwn1.propsets"), nullptr);

    // 1. Item preparation routes through selected-profile prepare_items hook.
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    item->name.add(nw::LanguageID::english, "Core Relic");
    EXPECT_TRUE(item->instantiate());

    auto item_arg = nw::smalls::Value::make_object(item->handle());
    item_arg.type_id = rt.object_subtype_for_tag(nw::ObjectType::item);
    auto count_res = rt.execute_script("core_iso_test.profile", "read_item_prepared_count", {item_arg});
    ASSERT_TRUE(count_res.ok()) << count_res.error_message;
    EXPECT_EQ(count_res.value.data.ival, 1);

    // 2. Native JSON round-trip & file name preview work without NWN compat.
    const auto item_path = temp_files / "core_relic.uti.json";
    ASSERT_TRUE(item->save(item_path, "json"));
    EXPECT_EQ(nw::Item::get_name_from_file(item_path), "Core Relic");

    auto* loaded_item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(loaded_item, nullptr);
    nlohmann::json item_json;
    ASSERT_TRUE(nw::serialize(item, item_json, nw::SerializationProfile::blueprint));
    EXPECT_TRUE(nw::deserialize(loaded_item, item_json, nw::SerializationProfile::blueprint));
    EXPECT_EQ(loaded_item->name.get(nw::LanguageID::english), "Core Relic");

    // 3. Area native JSON header round-trip works without NWN compat.
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->resref = nw::Resref{"core_area"};
    area->name.add(nw::LanguageID::english, "Core Arena");
    nlohmann::json area_json;
    nw::serialize(area, area_json);
    const auto area_path = temp_files / "core_area.are.json";
    {
        std::ofstream out{area_path};
        out << area_json.dump();
    }
    EXPECT_EQ(nw::Area::get_name_from_file(area_path), "Core Arena");

    // 4. Legacy GFF object I/O explicitly rejects when nw-compat-nwn1 is absent.
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    nw::GffBuilder builder{"UTC"};
    EXPECT_FALSE(nw::serialize(creature, builder.top, nw::SerializationProfile::blueprint));
    builder.build();
    nw::ResourceData gff_data;
    gff_data.bytes = builder.to_byte_array();
    nw::Gff gff{std::move(gff_data)};
    ASSERT_TRUE(gff.valid());
    EXPECT_FALSE(nw::deserialize(creature, gff.toplevel(), nw::SerializationProfile::blueprint));

    // 5. Door open-state discovery reads selected profile's DoorState propset.
    auto* door = nw::kernel::objects().make<nw::Door>();
    ASSERT_NE(door, nullptr);
    auto door_arg = nw::smalls::Value::make_object(door->handle());
    door_arg.type_id = rt.object_subtype_for_tag(nw::ObjectType::door);
    auto set_res = rt.execute_script("core_iso_test.profile", "set_door_open_state",
        {door_arg, nw::smalls::Value::make_int(2)});
    ASSERT_TRUE(set_res.ok()) << set_res.error_message;
    const nw::ObjectHandle door_handle = door->handle();
    int32_t open_state = -1;
    ASSERT_TRUE(rt.profile_door_open_states(std::span{&door_handle, 1}, std::span{&open_state, 1}));
    EXPECT_EQ(open_state, 2);

    // 6. Server world & simulation runtime initialize and step cleanly.
    nw::server::World world;
    ASSERT_TRUE(nw::server::initialize_world(world, 77u, 8u));
    nw::server::SimRuntime sim;
    ASSERT_TRUE(nw::server::initialize_sim_runtime(sim, world, nw::server::RunMode::live_game, 12345u, 0u));
    nw::server::SimTickStats stats{};
    EXPECT_TRUE(nw::server::step_sim_world(sim, stats));

    // 7. Physics world initializes and steps cleanly without NWN1 compat linked.
    nw::physics::PhysicsWorldState physics;
    ASSERT_EQ(nw::physics::initialize_physics_world(physics), nw::physics::PhysicsStatus::ok);
    EXPECT_EQ(nw::physics::step_physics_world(physics, 1.0f / 60.0f), nw::physics::PhysicsStatus::ok);
}

TEST_F(CoreIsolationFixture, LifecycleEventsJournalAndConversationsRunWithoutNwn1)
{
    auto& rt = nw::kernel::runtime();
    auto& objects = nw::kernel::objects();

    ASSERT_NE(rt.load_module_from_source("iso_game.hooks", R"(
import core.object as Obj;
import core.journal as J;

var g_spawns: int = 0;
var g_deaths: int = 0;

fn on_spawn(_self: object) { g_spawns = g_spawns + 1; }
fn on_death(_self: object) { g_deaths = g_deaths + 1; }
fn cond_allow(_self: object, _other: object): bool {
    return Obj.get_script_param("ok") == "1";
}
fn act_advance(_self: object, other: object) {
    J.add_entry(other, "q_iso", 20, false);
}
fn get_spawns(): int { return g_spawns; }
fn get_deaths(): int { return g_deaths; }
)"),
        nullptr);

    auto* player = objects.make<nw::Creature>();
    auto* npc = objects.make<nw::Creature>();
    ASSERT_NE(player, nullptr);
    ASSERT_NE(npc, nullptr);

    auto npc_arg = nw::smalls::Value::make_object(npc->handle());
    npc_arg.type_id = rt.object_subtype_for_tag(nw::ObjectType::creature);
    auto set_res = rt.execute_script("core_iso_test.profile", "set_creature_scripts", {
                                                                                          npc_arg,
                                                                                          nw::smalls::Value::make_string(rt.alloc_string("iso_game.hooks:on_spawn")),
                                                                                          nw::smalls::Value::make_string(rt.alloc_string("iso_game.hooks:on_death")),
                                                                                          nw::smalls::Value::make_string(rt.alloc_string("iso_dlg")),
                                                                                      });
    ASSERT_TRUE(set_res.ok()) << set_res.error_message;

    // Verify profile-isolated GameEvent script resolution & conversation ResRef resolution.
    const std::array evs{
        nw::gameplay::GameEvent{.target = npc->handle(), .kind = nw::gameplay::GameEventKind::creature_spawn},
        nw::gameplay::GameEvent{.target = npc->handle(), .kind = nw::gameplay::GameEventKind::creature_death},
    };
    std::array<nw::Resref, 2> scripts{};
    ASSERT_TRUE(nw::gameplay::resolve_game_event_scripts(rt, evs, scripts));
    EXPECT_EQ(scripts[0].view(), "iso_game.hooks:on_spawn");
    EXPECT_EQ(scripts[1].view(), "iso_game.hooks:on_death");

    const nw::ObjectHandle npc_h = npc->handle();
    nw::Resref conv_ref{};
    ASSERT_TRUE(nw::gameplay::resolve_conversation_resrefs(rt, std::span{&npc_h, 1}, std::span{&conv_ref, 1}));
    EXPECT_EQ(conv_ref.view(), "iso_dlg");

    // Verify Journal + ConversationSystem run end-to-end with zero NWN1 code/assets.
    nw::Journal jrl;
    nw::JournalCategory cat;
    cat.tag = "q_iso";
    cat.xp = 100;
    nw::JournalEntry e1;
    e1.id = 10;
    nw::JournalEntry e2;
    e2.id = 20;
    e2.end = 1;
    cat.entries.push_back(std::move(e1));
    cat.entries.push_back(std::move(e2));
    jrl.categories.push_back(std::move(cat));

    nw::gameplay::JournalState journal;
    nw::gameplay::set_journal_catalog(journal, std::move(jrl));

    auto dlg = std::make_shared<nw::Dialog>();
    auto* root = dlg->add_string("Greetings from custom profile");
    root->script_appears = nw::Resref{"iso_game.hooks:cond_allow"};
    root->set_condition_param("ok", "1");
    auto* rep = root->add_string("Finish quest");
    rep->node->script_action = nw::Resref{"iso_game.hooks:act_advance"};

    nw::gameplay::ConversationSystem convs;
    ASSERT_TRUE(nw::gameplay::register_conversation_dialog(convs, nw::Resref{"iso_dlg"}, dlg));

    const nw::gameplay::ConversationStartRequest start_req{
        .listener = player->handle(),
        .speaker = npc->handle(),
    };
    nw::gameplay::ConversationView view{};
    ASSERT_TRUE(nw::gameplay::start_conversations(convs, rt, &journal, 1,
        std::span{&start_req, 1}, std::span{&view, 1}));
    EXPECT_EQ(view.status, nw::gameplay::ConversationStatus::active);
    EXPECT_EQ(view.entry_text, "Greetings from custom profile");
    ASSERT_EQ(view.replies.size(), 1u);

    const nw::gameplay::ConversationReplyRequest rep_req{.listener = player->handle(), .reply_index = 0};
    ASSERT_TRUE(nw::gameplay::select_conversation_replies(convs, rt, &journal, 2,
        std::span{&rep_req, 1}, std::span{&view, 1}));
    EXPECT_EQ(view.status, nw::gameplay::ConversationStatus::ended);

    const nw::gameplay::JournalQueryRequest qreq{.actor = player->handle(), .quest_tag = "q_iso"};
    nw::gameplay::JournalEntryView qview{};
    ASSERT_TRUE(nw::gameplay::query_journal_entries(journal, std::span{&qreq, 1}, std::span{&qview, 1}));
    EXPECT_TRUE(qview.present);
    EXPECT_EQ(qview.entry_id, 20u);
    EXPECT_TRUE(qview.completed);
}
