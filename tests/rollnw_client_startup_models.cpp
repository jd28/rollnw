#include "../tools/client/startup_models.hpp"

#include <nw/kernel/ModelCache.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace {
using namespace nw;
using namespace nw::toolset;
namespace fs = std::filesystem;

class ClientStartupModels : public ::testing::Test {
protected:
    fs::path directory;
    StartupModels state;
    Vector<String> names;
    std::string error;

    static std::string model(std::string_view name)
    {
        return "newmodel " + std::string{name} + "\nsetsupermodel " + std::string{name}
        + " NULL\nbeginmodelgeom " + std::string{name}
        + "\nnode dummy root\nparent NULL\nendnode\nendmodelgeom " + std::string{name}
        + "\ndonemodel " + std::string{name} + "\n";
    }
    void write(const std::string& name, std::string_view bytes)
    {
        std::ofstream file{directory / name, std::ios::binary};
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(file);
    }
    void mount()
    {
        auto& resources = kernel::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.load_module(directory));
        resources.build_registry();
    }
    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        ASSERT_TRUE(kernel::runtime().profile_startup_models(names, error)) << error;
        ASSERT_GE(names.size(), 2u);
        directory = fs::temp_directory_path() / "rollnw-startup-models" / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(directory);
        fs::create_directories(directory);
        write("module.ifo.json", "{}");
        for (const auto& name : names) {
            write(name + ".mdl", model("original"));
        }
        mount();
    }
    void TearDown() override
    {
        kernel::models().clear();
        kernel::resman().unload_module();
        fs::remove_all(directory);
    }
    void finish()
    {
        for (size_t i = 0; i < names.size(); ++i) {
            ASSERT_TRUE(advance_startup_models(state, error)) << error;
        }
    }
};

TEST_F(ClientStartupModels, WarmsOneRootPerCallAndRetainsThroughOrdinaryUse)
{
    const auto objects = kernel::objects().object_count();
    for (size_t i = 0; i < names.size(); ++i) {
        ASSERT_TRUE(advance_startup_models(state, error)) << error;
        EXPECT_EQ(state.next, i + 1);
        EXPECT_EQ(kernel::models().map_.size(), i + 1);
    }
    EXPECT_EQ(state.names, names);
    const auto source = std::weak_ptr{kernel::models().map_.at(names[0]).original_};
    auto* first = kernel::models().load(names[0]);
    ASSERT_TRUE(first);
    kernel::models().release(names[0]);
    EXPECT_EQ(kernel::models().load(names[0]), first);
    kernel::models().release(names[0]);
    EXPECT_FALSE(source.expired());
    for (size_t i = 0; i < 10; ++i) {
        ASSERT_TRUE(advance_startup_models(state, error));
        EXPECT_EQ(state.next, names.size());
        EXPECT_EQ(kernel::models().map_.size(), names.size());
    }
    EXPECT_EQ(kernel::objects().object_count(), objects);
    kernel::models().clear();
    EXPECT_TRUE(source.expired());
}

TEST_F(ClientStartupModels, PublicationRestartsThePassAndReplacesTheResidentSource)
{
    ASSERT_TRUE(advance_startup_models(state, error));
    const auto old = std::weak_ptr{kernel::models().map_.at(names[0]).original_};
    const auto previous = state.resource_generation;
    write(names[0] + ".mdl", model("replacement"));
    ASSERT_TRUE(kernel::resman().refresh_module_resources(error)) << error;
    ASSERT_TRUE(advance_startup_models(state, error)) << error;
    EXPECT_EQ(state.next, 1u);
    EXPECT_NE(state.resource_generation, previous);
    EXPECT_TRUE(old.expired());
    EXPECT_EQ(kernel::models().map_.at(names[0]).original_->model.name, "replacement");
    finish();
}

TEST_F(ClientStartupModels, FailedOptionalModelDoesNotBlockOtherPreloadsOrRetryEveryFrame)
{
    write(names[0] + ".mdl", "malformed");
    ASSERT_TRUE(kernel::resman().refresh_module_resources(error)) << error;
    EXPECT_FALSE(advance_startup_models(state, error));
    EXPECT_NE(error.find(names[0]), std::string::npos);
    EXPECT_EQ(state.next, 1u);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(kernel::models().map_.size(), names.size() - 1);
    EXPECT_EQ(state.next, names.size());
    write(names[0] + ".mdl", model("recovered"));
    ASSERT_TRUE(advance_startup_models(state, error));
    EXPECT_FALSE(kernel::models().map_.contains(names[0]));
    ASSERT_TRUE(kernel::resman().refresh_module_resources(error)) << error;
    ASSERT_TRUE(advance_startup_models(state, error)) << error;
    EXPECT_EQ(kernel::models().map_.at(names[0]).original_->model.name, "recovered");
}

TEST_F(ClientStartupModels, ServiceRestartRequiresNoRetainedBorrowOrManualRelease)
{
    finish();
    ASSERT_FALSE(HasFatalFailure());
    const auto source = std::weak_ptr{kernel::models().map_.at(names[0]).original_};
    const auto previous = state.service_generation;
    kernel::services().shutdown();
    EXPECT_TRUE(source.expired());
    kernel::services().start();
    mount();
    ASSERT_TRUE(advance_startup_models(state, error)) << error;
    EXPECT_NE(state.service_generation, previous);
    EXPECT_EQ(state.next, 1u);
    EXPECT_EQ(kernel::models().map_.size(), 1u);
}
} // namespace
