# Camera collision and shared structural physics hulls

## Tactical camera follow-up for spawns and teleports

During play the tactical camera sweeps from its last resolved eye. With the default settings, a hard reset starts the sweep up to 0.52 m toward the focus at the eye's altitude. If the seed and the requested eye both land deep inside a hollow shell, the sweep can miss the wall entirely.

If this occurs in a module, record the entry or teleport position, yaw, pitch, and zoom. Check any longer reset sweep against both that spawn and a clear eye with a freestanding pillar halfway to the actor. The pillar case should preserve the requested framing.

## Context

Live play currently keeps the player's camera 100% manual (no automatic spring-arm zoom or shift) and renders a unified stencil-masked depth-fail silhouette (`lib/nw/render/shaders/render_silhouette.ps.hlsl`) whenever the controlled actor is occluded by tiles, placeables, or doors.

Two related collision gaps remain open:

1. **Camera-vs-building clipping:** Because the camera has no collision hull query, the player can orbit or walk the camera eye directly inside hollow NWN building shells or outside interior room walls into the black void.
2. **Character-vs-placeable / prop collision:** Walkmesh navigation does not currently collide against solid non-walkmesh decorative hulls (fences, tables, chairs, props) in a unified physics layer.

## Observed data (why render-triangle heuristics fail)

Direct inspection of NWN tile `.mdl` geometry in `tests/test_data/user/development/` explains why runtime raycast/swept-sphere anti-clipping against raw `RenderModel::primitives` breaks down:

- **No structural vs. decorative separation in tile meshes:** In `tcm02_f05_06.mdl` (144 trimeshes), decorative pillars (`pillars01`, `pillars03`), fences (`fence01`), gables (`gable01`), and roof beams (`roofbeam01`) are merged into 4–10 m AABBs alongside walls. In `tno01_b90_03.mdl` (62 trimeshes), 26 primitives have middle extent >= 1.5 m and 36 are small trim/props.
- **Non-manifold, hollow shells with mixed winding:** Building walls and roofs in `tcm02_f05_06.mdl` have 1,201 outward-facing triangles and 844 inward-facing triangles, with hollow interiors and no authored interior ceiling or solid volume representation.
- **Measured failure modes of runtime render-mesh heuristics:**
  - *First-hit spring-arm (ray or swept sphere):* Walking past buildings or merged tile pillars triggers sudden 8–12 m camera zoom shifts, which is disorienting and defeats the depth-fail silhouette pass.
  - *Soft push-in damping (`push_in_tau > 0`) or `min_distance` clamp:* Allows walking or orbiting to shove the camera through walls (especially when the character stands face-first against a wall).
  - *Eye-enclosure / roof-and-void ray heuristics:* Still leak into non-manifold or open-top NWN building shells where vertical rays escape through gaps or mixed-winding faces.
  - *Tilefade / screen-door fading on building tiles:* Exposes hollow unlit black interior pits beneath roofs and behind single-sided walls.

## Proposed direction

Solve both camera collision and dynamic/static object collision in a single shared collision/physics layer (e.g., Jolt Physics or a dedicated static/dynamic BVH) rather than ad-hoc render-triangle raycasts:

1. **Watertight structural collision hulls (baked or authored at load/cook time):**
   - Separate solid structural volumes (exterior building shells, interior room boundary walls, terrain/floors) from non-colliding visual detail (pillars, arches, trim, foliage, lamps, eaves).
   - For NWN tiles, derive watertight 2.5D/3D structural hulls from walkmesh non-walkable regions extruded to building height (or voxelized/convex-decomposed solid volumes), so building interiors are unambiguously "inside solid" with zero winding/crack leaks.
   - For native freeform 3D assets, author explicit collision hulls alongside render geometry.
2. **Unified collision layers & batch query contract:**
   - Collision layer masks separating `camera_structural`, `character_blocking` (including solid placeables/doors), and `visual_only`.
   - Flat batch swept-sphere / point-containment queries operating on contiguous arrays of camera/actor requests, returning resolved eye positions or push-out vectors with explicit out-of-range behavior.
3. **Camera policy once hulls exist:**
   - Keep silhouettes for decorative/overhead occlusion (pillars, trees, arches, placeables) and never shift the camera for them.
   - Only constrain the camera eye against `camera_structural` solid volumes so the player retains full manual control over zoom and framing without ever entering a hollow building shell or interior void.

## Verification criteria (when picked up)

- Zero camera penetration into exterior NWN building interiors or outside interior room walls during walk, orbit, and face-to-wall tests.
- Zero automatic camera zoom shifts when walking behind freestanding pillars, arches, fences, trees, or placeables (handled solely by the stencil silhouette).
- Measurable per-frame batch query cost reported on representative multi-tile areas before merging.
