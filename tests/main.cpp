#include <gtest/gtest.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/log.hpp>
#include <nw/profiles/nwn1/profile_support.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/util/string.hpp>

#include "test_kernel_restore.hpp"
#include "test_nwn_root.hpp"

#ifdef ROLLNW_TEST_PANEL_PROBE
namespace nw::test {
int run_client_panel_probe(int argc, char* argv[]);
}
#endif

namespace {

// Fixtures may replace or stop the process-owned services to obtain a clean
// runtime or select desktop resource paths. Restore test paths and game-mode
// services after fixture teardown so shard ordering cannot affect the next test.
// start() is a no-op on the common path.
class RestoreGameServices final : public ::testing::EmptyTestEventListener {
    const std::filesystem::path install_path_ = nw::kernel::config().install_path();
    const std::filesystem::path user_path_ = nw::kernel::config().user_path();

    void restore()
    {
        auto& services = nw::kernel::services();
        auto& config = nw::kernel::config();
        const bool paths_changed = config.install_path() != install_path_
            || config.user_path() != user_path_;
        if (paths_changed || services.mode() != nw::kernel::ServiceMode::game) {
            services.shutdown();
        }
        if (paths_changed) { config.set_paths(install_path_, user_path_); }
        services.start();
    }

    void OnTestEnd(const ::testing::TestInfo&) override
    {
        if (nw::test::game_services_restore_deferred()) { return; }
        restore();
    }

    void OnTestSuiteEnd(const ::testing::TestSuite&) override
    {
        nw::test::defer_game_services_restore(false);
        restore();
    }
};

} // namespace

int main(int argc, char* argv[])
{
    bool list_tests = false;
    for (int i = 0; i < argc; ++i) {
        if (nw::string::icmp("--gtest_list_tests", argv[i])) {
            list_tests = true;
        }
    }

    std::filesystem::create_directory("tmp");

    nw::init_logger(argc, argv);

    if (!nw::test::configure_dedicated_server("test_data/user/")) { return 1; }

    if (!list_tests) {
        nwn1::register_profile_support();
        nw::ConfigOptions config_options;
        config_options.profile = "nwn1";
        nw::kernel::config().initialize(std::move(config_options));
        nw::kernel::services().start();
    }

#ifdef ROLLNW_TEST_PANEL_PROBE
    if (argc > 1 && nw::string::icmp("--client-panel-probe", argv[1])) {
        const int result = nw::test::run_client_panel_probe(argc, argv);
        nw::kernel::services().shutdown();
        return result;
    }
#endif

    ::testing::InitGoogleTest(&argc, argv);
    ::testing::UnitTest::GetInstance()->listeners().Append(new RestoreGameServices);
    int failed = RUN_ALL_TESTS();

    if (!list_tests) {
        // Not necessary, but best to make sure it doesn't fault.
        nw::kernel::services().shutdown();
    }

    return failed;
}
