# Start the kernel

The kernel manages the active module and the services it uses. For an NWN1
game, register the compatibility adapter and choose a [profile](../smalls/docs/profile-packages.md)
before loading content. The [server startup code](../../../tools/server/main.cpp)
shows the complete path, including dependency checks.

## Load a project

The example assumes a source checkout as the working directory, an
[imported project](../../../tools/client/docs/editing.md#command-line-import)
at `example-project` and an application linked with the `nw` CMake target.
This target includes the NWN1 adapter.
Set [game data paths](../../../docs/build.md#game-data) if detection fails.

```cpp
#include <nw/compat/nwn1/profile_support.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>

int main(int argc, char** argv)
{
    nw::init_logger(argc, argv);
    if (!nwn1::register_profile_support()) { return 1; }

    nw::ConfigOptions config;
    config.profile = "nwn1";
    config.stdlib_path = "lib/nw/smalls/scripts";
    nw::kernel::config().initialize(std::move(config));

    const std::filesystem::path project{"example-project"};
    auto options = nw::kernel::module_load_options_for_project(project);
    options.require_dependencies = true;
    options.require_native_module = true;
    auto* module = nw::kernel::load_module(project, false, options);
    if (!module) {
        nw::kernel::services().shutdown();
        return 1;
    }

    // Inspect module resources here.
    nw::kernel::unload_module();
    nw::kernel::services().shutdown();
}
```

Passing `false` skips area instantiation. Pass `true` to load the areas
and run the post-instantiation phase. The project options search for hak
and talk table dependencies under the project and NWN user directories.

## Service lifetime

`load_module` starts services and can replace an existing service set.
`unload_module` recreates the services without a module. Release borrowed
objects before either operation and reacquire services afterward. Call
`services().shutdown()` when the application exits.

For work that uses base game data without loading a module, call
`nw::kernel::services().start()` after configuring the profile. The
[test runner](../../../tests/main.cpp) uses this sequence.

| Accessor in `nw::kernel` | Purpose |
| --- | --- |
| `resman()` | [Look up resources](resources.md) |
| `objects()` | [Manage object lifetimes](objects.md) |
| `strings()` | [Resolve and intern text](text.md) |
| `runtime()` | Run Smalls modules |
| `effects()` | Manage active effects |
