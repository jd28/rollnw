#include <gtest/gtest.h>

#include "../tools/ui/smalls_creature_spells.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/rules/Class.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <algorithm>
#include <cctype>

namespace nwk = nw::kernel;

TEST(ClientSmallsCreatureSpells, BuildsSortedFilteredRowsFromLiveLoadout)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/wizard_pm.utc");
    ASSERT_NE(creature, nullptr);

    nw::toolset::CreatureSpellViewSnapshot snapshot;
    nw::toolset::build_creature_spell_rows(nwk::runtime(), creature->handle(),
        -1, -1, snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::CreatureSpellViewStatus::ready)
        << snapshot.diagnostic;
    EXPECT_EQ(snapshot.selected_class, *nw::Class::make(10));
    EXPECT_TRUE(snapshot.memorizes);
    ASSERT_FALSE(snapshot.rows.empty());

    for (size_t index = 1; index < snapshot.rows.size(); ++index) {
        std::string previous{snapshot.text_view(snapshot.rows[index - 1].name)};
        std::string current{snapshot.text_view(snapshot.rows[index].name)};
        std::ranges::transform(previous, previous.begin(), [](unsigned char value) {
            return static_cast<char>(std::tolower(value));
        });
        std::ranges::transform(current, current.begin(), [](unsigned char value) {
            return static_cast<char>(std::tolower(value));
        });
        EXPECT_TRUE(previous < current
            || (previous == current
                && snapshot.rows[index - 1].spell_id < snapshot.rows[index].spell_id));
    }

    const auto fireball = std::ranges::find(snapshot.rows,
        *nw::Spell::make(58), &nw::toolset::CreatureSpellRow::spell_id);
    ASSERT_NE(fireball, snapshot.rows.end());
    EXPECT_EQ(fireball->level, 3);

    std::vector<uint32_t> matches;
    const std::string fireball_name{snapshot.text_view(fireball->name)};
    nw::toolset::filter_creature_spell_rows(snapshot, fireball_name, 3, matches);
    ASSERT_EQ(matches.size(), 1);
    EXPECT_EQ(snapshot.rows[matches.front()].spell_id, *nw::Spell::make(58));

    nw::toolset::filter_creature_spell_rows(snapshot, "", 10, matches);
    EXPECT_TRUE(matches.empty());
}

TEST(ClientSmallsCreatureSpells, RejectsNonCreatureHandles)
{
    nw::toolset::CreatureSpellViewSnapshot snapshot;
    nw::toolset::build_creature_spell_rows(
        nwk::runtime(), nw::ObjectHandle{}, -1, -1, snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::CreatureSpellViewStatus::invalid_object);
    EXPECT_TRUE(snapshot.rows.empty());
}

TEST(ClientSmallsCreatureSpells, ProjectsKnownStateForSpontaneousCaster)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/sorcrdd.utc");
    ASSERT_NE(creature, nullptr);

    nw::toolset::CreatureSpellViewSnapshot snapshot;
    nw::toolset::build_creature_spell_rows(nwk::runtime(), creature->handle(),
        *nw::Class::make(9), *nw::metamagic_none, snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::CreatureSpellViewStatus::ready)
        << snapshot.diagnostic;
    EXPECT_EQ(snapshot.selected_class, *nw::Class::make(9));
    EXPECT_FALSE(snapshot.memorizes);

    const auto light = std::ranges::find(snapshot.rows,
        *nw::Spell::make(100), &nw::toolset::CreatureSpellRow::spell_id);
    ASSERT_NE(light, snapshot.rows.end());
    EXPECT_TRUE(light->known);
    EXPECT_EQ(light->uses, 0);
}

TEST(ClientSmallsCreatureSpells, ReportsCreatureWithoutSpellcastingClasses)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc.json");
    ASSERT_NE(creature, nullptr);

    nw::toolset::CreatureSpellViewSnapshot snapshot;
    nw::toolset::build_creature_spell_rows(
        nwk::runtime(), creature->handle(), -1, -1, snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::CreatureSpellViewStatus::ready);
    EXPECT_TRUE(snapshot.classes.empty());
    EXPECT_TRUE(snapshot.rows.empty());
    EXPECT_EQ(snapshot.diagnostic, "Creature has no spellcasting classes");
}

