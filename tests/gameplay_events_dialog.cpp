#include <gtest/gtest.h>

#include <nw/formats/Dialog.hpp>
#include <nw/formats/Journal.hpp>
#include <nw/gameplay/conversation.hpp>
#include <nw/gameplay/events.hpp>
#include <nw/gameplay/journal.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/world.hpp>
#include <nw/smalls/runtime.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

int32_t read_script_int(nw::smalls::Runtime& rt, nw::StringView mod, nw::StringView fn)
{
    auto res = rt.execute_script(mod, fn, {});
    EXPECT_TRUE(res.ok()) << res.error_message;
    return res.ok() ? res.value.data.ival : -9999;
}

std::string read_script_string(nw::smalls::Runtime& rt, nw::StringView mod, nw::StringView fn)
{
    auto res = rt.execute_script(mod, fn, {});
    EXPECT_TRUE(res.ok()) << res.error_message;
    return res.ok() ? std::string(rt.get_string_view(res.value.data.hptr)) : std::string{};
}

nw::Journal make_test_journal()
{
    nw::Journal jrl;
    nw::JournalCategory cat;
    cat.tag = "q_bandits";
    cat.name.add(nw::LanguageID::english, "Bandit Camp");
    cat.priority = 1;
    cat.xp = 250;

    nw::JournalEntry e1;
    e1.id = 10;
    e1.end = 0;
    e1.text.add(nw::LanguageID::english, "Investigate the bandit camp.");

    nw::JournalEntry e2;
    e2.id = 20;
    e2.end = 0;
    e2.text.add(nw::LanguageID::english, "Report back to the guard.");

    nw::JournalEntry e3;
    e3.id = 30;
    e3.end = 1;
    e3.text.add(nw::LanguageID::english, "Bandits cleared.");

    cat.entries.push_back(std::move(e1));
    cat.entries.push_back(std::move(e2));
    cat.entries.push_back(std::move(e3));
    jrl.categories.push_back(std::move(cat));
    return jrl;
}

} // namespace

TEST(JournalFormat, GffMultiEntryParsingAndJsonRoundTrip)
{
    // Regression test for Journal.cpp:23 (previously indexed EntryList[i] instead of [j]).
    nw::GffBuilder builder{"JRL"};
    auto& cats = builder.top.add_list("Categories");

    for (uint32_t c = 0; c < 2; ++c) {
        auto& cat = cats.push_back(c);
        cat.add_field("Comment", nw::String{"comment"})
            .add_field("Name", nw::LocString{})
            .add_field("Picture", uint16_t{0})
            .add_field("Priority", uint32_t{c + 1})
            .add_field("Tag", nw::String{c == 0 ? "q_first" : "q_second"})
            .add_field("XP", uint32_t{100 * (c + 1)});
        auto& entries = cat.add_list("EntryList");
        for (uint32_t e = 0; e < 3; ++e) {
            nw::LocString txt;
            txt.add(nw::LanguageID::english, "entry_" + std::to_string(c) + "_" + std::to_string(e));
            entries.push_back(e)
                .add_field("End", static_cast<uint16_t>(e == 2 ? 1u : 0u))
                .add_field("ID", uint32_t{(e + 1) * 10})
                .add_field("Text", txt);
        }
    }
    builder.build();

    nw::ResourceData gff_data;
    gff_data.bytes = builder.to_byte_array();
    nw::Gff gff{std::move(gff_data)};
    ASSERT_TRUE(gff.valid());
    nw::Journal parsed{gff.toplevel()};
    ASSERT_TRUE(parsed.valid());
    ASSERT_EQ(parsed.categories.size(), 2u);
    ASSERT_EQ(parsed.categories[0].entries.size(), 3u);
    ASSERT_EQ(parsed.categories[1].entries.size(), 3u);

    EXPECT_EQ(parsed.categories[0].entries[0].id, 10u);
    EXPECT_EQ(parsed.categories[0].entries[1].id, 20u);
    EXPECT_EQ(parsed.categories[0].entries[2].id, 30u);
    EXPECT_EQ(parsed.categories[0].entries[2].end, 1u);
    EXPECT_EQ(parsed.categories[1].entries[1].text.get(nw::LanguageID::english), "entry_1_1");
    EXPECT_EQ(parsed.categories[1].entries[2].id, 30u);

    nlohmann::json j;
    nw::serialize(j, parsed);
    nw::Journal from_json{j};
    ASSERT_TRUE(from_json.valid());
    ASSERT_EQ(from_json.categories.size(), 2u);
    EXPECT_EQ(from_json.categories[1].tag, "q_second");
    EXPECT_EQ(from_json.categories[1].xp, 200u);
    ASSERT_EQ(from_json.categories[1].entries.size(), 3u);
    EXPECT_EQ(from_json.categories[1].entries[2].id, 30u);
    EXPECT_EQ(from_json.categories[1].entries[2].end, 1u);
}

