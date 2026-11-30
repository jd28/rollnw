#pragma once

#include "test_kernel_restore.hpp"

#include "nw/config.hpp"
#include "nw/kernel/Kernel.hpp"
#include "nw/smalls/Context.hpp"
#include "nw/smalls/Smalls.hpp"
#include "nw/smalls/runtime.hpp"

#include <gtest/gtest.h>
#include <memory>
#include <string_view>

inline nw::smalls::Script make_script(std::string_view source)
{
    return nw::smalls::Script("test", source, nw::kernel::runtime().diagnostic_context());
}

inline void start_smalls_language_services()
{
    nw::test::defer_game_services_restore();
    nw::kernel::services().shutdown();
    nw::kernel::services().create(nw::kernel::ServiceMode::language);
    nw::kernel::runtime().add_module_path(std::filesystem::path("stdlib/core"));
    nw::kernel::services().start(nw::kernel::ServiceMode::language);
}

class SmallsLexer : public ::testing::Test {
protected:
    void SetUp() override
    {
        start_smalls_language_services();
    }

    void TearDown() override
    {
        nw::kernel::services().shutdown();
    }
};

class SmallsLSP : public ::testing::Test {
protected:
    void SetUp() override
    {
        start_smalls_language_services();
        auto config = nw::kernel::runtime().diagnostic_config();
        config.debug_level = nw::smalls::DebugLevel::full;
        nw::kernel::runtime().set_diagnostic_config(config);
    }

    void TearDown() override
    {
        nw::kernel::services().shutdown();
    }
};

class SmallsParser : public ::testing::Test {
protected:
    static void SetUpTestSuite()
    {
        start_smalls_language_services();
    }

    static void TearDownTestSuite()
    {
        nw::kernel::services().shutdown();
    }
};

class SmallsResolver : public ::testing::Test {
protected:
    void SetUp() override
    {
        start_smalls_language_services();
    }

    void TearDown() override
    {
        nw::kernel::services().shutdown();
    }
};
