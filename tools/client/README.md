# rollnw | client

Run `rollnw-client` to play or edit a Neverwinter Nights module. Choose a
mode in the launcher with the mouse or the number keys.

- **1. Play** — Choose **Local**, select a module or project, then click
  **Play**. [Movement, combat and conversations](docs/gameplay.md)
- **2. Build** — Choose **Import Module...** for a `.mod` file or
  **Open Project...** for an existing project. [Edit an area](docs/editing.md)
- **3. Direct** — Choose a module and click **Direct** to run a session
  as a Dungeon Master. [DM controls](docs/gameplay.md#dm-controls)

## Getting started

Install Neverwinter Nights: Enhanced Edition and the hak files your module
requires. If discovery fails, set `NWN_ROOT` to the game installation and
`NWN_HOME` to your NWN user directory. [Build the client from source](../../README.md#build).

## Common tasks

- [Join a running game](docs/gameplay.md#join-a-game)
- [Enlarge the interface or change shortcut keys](docs/settings.md)
- [Pick up items and manage inventory](docs/gameplay.md#inventory-and-loot)
- [Set up the quickbar or turn off auto-hide](docs/gameplay.md#item-quickbar)
- [Test an area with F9](docs/editing.md#play-preview)
- [Import a module from the command line](docs/editing.md#command-line-import)

## Videos

[Client overview](https://youtu.be/1zftndVT2Is) · [Area editing](https://youtu.be/PvT9pjiYuU0) · [Item interactions](https://youtu.be/EhH9qhWr8ok)

## Development

- [Generate playtests from source](docs/playtests.md)
- [Client entry point](client_application.cpp) and [document transactions](docs/transactions.md)
- [UI runtime](../ui/README.md), [renderer](../../lib/nw/render/README.md) and [server](../server/README.md)
