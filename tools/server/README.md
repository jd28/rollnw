# rollnw | server

We want people to build a world together, jump in and play it together, and
keep it running after the editor closes. `rollnw-server` is being built to make
that work, from a module on your own computer to a shared persistent world.

The editor protocol is our first step. It's one way of working with the server.
The server will grow into a full game server, running movement, combat, AI,
scripts, and world state for single-player and multiplayer.

The server opens native JSON projects. Import is the explicit conversion step
for legacy modules; installed HAK/base-game resources can still supply legacy
blueprints. Import has no legacy-output option.

## A shared project

The editing experience we're aiming for is like Google Docs for a game project.
You open a workspace and work on its areas, creatures, conversations, scripts,
and resources. Other people can join that workspace and work alongside you.
Everyone sees the same current project, with changes appearing as they're made.

The project is saved as you work. You can close it, come back later, or open
that hosted workspace from another computer and pick up where you left off.
There's no separate step to turn your accepted edits into the real project.
The editor should make it clear when changes are still saving or the connection
is interrupted. "Saved" means the server has stored them.

The server owns the whole workspace. Clients get the documents and assets they
need, while keeping their own selection, camera, and undo history. People
connected to the same workspace shouldn't need to pass module files around or
manually synchronize copies.

Working alone should feel like using a normal desktop editor. Opening a local
project starts its server in the background. Joining a hosted workspace connects
to the server that's already running. Ordinary local work shouldn't require
a terminal, connection settings, or an external account service.

Importing a module brings its content into an editable project. Exporting makes
a package from the project's current contents. Neither is a substitute for
saving the work you're doing. Version control and merging independently edited
local and remote workspaces remain separate questions for later.

## From editing to playing

Playtesting should be a natural part of working on the project. Start a game
from its current saved contents, play alone or invite collaborators, and keep
editing while that test runs. The test has its own game state: fighting an NPC
or picking up an item doesn't change the authored project or live characters.

That playtest should use the same game server that runs a finished module.
Local single-player, co-op, and dedicated hosting should all use that path.
A single-player module should be something friends can join. A dedicated host
should keep running independently of the people using the editor.

We want area instancing to be an ordinary part of building those games. Two
parties could enter separate copies of a dungeon, each with its own creatures
and state. For larger communities, a server group could host different modules
or more copies of the same module, share a character vault, and let players
move between them through portals.

Those are the goals. Instance costs, player capacity, and threading still need
to be measured; the [architecture plan](../../issues/rollnw-server-live-world-architecture.md#rollnw-server-live-world-architecture)
covers those details.

## Where we are

Server-authoritative workspace browsing, multi-client editing (scalar/text
properties, spatial/spawn transforms, terrain painting/erasing, Sound lists,
Appearance & Item Properties, Feats/Classes/Spells collections, Inventory &
Store containers/equipment, and Area/Blueprint lifecycle with topology patches),
durable SQLite journaling with crash recovery, personal undo/redo, and native
JSON checkpoints are implemented and verified on Linux CPU/headless network
tests across the single consolidated v1 protocol.

Open gates remaining: interactive graphical GPU/Wayland shell acceptance,
Windows runtime verification, and post-merge performance baselines
([performance baseline plan](../../issues/server-performance-baselines.md)).
See the [authoritative plan](../../issues/server-client-plan.md) for current
status and verification limits.

Headless 60 Hz gameplay simulation is also implemented behind `--mode live`
(up to 256 sessions) and `--mode preview` (up to 8 sessions): module bootstrap
(`populate_sim_runtime_from_module` registering areas, navmeshes/doors/triggers,
and authored creatures), automatic session-join actor binding and disconnect
cleanup, fixed-step tick clock, deterministic `DiceRng` and server-authoritative
combat/ability policy via selected-profile hooks, spatial index and batch Detour
navigation with live door tile rebuilds, binary `RNSC`/`RNSP`/`RNSE` gameplay
wire codecs (20 Hz unreliable spatial poses with bounded round-robin keyframe
refresh + reliable event/visibility lanes with `resync_required` snapshot
recovery), and gas-bounded Smalls scripts, trigger polygons, repeating effects,
and incremental GC. See the [simulation plan](../../issues/closed/server-simulation-plan.md)
and [serial capacity baselines](../../issues/server-simulation-baselines.md)
for details and measured limits.

## Try the current build

From the repository root, `rollnw` builds self-contained static Abseil and
Protobuf alongside vendored GNS (no first-party OpenSSL dependency) so
`rollnw-server`, `rollnw-client`, and `libGameNetworkingSockets` require no
system `libprotobuf` or `libabsl` runtime libraries (pass
`-DROLLNW_USE_SYSTEM_SERVER_DEPS=ON` to opt into system packages instead):

```sh
cmake -S . -B build-server -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DROLLNW_BUILD_SERVER=ON -DROLLNW_BUILD_RENDERER=OFF
cmake --build build-server
./build/tools/client/rollnw-client import /path/to/module.mod /path/to/project
./build-server/tools/server/rollnw-server --module /path/to/project --build
./build-server/tools/server/rollnw-server --module /path/to/project
./build-server/tools/server/rollnw-server --module /path/to/project --mode live --max-players 64 --seed 42
```

The standalone `--build` command bakes navigation for all profile clearance
classes and exits before networking. Live and preview launches check the
same [per-area files](../../issues/nav-native-baked-area-format.md) and
rebake changed inputs or missing and damaged files before simulation starts.

A native JSON project directory without `--config` enables full multi-client
authoring for up to eight editors. NWN resources need to be available through
installation discovery or `NWN_ROOT`; `--install` and `--user` let you set the
paths explicitly.

`--profile ROOT` selects an installed Smalls profile; the default is `nwn1`.
Standalone startup freezes that profile's declared shared rule catalogues after
module resources load and before publishing readiness. Invalid declarations stop
startup with a diagnostic. Authenticated clients that finish dependency loading
can discover catalogue access, install its manifest, and request granted pages
through the existing paced transfer.

This starts a local host at `127.0.0.1:5121`, accepts up to eight clients,
and prints a process-lifetime token. For local development, use
`--bypass-authentication` and connect with
`rollnw-client --connect 127.0.0.1:5121`. Opening a filesystem project in the
client starts and owns a local child server automatically.

See the [development reference](DEVELOPMENT.md) for connection files and limits.
