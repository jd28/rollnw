#include <gtest/gtest.h>

#include "nw/kernel/FactionSystem.hpp"
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>

#include <nlohmann/json.hpp>

#include <fstream>
#include <limits>
#include <memory>

namespace nwk = nw::kernel;

TEST(Kernel, FactionSystem)
{
    auto mod = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    EXPECT_TRUE(mod);

    auto num = nwk::factions().count();
    EXPECT_EQ(num, 5);

    auto name1 = nwk::factions().name(0);
    EXPECT_EQ(name1, "PC");

    auto name2 = nwk::factions().name(1000);
    EXPECT_EQ(name2, "");

    auto id1 = nwk::factions().faction_id("PC");
    EXPECT_EQ(id1, 0);

    auto id2 = nwk::factions().faction_id("nonextant");
    EXPECT_EQ(id2, std::numeric_limits<uint32_t>::max());

    auto id3 = nwk::factions().faction_id("Hostile");
    EXPECT_EQ(id3, 1);

    auto rep1 = nwk::factions().locate(0, id3);
    EXPECT_EQ(rep1.faction_1, 0);
    EXPECT_EQ(rep1.faction_2, 1);
    EXPECT_EQ(rep1.reputation, 0);

    auto rep2 = nwk::factions().reputation(0, id3);
    EXPECT_EQ(rep2, 0);

    auto id4 = nwk::factions().faction_id("Defender");
    EXPECT_EQ(id4, 4);

    auto rep3 = nwk::factions().locate(4, 2);
    EXPECT_EQ(rep3.faction_1, 4);
    EXPECT_EQ(rep3.faction_2, 2);
    EXPECT_EQ(rep3.reputation, 50);

    auto all = nwk::factions().all();
    EXPECT_EQ(all.size(), 5);
    EXPECT_EQ(all[id4], "Defender");
}

namespace {
namespace fs = std::filesystem;
using namespace nw;

class NativeFactionSources : public ::testing::Test {
protected:
    fs::path root;
    nlohmann::json document;
    std::string legacy;
    std::unique_ptr<kernel::FactionSystem> system;
    std::unique_ptr<StaticDirectory> custom;

    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        root = fs::path{"tmp/native_factions"} / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(root);
        write(root / "module/module.ifo.json", "{}");
        document = nlohmann::json::parse(ByteArray::from_file("test_data/user/scratch/repute.fac.json").string_view());
        const Faction factions{document};
        legacy = std::string{serialize(factions).to_byte_array().string_view()};
        system = std::make_unique<kernel::FactionSystem>(kernel::global_allocator());
    }
    void TearDown() override
    {
        system.reset();
        kernel::services().shutdown();
        custom.reset();
        fs::remove_all(root);
    }
    void write(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file{path, std::ios::binary};
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(file);
    }
    void mount()
    {
        auto& resources = kernel::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.load_module(root / "module"));
        resources.build_registry();
        ASSERT_EQ(resources.module_format(), ModuleResourceFormat::native_json);
    }
    void reject(std::string_view expected)
    {
        const auto before = system->all();
        try {
            system->initialize(kernel::ServiceInitTime::module_post_load);
            FAIL() << "Expected faction load rejection";
        } catch (const std::runtime_error& ex) {
            const std::string_view message{ex.what()};
            EXPECT_NE(message.find(expected), message.npos) << message;
            EXPECT_NE(message.find("repute.fac"), message.npos) << message;
            EXPECT_NE(message.find("FactionSystem.cpp:"), message.npos) << message;
        }
        EXPECT_EQ(system->all(), before);
    }
};

TEST_F(NativeFactionSources, JsonLoadsAndInvalidReplacementsRetainThePublishedTable)
{
    write(root / "module/repute.fac.json", document.dump());
    mount();
    ASSERT_NO_THROW(system->initialize(kernel::ServiceInitTime::module_post_load));
    ASSERT_EQ(system->count(), 5u);
    EXPECT_EQ(system->name(0), "PC");
    EXPECT_EQ(system->faction_id("Defender"), 4u);
    EXPECT_EQ(system->reputation(4, 2), 50u);
    write(root / "module/repute.fac.json", "{broken");
    mount();
    reject("parse_error");
    auto unsupported = document;
    unsupported["$version"] = 2;
    write(root / "module/repute.fac.json", unsupported.dump());
    mount();
    reject("Unsupported native faction format");
    for (const auto* field : {"factions", "reputations"}) {
        for (const auto& invalid : {nlohmann::json(nullptr), nlohmann::json::object(),
                 nlohmann::json("invalid"), nlohmann::json(0), nlohmann::json(false)}) {
            auto malformed = document;
            malformed[field] = invalid;
            write(root / "module/repute.fac.json", malformed.dump());
            mount();
            reject("factions and reputations must be arrays");
            EXPECT_EQ(system->faction_id("Defender"), 4u);
            EXPECT_EQ(system->reputation(4, 2), 50u);
        }
    }
    write(root / "module/repute.fac.json", legacy); // Extension cannot hide project GFF bytes.
    mount();
    reject("Native JSON faction resource required");
    auto empty = document;
    empty["factions"] = nlohmann::json::array();
    empty["reputations"] = nlohmann::json::array();
    write(root / "module/repute.fac.json", empty.dump());
    mount();
    ASSERT_NO_THROW(system->initialize(kernel::ServiceInitTime::module_post_load));
    EXPECT_EQ(system->count(), 0u);
    EXPECT_EQ(system->faction_id("Defender"), std::numeric_limits<uint32_t>::max());
}

TEST_F(NativeFactionSources, LegacyReadsRequireTheWinningHakOrBaseLayer)
{
    write(root / "base/repute.fac", legacy);
    auto& resources = kernel::resman();
    resources.unfreeze();
    ASSERT_TRUE(resources.add_base_container(root, "base"));
    mount();
    const Resource key{Resref{"repute"}, ResourceType::fac};
    ResourceLayer layer{};
    ASSERT_TRUE(resources.resource_layers({&key, 1}, {&layer, 1}));
    ASSERT_EQ(layer, ResourceLayer::base);
    ASSERT_NO_THROW(system->initialize(kernel::ServiceInitTime::module_post_load));
    ASSERT_EQ(system->count(), 5u);
    write(root / "module/repute.fac", legacy);
    mount();
    reject("Native JSON faction resource required");
    write(root / "hak/fixture/repute.fac", legacy);
    resources.unfreeze();
    ASSERT_EQ(resources.load_module_haks({"fixture"}, {root / "hak"}), 1u);
    resources.build_registry();
    ASSERT_NO_THROW(system->initialize(kernel::ServiceInitTime::module_post_load));
    EXPECT_EQ(system->count(), 5u);
    write(root / "override/repute.fac", legacy);
    resources.unfreeze();
    ASSERT_TRUE(resources.add_override_container(root, "override"));
    resources.build_registry();
    reject("Native JSON faction resource required");
    write(root / "custom/repute.fac", legacy);
    custom = std::make_unique<StaticDirectory>(root / "custom");
    resources.unfreeze();
    ASSERT_TRUE(resources.add_custom_container(custom.get(), false));
    resources.build_registry();
    reject("Native JSON faction resource required");
}
} // namespace
