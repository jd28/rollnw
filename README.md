# rollnw

**rollnw** is a modern, open-source RPG engine and toolset inspired by
*Neverwinter Nights* (NWN). The goal is to give anyone the tools to turn
a story they’ve imagined into a world others can explore and shape.

NWN let players build adventures, run sessions as Dungeon Masters, and
host persistent worlds. rollnw aims to extend that creative control to
the design of the game itself.

[Explore the client](tools/client/README.md) · [Watch collaborative editing](https://youtu.be/RPTEqQSBILA) · [Follow the roadmap](ROADMAP.md)

## An engine for original RPGs

The C++ engine handles rendering, navigation, and networking. Game authors
define rules in [Smalls](lib/nw/smalls/docs/index.md), rollnw's scripting
language. This lets a project specify how characters advance, which actions
they can take, and how the game resolves those actions.

The same editor and server could then support a turn-based science fiction
RPG and a real-time fantasy game, each with its own rules, art, and
interface.

The project targets single-player adventures, cooperative campaigns, and
community-run persistent worlds. One long-term goal is for players to
travel between regions hosted on different servers without having to
export or recreate their characters.

## Current capabilities

NWN is the first supported ruleset. The client can import an NWN module
into an editable project. Multiple builders can work on the same area,
and each can press **F9** to explore a private copy of the current edits.

- [Try the editor](tools/client/docs/editing.md) or [play a module](tools/client/docs/gameplay.md)
- [Host a local game](tools/server/README.md)
- [View models with mudl](tools/mudl/README.md)
- [Run your first script](lib/nw/smalls/docs/index.md#run-your-first-script) or [set up VS Code](tools/vscode-smalls/README.md)
- [Explore the library](lib/nw/README.md) and [renderer](lib/nw/render/README.md)

## Build

[Windows, Linux and macOS instructions](docs/build.md) · [Game data](docs/build.md#game-data)

On Linux with CMake 3.21+, Ninja and C++20, run from the checkout root.

```sh
cmake --preset linux-renderer-dev
cmake --build --preset linux-renderer-dev --target rollnw-client mudl
./build-renderer/tools/client/rollnw-client
```

### Running the tests

[Test instructions](docs/build.md#running-the-tests) · [Benchmarks](benchmarks/README.md)

## Development

[Documentation](docs/README.md) · [Releases](docs/releases.md) · [Issues](issues/README.md)

rollnw is under active development. Smalls evolves with the scripting needs
of RPG authors. Its syntax, script APIs, and the engine's C++ interfaces can
change. Pin a revision for builds.

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![ci](https://github.com/jd28/rollnw/actions/workflows/ci.yml/badge.svg)](https://github.com/jd28/rollnw/actions/workflows/ci.yml)
[![CodeQL](https://github.com/jd28/rollnw/actions/workflows/codeql-analysis.yml/badge.svg)](https://github.com/jd28/rollnw/actions/workflows/codeql-analysis.yml)
[![codecov](https://codecov.io/gh/jd28/rollnw/branch/main/graph/badge.svg?token=79PNROEEUU)](https://codecov.io/gh/jd28/rollnw)

## License and credits

Copyright (c) 2011–2026 jmd (joshua.m.dean@gmail.com). Licensed under the
[GNU General Public License v3.0 or later](LICENSE) (`GPL-3.0-or-later`).
Modules, assets, and Smalls scripts authored with rollnw are not covered by
this license and remain yours under whatever license you choose. Thanks to
BioWare, Beamdog, and the open-source projects that make rollnw possible.
Dependencies retain their own licenses.

rollnw is an independent, unofficial project. It is **not affiliated with,
authorized by, sponsored by, or endorsed by BioWare, Beamdog, Electronic Arts,
or Wizards of the Coast.** Neverwinter Nights, Dungeons & Dragons, and related
names are the trademarks of their respective owners, used here only to describe
what this project interoperates with. No game assets or game data are
distributed with this repository — you need your own copy of the game, and so
does the test suite.
