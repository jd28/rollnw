# Delayed Smalls commands in a live world

Implemented in Smalls and the simulation · 2026-12-29

Use the same live simulation for one player and for a persistent world.
A script can run code later in that world. The callback expires with the
world. A module decides which facts should survive a restart.

| Example | On restart |
| --- | --- |
| Magic Missile in flight | Discard it like a pending combat swing. Apply no late hit. |
| Completed quest | A module that records progress can restore the milestone. |
| Shop that reopens at dawn | Restore the shop state and opening time. Current scripts can schedule a fresh callback. |

## Script contract

[`core.time.delay_ticks(ticks: int, callback: fn()): bool`](../lib/nw/smalls/scripts/core/time.smalls)
queues a single call in the current simulation. See the
[scripting example](../lib/nw/smalls/docs/index.md#run-code-later-in-a-live-world).

- A positive delay counts simulation ticks. Zero means next tick, even
  inside a callback. Pause freezes the clock. Equal deadlines run in
  insertion order.
- Scheduling returns `false` outside a simulation, for a negative delay,
  an overflowing deadline or sequence, an invalid callback, a full queue,
  or a direct capture of a frame-local value struct or borrowed propset.
  Copy the field you need. A nested closure that later reads an expired
  borrow fails at execution.
- Captures share mutable locals. Validate object handles at execution.
  A player leaving the world does not cancel a released spell.
- [`dispatch_delayed_commands`](../lib/nw/server/sim_runtime.cpp) runs
  before damage and death checks. Callbacks and the hooks that follow share one
  [script budget](../lib/nw/server/sim_scripts.hpp#L49).
  The defaults are 50,000 gas per call and 500,000 per tick. Unstarted
  callbacks stay queued when the budget runs out. Hooks that exceed the
  remaining budget can be skipped. A callback that fails or exceeds its
  allowance is logged and released. Retrying could duplicate side effects.

In the [NWN1 ability script](../lib/nw/smalls/scripts/nwn1/ability.smalls),
`resolve_use` describes the volley. A preview query can run the handler
without launching anything. At release, `execute_ability_impact` calls
`_release_volleys` to schedule the hits. A rejected launch preserves the
prepared use.

## Lifetime and reload

Each [`SimWorld`](../lib/nw/server/sim_world.hpp) owns a
[queue](../lib/nw/smalls/DelayedCommands.hpp) on the simulation thread.
Each entry holds a 64-bit deadline, a 64-bit sequence and a 32-bit
[root slot](../lib/nw/smalls/runtime.cpp#L2846). Dispatch removes each
due entry before calling Smalls and keeps its root until the call returns.
Exiting F9 releases only that preview's roots.

The VM borrows stable queue addresses so it can release all pending work
before shutdown or [any bytecode eviction](../lib/nw/smalls/runtime.cpp#L2387).
This includes work from other modules in the same VM. A
[closure](../lib/nw/smalls/runtime.hpp#L282) can capture closures that
reference other compiled modules. An edit or failed lookup that evicts
no bytecode leaves the queues intact.

## Persistence boundary

The [live checkpoint format](../lib/nw/server/sim_checkpoints.hpp#L105)
is unchanged. Capturing a checkpoint or rejecting a restore leaves callbacks
running. A successful restore discards pending work. Checkpoints omit VM
frames, closures and captured locals.

For module-defined persistence, start with existing player
[entry](../lib/nw/server/sim_runtime.cpp#L1453) and
[departure](../lib/nw/server/sim_runtime.cpp#L1521) hooks. Write important
changes when they happen since a crash can skip departure. Use stable
world and character identities. Let the module version its own records.
Storage and identity are separate work from scheduling.

One lifecycle gap matters before offering a world-ready hook.
[Bootstrap queues module load](../lib/nw/server/sim_runtime.cpp#L1015),
then [checkpoint restore clears pending events](../lib/nw/server/sim_checkpoints.cpp#L1453).
Ensure initialization runs once after fresh startup or successful recovery
and before players enter. Keep preview writes isolated from live records.

## Cost and checks

ASSUMPTION: Most ticks have no due work and 4,096 pending calls suffice
per world — this sets the provisional queue limit. Measure gameplay queue
depth and capture sizes when integrating spells.

The [Watch recruit's Magic Missile](server-ability-use-pipeline.md#magic-missile-release-and-impact)
schedules three callbacks at release. The second launch and the two hits
share the volley data. A five-missile cast uses nine callbacks.

The [server loop](../tools/server/main.cpp#L630) exposes each tick in a
catch-up batch. An idle tick checks the heap head. Push and pop visit
O(log n) entries. Scheduling also checks each direct capture. The queue
uses 24 bytes per entry on Linux x86-64 and retains the reachable VM
objects until release. The limit bounds entries, so a captured array can
still retain substantial memory.

In one Linux x86-64 [stress test](../tests/server_sim_milestone3.cpp#L499)
with `-O0 -DNDEBUG` and other suites running, 4,096 callbacks sharing one
integer took 4,539 µs to dispatch. The VM heap shrank by 368,730 bytes
after release and collection. This excludes queue storage, root tables
and native vector allocations.

Regression coverage includes [scheduling and budgets](../tests/server_sim_milestone3.cpp#L281),
[GC and mutable captures](../tests/smalls_gc.cpp#L578),
[disconnect](../tests/gameplay_events_dialog.cpp#L562),
[F9 teardown](../tests/rollnw_client_preview.cpp#L1117) and
[checkpoint restore](../tests/server_sim_checkpoints.cpp#L387).
