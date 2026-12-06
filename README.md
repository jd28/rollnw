[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![ci](https://github.com/jd28/rollnw/actions/workflows/ci.yml/badge.svg)](https://github.com/jd28/rollnw/actions/workflows/ci.yml)
[![CodeQL](https://github.com/jd28/rollnw/actions/workflows/codeql-analysis.yml/badge.svg)](https://github.com/jd28/rollnw/actions/workflows/codeql-analysis.yml)
[![codecov](https://codecov.io/gh/jd28/rollnw/branch/main/graph/badge.svg?token=79PNROEEUU)](https://codecov.io/gh/jd28/rollnw)

# rollnw

rollnw is a C++ framework for RPG tools and runtimes, inspired by Neverwinter
Nights and growing toward a modern authored game and toolset.

The project is in *active development*. Pin a Git revision and rebuild consumers
when updating; APIs and the C++ ABI can change. See the [release guide](docs/releases.md)
for snapshot and tool versioning.

## [nw](https://jd28.github.io/rollnw/)

The shared C++ library for content formats, resource management, game objects,
and rules. Its [renderer](lib/nw/render/README.md) brings NWN and glTF
assets into a common runtime with PBR materials, skinned animation, particles,
lighting, and shadows. These libraries underpin the tools below and can be used
in other applications.

## [smalls](lib/nw/smalls/docs/index.md)

A statically typed, embeddable scripting language for game rules and tooling.
Modules, generics, arrays, and maps support reusable scripts that connect to
the library through native functions. The
[VS Code extension](tools/vscode-smalls/README.md) provides syntax highlighting
and language-server support for writing and navigating Smalls code.

## [client](tools/client/README.md)

The module viewer and authoring workbench, installed as `rollnw-client`.
Import a module into an editable project, explore its areas and resources,
and edit objects and terrain with previews, undo, and save. Focused editors
cover creature appearance and progression, item properties, inventory, and
other supported object data.

**Watch the demos:** [Overview](https://youtu.be/1zftndVT2Is) · [Area Editing](https://youtu.be/PvT9pjiYuU0) · [Item Interactions](https://youtu.be/EhH9qhWr8ok)

## [server](tools/server/README.md)

The authoritative workspace and game server, installed as `rollnw-server`.
Today it powers collaborative multi-client module editing (up to eight editors
over GameNetworkingSockets) with server-owned browsing, propset/property and
terrain editing, inventory and collection authoring, durable SQLite journaling
with crash recovery, per-client undo/redo, and atomic native JSON checkpoints.
Opening a local project in `rollnw-client` starts and owns a local server
automatically, or you can run `rollnw-server` standalone for shared remote
editing. Headless 60 Hz gameplay simulation (`--mode live` and `--mode preview`,
up to 256 players, module bootstrap and session actor binding, deterministic
PRNG and server-authoritative combat/ability policy, spatial queries and Detour
navigation, Lane A/B wire replication with bounded keyframe refresh and resync
recovery, and gas-bounded Smalls scripts, triggers, and repeating effects) is
implemented in `rollnw-server`; full client gameplay integration is in active
development.

**Watch the demo:** [Collaborative Editing](https://youtu.be/RPTEqQSBILA)

## [mudl](tools/mudl/README.md)

A model and effects viewer for NWN and glTF assets. Inspect model hierarchies,
play animations and effects, and check materials through the shared renderer.
Its command-line tools also produce repeatable screenshots, turntable sequences,
and fixed-step rendering benchmarks, including offscreen runs.

## Build

Requires CMake 3.21+ and a C++20 compiler. Renderer tools (`rollnw-client` and `mudl`)
run on Linux and Windows via Vulkan, and on macOS (Apple Silicon) via native Metal.

Linux binary packages built from current source, including the VS Code language
server, target Ubuntu 24.04 or a compatible runtime. GCC CI uses Ubuntu's GCC 14
packages without a toolchain PPA. The 2026.10.24 release retains its Ubuntu 22.04
build baseline.

For a Linux renderer build with Ninja:

```sh
cmake --preset linux-renderer-dev
cmake --build --preset linux-renderer-dev --target rollnw-client mudl
./build-renderer/tools/client/rollnw-client
```

Use `windows-renderer-dev` for Windows and `macos-renderer-dev` for macOS Apple Silicon
(which outputs to `build-renderer-macos/tools/client/rollnw-client`). Library development
presets are `linux-dev`, `macos-dev`, and `windows-dev`; see
[CMakePresets.json](CMakePresets.json) for the available configurations.

To work with NWN content, install NWN:EE and any required hak files. If discovery
fails, set `NWN_ROOT` to the game installation and `NWN_HOME` to its user directory.
In the toolset, choose **Import Module...** on Home. See the
[toolset guide](tools/client/README.md#getting-started) for the workflow.

### Running the tests

**The test suite requires an NWN installation.** This repository ships no game
assets, so the tests read game data from an install rather than from a copy
checked in here. The suite refuses to start without one.

Dedicated-server data is enough for everything except renderer work, and
`scripts/ci/ensure_nwn.sh` fetches it (this is what CI uses):

```sh
./scripts/ci/ensure_nwn.sh        # downloads to ./nwn
NWN_ROOT=./nwn ./build/tests/rollnw_test
```

`NWN_ROOT` can point at any installation containing `data/nwn_base.key` —
dedicated server, GOG, Steam or Beamdog client. Note that the dedicated-server
data indexes models, textures and PLT layers but ships **zero bytes** for them,
so tests needing those assets skip unless `NWN_ROOT` is a full game install.

## More

[Documentation](https://jd28.github.io/rollnw/) ·
[Roadmap](ROADMAP.md) ·
[Tests](tests/) ·
[Local issues](issues/README.md)

Copyright (c) 2011–2026 jmd (joshua.m.dean@gmail.com). Licensed under the
[GNU General Public License v3.0 or later](LICENSE) (`GPL-3.0-or-later`).
Modules, assets, and Smalls scripts authored with rollnw are not covered by
this license and remain yours under whatever license you choose. Thanks to
BioWare, Beamdog, and the open-source projects that make rollnw possible;
dependencies retain their own licenses.

rollnw is an independent, unofficial project. It is **not affiliated with,
authorized by, sponsored by, or endorsed by BioWare, Beamdog, Electronic Arts,
or Wizards of the Coast.** Neverwinter Nights, Dungeons & Dragons, and related
names are the trademarks of their respective owners, used here only to describe
what this project interoperates with. No game assets or game data are
distributed with this repository — you need your own copy of the game, and so
does the test suite.
