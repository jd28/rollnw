# Missing creature PERSPACE navigation policy

## Closed 2026-12-18

In the installed NWN1 `base_2da.bif`, all 838 named appearances have
`PERSPACE`. The 14,262 rows without it also lack `LABEL`. The NWN1 data
spec omits these unused slots. Server placement, F9 and the toolset reject
unknown appearance IDs.

For a valid custom row missing `PERSPACE`, the NWN1 profile supplies the
first configured clearance radius at unit scale. That limit already includes
the margin. Scale multiplies it by the larger horizontal axis. Missing
`CREPERSPACE` inherits only an authored `PERSPACE`. If both are missing,
the row has no collision body. An explicit zero body radius stays zero.

The profile regression covers a nonstock first radius, inheritance and zero.
This is rollnw policy. The historical NWN engine's behavior is unverified.

## Original issue

The 2026-08-27 appearance audit observed 15,100 rows, only 838 finite
`PERSPACE` values, and 14,262 missing values. The measured values range from
0.01 m to 6.0 m. This is not evidence that every missing row has radius zero,
and resource or model names must not be used to infer a radius.

An already-eroded `NavWorldState` can reject an actor whose radius class is not
the world's class, but it still needs a real radius before classification. Find
the actual runtime fallback used by NWN appearance resolution, or collect the
resolved spatial radius after creature instantiation. Until then, the Recast
candidate may audit known rows and the selected F9 actor only; it must not
register unknown game-mode actors into a fabricated class.