TEST(GameplayJournal, CatalogValidationProgressionAndSmallsBindings)
{
    auto& objects = nw::kernel::objects();
    auto& rt = nw::kernel::runtime();

    auto* hero = objects.make<nw::Creature>();
    ASSERT_NE(hero, nullptr);
    const nw::ObjectHandle hero_h = hero->handle();

    nw::gameplay::JournalState journal;
    nw::gameplay::set_journal_catalog(journal, make_test_journal());

    // Invalid quest & entry reject explicitly when catalog is loaded.
    const std::array bad_reqs{
        nw::gameplay::JournalUpdateRequest{.actor = hero_h, .quest_tag = "q_missing", .entry_id = 10},
        nw::gameplay::JournalUpdateRequest{.actor = hero_h, .quest_tag = "q_bandits", .entry_id = 999},
    };
    std::array<nw::gameplay::JournalUpdateResult, 2> bad_res{};
    ASSERT_TRUE(nw::gameplay::update_journal_entries(journal, bad_reqs, 1, bad_res));
    EXPECT_EQ(bad_res[0].status, nw::gameplay::JournalStatus::unknown_quest);
    EXPECT_EQ(bad_res[1].status, nw::gameplay::JournalStatus::unknown_entry);

    // Advance 10 -> 20, verify non-regression back to 10 without allow_override_higher, then complete at 30.
    nw::gameplay::JournalUpdateRequest req{.actor = hero_h, .quest_tag = "q_bandits", .entry_id = 10};
    nw::gameplay::JournalUpdateResult res{};
    ASSERT_TRUE(nw::gameplay::update_journal_entries(journal, std::span{&req, 1}, 5, std::span{&res, 1}));
    EXPECT_EQ(res.status, nw::gameplay::JournalStatus::ok);
    EXPECT_FALSE(res.completed);
    EXPECT_EQ(res.xp_awarded, 0u);

    req.entry_id = 20;
    ASSERT_TRUE(nw::gameplay::update_journal_entries(journal, std::span{&req, 1}, 6, std::span{&res, 1}));
    EXPECT_EQ(res.status, nw::gameplay::JournalStatus::ok);
    EXPECT_EQ(res.previous_entry_id, 10u);

    req.entry_id = 10;
    ASSERT_TRUE(nw::gameplay::update_journal_entries(journal, std::span{&req, 1}, 7, std::span{&res, 1}));
    EXPECT_EQ(res.status, nw::gameplay::JournalStatus::unchanged);
    EXPECT_EQ(res.current_entry_id, 20u);

    req.entry_id = 30;
    ASSERT_TRUE(nw::gameplay::update_journal_entries(journal, std::span{&req, 1}, 8, std::span{&res, 1}));
    EXPECT_EQ(res.status, nw::gameplay::JournalStatus::ok);
    EXPECT_TRUE(res.completed);
    EXPECT_TRUE(res.newly_completed);
    EXPECT_EQ(res.xp_awarded, 250u);

    // Smalls core.journal script bindings.
    ASSERT_NE(rt.load_module_from_source("test.p3_journal", R"(
import core.journal as J;

fn check_entry(actor: object): int {
    return J.get_entry(actor, "q_bandits");
}
fn check_completed(actor: object): bool {
    return J.is_completed(actor, "q_bandits");
}
fn reset_to_ten(actor: object): bool {
    return J.add_entry(actor, "q_bandits", 10, true);
}
)"),
        nullptr);

    {
        nw::gameplay::ScopedJournalRuntimeBinding scope{rt, &journal, 9};
        auto r1 = rt.execute_script("test.p3_journal", "check_entry", {nw::smalls::Value::make_object(hero_h)});
        ASSERT_TRUE(r1.ok()) << r1.error_message;
        EXPECT_EQ(r1.value.data.ival, 30);

        auto r2 = rt.execute_script("test.p3_journal", "check_completed", {nw::smalls::Value::make_object(hero_h)});
        ASSERT_TRUE(r2.ok()) << r2.error_message;
        EXPECT_TRUE(r2.value.data.bval);

        auto r3 = rt.execute_script("test.p3_journal", "reset_to_ten", {nw::smalls::Value::make_object(hero_h)});
        ASSERT_TRUE(r3.ok()) << r3.error_message;
        EXPECT_TRUE(r3.value.data.bval);
    }

    // Outside scope, unbound core.journal returns 0 / false cleanly.
    auto unbound = rt.execute_script("test.p3_journal", "check_entry", {nw::smalls::Value::make_object(hero_h)});
    ASSERT_TRUE(unbound.ok());
    EXPECT_EQ(unbound.value.data.ival, 0);

    objects.destroy(hero_h);
}

