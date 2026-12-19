# Predict direct movement for the controlled character

Open follow-up for live play. The [navigation bake](nav-native-baked-area-format.md)
can ship independently.

## Why movement can feel delayed

The client samples direct movement at 60 Hz. It sends the latest
`move_axis` command and a stop on release. The server resolves movement
and publishes actor poses at 20 Hz by default. The client samples those
poses 75 ms behind the current time to smooth packet arrivals. That delay
also applies to the controlled character and its follow camera. Measure
end-to-end latency separately from this configured delay.

## Proposed scope

- Show the controlled character's response to WASD and stick input on
  the next rendered frame. Drive the follow camera from the same pose.
  Keep remote actors on the existing interpolation timeline.
- Keep authoritative positions, collision, door traversal, combat and
  safe placement on the server. Keep click-to-move paths server-owned.
  Avoid sending the five RNAV surfaces or building a navmesh on entry.
- Compare prediction from the latest pose and local input against a
  version using nearby collision geometry. Camera walls alone cannot
  establish walkability or scaled creature clearance. Measure how often
  each approach needs correction before adding client data.

## Reconciliation

`SimCommand.sequence` is assigned when sending. The client and server
both coalesce movement. The server's `last_sequence` advances on admission,
and one held axis can drive several ticks. A pose tick alone cannot tell
the client which input produced that pose.

Associate the controlled actor's authoritative pose with the last movement
input applied and its simulation tick. Cover coalesced commands, release,
hold expiry, rejection and interrupted movement. Keep a bounded input
history. Reconcile from the latest confirmed pose and replay only input
time the server has yet to simulate. Ignore stale snapshots. Fall back to
the authoritative pose when history is insufficient.

Smooth small visual corrections without changing simulation state. Clear
prediction on teleports, area or controlled-actor changes, death and
reconnect. Revalidate after scale or door changes. A blocked move must
settle without repeated sliding through a wall or pulling the camera back.

## Verification

1. Measure input-to-first-visible-motion and release-to-stop before and
   after on loopback and under added round-trip delay, jitter, loss and
   reordering. Report median and p95 latency, correction frequency and
   distance, frame cost, area entry time and extra bytes per player.
2. Test starts, stops, reversals, slopes, seams, closing doors, occupied
   passages and a resize mid-stride. Verify convergence after input
   stops, including a lost release and a stale pose after transfer.
3. Run two peers. Confirm the local camera responds with the actor,
   remote movement stays smooth, both clients converge to the same
   authoritative result, and no client needs an RNAV file.

Start in `tools/client/client_application_frame.cpp`, `tools/client/live_session.cpp`,
`lib/nw/server/sim_protocol.hpp` and `lib/nw/server/sim_runtime.cpp`.
Extend `LivePlaySessionTest`, `SimAdmission` and the two-peer `SimLoopback` test.
