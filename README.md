# rollnw

C++ tools and libraries for role-playing games using Neverwinter Nights content.

- [Play or edit modules](tools/client/README.md)
- [Host a local game](tools/server/README.md)
- [View models with mudl](tools/mudl/README.md)
- [Write Smalls scripts](lib/nw/smalls/docs/index.md) or [set up VS Code](tools/vscode-smalls/README.md)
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

## Project

[Documentation](docs/README.md) · [Roadmap](ROADMAP.md) · [Releases](docs/releases.md) · [Issues](issues/README.md)

Smalls evolves as we build RPG features. Its syntax and APIs can change.
Pin a revision for scripts and C++ builds.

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
