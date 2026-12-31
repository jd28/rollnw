# Ground targeting in the Watch

[Try Fireball in the Watch](../tools/client/docs/gameplay.md#target-a-spell).
The orange area shows the projected blast. A red ring means the enemy
is exposed now. The simulation checks again on arrival. Only enemies
can take damage, and a save or resistance can change the outcome.

The tint is the first playable version. The [animated spell indicator
plan](functional-gameplay-ui.md#animated-spell-indicators) covers custom
materials, reduced motion and how to compare both previews in the Watch.

## Patterns & Conventions Found

- The Linux x86-64 Release client renders through Vulkan. The owner thread
  runs simulation ticks at 60 Hz and pose updates arrive at 20 Hz.
  The Watch has three wolves, a scout and the recruit. Most frames have
  no targeting gesture. A quickbar has at most 36 entries.
- [Actor actions](../lib/nw/gameplay/actions.cpp) already approach a
  point. The quickbar uses the same command flags and cancellation rules
  for F9, Direct and Play.
- [Ability scripts](../lib/nw/smalls/scripts/nwn1/ability.smalls) use the
  existing delayed commands, saving throws and damage reports.
- The installed spell row 58 has a hand conjure, area gesture and projectile.
  The mudl export at 10 m gives 1500 ms conjuring, 1000 ms casting and
  561 ms flight. Its timing calculation is in `tools/mudl/mudl_commands.cpp:591`.
- The NWN1 profile sets a 5 m radius. The Watch grants six training casts
  without changing the recruit's class levels or Magic Missile count.

## Architecture Decision

Use one circle with a fixed world point and collect enemies at arrival.
Share floor and wall checks between the marker and simulation. Detour
routing can turn corners and uses agent clearance. A blast needs a
straight segment on the authored surface. Check active door and placeable
meshes along that segment.

## Component Design

- The [owner's quickbar rows](server-ability-use-pipeline.md#client-messages)
  carry the profile radius in metres. Zero selects creatures. Positive
  values through 100 select ground. The server resolves its own radius.
- [Ground queries](../lib/nw/gameplay/ground_target.hpp) borrow the area's
  vertex, index, material and walkability arrays. Each face has three
  indices and one material. The material indexes the walkability table.
  Missing materials block, invalid indices reject the patch and non-finite
  triangles are skipped. An invalid point or missing floor rejects the cast.
- Each batch starts at one point on the floor. Every input ray has a world
  endpoint. The output overwrites it with the last reachable point and a
  flag for whether the ray reached the endpoint. Floor spans must connect
  within 0.45 m vertically. Wall tests run 0.75 m above the segment.
- The simulation borrows its area lookup only during the current tick,
  including delayed callbacks. The client keeps its own tile geometry for
  the scene and reuses scratch space across frames. F9 keeps private
  creature copies through the end of preview.

## Implementation Map

The [quickbar](../tools/client/play_quickbar.cpp) uses the viewport pick.
The [client](../tools/client/live_play_runtime.cpp) draws the circle and
enemy rings with the viewer's transient geometry. The marker, click and
release all use the same floor and wall test. A blocked click leaves the
spell selected.

## Data Flow

One point command → approach and release → one delayed callback → current
spatial candidates → exposure, hostility, saves and damage. Queue failure
keeps the cast. The projectile and blast share a destination. Missing art
or audio has no effect on damage.

## Build Sequence

1. Run `GameplayNarrative.GroundExposure*` for wall, floor and range
   boundaries and `ClientRmlRuntime.Ability*` for selection and cancellation.
2. Run `GameplayNarrative.Watch*Fireball` for movement before impact,
   friendly targets in the circle, slot use and F9 isolation.
3. With installed game data, `ClientGfxResources.WatchFireball` captures
   aiming, conjuring, casting, flight and impact under `tmp/gameplay/`
   in the test directory. It checks the queued sounds and active particles.

## Critical Details

While aiming, the client scans the actor rows and walkmesh. One patch
serves a caster ray, 96 directions with four floor samples each and one
ray per nearby enemy. Each ray scans the local faces and sorts intersecting
floor spans. The simulation uses one indexed radius query per explosion.
The 20 Hz poses and radial samples make the preview approximate.

## Doors and placeables

A solid door or placeable marked Plot blocks the blast and takes no damage.
Fireball currently damages enemy creatures only. Future destructible-object
handling must skip damage when `DoorState.plot` or `PlaceableState.plot` is set.

The simulation and F9 borrow the active navigation obstacle arrays. The
live client imports the same PWK and DWK meshes from replicated models,
then selects the current door variant by handle. Each obstacle triangle
indexes an active state and a surface material. Walkable or inactive rows
are skipped. Solid faces and flat footprints on this floor block rays.
An object without an authored walkmesh contributes no cover.

Verify steep ramps, stacked floors and missing client walkmeshes separately.