TEST(ClientSmallsCreatureSpells, ServerRecordProvidersMatchAllOfferedSelectionsThroughOwnedPages)
{
    using namespace nw;
    using namespace nw::smalls;
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto& rt = nwk::runtime();
    std::string error;
    for (const auto fixture : {"wizard_pm.utc", "sorcrdd.utc", "pl_agent_001.utc.json"}) {
        auto* creature = nwk::objects().load_file<Creature>(std::string{"test_data/user/development/"} + fixture);
        ASSERT_NE(creature, nullptr) << fixture;
        const auto owner = creature->handle();
        const auto cleanup = create_scope_exit([&] { nwk::objects().destroy(owner); });
        CreatureSpellViewSnapshot local;
        build_creature_spell_rows(rt, owner, -1, -1, local);
        ASSERT_EQ(local.status, CreatureSpellViewStatus::ready) << local.diagnostic;
        const std::array choices{
            ProfileRecordSelection{owner, "creature_spell_classes", PropsetClient::toolset, {}},
            ProfileRecordSelection{owner, "creature_spell_modifiers", PropsetClient::game, {}}};
        Runtime::ScopedRoots roots{rt, 32};
        std::vector<ProfileRecordView> declarations;
        std::vector<Value> sources;
        ASSERT_TRUE(rt.profile_record_sources(choices, declarations, sources, roots, error)) << error;
        ASSERT_EQ(sources.size(), 2u);
        std::array<RecordPage, 2> pages;
        const std::array requests{RecordPageSelection{0, declarations[0].fields}, RecordPageSelection{1, declarations[1].fields}};
        rt.gc()->collect_full();
        ASSERT_TRUE(capture_record_pages(rt, sources, requests, pages, error)) << error;
        ASSERT_EQ(pages[0].total, local.classes.size());
        ASSERT_EQ(pages[1].total, local.metamagic.size());
        const auto label = [&](const RecordPage& page, size_t row, std::string_view prefix, int32_t id) {
            const auto strref = page.integers[page.columns[1].offset + row];
            std::string text = strref < 0 ? std::string{} : std::string{nwk::strings().get(uint32_t(strref))};
            return text.empty() || text.starts_with("Bad Strref") ? std::string{prefix} + " " + std::to_string(id) : text;
        };
        for (size_t i = 0; i < local.classes.size(); ++i) {
            EXPECT_EQ(pages[0].integers[pages[0].columns[0].offset + i], local.classes[i].value);
            EXPECT_EQ(pages[0].booleans[pages[0].columns[2].offset + i] != 0, local.classes[i].memorizes);
            EXPECT_EQ(label(pages[0], i, "Class", local.classes[i].value), local.text_view(local.classes[i].name));
        }
        for (size_t i = 0; i < local.metamagic.size(); ++i) {
            EXPECT_EQ(pages[1].integers[pages[1].columns[0].offset + i], local.metamagic[i].value);
            EXPECT_EQ(label(pages[1], i, "Metamagic", local.metamagic[i].value), local.text_view(local.metamagic[i].name));
        }
        size_t selections = 0, copied_rows = 0, value_bytes = 0;
        for (const auto& class_choice : local.classes) {
            for (const auto& modifier : local.metamagic) {
                const ProfileRecordSelection request{owner, "creature_spell_rows", PropsetClient::toolset, {class_choice.value, modifier.value}};
                CreatureSpellViewSnapshot expected;
                build_creature_spell_rows(rt, owner, class_choice.value, modifier.value, expected);
                ASSERT_EQ(expected.status, CreatureSpellViewStatus::ready) << expected.diagnostic;
                ASSERT_TRUE(rt.profile_record_sources({&request, 1}, declarations, sources, roots, error)) << error;
                rt.gc()->collect_full();
                std::vector<RecordPage> captured;
                for (uint32_t first = 0;; first += record_snapshot_page_limit) {
                    const RecordPageSelection page_request{0, declarations[0].fields, first};
                    RecordPage page;
                    ASSERT_TRUE(capture_record_pages(rt, sources, {&page_request, 1}, {&page, 1}, error)) << error;
                    ASSERT_EQ(page.total, expected.rows.size());
                    const bool complete = first + page.count == page.total;
                    captured.push_back(std::move(page));
                    if (complete) { break; }
                }
                sources.clear(); // Comparison uses only the owned copied values.
                for (const auto& page : captured) {
                    ASSERT_EQ(page.columns.size(), 4u);
                    EXPECT_EQ(page.columns[0].name, "spell");
                    EXPECT_EQ(page.columns[3].name, "known");
                    for (uint32_t i = 0; i < page.count; ++i) {
                        const auto id = page.integers[page.columns[0].offset + i];
                        const auto row = std::ranges::find(expected.rows, id, &CreatureSpellRow::spell_id);
                        ASSERT_NE(row, expected.rows.end());
                        EXPECT_EQ(page.integers[page.columns[1].offset + i], row->level);
                        EXPECT_EQ(page.integers[page.columns[2].offset + i], row->uses);
                        EXPECT_EQ(page.booleans[page.columns[3].offset + i] != 0, row->known);
                    }
                    copied_rows += page.count;
                    value_bytes += page.integers.size() * sizeof(int32_t) + page.booleans.size();
                }
                ++selections;
            }
        }
        RecordProperty(std::string{fixture} + "_classes", int(local.classes.size()));
        RecordProperty(std::string{fixture} + "_modifiers", int(local.metamagic.size()));
        RecordProperty(std::string{fixture} + "_selections", int(selections));
        RecordProperty(std::string{fixture} + "_rows", int(copied_rows));
        RecordProperty(std::string{fixture} + "_primitive_value_bytes", int(value_bytes)); // Excludes schema/framing, not a wire measurement.
        const ProfileRecordSelection invalid{owner, "creature_spell_rows", PropsetClient::game, {INT32_MAX, INT32_MAX}};
        const auto previous = declarations;
        EXPECT_FALSE(rt.profile_record_sources({&invalid, 1}, declarations, sources, roots, error));
        EXPECT_EQ(declarations, previous);
        EXPECT_NE(error.find("not offered"), error.npos) << error;
    }
}
