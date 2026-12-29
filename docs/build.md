# Build and test rollnw

For the desktop client, build the renderer preset for your system. The
client target includes the local server. The `mudl` target adds the model
viewer. For a [server without graphics](../tools/server/DEVELOPMENT.md#build-and-run)
or the [Smalls interpreter](../lib/nw/smalls/docs/index.md), use their
smaller builds.

Start in the repository root with CMake 3.21 or newer and a C++20 compiler.
Linux and macOS use Ninja. Windows uses Visual Studio 2022.

## Linux

```sh
cmake --preset linux-renderer-dev
cmake --build --preset linux-renderer-dev --target rollnw-client mudl
./build-renderer/tools/client/rollnw-client
```

## Windows

In a Visual Studio developer shell, run the following commands.

```powershell
cmake --preset windows-renderer-dev
cmake --build --preset windows-renderer-dev --config Release --target rollnw-client mudl
./build-renderer-windows/tools/client/Release/rollnw-client.exe
```

## macOS on Apple Silicon

```sh
cmake --preset macos-renderer-dev
cmake --build --preset macos-renderer-dev --target rollnw-client mudl
./build-renderer-macos/tools/client/rollnw-client
```

Linux and Windows use Vulkan. macOS uses Metal. For other configurations,
see [CMake presets](../CMakePresets.json).

## Game data

To open NWN modules, install Neverwinter Nights: Enhanced Edition and
the module's required hak files. If automatic discovery fails, set these
environment variables before launching the [client](../tools/client/README.md)
or [model viewer](../tools/mudl/README.md).

| Variable | Directory |
| --- | --- |
| `NWN_ROOT` | Game installation containing `data/nwn_base.key` |
| `NWN_HOME` | NWN user directory containing your modules and hak files |

Use the NWN user folder itself as `NWN_HOME`. On Windows, automatic
discovery checks the GOG installation path and the current Documents
location, including OneDrive redirection. Restart the application after
changing these variables.

Keep packaged tools with their accompanying assets. Use `--version` or
`--build-info` on the client and server to check which builds you have.

## Running the tests

The test suite requires NWN data. With the Linux renderer preset configured
above, build all targets, then run CTest.

```sh
cmake --build --preset linux-renderer-dev
ctest --test-dir build-renderer --output-on-failure
```

For headless testing on Linux, the CI script downloads dedicated server
data into `./nwn`. Set `NWN_ROOT` to an absolute path because tests run
from their own working directories.

```sh
./scripts/ci/ensure_nwn.sh
cmake --preset linux-dev
cmake --build build
NWN_ROOT="$PWD/nwn" ctest --test-dir build --output-on-failure
```

Dedicated server data has no model, texture or PLT contents. Tests requiring
those assets skip. Use a full game installation for rendering and
[playable test projects](../tools/client/docs/playtests.md).
