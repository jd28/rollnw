# How much better can water look within the current frame budget?

The [water material](../lib/nw/render/docs/weather.md#water) on
`feature/water` uses the original mesh, filtered waves and a static
shore map in the existing water pass. Check the coast in The Awakening,
`pl_coastrd_002`, in motion as well as in stills.

## Reproduction cameras

| View | Camera position | Target | What to inspect |
| --- | --- | --- | --- |
| Tactical | 12,62,9 | 27,54,0 | Shoreline contact, variation between open and sheltered water |
| Bank | 23,55,5 | 30,50,0 | Diagonal trunk shadow at lower left, foam and reflected bank |
| Low | 12,62,2 | 27,54,0 | Reflections, horizon, repeated wave patterns |
| Near | 21,58,1.5 | 24,57,0 | Highlight shimmer, rain impacts, seams while panning |

For an inland channel use `pl_delta_001` at 33,56,4 looking at 47,70,0.
The coast had 93 planar water surfaces and the delta had 47. Both had
a single water level at Z = -1 m. A second water level in one area still
needs a representative scene. Check the open-water fallback there before
adding per-level data.

### Software Vulkan comparison, 2026-12-15

Linux Release, llvmpipe, 960 × 540, quality 1, area time 11 s, 16 ms
simulation steps, 8 warmup frames and 48 samples per run. Baseline
`b723569cd`. Values are median / p95 in milliseconds from the pass timers.
The clear cameras use the coast. Rain uses `rain:0.75` at the near camera.
The city view at 126,110,7 looking at 135,115,1 in `ms_4city` has
four water surfaces outside the view. It still allocates a 4 MiB
shore map. The dry control is `nr_hallow_005` at 12,4,6 looking at 15,15,0.
Neither view submits water indices. Hallow has no water records and
only the shared 64 KiB base wave upload was added during initialization.

| View | Water before | Water after | Scene before | Scene after |
| --- | ---: | ---: | ---: | ---: |
| Tactical | 0.479 / 1.915 | 0.686 / 1.216 | 34.469 / 41.363 | 34.000 / 40.399 |
| Low | 0.394 / 0.990 | 0.521 / 0.890 | 33.391 / 40.500 | 33.937 / 41.292 |
| Rain | 0.605 / 1.817 | 0.796 / 1.284 | 35.393 / 39.777 | 35.961 / 42.871 |
| City | — | — | 65.210 / 70.553 | 58.315 / 67.837 |
| Hallow | — | — | 22.200 / 26.652 | 21.641 / 25.663 |

Disabling water changed 63.4% of tactical pixels and 51.0% of low-view pixels.
The water geometry submitted in the tactical view went from
26,520 indices to 450 with the same 67 visible water records. In a separate
four-frame control using the new shader on both meshes, disabling subdivision
changed ten pixels by more than three values in any 8-bit RGB channel.
The coast uses 2.5 MiB for the 1024 × 640 field and the renderer uses
85.33 KiB for the mipped waves. There are no new render passes. The
default shader takes two wave samples and up to four shore samples
including the local distance. These measurements leave the physical GPU
budget open.

### Tree shadows on water

In the tactical view, compare the diagonal shadow with the reflection
directly below the tree. Only the shadow should disappear with
`--no-shadows`. The wave displacement and slope now move the existing
directional shadow sample. With shadows disabled the tactical captures
matched pixel for pixel against `04510afe2`.

With shadows enabled, the same 48-frame llvmpipe procedure gave the
following times in milliseconds. A trial with a second directional
lookup took 0.886 ms median for tactical water and was dropped.

| View | Water before | Water after | Scene before | Scene after |
| --- | ---: | ---: | ---: | ---: |
| Tactical | 0.621 / 1.304 | 0.661 / 2.306 | 38.094 / 44.989 | 39.701 / 47.640 |
| Bank | 0.571 / 0.909 | 0.709 / 1.094 | 33.981 / 39.207 | 34.361 / 39.292 |
| Delta | 0.542 / 0.942 | 0.573 / 1.155 | 25.954 / 28.019 | 26.617 / 48.689 |

## What should the water reflect when an area has a skybox?

The area loader preserves the NWN skybox ID. The renderer currently draws a
procedural sky and water samples its gradient with mean cloud cover. In The
Awakening, 600 of 609 areas store ID 0. Check ID 0 and custom catalog rows
against their actual assets before choosing how to layer a horizon, moving
clouds and fog. An authored panorama may already include clouds or a sun.

When skybox rendering lands, compare the visible horizon with the reflection
through a change in daylight and wind. Try sampling the same sky resource
for both. Count the added samples and texture memory. Keep the procedural
fallback for missing assets.

## Evidence for each change

Use the [area benchmark](../lib/nw/render/docs/weather.md#try-it) with the
same camera, resolution, quality, clock and simulation step on each revision.
Capture clear, strong wind and rain. Check a dry view with no water for
overhead. Keep tile joins aligned, rain impacts distinct from snow, and the
surface stable as the camera moves.

Compare matched runs on the same physical GPU. Record median and p95 GPU
milliseconds for water and total scene, extra passes, memory, and visible water
coverage. Aim to keep the current cost. Discuss measured tradeoffs before
adding work to the default path. Check a moving camera near an area edge
and watch for reflection popping at narrow piers. Terrain probes can miss
thin objects, and extending reflections to dynamic objects would require
different input data.
