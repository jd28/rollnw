# Keep invalid particle effects from blocking unrelated scene updates

Open · 2026-12-28 · Renderer

## What happened

In a Missing Patrol playtest, a healing burst remained in the area after its
particles faded. The renderer treated its missing model owner as an error.
The client logged three rejected equipment changes and 5,080 failed attempts
to update scene membership. Gear stayed visible, corpses lingered and loot
bags failed to appear.

The renderer now accepts valid world-space effects and keeps them in the
area during model exchanges. The remaining issue is how to handle a genuinely
invalid effect that has no bearing on the requested change.

## Where the failure spreads

Both `exchange_prepared_area_visuals` and `update_prepared_area_memberships`
validate the entire installed area in
[preview_scene_visuals.cpp](../lib/nw/render/viewer/preview_scene_visuals.cpp).
One bad particle row can reject the whole batch. In
[live_play_runtime.cpp](../tools/client/live_play_runtime.cpp), equipment
updates leave the pending queue before the exchange succeeds, while failed
removals can recur every frame.

Model compaction remaps particle owner indices, including those of surviving
objects. Skipping validation alone could allow an invalid index or stale
handle to reach the renderer.

## Reproduction and acceptance

Extend [PreparedVisualExchange](../tests/render_viewer_prepared_exchange.cpp).
Install a valid area, then corrupt one unrelated emitter's owner or effect
reference. Exercise both an equipment swap and an area removal and insertion.
Keep the existing coverage for valid world bursts and attached emitters.

- Isolate the bad emitter before any unsafe access. Report enough information
  to identify it without repeating the same warning each frame.
- Apply independent changes and preserve unaffected particle playback. Verify
  that a rejected equipment update cannot silently leave the old model in place.
- Reject malformed incoming visuals and unsafe shared model or attachment
  data atomically. Preserve both sides of a rejected exchange.
- Extend the [Missing Patrol replay](../tests/rollnw_client_live_play.cpp)
  to verify Hide and Show, corpse selection, bag replacement, looting and
  final despawn with an unrelated faulty effect present.

Keep the common path within the existing validation pass. Record any extra
per-frame scans or allocations required by the fix.
