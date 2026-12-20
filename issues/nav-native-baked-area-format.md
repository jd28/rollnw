# Baked area navigation

Import bakes the converted project before reporting success. Reimporting
reuses the same caches. To prepare an existing project separately, run `rollnw-server --module <project-directory> --build`.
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
build. A legacy tile with no WOK or model contributes no floor and produces
a warning. The build rejects unresolved areas with no remaining geometry,
invalid tile IDs and malformed models. Editor placement requires complete
geometry. An empty tile within a class is legal.

The calling thread gathers resources and checks the cache. Only misses go
into the work queue. A batch holds up to 16 areas per worker and 32 MiB of
serialized input prefixes. A larger individual area runs alone. These limits
bound staging, while geometry arrays and Recast scratch use additional memory.
One miss runs on the caller. Multiple misses share up to 16 threads including
the caller, capped at the reported hardware concurrency.

Workers take the largest tile grids first. Each owns the geometry, door
projection and clearance meshes for one area. They publish independently
and update the progress counts after each successful write. The caller
waits for the batch and reports the first failure in module order.
A retry can use any completed file, even if another area failed.

For a local launch, the child atomically replaces `ready.json.nav` beside
the readiness file. Import uses `.rollnw/cache/navigation/import.progress`
and removes it on completion. Each contains one line of three decimal counts
in order, completed areas, total areas and newly baked areas. Counts include
cache hits and tileless areas in the completed total. The launcher reads
at most 64 bytes. Only advancing valid counts renew the two-minute startup
deadline. Only `ready.json` indicates that the server is listening.

## RNAV v2

The native little-endian format includes a version for the producer and a
Detour ABI tag for mesh version, reference width and polygon vertex limit.
Increment the producer version for changes to the format, door projection
or rasterization policy. This is local build output for a compatible engine.

- Arrays have unsigned 32-bit counts, packed float32 XYZ positions and
  unsigned 32-bit indices. Obstacle masks contain byte values zero or one.
- Each door stores an authored area ordinal and the first of three
  consecutive obstacle states (closed, open one, open two). Bounds,
  projected positions and valid-side bits follow the input prefix.
- Each clearance section starts with a uint32 byte length. For each tile
  touched by any obstacle state, in row-major order, it stores a counted
  list of increasing terrain triangle indices. The obstacle range table
  determines which tiles have lists, including inactive door states.
- The section ends with width × height row-major Detour tiles. Each tile
  has a uint32 byte length. Zero marks an empty tile. Nonempty payloads
  include the polygon links computed by installing the entire mesh once
  at bake time. No process pointers are written.
- A byte count and XXH3-128 receipt cover all preceding bytes. The receipt
  detects damage and does not authenticate content. Files over 1 GiB fail.

Activation checks the pinned revision and profile, resolves current door
handles and installs all classes together. A failed load does no Recast
work. A deferred area keeps its descriptor until a successful load.
The version change invalidates v1 files once. The loader maps the published
file read-only on POSIX and uses a buffered read on Windows. Mappings live
until all jobs finish. A producer must replace files by rename and never
truncate a published file in place. At 128 tiles and above, independent
clearance sections load concurrently. The calling thread participates in
a bounded worker pool, which persists for that thread's lifetime.

Every mesh starts empty with the baked capacity and insertion order, so
Detour's initial tile slots and salts reproduce the same polygon references.
The loader checks the tile layout, active link chains, free suffix and
target references before publishing any surface. The rollnw overload of
Detour's `addTile` restores those links. Ordinary insertions and live door
updates use the normal Detour link search. Each world owns writable tile
copies and its own search graph. All worlds share one immutable geometry
source for obstacle changes. No actor state or paths are cached.

## Live play

WASD sends a movement axis and ground clicks send a destination. The
server resolves movement on the actor's clearance surface and replicates
poses. Remote clients never need an RNAV file. Toolset preview runs a
simulation locally and reads the same format. Both clients use local tile
geometry for camera collision. They only need welded triangle adjacency
for the boundary extrusion fallback.

## Measurements

### Cold module builds

A Linux Release build of The Awakening on a Ryzen AI 9 HX 370 processed
604 areas with 48,471 tiles. The median area contained 64 tiles and the
largest contained 512. Each cold run started with an empty navigation cache.
Times measure the navigation stage of `rollnw-server --build`. Peak resident
memory covers the whole process, including the loaded module.

| Threads including caller | Maximum queued areas | Cold bake | Peak memory |
| ---: | ---: | ---: | ---: |
| 1 (serial baseline) | 1 | 225.6 s | 348 MiB |
| 12 | 48 | 39.2 s | 435 MiB |
| 16 | 64 | 33.0 s | 457 MiB |
| 16 | 128 | 27.2 s | 478 MiB |
| 16 | 256 | 24.0–25.4 s | 505–509 MiB |

The last row covers three runs. Other rows are single observations.
All 604 files matched the serial baseline byte for byte in every run.
Larger batches reduced idle time between dispatches. The final build used
more aggregate CPU time to reduce wall time. Alternating three unchanged
builds of each version gave median navigation checks of 628 ms before and
618 ms after. All six checks reused all files.

### Individual areas

Linux Release build on a Ryzen AI 9 HX 370. The 16×16 area is Chapter 1
`map_m1q5a`. Larger cases repeat its terrain while retaining the original
32 doors and object set. Navigation activation includes file access,
validation, geometry, all five surfaces and polygon graphs. These figures
exclude rendering, actor creation and network latency.

| Tiles | v2 bytes | First bake | Unchanged check | First activation | Warm v1 | Warm v2 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 16×16 | 2,810,500 | 1.35 s | 3.5 ms | 1.9 ms | 5.2 ms | 0.86 ms |
| 32×32 | 9,836,060 | 6.06 s | 5.1 ms | 4.4 ms | 17.4 ms | 3.63 ms |
| 64×64 | 37,941,400 | 21.31 s | 11.6 ms | 19.2 ms | 60.6 ms | 13.38 ms |

Bake times are single observations. The v1 baseline used 11 warm loads.
For v2, each of three fresh processes checked the existing cache twice,
then loaded it 11 times, releasing the previous area between loads.
The table gives medians across processes for the second check, first load
and 11-load median. The checks warm the OS file cache. First activation
still includes worker startup and initial allocations.

The 64×64 v1 profile spent about 27 ms binning terrain and 14 ms connecting
tiles. The new file adds 354,764 bytes on that map. An unchanged check
skips the unused edge weld but still gathers normalized geometry for all
areas. Checking 113 Chapter 1 areas took 60–63 ms over four passes with no
rebakes. All 565 surfaces matched fresh builds across 293,010 debug
triangles. A door toggle succeeded in all 111 areas with doors.

### Client camera collision

The client builds a separate Jolt query world on area entry. Obscuring WOK
surfaces use one copy of each wall because camera queries hit both faces.
The camera uses Jolt's faster tree builder for query-only worlds. These
medians cover 11 setups from the same terrain snapshots, excluding graphics.

| Tiles | Previous camera setup | New camera setup |
| --- | ---: | ---: |
| 16×16 | 13.0 ms | 8.3 ms |
| 32×32 | 39.2 ms | 19.0 ms |
| 64×64 | 156.5 ms | 72.2 ms |

Comparing Jolt tree builders on the new 64×64 geometry, the median time per
sphere sweep rose from 0.65 to 0.85 µs over 11 batches of 8,192 sweeps.
Both returned 3,129 hits with the same summed hit fractions. Separate
tests check wall contact normals from both directions and camera orbits.