TEST(GameplayConversation, BranchingConditionsParamsActionsJournalAndPruning)
{
    auto& objects = nw::kernel::objects();
    auto& rt = nw::kernel::runtime();

    auto* player = objects.make<nw::Creature>();
    auto* npc = objects.make<nw::Creature>();
    ASSERT_NE(player, nullptr);
    ASSERT_NE(npc, nullptr);
    const nw::ObjectHandle player_h = player->handle();
    const nw::ObjectHandle npc_h = npc->handle();

    ASSERT_NE(rt.load_module_from_source("test.p3_dlg", R"(
import core.object as Obj;
import core.journal as J;

var g_actions: int = 0;
var g_ends: int = 0;
var g_aborts: int = 0;
var g_last_param: string = "";

fn cond_param(_self: object, _other: object): bool {
    var mode = Obj.get_script_param("mode");
    return mode == "allow";
}

fn cond_quest_started(_self: object, other: object): bool {
    return J.get_entry(other, "q_bandits") >= 10;
}

fn act_record(_self: object, _other: object) {
    g_actions = g_actions + 1;
    g_last_param = Obj.get_script_param("tag");
}

fn on_end(_self: object, _other: object) { g_ends = g_ends + 1; }
fn on_abort(_self: object, _other: object) { g_aborts = g_aborts + 1; }

fn get_actions(): int { return g_actions; }
fn get_ends(): int { return g_ends; }
fn get_aborts(): int { return g_aborts; }
fn get_last_param(): string { return g_last_param; }
)"),
        nullptr);

    // Build a branching Dialog:
    //   starts[0]: cond_param(mode="deny") -> skipped
    //   starts[1]: cond_param(mode="allow") -> "Hello adventurer" (action: act_record(tag="greet"))
    //     reply[0]: "Hidden reply" (cond_quest_started -> false initially)
    //     reply[1]: "I will help" (quest="q_bandits", entry=10, action=act_record(tag="accept"))
    //       -> next entry: "Thank you!" (quest="q_bandits", entry=30, 0 replies -> auto-ends & runs script_end)
    //     reply[2]: "Tell me more"
    //       -> next entry: "The camp is north."
    //         reply[0]: "Goodbye" -> 0 next entries -> ends & runs script_end
    auto dlg = std::make_shared<nw::Dialog>();
    dlg->script_end = nw::Resref{"test.p3_dlg:on_end"};
    dlg->script_abort = nw::Resref{"test.p3_dlg:on_abort"};

    auto* s0 = dlg->add_string("Blocked greeting");
    s0->script_appears = nw::Resref{"test.p3_dlg:cond_param"};
    s0->set_condition_param("mode", "deny");

    auto* s1 = dlg->add_string("Hello adventurer");
    s1->script_appears = nw::Resref{"test.p3_dlg:cond_param"};
    s1->set_condition_param("mode", "allow");
    s1->node->script_action = nw::Resref{"test.p3_dlg:act_record"};
    s1->node->set_action_param("tag", "greet");

    auto* r_hidden = s1->add_string("Hidden reply");
    r_hidden->script_appears = nw::Resref{"test.p3_dlg:cond_quest_started"};

    auto* r_accept = s1->add_string("I will help");
    r_accept->node->quest = "q_bandits";
    r_accept->node->quest_entry = 10;
    r_accept->node->script_action = nw::Resref{"test.p3_dlg:act_record"};
    r_accept->node->set_action_param("tag", "accept");
    auto* e_thanks = r_accept->add_string("Thank you!");
    e_thanks->node->quest = "q_bandits";
    e_thanks->node->quest_entry = 30;

    auto* r_more = s1->add_string("Tell me more");
    auto* e_north = r_more->add_string("The camp is north.");
    (void)e_north->add_string("Goodbye");

    nw::gameplay::JournalState journal;
    nw::gameplay::set_journal_catalog(journal, make_test_journal());

    nw::gameplay::ConversationSystem convs;
    ASSERT_TRUE(nw::gameplay::register_conversation_dialog(convs, nw::Resref{"dlg_guard"}, dlg));

    // Start conversation -> selects starts[1], filters out r_hidden, shows 2 replies.
    const nw::gameplay::ConversationStartRequest start_req{
        .listener = player_h,
        .speaker = npc_h,
        .dialog_override = nw::Resref{"dlg_guard"},
    };
    nw::gameplay::ConversationView view{};
    std::vector<nw::gameplay::ConversationJournalEvent> jevs;
    ASSERT_TRUE(nw::gameplay::start_conversations(convs, rt, &journal, 1,
        std::span{&start_req, 1}, std::span{&view, 1}, &jevs));
    EXPECT_EQ(view.status, nw::gameplay::ConversationStatus::active);
    EXPECT_EQ(view.entry_text, "Hello adventurer");
    ASSERT_EQ(view.replies.size(), 2u);
    EXPECT_EQ(view.replies[0].text, "I will help");
    EXPECT_EQ(view.replies[1].text, "Tell me more");
    EXPECT_EQ(read_script_int(rt, "test.p3_dlg", "get_actions"), 1);
    EXPECT_EQ(read_script_string(rt, "test.p3_dlg", "get_last_param"), "greet");

    // Duplicate start while active rejects explicitly.
    nw::gameplay::ConversationView dup_view{};
    ASSERT_TRUE(nw::gameplay::start_conversations(convs, rt, &journal, 2,
        std::span{&start_req, 1}, std::span{&dup_view, 1}));
    EXPECT_EQ(dup_view.status, nw::gameplay::ConversationStatus::already_in_conversation);

    // Out-of-range reply rejects without closing conversation.
    nw::gameplay::ConversationReplyRequest bad_reply{.listener = player_h, .reply_index = 99};
    nw::gameplay::ConversationView bad_view{};
    ASSERT_TRUE(nw::gameplay::select_conversation_replies(convs, rt, &journal, 3,
        std::span{&bad_reply, 1}, std::span{&bad_view, 1}));
    EXPECT_EQ(bad_view.status, nw::gameplay::ConversationStatus::invalid_reply);
    EXPECT_EQ(convs.active.size(), 1u);

    // Select reply 0 ("I will help") -> updates journal to 10, advances to "Thank you!" (quest=30, 0 replies) -> auto-ends!
    nw::gameplay::ConversationReplyRequest accept_reply{.listener = player_h, .reply_index = 0};
    nw::gameplay::ConversationView end_view{};
    jevs.clear();
    ASSERT_TRUE(nw::gameplay::select_conversation_replies(convs, rt, &journal, 4,
        std::span{&accept_reply, 1}, std::span{&end_view, 1}, &jevs));
    EXPECT_EQ(end_view.status, nw::gameplay::ConversationStatus::ended);
    EXPECT_EQ(end_view.entry_text, "Thank you!");
    EXPECT_TRUE(convs.active.empty());
    EXPECT_EQ(read_script_int(rt, "test.p3_dlg", "get_actions"), 2);
    EXPECT_EQ(read_script_string(rt, "test.p3_dlg", "get_last_param"), "accept");
    EXPECT_EQ(read_script_int(rt, "test.p3_dlg", "get_ends"), 1);
    ASSERT_EQ(jevs.size(), 2u);
    EXPECT_EQ(jevs[0].entry_id, 10u);
    EXPECT_EQ(jevs[1].entry_id, 30u);
    EXPECT_TRUE(jevs[1].completed);
    EXPECT_EQ(jevs[1].xp_awarded, 250u);

    // Start again -> now r_hidden IS visible because quest >= 10! Then kill NPC and verify prune_conversations aborts.
    ASSERT_TRUE(nw::gameplay::start_conversations(convs, rt, &journal, 5,
        std::span{&start_req, 1}, std::span{&view, 1}));
    EXPECT_EQ(view.status, nw::gameplay::ConversationStatus::active);
    EXPECT_EQ(view.replies.size(), 3u);
    EXPECT_EQ(view.replies[0].text, "Hidden reply");

    auto* vitals = objects.components().get_or_create_vitals(npc_h);
    ASSERT_NE(vitals, nullptr);
    vitals->hp_max = 10;
    vitals->hp_current = 0;

    std::vector<nw::gameplay::ConversationExit> pruned;
    EXPECT_EQ(nw::gameplay::prune_conversations(convs, rt, &journal, 6, &pruned), 1u);
    ASSERT_EQ(pruned.size(), 1u);
    EXPECT_EQ(pruned[0].actor, player_h);
    EXPECT_EQ(pruned[0].speaker, npc_h);
    EXPECT_TRUE(convs.active.empty());
    EXPECT_EQ(read_script_int(rt, "test.p3_dlg", "get_aborts"), 1);

    objects.destroy(npc_h);
    objects.destroy(player_h);
}

