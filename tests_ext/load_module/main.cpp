#include <nw/compat/nwn1/profile_support.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/Module.hpp>

#include <nlohmann/json.hpp>

#include "../../tests/test_nwn_root.hpp"

int main(int argc, char* argv[])
{
    if (argc <= 1) { return 1; }

    nw::init_logger(argc, argv);
    if (!nw::test::configure_dedicated_server("test_data/user/")) { return 1; }
    nwn1::register_profile_support();
    nw::ConfigOptions config_options;
    config_options.profile = "nwn1";
    nw::kernel::config().initialize(std::move(config_options));
    nw::test::register_source_nwn1_packages();

    auto mod = nw::kernel::load_module(argv[1]);
    if (!mod) { return 1; }

    auto j = nw::kernel::stats();
    LOG_F(INFO, "\n{}", j.dump(2));

    return 0;
}
