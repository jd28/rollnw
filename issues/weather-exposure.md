# How should exterior shelter affect precipitation and wetness?

Open design question for area rendering. The current exterior renderer depth-tests
world-space rain and snow against the camera view. A covered walkway can still
contain visible drops between the roof and the floor. Upward-facing stone can
also look wet under a roof. Legacy interior areas have no automatic precipitation.

An overhead depth map could mask rain and surface wetness together. The input
would need to distinguish shelter from foliage and decorative geometry. It also
needs a decision about whether a roof hidden by camera cutaway still shelters
the actor. A 512 × 512 D32 map costs 1 MiB per active view plus the caster draw
and depth samples. The cost of refreshing it as doors move is unmeasured.

Before choosing a representation, compare an exposed street and an adjacent
covered walkway with the same rain and oblique wind. Test a camera under the
roof and a camera looking through cutaway geometry. Measure caster count and
GPU time alongside the current precipitation pass.
