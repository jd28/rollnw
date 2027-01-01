# Connected area membership

Tier 1 • 31 December 2026

## Patterns & Conventions Found

Build lists catalog CAFs (`tools/client/browser_commands.cpp:270`). Play and
Direct instantiate the ordered IFO references (`lib/nw/objects/Module.cpp:137,
230`). A read-only sample of The Awakening has 604 listed areas and 609 CAFs.
The connected UI submits one create or delete at a time. The wire accepts
one to four rows (`lib/nw/server/workspace_protocol.hpp:151`). Request frequency
is unmeasured. ASSUMPTION: extra CAFs may be drafts — preserve those files.

## Architecture Decision

Keep the existing owner-thread lifecycle. Change just the requested membership
and preserve the IFO's other fields and ordering. A file-by-file crash can
leave an unlisted CAF. Publish CAFs before adding references and remove
references before deleting files so interruption never creates a dangling
reference. Existing workspace replacement commits expect existing files.
Use the lifecycle's durable file helpers and rollback instead of introducing
a second journal. If recovery itself fails, report it and keep the safe
unlisted state.

## Component Design

The editor host owns one native module, one catalog and one authoring session.
Each batch borrows those for the duration of the call. Reuse the checkpoint
barrier, registered module's digest, resource bounds, catalog charge and
revision publication in `lib/nw/server/{workspace_lifecycle,catalog_views,
browser_catalog}.cpp`. Validate before touching files. Reject stale inputs,
invalid membership, collisions, deleting the entry or the last playable area.

## Implementation Map

Change `lib/nw/server/workspace_lifecycle.cpp`, extend the two-peer cases in
`tests/server_workspace_authoring.cpp` and verify a native module reload in
`tests/rollnw_client_area_creation.cpp`. Keep existing C++ style, diagnostic
strings, spans, lifecycle replies and GoogleTest fixtures. No UI or wire change.

## Data Flow

Checkpoint → verify the module and targets → prepare ordered references,
bytes and catalog charges → publish files in safe order → refresh the
registry, source proof and resident list → publish one revision for all peers.
On Linux the additional cold work is one bounded IFO read, parse and rewrite,
a linear pass over its entries against at most four targets and temporary
storage proportional to the document and selected files. No per-frame work.

## Build Sequence

1. Check the existing peer, rejection and native module paths.
2. Implement membership and safe ordering through the existing batch handlers.
3. Run connected create/delete, rejection, rollback and native reload checks.

## Critical Details

The first connected create wrote both files and started with two areas,
but the client never opened the new tab. The single startup IFO is already
loaded into a native module. Its cached bytes stay published until the
preview consumer releases them. The normal frame processes a revision
after stopping F9. Accept the native module document there alongside CAF,
UTC and UTI, leaving other assets held. The same release and registry
refresh cover the batch. No extra polling or resource downloads are needed.
Drive this step in the connected command tests and verify the tab, catalog,
native reload and navigation. Failure must stop the test with its diagnostic.

The simplification pass removed a directory-wide adoption step, a second
persistence path and separate single-area behavior. Success requires two
peers to observe one revision, preservation of unrelated data and drafts,
correct native load after create and delete, and no destructive changes on
rejection. A catalog-only success is insufficient.

## Verification

The connected client command tests opened the new tab and returned to
Home after deletion. A separate `rollnw-server --build` on each resulting
project loaded `start` and `command_area` after creation, then just `start`
in the deletion case. Navigation was available for every listed area.
The two-peer tests cover publication, unlisted drafts, stale writes, entry
protection and rollback. Changing the module entry point in the UI and
walking into the new area in Play remain separate checks.
