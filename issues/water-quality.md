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

### Ship and shoreline foam, 2026-12-16

In The Awakening's `pl_piratship_001`, use `rain:1` and look from 16,30,5
toward 21.4,39,0 for the hull, or from 23,33,5.9 toward 23.8,41,1.2 for
the deck. Check that broken crests move with the swell and the wash
separates from the hull as it recedes. At `clear`, check that the same
view has no offshore whitecaps. The shore field covers the static hulls
on these tiles. Moving boats do not generate wakes.

Median and p95 water pass times in milliseconds against `68c58f03b`.
Linux software Vulkan, 960 × 540, quality 1, area time 11.25 s, 40 ms
steps, eight warmup frames and 48 samples per run. Two alternating
before/after pairs gave 96 samples per view for each shader.

| View | Before | After | Water draws in both |
| --- | ---: | ---: | ---: |
| Hull in rain | 0.304 / 0.438 | 0.320 / 0.442 | 25 |
| Tactical coast, clear | 0.392 / 0.462 | 0.392 / 0.455 | 67 |
| Near coast, `rain:0.9` | 0.380 / 0.456 | 0.379 / 0.439 | 62 |

No draws dropped. These runs do not measure physical GPU cost. The four
quadrants of a test copy of the Blackwell basin used blood, slime and
both lava styles. The captures matched pixel for pixel at `rain:0.8`.

#### Fading foam behind the crest

For the hull camera above, compare six 736 × 422 captures at `rain:1`
with 5, 12, 19, 26, 33 and 40 warmup frames and three measured frames
at 40 ms per step. Look for thin patches behind the crest with gaps
of open water. A second continuous stripe was a problem in the first
prototype. The quarter-second approximation left gaps in all six views.

Median and p95 water pass times in milliseconds against `97f49c7b1`,
using the same software Vulkan timing procedure as above.

| View | Before | With trail | Water draws in both |
| --- | ---: | ---: | ---: |
| Hull in rain | 0.325 / 0.416 | 0.323 / 0.404 | 25 |
| Tactical coast, clear | 0.351 / 0.436 | 0.382 / 0.465 | 67 |
| Near coast, `rain:0.9` | 0.367 / 0.471 | 0.401 / 0.472 | 62 |

No dropped draws or validation errors. The clear hull and coast, quality
0 hull in rain and four non-water liquid quadrants matched pixel for
pixel. Check motion and timing on a physical GPU before drawing conclusions
about frame cost.

### Blackwell fountain, 2026-12-16

In `ms_4city`, look from 82,92,6 toward 82,80,2 or from 80,80.1,15
toward 80,80,0. A stain on the floor of the basin used to appear as a dry
patch left of the statue. On tile `tcn01_r14_01` the floor is at −0.60 m,
the decal at −0.59 m and the water at −0.30 m in tile space. Drawing the
transparent decal last covered the water because the water pass blends
without writing depth.

The area renderer now draws fully submerged tile details before water.
It compares primitive bounds within the same static tile. Details that
touch the surface or extend outside the water bounds keep their original
order. This check does not resolve crossing triangles or underwater cameras.

Linux software Vulkan at 960 × 600, clear weather, area time 11.25 s,
12 warmup frames and three samples at 40 ms per step. The street view
changed only inside the patch, with 5,877 draws and zero drops in both
captures. At `rain:0.65` the changes occupied the same rectangle. Both
water-off views, the city view facing away from the fountain and the
tactical coastline matched pixel for pixel.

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

### Liquid material comparison, 2026-12-15

A copy of `pl_slimelakes` without the 12 decorative overlays, from 45,25,16
toward 27,38,0. Linux Release on software Vulkan at 960 × 540, area time 11,
16 ms steps, 8 warmup frames, 30 measured frames. Same executable, varying
only the shader and the selected 13 tiles. All three submitted 32 water
records. The two ordinary water screenshots had identical SHA-256 hashes.

| Material | Water median / p95 (ms) | Scene median / p95 (ms) |
| --- | --- | --- |
| Original shader at `6f702a5da` | 0.843 / 1.119 | 32.049 / 37.891 |
| Water, no override | 0.879 / 1.274 | 31.721 / 39.527 |
| Slime on one lake | 0.903 / 1.368 | 33.810 / 38.401 |

These are single runs. CPU contention during a separate concurrent build
pushed the slime pass median to 3.094 ms. Repeat on a physical GPU before
drawing conclusions about frame cost.

### Magma Core, 2026-12-15

