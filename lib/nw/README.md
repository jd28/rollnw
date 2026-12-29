# rollnw C++ library

Use `nw-core` to load Neverwinter Nights content, inspect objects and run
game rules. If you want to play or edit a module, start with the
[desktop client](../../tools/client/README.md).

## Choose a starting point

- [Start the kernel and load a module](docs/kernel.md)
- [Find a file in a module or hak](docs/resources.md)
- [Choose a file reader](docs/formats.md) or [build a GFF file](docs/serialization.md)
- [Load and release a creature](docs/objects.md)
- [Decode text and localized strings](docs/text.md)
- [Inspect NWScript](docs/script.md) or [write a Smalls script](smalls/docs/index.md)
- [Find the rules for a game profile](docs/rules.md)
- [Trace a model through the renderer](render/README.md)

## Build the library

From a Linux checkout with CMake, Ninja and a C++20 compiler, run the
following commands.

```sh
cmake --preset linux-dev
cmake --build build --target nw-core
```

[Other builds and test data](../../docs/build.md) · [Versioning and releases](../../docs/releases.md)
