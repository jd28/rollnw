# Navigation radius classes and crowd movement

### Profile inputs and live scale

A profile publishes base dimensions in metres through `core.creature.AppearanceInfo`.
NWN1 maps `PERSPACE` to `navigation_radius`, `CREPERSPACE` to
`collision_radius`, and supplies a 0.1 m navigation margin. Only the NWN1
profile substitutes the former when the latter is missing. An explicit
zero body radius is valid. A missing body radius gives no blocker. A valid
appearance missing terrain clearance gets the first configured radius with
no extra margin. This radius scales with the actor in simulation, F9 and
placement. Unused appearance slots remain invalid. See the
[stock table audit](closed/nav-missing-perspace-policy.md).

`core.object.set_scale` and prepared toolset edits update the spatial
component. All three axes must be finite and strictly positive. A successful
write records the request. The server validates fit at the next simulation
boundary, before actions and after scripted events. Local preview checks
before movement. Multiple writes between checks collapse to the last value.

`refresh_area_actor_dimensions` reads an area's dense actor handles and
retains a parallel row of accepted XYZ floats and a signed appearance ID
(16 bytes per actor). A component revision match skips the scan. Otherwise
the server walks actor indices in order, looking up visual and spatial
components by generational handle because the two pools compact independently.
Movement still reads a 32-byte hot pose. Handles also cross the scripting
boundary when the affected attack ranges are resolved in one batch.

### Fixed navigation surfaces

The NWN1 profile reads optional `NAVRADIUS` and `NAVHEIGHT` columns from
`creaturesize.2da`. The stock table omits them. The five defaults below
live in `nwn1.appearances`. Values in metres include the terrain margin.
The profile skips row zero and leaves the combat size modifiers alone.

| Row | Radius limit (m) | Height limit (m) |
| --- | ---: | ---: |
| 1 | 0.375 | 2 |
| 2 | 0.500 | 2 |
| 3 | 0.750 | 3 |
| 4 | 1.250 | 4 |
| 5 | 3.125 | 8 |

`core.creature.publish_navigation_clearances` copies a nonempty array of
two floats per row into the active rules service. Reject nonfinite,
nonpositive, duplicate or decreasing dimensions and counts above 65,535.
An area copies these rows on initialization and retains one world per row
for its lifetime. Bakes require published profile rows. Only the raw
geometry test path accepts a caller-supplied fallback.
The default Recast grid rounds up to 0.125 m horizontally and 0.1 m
vertically. An erosion above 127 cells or height outside 1–255 cells
rejects the build. The baker uses a temporary closed-door surface to
locate approaches. For direct interactions, the mover stands outside the
closed bounds expanded by its collision and clearance radii.

For each actor, select the first row that covers both
`navigation_radius * max(scale.x, scale.y) + navigation_margin` and
`agent_height * scale.z`. The latter uses the simulation's 2 m baseline.
A wider or taller shape can lose access to a passage. Conservative rounding
can also exclude a gap that would fit the exact body. The authored combat
size stays unchanged. Spawning, resizing, probing and releasing agents
never build or discard surfaces. A missing fit rejects navigation admission.
A failed live resize restores the previous scale and leaves its route
and position intact. Check displaced landings on the old mesh and allow
one cell of vertical variation at the same XY.

The route carries a zero-based surface index. Reuse the path when both
surface and position stay unchanged. Otherwise discard stale polygons
and requeue the active destination. Movement queries batch consecutive
equal indices to preserve collision order. A door change updates affected
tiles on every surface, including idle ones. The closed door walkmesh's
projected half-width bounds the automatic traversal link. Detour's link
attachment tolerance is independent of that width. Door model height
does not supply headroom. Low ceilings require navigation geometry.

The placement editor checks the current geometry and ordered profile limits
against its retained worlds, then against the project bake on a cold query.
A match loads all five surfaces without rasterization. A creature-only edit
reuses the loaded worlds. Unpackaged areas and unsaved changes can lack a
matching bake. In that case the editor builds only the requested classes
and retains them with the geometry snapshot. Placement never writes the
project cache. F9 owns its simulation surfaces separately.

### Measured navigation costs

Linux release build on a Ryzen AI 9 HX 370 with Chapter 1 geometry.
The test counted calls to `build_tiled_nav_world` with a linker wrapper.
Each of 113 areas retained five surfaces. 111 also needed the temporary
door projection. The probe landed a human at a point that admitted double
scale, then increased uniform scale from 1 to 2 by 0.01 seven times per
area. All 113 spawns and 79,100 writes completed without a new build.
A single actor occupied each test area.