In copies of `ms_wp_004`, select both sides of the bridge. The two
selections cover 22 and 53 tiles, with five shared. Applying the same
material to all 70 removes the straight edge beneath the crossing.
Compare from 86,58,11 toward 84,69,-1 at area time 11. Both presets
submitted 32 water records. The imported tiles submitted none.

One Linux software Vulkan run per material at 1280 × 720, 16 ms steps,
12 warmup frames and 45 measured frames.

| Material | Water median / p95 (ms) | Scene median / p95 (ms) |
| --- | --- | --- |
| Imported tiles | 0.114 / 0.431 | 24.748 / 29.755 |
| Crusted lava | 0.377 / 0.715 | 23.815 / 27.573 |
| Flowing lava | 0.281 / 0.640 | 23.617 / 26.437 |

### Lava light on nearby surfaces, 2026-12-15

Repeat the bridge view above using Flowing lava. Three paired runs of
45 measured frames on Linux software Vulkan gave the following results.
The extra time showed up mainly in the opaque pass.

| Light from lava | Scene medians by run (ms) | Area lights | Forward+ lights | Peak lights per cluster |
| --- | --- | ---: | ---: | ---: |
| Off | 22.735, 19.544, 19.991 | 414 | 31 | 14 |
| On | 26.916, 25.638, 26.171 | 484 | 78 | 23 |

Both used four shadow slots. The bridge, character and wide views had
zero reported cluster overflows. The unstyled area matched pixel for pixel.
For the character view, put a temporary creature at 85.35,72.65,0 and
look from 86.55,69,3.62 toward 85.35,72.65,0.8. Compare the default
glow against a blue tint and black. Black brought the Forward+ count
back from 81 to the original 37 without changing the tile light indices.

An experimental side-plane test reduced bridge cluster references from
24,085 to 17,365. The median of three scene medians changed from 26.171
to 26.145 ms, so the shared culling code was left alone.

### Magma Core on Radeon 890M, 2026-12-15

Linux Release, RADV 26.2.7. Repeat the bridge view at 60° FOV with
16 ms steps, 60 warmup frames and 180 measured frames per run. The
flowing rows pool two runs per setting, reversing the order the second
time. Other rows use one run each. The imported tiles bypass the liquid
pass. Times are median / p95 GPU milliseconds from the area benchmark.

| Viewport | Material | Liquid pass | Scene |
| --- | --- | ---: | ---: |
| 2589 × 1855 | Imported tiles | — | 2.791 / 2.873 |
| 2589 × 1855 | Flowing, light off | 0.362 / 0.406 | 2.530 / 2.621 |
| 2589 × 1855 | Flowing, light on | 0.404 / 0.441 | 4.114 / 4.257 |
| 2589 × 1855 | Crusted, light on | 0.883 / 0.982 | 4.545 / 4.696 |
| 1280 × 720 | Imported tiles | — | 1.226 / 1.283 |
| 1280 × 720 | Flowing, light off | 0.096 / 0.107 | 1.124 / 1.168 |
| 1280 × 720 | Flowing, light on | 0.096 / 0.103 | 1.550 / 1.616 |
| 1280 × 720 | Crusted, light on | 0.187 / 0.195 | 1.581 / 1.636 |

At the larger resolution the 70 lava lights added 1.58 ms to the median
scene time. The opaque pass went from 1.659 to 3.241 ms. At 720p the
median scene cost of the lights was 0.43 ms.

In a separate uncapped editor run, the 2589 × 1855 bridge viewport with
flowing lava and lighting averaged 136.6 FPS over 2,732 frames after a
three-second warmup. The p95 frame interval was 11.02 ms including the UI.
Across 7,944 frames including camera changes, no light clusters overflowed.
Check whether the glow distracts from characters during an encounter
before changing its intensity.

## When should material selection go below tile granularity?

In The Awakening, the central walkway in `ms_pof_5` separates four visible
pools. The two front pools each select 15 tiles. Cells 45, 58 and 71 have
liquid on both sides of the walkway. An edit can extend across the walkway
within those cells. Compare a different material on each side before deciding
whether a sub-tile mask is worth the extra sampling, save data and editing
complexity. The same limitation applies to a bridge across a river. Existing
decorative overlays are preserved and can still cover a styled surface.

The selection query rasterizes the cached liquid triangle prefix at the
hit height (8 cm tolerance) and subtracts non-fading terrain above it.
Cardinal flood fill returns sorted, unique row-major cell indices. Each click
and commit uses at most 1024 × 1024 samples, up to 64 per tile axis. That is
up to 4 MiB of RGBA scratch plus one queue index per reached sample and a
byte per tile. No flood runs on hover, on color drag or in the render loop.
Time the click separately from the frame. A narrow channel can disappear
below that sample spacing.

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