TEST(GameplayConversation, ObserversSeeTheSameLockedChoicesAndNeverRunControllerActions)
{
    using namespace nw::gameplay;
    auto& rt = nw::kernel::runtime();
    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* pc = objects.make<nw::Creature>();
    auto* guest = objects.make<nw::Creature>();
    auto* npc = objects.make<nw::Creature>();
    ASSERT_TRUE(area && pc && guest && npc);
    for (const auto actor : {pc->handle(), guest->handle(), npc->handle()}) {
        objects.components().set_area(actor, area->handle().id);
        objects.components().set_position(actor, {1, 1, 0});
    }
    ASSERT_NE(rt.load_module_from_source("test.guide", R"(
import core.journal as J;
var greetings: int = 0;
fn greet(_self: object, pc: object) {
    greetings = greetings + 1;
    J.set_objective(pc, "The lost scout", "Light the beacons", 1, 1, 3, 0, false);
}
fn count(): int { return greetings; }
fn has_signal(_self: object, pc: object): bool {
    return J.objective_progress(pc, "The lost scout", "Light the beacons", 1) == 3;
}
)"),
        nullptr);
    auto dlg = std::make_shared<nw::Dialog>();
    auto* greeting = dlg->add_string("Did you see the signal?");
    greeting->node->script_action = nw::Resref{"test.guide:greet"};
    auto* locked = greeting->add_string("The way is clear.");
    locked->script_appears = nw::Resref{"test.guide:has_signal"};
    locked->set_condition_param("rollnw.locked", "Light all three beacons");
    locked->set_condition_param("rollnw.tag", "Scout");
    locked->set_condition_param("rollnw.check", "Signal");
    auto* more = greeting->add_string("Which beacons?");
    auto* east = more->add_string("看东边。", nw::LanguageID::chinese_simplified);
    east->add_string("إلى اللقاء.");
    ConversationSystem system;
    JournalState journal;
    const auto speaker = npc->handle();
    const auto player = pc->handle();
    const auto observer = guest->handle();
    const nw::Resref ref{"scout"};
    ASSERT_TRUE(register_conversation_dialog(system, ref, dlg));
    const ConversationStartRequest start{player, speaker, ref};
    const ConversationStartRequest join{observer, speaker};
    ConversationView turn;
    ASSERT_TRUE(start_conversations(system, rt, &journal, 1, {&start, 1}, {&turn, 1}));
    ASSERT_EQ(turn.status, ConversationStatus::active);
    ASSERT_EQ(turn.replies.size(), 2u);
    ASSERT_EQ(journal.rows.size(), 1u);
    EXPECT_EQ(journal.rows.front().objective.progress, 1u);
    EXPECT_EQ(turn.replies[0].locked_reason, "Light all three beacons");
    EXPECT_EQ(turn.replies[0].tag, "Scout");
    EXPECT_EQ(turn.replies[0].check, "Signal");
    const auto id = turn.conversation_id;
    ASSERT_TRUE(observe_conversations(system, {&join, 1}, {&turn, 1}));
    EXPECT_TRUE(turn.observing);
    EXPECT_EQ(turn.conversation_id, id);
    EXPECT_EQ(read_script_int(rt, "test.guide", "count"), 1);
    EXPECT_EQ(turn.replies[0].locked_reason, "Light all three beacons");
    ASSERT_TRUE(observe_conversations(system, {&join, 1}, {&turn, 1}));
    EXPECT_EQ(turn.status, ConversationStatus::already_in_conversation);
    const ConversationReplyRequest spoof{observer, 1};
    ASSERT_TRUE(select_conversation_replies(system, rt, &journal, 2, {&spoof, 1}, {&turn, 1}));
    EXPECT_EQ(turn.status, ConversationStatus::not_in_conversation);
    const ConversationReplyRequest denied{player, 0};
    ASSERT_TRUE(select_conversation_replies(system, rt, &journal, 2, {&denied, 1}, {&turn, 1}));
    EXPECT_EQ(turn.status, ConversationStatus::invalid_reply);
    const ConversationReplyRequest next{player, 1};
    ASSERT_TRUE(select_conversation_replies(system, rt, &journal, 3, {&next, 1}, {&turn, 1}));
    ASSERT_TRUE(query_conversation_views(system, {&observer, 1}, nw::LanguageID::english, {&turn, 1}));
    EXPECT_TRUE(turn.observing);
    EXPECT_EQ(turn.entry_text, "看东边。");
    ASSERT_EQ(turn.replies.size(), 1u);
    EXPECT_EQ(turn.replies.front().text, "إلى اللقاء.");
    objects.components().set_position(observer, {10, 1, 0});
    std::vector<ConversationExit> exits;
    EXPECT_EQ(prune_conversations(system, rt, &journal, 4, &exits), 0u);
    ASSERT_EQ(exits.size(), 1u);
    EXPECT_EQ(exits.front().actor, observer);
    EXPECT_TRUE(exits.front().observing);
    ASSERT_TRUE(observe_conversations(system, {&join, 1}, {&turn, 1}));
    EXPECT_EQ(turn.status, ConversationStatus::speaker_unavailable);
    objects.components().set_position(observer, {1, 1, 0});
    ASSERT_TRUE(observe_conversations(system, {&join, 1}, {&turn, 1}));
    EXPECT_EQ(turn.entry_text, "看东边。");
    exits.clear();
    EXPECT_EQ(prune_conversations(system, rt, &journal, 5, &exits, player), 1u);
    EXPECT_EQ(exits.size(), 2u);
    EXPECT_TRUE(system.active.empty());

    greeting->set_condition_param("rollnw.private", "1");
    ASSERT_TRUE(start_conversations(system, rt, &journal, 6, {&start, 1}, {&turn, 1}));
    ASSERT_EQ(turn.status, ConversationStatus::active);
    ASSERT_TRUE(observe_conversations(system, {&join, 1}, {&turn, 1}));
    EXPECT_EQ(turn.status, ConversationStatus::speaker_unavailable);
    EXPECT_TRUE(turn.replies.empty());
    for (auto h : {player, observer, speaker, area->handle()}) {
        objects.destroy(h);
    }
}

