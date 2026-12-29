# Server development

[Choose a server mode](README.md) · [Connect an editor](#build-and-run) · [Configure access](#configured-read-only-admission) · [Run a simulation](#simulation-mode) · [Save a live checkpoint](#live-checkpoints)

## Build and run

To build just the server on Linux, run these commands in a checkout
with CMake, Ninja and a C++20 compiler.

```sh
cmake -S . -B build-server -G Ninja -DCMAKE_BUILD_TYPE=Release -DROLLNW_BUILD_SERVER=ON
cmake --build build-server --target rollnw-server
./build-server/tools/server/rollnw-server --help
```

The [desktop build](../../docs/build.md) also builds the server. Examples
below use a build directory named `build`. Substitute your actual directory.

GameNetworkingSockets, Abseil and Protobuf are bundled and built statically
by default. Set `ROLLNW_USE_SYSTEM_SERVER_DEPS=ON` to use system Protobuf.
Use `--profile` to choose the [Smalls profile](../../lib/nw/smalls/docs/profile-packages.md).
The default is `nwn1`.
The headless server discovers packaged Smalls scripts beside its executable or
accepts `--stdlib PATH`. NWN paths can be explicit with `--install` and `--user`.

To prepare navigation without starting a host, run
`rollnw-server --module ./example-project --build`. Live and preview
sessions reuse completed areas and rebuild missing or changed data.

### Connect editors on one computer

For local testing, start the editor host with the project path.

```sh
./build/tools/server/rollnw-server --module ./example-project --bypass-authentication
```

In another terminal, start a client. Repeat for additional editors.

```sh
./build/tools/client/rollnw-client --connect 127.0.0.1:5121
```

Open Project, Recent Projects and `--module` own a child server. Endpoint opens
attach to an existing server. Disconnect/close stops only an owned child.
`workspace.connect` and `workspace.disconnect` are ordinary shell commands.
Nothing selects or opens a document on connection.

Without the explicit local authentication bypass, the server prints a temporary
client token. A client connection file accepts `port` and `token` fields:

```json
{"version":1,"port":5121,"token":"<64 lowercase hexadecimal characters>"}
```

Pass that file to `--connect` or `workspace.connect`. Credentials are not saved
in recents. This is loopback development access, not verified remote identity.
`--identity` can print the existing keypair fingerprint; proof/trust is deferred.

## Startup and resource protocol

The existing GNS greeting authenticates first. The first application response
is the shared ordered HAK/custom-TLK declaration. Clients validate dependencies
using existing resource and string loaders. Missing/invalid local dependencies
stop startup visibly; they are never downloaded. Resource requests require the
matching dependency acknowledgement.

Browser protocol v1 uses bounded JSON messages over the existing transport:
`browse_ready`, `browse_catalog_request`, `browse_catalog`,
`browse_resources_request`, `browse_chunks`. Incarnation, catalog generation and
request sequence are canonical decimal strings. Numeric IDs index the immutable
catalog; requests never contain filesystem paths. Catalog pages contain at most
24 rows; resource batches at most four IDs/offsets. A reply carries at most
24 KiB of raw chunk data total, hex encoded within the 64 KiB transport limit.
The client keeps one batch outstanding, pacing within 256 KiB transport queues.
Resources are limited to 256 MiB each and catalogs to 100,000 rows. Invalid
identity, offset, order, length, path or generation rejects. Server source files
changed since catalog construction reject; restart creates a new incarnation.

The client stages ordered chunks outside the resource mount and atomically
publishes only complete files. It fetches runtime support assets before using
resource-dependent services, then selected data. Areas and standalone blueprints
use server projections; remaining document types use selected resource bytes.
Gameplay scripts (`nss`, `ncs`, `ndb`), journals and character files are selected
documents, not startup assets. UI/runtime Smalls packages remain support assets.
The existing module resource slot preserves override/HAK precedence. No renderer
or synchronous resource lookup waits on network I/O.

## Cache and presentation

Session directories use `$XDG_CACHE_HOME/rollnw/client` or
`~/.cache/rollnw/client` on Linux, `%LOCALAPPDATA%/rollnw/client/cache` on Windows,
and `~/Library/Caches/rollnw/client` on macOS. Resources, incomplete transfers and
minimaps have separate directories. There is no cross-session reuse. Release UI,
renderer and kernel consumers before removing a session directory.

The browser is built from the complete in-memory server catalog, never a partial
cache scan. Compact area tile records feed the existing local CPU compositor;
visible thumbnails are requested first. Ordinary tabs, workbench sections,
filters, selection and shell commands remain available. Authored command effects,
arbitrary script commands and direct native commits reject in read-only mode.

## Verification

`rollnw_browser_test` tests catalog/chunk validation, large transfers, atomic
publication, cache failure/isolation and command effects. `rollnw_browser_probe`
uses the actual client adapter in an independent process.
`tests/server_browser_processes.py` starts a server and two probes, verifies
source hashes, independent cache cleanup and attached-server survival. Only the
server receives the project path. The consolidated plan records graphical,
dependency, rendering and platform evidence; a handshake alone is not acceptance.

The former equipment/world protocol and EntityId tables are retired. Ordinary
inventory and gameplay equipment remain native engine functionality. Server view
identity uses full ObjectHandles with explicit common scope grants.

## Configured read-only admission

A module host may use `--config host.json` with version 3 and 1..8 distinct,
nonzero tokens. Each token admits one concurrent reader of this module:

```json
{"version":3,"tokens":["<64 hexadecimal characters>"]}
```

Alternatively, version 3 selects broker admission:

```json
{"version":3,"broker":{"port":5120,"token":"<member credential>"},"session_capacity":8}
```

Both modes use the same dependency-first read-only catalog/view startup and
support `--port auto`. They do not instantiate a configured actor. Readiness for
a brokered host waits for successful member registration. Old actor/session
configurations reject; their permissions are never widened implicitly.

Start a loopback broker with `--broker --config broker.json`. Broker config v2
contains `players` and `instances` arrays of `{id, token}`, and `grants` containing
only `{player, instance}` indices into those arrays. Membership permits session
admission; it conveys no object identity or editing permission. Broker wire v3
rejects old redeemed actor/permission fields. Tickets retain expiry, single-attempt
redemption, incarnation binding and duplicate-player rejection. Disconnecting the
broker revokes its connected sessions. This remains development admission, not
verified remote access, character ownership or a gameplay simulation.

## Simulation mode

Pass `--mode live` (1..256 sessions) or `--mode preview` (1..8 sessions) with
optional `--max-players N` (standalone) and `--seed UINT64` (deterministic
`DiceRng`) to run the 60 Hz fixed-step gameplay runtime instead of workspace
authoring. Gameplay traffic uses binary codecs `RNSC` (client commands), `RNSP`
(20 Hz unreliable AOI spatial updates), and `RNSE` (reliable gameplay events)
over the existing GNS transport. Contract and loopback coverage lives in
`tests/server_simulation.cpp`, `tests/server_navigation.cpp`,
`tests/server_sim_runtime.cpp`, `tests/server_sim_milestone3.cpp`, and
`tests/server_sim_loopback.cpp`; see [server-simulation-plan.md](../../issues/closed/server-simulation-plan.md)
and [server-simulation-baselines.md](../../issues/server-simulation-baselines.md).

### Live checkpoints

For a live game, add `--checkpoint-dir ./checkpoints` to periodically write
`live_checkpoint.rnlc`. The default interval is 60 seconds. Set
`--checkpoint-interval-sec` to a whole number from 1 to 86400 to change it.

Restart the same module in live mode with
`--resume-checkpoint ./checkpoints/live_checkpoint.rnlc` to load the file.
Include `--checkpoint-dir` again to continue saving. These options apply
to live games only. The editor has a separate workspace journal.

### Player death and respawn

The simulation sends the module's `on_player_death` event on the transition
to zero HP. Waiting requires no command. A living pose from the server ends
the wait, including an in-place revival by a DM or script.

The **Respawn** button sends `RNSC` v1 command 22 for the session's own dead
avatar with all other fields at their defaults. The server runs the module's
`on_spawnbtndn` script synchronously before moving the avatar. Both hooks
receive the module and player in that order.

A bare resource reference selects the Smalls module's default entry point
when that module exists. An empty field or a bare reference with no Smalls
module uses the active profile's `on_player_death` or `on_spawn_button_down`
function. This also covers imported modules with legacy resource references.
The default profile logs each event and allows the usual respawn. An explicit
`module:function` binding takes precedence even if the function is missing.

Return `true` to use the module entry point, a `vec3` to request a position
in the entry area, or `false` to decline. A missing configured function,
script error or failed placement rejects the request. The server checks the
landing for a living creature before restoring full HP. The same character,
equipment and journal remain in the running world.
