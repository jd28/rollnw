# Smalls value-record array slice returns an invalid native value

Observed 2026-11-22 during pure known-spell candidate preparation. Open;
root cause not yet isolated. Parent: [record collection authoring](closed/server-record-collection-authoring.md).

A CreatureSpellbook.entries value-record array passed to
`core.array.slice(source, 0, core.array.len(source))` fails execution with
`Native 'core.array.slice' returned invalid value`. Reproduction evidence:
`tmp/server-client-verification/known-spell-candidates/`, existing
ClientObjectEdits.CreatureKnownSpellCommitUsesSmallsAndRestoresUndoRedo case.
The fixture creature is sorcrdd.utc. Explicit reserve plus push of each SpellEntry
works and leaves the source unchanged, including after modifying the candidate.

Investigate native slice output allocation/type metadata and value-record copy
handling before changing generic semantics. Reuse array tests to cover complete,
partial and empty slices, type preservation, and non-aliasing mutations. Do not
claim a compiler or GC root cause from the current diagnostic alone. The server
spell preparation uses the explicit copy and does not depend on repairing slice.