TEST(GameplayJournal, ScopedParallelObjectivesRejectCrossPartyAndTerminalWrites)
{
    using namespace nw::gameplay;
    auto& objects = nw::kernel::objects();
    const auto actor = objects.make<nw::Creature>()->handle();
    const auto friend_pc = objects.make<nw::Creature>()->handle();
    const auto other = objects.make<nw::Creature>()->handle();
    JournalState journal;
    journal.parties[other.to_ull()] = 2;
    std::array updates{
        JournalObjectiveUpdate{actor, "Rescue", {.name = "Find the key", .target = 1}},
        JournalObjectiveUpdate{actor, "Rescue", {.name = "Beacons", .scope = JournalScope::party, .party = 1, .progress = 1, .target = 3}},
        JournalObjectiveUpdate{actor, "Rescue", {.name = "Warn the town", .scope = JournalScope::world, .outcome = JournalOutcome::failed, .target = 1, .optional = true}}};
    std::array<JournalStatus, 3> results{};
    ASSERT_TRUE(update_journal_objectives(journal, updates, 1, results));
    for (auto result : results) {
        EXPECT_EQ(result, JournalStatus::ok);
    }
    std::vector<JournalEntryView> rows;
    collect_actor_journal(journal, actor, rows);
    EXPECT_EQ(rows.size(), 3u);
    collect_actor_journal(journal, friend_pc, rows);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].objective.progress, 1u);
    collect_actor_journal(journal, other, rows);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].objective.outcome, JournalOutcome::failed);
    EXPECT_TRUE(rows[0].objective.optional);
    updates[0].objective.progress = 2;
    updates[1].actor = other;
    updates[2].objective.outcome = JournalOutcome::active;
    ASSERT_TRUE(update_journal_objectives(journal, updates, 2, results));
    for (auto result : results) {
        EXPECT_EQ(result, JournalStatus::invalid_input);
    }
    updates[1].actor = friend_pc;
    updates[1].objective.progress = 3;
    updates[1].objective.outcome = JournalOutcome::completed;
    ASSERT_TRUE(update_journal_objectives(journal, updates, 3, results));
    EXPECT_EQ(results[1], JournalStatus::ok);
    EXPECT_EQ(clear_actor_journal(journal, actor), 1u);
    collect_actor_journal(journal, friend_pc, rows);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_TRUE(rows.front().completed);
    EXPECT_EQ(rows.front().objective.progress, 3u);
    for (auto h : {actor, friend_pc, other}) {
        objects.destroy(h);
    }
}

