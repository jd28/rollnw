# TLK save boundary failures

Observed on Linux while constructing the large-label fixture for server Spells
presentation (2026-11-03). Evidence is retained in
`tmp/server-client-verification/workbench-spells-focused-2.log`.

- `Tlk::save_as` stages to `temp_directory_path() / path.filename()`. When the
  requested destination is that same path, `move_file_safely` reports error 17.
  The method returns void, so the caller cannot directly observe save failure.
- For a new table, `save_as` uses the largest modified string index as the
  entry count, then iterates strictly below that count. Source inspection shows
  that the highest new entry is omitted (including a sole entry at index zero).
  The failing fixture loaded an empty table and obtained invalid-string results.

Follow-up: reproduce each independently with a small TLK round trip, then fix
entry-count and staging ownership/error contracts. Cover an empty/new table,
editing/extending existing tables, temp-directory destinations and I/O failure.
Do not modify source/user talk tables during tests.

The Spells test now edits an existing fixture in a unique temporary subdirectory
and verifies the loaded label length before checking the presentation budget.
No TLK implementation change is part of that server presentation checkpoint.
