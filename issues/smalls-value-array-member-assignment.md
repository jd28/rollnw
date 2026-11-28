# Smalls value-array member assignment loses the write

Observed 2026-11-22 while testing the spellbook storage cutover. Open;
compiler versus VM responsibility is not yet isolated.

With a `[[value_type]] SlotCount { class_id: int; spell_level: int; count: int; }`
record in `array!(SlotCount)`, `counts[0].count = 0` compiled and executed without
an error but the subsequent resize still read the original count. The parity test
returned seven spell rows where the native resize returned two. Replacing the
whole record (`counts[0] = SlotCount {class_id = 7, spell_level = 0, count = 0}`)
made the test pass. Production spellbook transforms use explicit record writes.

Evidence: `tmp/server-client-verification/profile-spell-slot-capacity-fixed/`
contains the failing `ObjectAbilities.ProfileSlotCapacityAndAllocationMatchNative`
run; `profile-spell-slot-capacity-record-writes/` contains the passing run with
whole-record assignments. No claim is made that all nested assignments fail.

Follow-up: add an isolated compiler/VM regression comparing direct member writes,
load/modify/store, and whole-record replacement. Trace generated array access and
field assignment instructions; preserve updates to the underlying array or reject
unsupported lvalues explicitly instead of silently discarding writes. Include
nested value fields and compound assignments. This is separate from the existing
[temporary field-read failure](smalls-temporary-struct-field-access.md).
