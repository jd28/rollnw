# How much better can water look within the current frame budget?

Use a dedicated follow-up branch. Start with the coast in The Awakening,
`pl_coastrd_002`. From the tactical camera the cliff meets the water in a
hard line. Low over the surface, repeated wave bands stand out and the land
has no reflection. Test these views in motion as well as in stills.

## First comparisons

| View | Camera position | Target | What to inspect |
| --- | --- | --- | --- |
| Tactical | 12,62,9 | 27,54,0 | Shoreline contact, variation between open and sheltered water |
| Low | 12,62,2 | 27,54,0 | Reflections, horizon, repeated wave patterns |
| Near | 21,58,1.5 | 24,57,0 | Highlight shimmer, rain impacts, seams while panning |

1. Start with the existing single pass. Compare the current wave bands with
   less regular slopes and broader highlights at a distance. Trade out work
   in the current wave and glint calculations. Check temporal stability while
   zooming between the tactical and near cameras.
2. Test where the water actually meets land. Some NWN tiles have no bottom
   mesh. Inspect available geometry before choosing how to get depth or
   distance to the bank. Try shallows and localized foam on a rocky coast
   and a calm inland bank. Keep opaque deep water where depth is unknown.
3. Compare a reflection of the nearby cliffs against today's sky and lights.
   The water pass has no sampled scene color or depth. Price any new render
   targets, copies, synchronization and off-screen fallback separately.
   A single extra 1920 × 1080 RGBA8 image is about 7.9 MiB before alignment.
   A reflected scene would also incur culling and draw costs.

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
adding work to the default path. The existing 30-frame software Vulkan
comparison at 960 × 540 on the tactical view measured a median water interval
of 1.09 ms before and 1.06 ms after the first weather material change.
Those llvmpipe measurements leave the hardware budget open.
