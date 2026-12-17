# TLK save boundary failures

Rechecked 2026-12-16 on Linux with disposable TLK files. The highest-index
failure from the November 3 Spells fixture is fixed (commits `673170bdc` and
`027559ee5`). A new table with strings at 0 and 5 now round-trips six entries.
The following failures remain reproducible.

- `Tlk::save_as` stages to `temp_directory_path() / path.filename()`. When the
  requested destination is that same path, `move_file_safely` reports error 17.
  The file exists but the table stays modified. The method returns void, so
  the caller cannot directly observe save failure.
- Extend that six-entry table at index 6 and save to a missing parent directory.
  After error 2 the live table reports seven entries, but reads of the original
  strings at 0 and 5 both return empty. Failed publication must preserve the
  loaded data and pending edits.
- Edit only the text of a voiced entry with flags 7, sound resource `a` and
  duration 1.25 seconds. The saved entry has flags 1, an empty sound resource
  and duration zero. Text edits should preserve sound metadata.

Use isolated synthetic round trips to test staging, failed publication and
sound retention. Leave source and user talk tables untouched.

The Spells test now edits an existing fixture in a unique temporary subdirectory
and verifies the loaded label length before checking the presentation budget.
No TLK implementation change is part of that server presentation checkpoint.