On the 16×16 map `map_m1q5a`, the former implementation spent 4.58 s
across one 100-step ramp and built 22 extra worlds. The fixed set took
a median 0.158 ms per ramp across seven runs and switched surfaces twice.
Timing includes the spatial component write and dimension refresh.
The five retained meshes took a median 1.19 s to build from prepared
geometry and used about 4.24 MiB of additional allocated heap, measured
with `mallinfo2`. Before offline baking, a complete navigation initialization including the
door projection took 1.37 s. See [the bake measurements](nav-native-baked-area-format.md)
for current loading costs.

Detour requested 2,346 bytes per query during initialization, down from
2,525,290 bytes. The engine searches its own polygon graph. Surface motion
uses Detour's separate small pool. Revisit the main pool size if switching
to Detour's graph search.

### Scale replication

The server marks accepted changes dirty even at rest. RNSP v1 uses 44-byte
rows when every actor in a frame is unit scale. RNSP v2 appends three
little-endian float32 scale values after maximum HP on every row in that
frame. The client interpolates XYZ with the pose and updates the model root,
attachments, bounds and camera. RNLC v3 adds the same three floats after yaw
on saved actors and keeps the v2 journal layout. Unit-scale saves use v1.
The navigation-only reader accepts legacy journal stages in v2 and v3 and
rejects unsupported objectives. Older frames and saves default to unit scale.
Restore checks that a clearance class exists before applying the saved pose,
then registers the actor against the restored door states.

In the Linux release test with 64 moving actors at 20 Hz, unit-scale frames
remained 2,856 bytes. The same batch with one resized actor encoded to 3,624
bytes. Collection and encoding of unit-scale frames measured 4.59 µs before
and 6.33 µs after in separate runs. The 200-actor checkpoint test measured
median capture times of 34.10 µs before and 34.08 µs after. These short
runs do not isolate timing variance or include area initialization.

### Live creature spacing

The body radius is `collision_radius * s`. Death removes the blocker
immediately. Two living actors whose vertical intervals overlap use the
sum of their radii. This includes player pairs. Any future player-pair
exception belongs in `separation_radius` and needs actual player ownership
because avatars also have creature handles.

On ticks with movement the server sorts the living blocker indices by X.
Direct input slides at contact. A route past an occupied point can take a
tangent around it. The simulation reserves steps in dense actor order,
projects the batch onto the walkable surface, then checks the projected
steps again to catch wall slides. A rejected projection leaves the actor in
place and invalidates its cached polygon. The area reuses one index and
one XY step per actor. Sorting costs O(n log n) and candidate checks depend
on local density, up to O(n²) if all actors share the same X range.

Occupied door exits wait for space. Local steering can stall in crowded
choke points. It does not plan a detour around a group.

### Safe locations

`find_safe_actor_locations` takes parallel request and result spans for one
area. Each request identifies the actor to exclude, the requested XYZ
point in metres, whether the actor is dead, and whether a whole-area search
is allowed. A probe returns a position, radius and status without moving
any actor. Invalid requests are rejected. The server selects the requesting
actor’s clearance mesh for terrain, walls and doors. It checks living bodies
on that floor. Traps and nearby enemies have no special placement rules.

The first choice is the nearest walkable point within Detour's registration
window. Validate the resulting height and polygon before accepting it.
At an outside edge or occupied point, try up to four rings of eight
directions along the connected surface. At identical coordinates, try
the side of the existing actor first. The first legal result wins.
Only automatic DM area selection can also search outward from the map
centre, with at most one additional origin per tile. Each candidate scans
up to the area's actor count. Ordinary movement skips this search entirely.

Successful rows report `ok` or `clamped`. Without a local polygon the
result is `off_mesh`. Exhausting the local probes gives `blocked`.
Navigation admission and transfers request a temporary destination agent
and consume it in the same operation. Install each success in input order
so later actors see earlier placements. A failed player join releases the
new avatar. A rejected teleport or area change keeps the source actor,
route and session intact. Tileless simulation areas without a navigation
mesh retain their existing direct placement behavior.

`SimNavigation` covers shared entrances, map edges, blocked door exits,
routes past a guard and a map whose centre has no floor. `SimDmRuntime`
checks failed moves and an NPC jump onto an occupied spot.

### Live stationary guard reproduction

The `GameplayNarrative.ScoutAtTheGate` project provides a two-actor case.
Start the [scout preview](../tools/client/docs/playtests.md#replaying-the-scout-conversation)
and click the street directly beyond the stationary scout. Check that the
player walks around the scout and can approach to talk without overlapping.
Pointer picking and movement clearance have different inputs. The rendered
bounds used for a talk cursor do not establish a navigation radius.
