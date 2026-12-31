# Gameplay audio

Planned independent track on the [roadmap](../ROADMAP.md#gameplay-audio).
The first listening test is a Magic Missile cast in
[The Missing Patrol](../tools/client/docs/playtests.md#playing-the-missing-patrol).

## What plays today

The [client](../tools/client/play_audio.cpp) plays WAV resources from the
active module and game installation. It can overlap 12 spell sounds and
has a separate potion stream. An interrupted cast stops that caster's
chant and gesture. Released missiles and impacts finish independently.
[Sound requests](../tools/client/play_sounds.hpp) carry timing and a
resource name. They have no position or listener.

## Listening tests

Run the same scene in F9, Direct and Play. Use headphones or stereo
speakers. Repeat with the camera facing the opposite direction.

| Step | Test | Pass condition |
| --- | --- | --- |
| Spatial spells | Cast across the screen, then move farther away. | The voice stays with the caster, each bolt travels toward the wolf, and the hit comes from the wolf. Distant sounds get quieter. |
| Authored sounds | Walk past a looping sound with an [authored radius](../tools/client/docs/editing.md#place-objects). Leave and reenter the area. | Volume follows the configured distances. The loop stops on exit and resumes only once on return. |
| Scripted sounds | Trigger a bell at a world position, then attach a sound to a moving creature. | The bell stays in place. The second sound follows the creature. Neither requires a visual effect. |
| Combat and ambience | Walk through rain, strike with a weapon and open a door. | Footsteps follow contact with the ground. Hits and door sounds coincide with the action. Weather follows the area. |
| Occlusion | Close a door between the listener and a sound. Reopen it. | The source becomes muffled and then clear again. UI feedback stays unchanged. |
| Mixing | Speak to the scout during overlapping effects. Adjust each volume control. | Speech stays intelligible. Speech, effects, ambience and UI levels can change independently. |

## Decisions before implementation

- Compare a camera listener with a character listener using camera orientation.
  Check orbit, zoom and free camera movement in Direct before choosing a default.
- Keep resource selection in the profile. Determine which source positions and
  sound settings the client already receives before adding network data.
- Test a crowded fight at the current voice limit. Record dropped sounds,
  first-play decode time and frame time before changing the limit or adding a
  cache. Measure how often moving sources need an occlusion check.

Missing sounds, muted channels and exhausted voices must leave simulation
timing, spell results and item use unchanged.
