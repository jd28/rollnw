# mudl

Use `mudl` to inspect a 3D model, test animations or save a screenshot.
It uses the [same renderer](../../lib/nw/render/README.md) as the game client.

## Open a model

Run `mudl` to open the viewer. To load a specific model, pass a glTF file
or an NWN resource name. For example, with a [full NWN installation](../../docs/build.md#game-data),
run `mudl c_aribeth`.

From a [Linux renderer build](../../README.md#build), try the helmet
included in the repository.

```sh
./build-renderer/tools/mudl/mudl tests/test_data/renderer/DamagedHelmet/glTF-Binary/DamagedHelmet.glb
```

| Action | Mouse or keyboard |
| --- | --- |
| Rotate | Left drag or arrow keys |
| Zoom | Scroll wheel or Q and E |
| Fit the model in view | F |
| Pause or resume | P |
| Exit | Escape |

## Capture and inspect

With `mudl` on your path, try these commands from a terminal.

```sh
mudl stats c_aribeth
mudl screenshot c_aribeth ./portrait.png
mudl help
```

- [Full viewer controls](reference.md#viewer-controls)
- [Screenshots and turntables](reference.md#headless-capture) or [watch an animated example](readme-assets/c_aribeth-turntable.gif)
- [Spells and effects](reference.md#spells-and-vfx)
- [Particle previews](reference.md#particles)
- [Command reference and flags](reference.md)
