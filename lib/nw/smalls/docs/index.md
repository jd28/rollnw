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

## Next steps

- [Edit scripts in VS Code](../../../../tools/vscode-smalls/README.md) or [connect a language client](../../../../tools/smalls-lsp/README.md).
- [Read the language specification](spec.md) for syntax, types and functions.
- [Follow the profile loading order](profile-packages.md) to find the rules a game uses.
- [Generate configuration from NWN data](load-config.md#generated-snapshot-contract) with `smalls-datagen`.
- [Load shared configuration](load-config.md) or [work with live object properties](propset-architecture.md).
- [Review ownership and error handling](conventions.md) before changing the runtime.