TEST(ServerLifecycleAndConversation, WireProtocolAndSimRuntimeHooks)
{
    auto& objects = nw::kernel::objects();
    auto& rt = nw::kernel::runtime();

    ASSERT_NE(rt.load_module_from_source("test.p3_hooks", R"(
import core.object as Obj;
import core.time as Time;

var g_mod_load: int = 0;
var g_mod_enter: int = 0;
var g_mod_leave: int = 0;
var g_removed: int = 0;
var g_mod_pdeath: int = 0;
var g_mod_hb: int = 0;
var g_mod_ud: int = 0;
var g_area_enter: int = 0;
var g_area_exit: int = 0;
var g_plc_used: int = 0;
var g_cre_death: int = 0;
var g_ud_param: string = "";

fn on_mod_load(_m: object) { g_mod_load = g_mod_load + 1; }
fn on_mod_enter(_m: object, _p: object) { g_mod_enter = g_mod_enter + 1; }
fn on_mod_leave(_m: object, player: object) {
    g_mod_leave += 1;
    assert(Obj.is_valid(player));
    assert(Time.delay_ticks(1, fn() {
        if (!Obj.is_valid(player)) { g_removed += 1; }
    }));
}
fn removed(): int { return g_removed; }
fn on_mod_pdeath(_m: object, _p: object) { g_mod_pdeath = g_mod_pdeath + 1; }
fn on_mod_hb(_m: object) { g_mod_hb = g_mod_hb + 1; }
fn on_mod_ud(_m: object) { g_mod_ud = g_mod_ud + 1; g_ud_param = Obj.get_script_param("event_id"); }
fn on_area_enter(_a: object, _p: object) { g_area_enter = g_area_enter + 1; }
fn on_area_exit(_a: object, _p: object) { g_area_exit = g_area_exit + 1; }
fn on_plc_used(_plc: object, _user: object) { g_plc_used = g_plc_used + 1; }
fn on_cre_death(_c: object) { g_cre_death = g_cre_death + 1; }

fn get_mod_load(): int { return g_mod_load; }
fn get_mod_enter(): int { return g_mod_enter; }
fn get_mod_leave(): int { return g_mod_leave; }
fn get_mod_pdeath(): int { return g_mod_pdeath; }
fn get_mod_hb(): int { return g_mod_hb; }
fn get_mod_ud(): int { return g_mod_ud; }
fn get_area_enter(): int { return g_area_enter; }
fn get_area_exit(): int { return g_area_exit; }
fn get_plc_used(): int { return g_plc_used; }
fn get_cre_death(): int { return g_cre_death; }
fn get_ud_param(): string { return g_ud_param; }
)"),
        nullptr);

    // 1. Wire codec round-trip for new conversation commands and events.
    nw::server::SimCommandPacket cmd_pkt;
    cmd_pkt.world = 77;
    cmd_pkt.commands.push_back(nw::server::SimCommand{
        .sequence = 1,
        .actor = nw::ObjectHandle{nw::ObjectID{10}, nw::ObjectType::creature, 1},
        .target = nw::ObjectHandle{nw::ObjectID{20}, nw::ObjectType::creature, 1},
        .kind = nw::server::SimCommandKind::start_conversation,
    });
    cmd_pkt.commands.push_back(nw::server::SimCommand{
        .sequence = 2,
        .actor = nw::ObjectHandle{nw::ObjectID{10}, nw::ObjectType::creature, 1},
        .param0 = 1,
        .kind = nw::server::SimCommandKind::select_conversation_reply,
    });
    cmd_pkt.commands.push_back(nw::server::SimCommand{
        .sequence = 3,
        .actor = nw::ObjectHandle{nw::ObjectID{10}, nw::ObjectType::creature, 1},
        .kind = nw::server::SimCommandKind::abort_conversation,
    });
    std::string encoded_cmd;
    std::string err;
    ASSERT_TRUE(nw::server::encode_sim_commands(std::span{&cmd_pkt, 1}, std::span{&encoded_cmd, 1}, err)) << err;
    nw::server::SimCommandPacket decoded_cmd;
    const std::string_view cmd_view{encoded_cmd};
    ASSERT_TRUE(nw::server::decode_sim_commands(std::span{&cmd_view, 1}, std::span{&decoded_cmd, 1}, err)) << err;
    EXPECT_EQ(decoded_cmd, cmd_pkt);

    nw::server::SimEventBatch ev_batch;
    ev_batch.world = 77;
    ev_batch.tick = 4;
    ev_batch.events.push_back(nw::server::SimEventRow{
        .value0 = 1,
        .value1 = 2,
        .kind = nw::server::SimEventKind::conversation_started,
    });
    ev_batch.events.push_back(nw::server::SimEventRow{
        .value0 = 2,
        .value1 = 1,
        .kind = nw::server::SimEventKind::conversation_advanced,
    });
    ev_batch.events.push_back(nw::server::SimEventRow{
        .value0 = 0,
        .kind = nw::server::SimEventKind::conversation_ended,
    });
    ev_batch.events.push_back(nw::server::SimEventRow{
        .value0 = 30,
        .value1 = 1,
        .value2 = 250,
        .kind = nw::server::SimEventKind::journal_updated,
    });
    std::string encoded_ev;
    ASSERT_TRUE(nw::server::encode_sim_event_batches(std::span{&ev_batch, 1}, std::span{&encoded_ev, 1}, err)) << err;
    nw::server::SimEventBatch decoded_ev;
    const std::string_view ev_view{encoded_ev};
    ASSERT_TRUE(nw::server::decode_sim_event_batches(std::span{&ev_view, 1}, std::span{&decoded_ev, 1}, err)) << err;
    EXPECT_EQ(decoded_ev, ev_batch);

    // 2. SimRuntime lifecycle hooks + placeable_used + conversation commands.
    auto* mod = objects.make<nw::Module>();
    auto* area = objects.make<nw::Area>();
    auto* plc = objects.make<nw::Placeable>();
    ASSERT_NE(mod, nullptr);
    ASSERT_NE(area, nullptr);
    ASSERT_NE(plc, nullptr);

    mod->scripts.on_load = nw::Resref{"test.p3_hooks:on_mod_load"};
    mod->scripts.on_client_enter = nw::Resref{"test.p3_hooks:on_mod_enter"};
    mod->scripts.on_client_leave = nw::Resref{"test.p3_hooks:on_mod_leave"};
    mod->scripts.on_player_death = nw::Resref{"test.p3_hooks:on_mod_pdeath"};
    mod->scripts.on_heartbeat = nw::Resref{"test.p3_hooks:on_mod_hb"};
    mod->scripts.on_user_defined = nw::Resref{"test.p3_hooks:on_mod_ud"};

    area->resref = nw::Resref{"p3_area"};
    area->scripts.on_enter = nw::Resref{"test.p3_hooks:on_area_enter"};
    area->scripts.on_exit = nw::Resref{"test.p3_hooks:on_area_exit"};
    area->placeables.push_back(plc);
    objects.components().set_area(plc->handle(), area->handle().id);
    objects.components().set_position(plc->handle(), {1.0f, 1.0f, 0.0f});

    // Set placeable on_used via NWN1 PlaceableState propset using Smalls.
    ASSERT_NE(rt.load_module_from_source("test.p3_setup", R"(
import nwn1.propsets as Props;
import core.types as T;

fn set_plc_used(plc: Placeable, script: string) {
    var ps = get_propset!(Props.PlaceableState)(plc);
    ps.on_used = T.resref(script);
}
fn set_cre_death(cre: Creature, script: string) {
    var cs = get_propset!(Props.CreatureDescriptor)(cre);
    cs.on_death = T.resref(script);
}
fn set_cre_conv(cre: Creature, dlg: string) {
    var cs = get_propset!(Props.CreatureDescriptor)(cre);
    cs.conversation = T.resref(dlg);
}
)"),
        nullptr);

    auto plc_arg = nw::smalls::Value::make_object(plc->handle());
    plc_arg.type_id = rt.object_subtype_for_tag(nw::ObjectType::placeable);
    auto plc_res = rt.execute_script("test.p3_setup", "set_plc_used", {
                                                                          plc_arg,
                                                                          nw::smalls::Value::make_string(rt.alloc_string("test.p3_hooks:on_plc_used")),
                                                                      });
    ASSERT_TRUE(plc_res.ok()) << plc_res.error_message;

    nw::Vector<nw::Area*> mod_areas;
    mod_areas.push_back(area);
    mod->areas = std::move(mod_areas);
    mod->instantiated_ = true;
    mod->entry_area = area->resref;

    nw::server::World world;
    ASSERT_TRUE(nw::server::initialize_world(world, 77u, 4u));
    nw::server::SimRuntime sim;
    ASSERT_TRUE(nw::server::initialize_sim_runtime(sim, world, nw::server::RunMode::live_game, 1, 0, 8));
    sim.script_budget.heartbeat_interval_ticks = 2;

    std::string diag;
    ASSERT_TRUE(nw::server::populate_sim_runtime_from_module(sim, *mod, diag)) << diag;

    nw::ObjectHandle player_h{};
    nw::server::AreaInstanceId player_area{};
    ASSERT_TRUE(nw::server::bind_sim_session_on_join(sim, 0, player_h, player_area, diag)) << diag;

    // Set on_death on the player creature too so we test both creature_death and module_player_death.
    auto player_arg = nw::smalls::Value::make_object(player_h);
    player_arg.type_id = rt.object_subtype_for_tag(nw::ObjectType::creature);
    auto cd_res = rt.execute_script("test.p3_setup", "set_cre_death", {
                                                                          player_arg,
                                                                          nw::smalls::Value::make_string(rt.alloc_string("test.p3_hooks:on_cre_death")),
                                                                      });
    ASSERT_TRUE(cd_res.ok()) << cd_res.error_message;

    // Enqueue a user-defined module event and an interact_placeable command.
    const nw::gameplay::GameEvent ud_ev{
        .target = mod->handle(),
        .actor = player_h,
        .user_defined_id = 1042,
        .kind = nw::gameplay::GameEventKind::module_user_defined,
    };
    EXPECT_EQ(nw::server::enqueue_sim_events(sim, std::span{&ud_ev, 1}), 1u);

    const nw::server::SimCommand use_cmd{
        .sequence = 1,
        .actor = player_h,
        .target = plc->handle(),
        .kind = nw::server::SimCommandKind::interact_placeable,
    };
    nw::server::Status cmd_status = nw::server::Status::invalid_input;
    ASSERT_TRUE(nw::server::enqueue_sim_commands(sim, 0, std::span{&use_cmd, 1}, std::span{&cmd_status, 1}));
    EXPECT_EQ(cmd_status, nw::server::Status::ok);

    // Step tick 0: fires module_load, module_client_enter, area_enter, module_user_defined, placeable_used, module_heartbeat.
    nw::server::SimTickStats stats{};
    ASSERT_TRUE(nw::server::step_sim_world(sim, stats));
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_mod_load"), 1);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_mod_enter"), 1);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_area_enter"), 1);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_mod_ud"), 1);
    EXPECT_EQ(read_script_string(rt, "test.p3_hooks", "get_ud_param"), "1042");
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_plc_used"), 1);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_mod_hb"), 1);

    // Register a simple NPC with conversation + start/select through SimCommand!
    auto* npc = objects.make<nw::Creature>();
    ASSERT_NE(npc, nullptr);
    objects.components().set_area(npc->handle(), area->handle().id);
    objects.components().set_position(npc->handle(), {2.0f, 1.0f, 0.0f});
    auto npc_arg = nw::smalls::Value::make_object(npc->handle());
    npc_arg.type_id = rt.object_subtype_for_tag(nw::ObjectType::creature);
    auto cc_res = rt.execute_script("test.p3_setup", "set_cre_conv", {
                                                                         npc_arg,
                                                                         nw::smalls::Value::make_string(rt.alloc_string("p3_wire_dlg")),
                                                                     });
    ASSERT_TRUE(cc_res.ok()) << cc_res.error_message;

    auto dlg = std::make_shared<nw::Dialog>();
    auto* e0 = dlg->add_string("Welcome!");
    auto* r0 = e0->add_string("Farewell");
    r0->node->quest = "q_bandits";
    r0->node->quest_entry = 10;
    nw::gameplay::set_journal_catalog(sim.journal, make_test_journal());
    ASSERT_TRUE(nw::gameplay::register_conversation_dialog(sim.conversations, nw::Resref{"p3_wire_dlg"}, dlg));

    const nw::server::SimCommand talk_cmd{
        .sequence = 2,
        .actor = player_h,
        .target = npc->handle(),
        .kind = nw::server::SimCommandKind::start_conversation,
    };
    ASSERT_TRUE(nw::server::enqueue_sim_commands(sim, 0, std::span{&talk_cmd, 1}, std::span{&cmd_status, 1}));
    EXPECT_EQ(cmd_status, nw::server::Status::ok);
    ASSERT_TRUE(nw::server::step_sim_world(sim, stats));
    EXPECT_EQ(sim.conversations.active.size(), 1u);

    const nw::server::SimCommand reply_cmd{
        .sequence = 3,
        .actor = player_h,
        .param0 = 0,
        .kind = nw::server::SimCommandKind::select_conversation_reply,
    };
    ASSERT_TRUE(nw::server::enqueue_sim_commands(sim, 0, std::span{&reply_cmd, 1}, std::span{&cmd_status, 1}));
    EXPECT_EQ(cmd_status, nw::server::Status::ok);
    ASSERT_TRUE(nw::server::step_sim_world(sim, stats));
    EXPECT_TRUE(sim.conversations.active.empty());

    nw::gameplay::JournalQueryRequest qreq{.actor = player_h, .quest_tag = "q_bandits"};
    nw::gameplay::JournalEntryView qview{};
    ASSERT_TRUE(nw::gameplay::query_journal_entries(sim.journal, std::span{&qreq, 1}, std::span{&qview, 1}));
    EXPECT_TRUE(qview.present);
    EXPECT_EQ(qview.entry_id, 10u);

    // Kill player -> next tick fires creature_death + module_player_death.
    auto* vitals = objects.components().get_or_create_vitals(player_h);
    ASSERT_NE(vitals, nullptr);
    vitals->hp_current = 0;
    ASSERT_TRUE(nw::server::step_sim_world(sim, stats));
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_cre_death"), 1);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_mod_pdeath"), 1);

    // Disconnect session -> fires area_exit + module_client_leave while actor is still live.
    nw::server::release_sim_session_on_disconnect(sim, 0);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_area_exit"), 1);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "get_mod_leave"), 1);
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "removed"), 0);
    ++sim.world.clock.current_tick;
    ASSERT_TRUE(nw::server::step_sim_world(sim, stats));
    EXPECT_EQ(read_script_int(rt, "test.p3_hooks", "removed"), 1);

    objects.destroy(npc->handle());
    objects.destroy(plc->handle());
    objects.destroy(area->handle());
    objects.destroy(mod->handle());
}
