# Baked area navigation

Build a project with `rollnw-server --module <project-directory> --build`.
This command exits before opening a network connection. Live and preview
launches run the same incremental preparation before simulation starts.
Editor preview checks the selected area against its current geometry,
including unsaved edits. Legacy modules without a project use memory
for the same payloads.

## Build and invalidation

The builder writes one file per area with usable geometry under
`.rollnw/cache/navigation/`. The key is the exact input prefix of the file.
It includes tile dimensions, cell and rasterization parameters, the ordered
profile limits, transformed floor and obstacle geometry, per-triangle
walkability, dense obstacle owners and initial states, and door records.
NWN1 supplies five clearance rows. An unused material row, creature change,
light edit, script change or timestamp change does not alter this prefix.

The builder checks that prefix and the file receipt before projecting doors
or rasterizing tiles. A hit leaves the file untouched. A miss projects the
door approaches with all doors closed, then bakes each clearance row.
A same-directory rename publishes the complete file. Missing or corrupt
output gets replaced at build time. Tileless areas have an empty descriptor.
Invalid input dimensions, unsupported clearances and failed writes stop the
build. An empty tile within a class is legal.

## RNAV v1

The native little-endian format includes a version for the producer and a
Detour ABI tag for mesh version, reference width and polygon vertex limit.
Increment the producer version for changes to the format, door projection
or rasterization policy. This is local build output for a compatible engine.

- Arrays have unsigned 32-bit counts, packed float32 XYZ positions and
  unsigned 32-bit indices. Obstacle masks contain byte values zero or one.
- Each door stores an authored area ordinal and the first of three
  consecutive obstacle states (closed, open one, open two). Bounds,
  projected positions and valid-side bits follow the input prefix.
- Each clearance row stores width × height row-major tiles. A uint32 byte
  length precedes each pristine Detour payload. Zero marks an empty tile.
- A byte count and XXH3-128 receipt cover all preceding bytes. The receipt
  detects damage and does not authenticate content. Files over 1 GiB fail.

Activation checks the pinned revision and profile, resolves current door
handles and installs all classes together. A failed load does no Recast
work. A deferred area keeps its descriptor until a successful load.
The loader scans the file sequentially and copies each nonempty tile to
owned storage because Detour patches its links. It reconstructs spatial
ranges and polygon graphs. The area pins one immutable geometry source
because the worlds borrow it across moves for door tile updates. No actors,
paths, scratch buffers or process-specific handles are serialized.

## Measurements

Linux release build on a Ryzen AI 9 HX 370. The 16×16 area is Chapter 1
`map_m1q5a`. Larger cases repeat its terrain while retaining the original
32 doors and object set. Build and reuse are single observations. Load is
the median of 11 warm file reads including validation, geometry, all five
surfaces and polygon graphs. These timings exclude rendering and actor
instantiation.

| Tiles | File bytes | First bake | Unchanged check | Navigation load |
| --- | ---: | ---: | ---: | ---: |
| 16×16 | 2,464,708 | 1.29 s | 6.2 ms | 5.2 ms |
| 32×32 | 9,481,296 | 5.20 s | 16.4 ms | 17.4 ms |
| 64×64 | 37,586,636 | 21.07 s | 64.6 ms | 60.6 ms |

The 64×64 unchanged check spent 54.7 ms gathering inputs. Area activation
does not gather them again. The aggregate startup cost still includes
input checks across every area, even when most loads are deferred.
