# Smalls

Smalls is rollnw's scripting language for RPGs. Its design follows the
needs of game authors. For example, the
[patrol quest](../../../../tests/gameplay/patrol.smalls) tracks wolf kills
for the whole group but checks each character's inventory separately
when they report to the scout.

**Syntax, language features and script APIs can change** as new encounters,
combat rules and tools expose gaps in the language. Pin the rollnw revision
your project uses. When upgrading, check your scripts and replay the
affected encounters.

## Run your first script

Create an `examples` folder in a source checkout. Save the following as
`examples/hello.smalls`.

```smalls
fn main() {
    print("Hello from Smalls");
}
```

From the repository root on Linux, build the command-line tool, check
the script, then run it.

```sh
cmake --preset linux-dev
cmake --build build --target smalls
./build/tools/smalls/smalls check --scripts lib/nw/smalls/scripts -I examples hello
./build/tools/smalls/smalls run --scripts lib/nw/smalls/scripts -I examples hello
```

Look for `Module 'hello' compiled successfully` and then `Hello from Smalls`.
The final argument is the module name without `.smalls`. The `-I` option
locates your file. If `print` is unknown, check the `--scripts` path to the
standard library.

## Run code later in a live world

Use `core.time.delay_ticks` in a gameplay script. At 60 ticks per second,
this example prints the target's name a second later if it still exists.

```smalls
import core.object as Obj;
import core.time as Time;

fn announce_later(target: object): bool {
    return Time.delay_ticks(60, fn() {
        if (Obj.is_valid(target)) { println(Obj.get_name(target)); }
    });
}
```

The call returns immediately. A delay of zero runs on the next tick.
Pausing freezes the countdown. Callbacks due together run in the order
scheduled, subject to the world's script budget.

Capture individual fields or object handles. The call returns `false`
for direct captures of stack-backed structs or borrowed property records,
a missing callback, a negative or overflowing delay, a full queue or a
call outside a running simulation.

Stopping F9 clears its own queue. Restoring a checkpoint clears that
world's queue. Unloading compiled scripts clears every queue in the VM.

## Play a visual once

Use `core.visual.play_visual` for a projectile or a flash. This example uses
the NWN1 profile's blue impact at the target's position.

```smalls
import core.visual as Visual;
import nwn1.visual_effects as Vfx;

fn flash(target: object): bool {
    return Visual.play_visual(target, target, Vfx.impact_magic_blue, 0);
}
```

For a projectile, pass the caster first and the flight time in ticks last.
The call queues presentation only. Schedule damage separately with
`delay_ticks` so missing art never changes the result of a spell.

The target must be a creature. Zero ticks ignores the source. A flight
of 1–65,535 ticks requires two creatures in the same area. The call returns
`false` for invalid inputs, a negative visual ID, a full queue or a call
outside a simulation. The client's [profile](../scripts/nwn1/visual_effects.smalls)
chooses the model and attachment for each ID.

## Next steps

- [Edit scripts in VS Code](../../../../tools/vscode-smalls/README.md) or [connect a language client](../../../../tools/smalls-lsp/README.md).
- [Read the language specification](spec.md) for syntax, types and functions.
- [Follow the profile loading order](profile-packages.md) to find the rules a game uses.
- [Generate configuration from NWN data](load-config.md#generated-snapshot-contract) with `smalls-datagen`.
- [Load shared configuration](load-config.md) or [work with live object properties](propset-architecture.md).
- [Review ownership and error handling](conventions.md) before changing the runtime.
