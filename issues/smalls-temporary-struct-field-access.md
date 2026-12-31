# Smalls: field access on a returned appearance row fails at runtime

Observed 2026-10-29 during server-client creature rig preparation. Open; compiler
versus VM ownership of the failure has not been isolated.

The following expression in `nwn1.display.creature_models` compiled, but executing
it with an initialized NWN profile and appearance 6 failed:

```smalls
var label = S.to_lower(Appearances.get_info(appearances[i]).label);
```

The runtime reported `STACK_FIELDGET requires stack value`, with the stack pointing
to this expression and then `nwn1.profile.project_creature_models`. The browser
acquisition, appearance projection, load-report and gameplay timing tests exposed
it. Retaining the returned row before reading its field avoids the failure:

```smalls
var appearance = Appearances.get_info(appearances[i]);
var label = S.to_lower(appearance.label);
```

The server-client slice uses this existing local-variable pattern. It does not
change the VM or claim that all returned-struct expressions fail. Follow-up:
reduce this case to a small compiler/VM regression, inspect the emitted value
storage and field-get instruction, and fix the boundary while preserving local
value and heap/native return semantics. Verify both direct field access and the
local-variable form, including nested calls. No performance result is claimed.

Observed again on 2026-11-08 in the headless visual snapshot test: with
`rows: array!(array!(core.visual.VisualModelState))`, the expression
`rows[0][16383].colors[9]` failed with the same runtime diagnostic after a native
snapshot and garbage collection. Assigning `var last = rows[0][16383];` before
reading `last.colors[9]` passes, including the 16,384-row boundary. The profile's
visual record producer already uses local row values. No VM change was made.
The failing log/XML is retained under
`tmp/server-client-verification/resolved-visual-records-native-0-attempt1.*`;
the corrected native cohort is `resolved-visual-records-native-0.*`.

On 2026-12-30 the Watch spell test hit the same diagnostic while reading
`blocked.volleys[0].damage.dice`. The array contained heap records with
a nested `core.types.DiceRoll` value. In a delayed impact, assigning
`var roll = volley.damage` and checking `roll.dice` also produced zero
damage for both shots. Storing the three integers directly on the volley
restored the two separate rolls. The cause of the nested read remains open.
