> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-component-design-durable-commit-and-recovery"></a>

### Component Design: durable commit and recovery

The owner loop accepts a new mutation only when the previous batch has reached
project files and its pending records have been durably cleared. Queued requests
remain bounded, unaccepted work and are revalidated at admission. SQLite,
serializers and file writes start on that server owner; client rendering runs
in its separate process. Both sync latency and server-pump delay must be measured,
especially for large documents, before adding scheduling machinery.

1. Decode bounded input, authenticate the stream/grant and check request identity
   before resolving targets. An exact retained duplicate returns its original
   outcome even after restart; a different payload at that key rejects.
2. Validate the entire typed operation: handle/owner, supported family/schema,
   all component preconditions, values, references and batch limits. Build owned
   before/after native data and the full read/write dependency set. Resolve all
   resource lookups from the committed dependency generation.
3. Prepare on the kernel owner. For simple fields reuse native prepare/apply
   validation. If staging temporarily mutates native objects, hold an exclusive
   observation window through serialization in step 4: no pump, query, observer,
   notification or externally visible mutation epoch. Capture every policy side
   effect. Never execute an arbitrary script/UI command to reconstruct state.
   Unsupported unbounded policies stay disabled until their family has a
   staging/rollback contract.
4. Serialize complete prepared native documents, validate lossless round trips,
   and derive typed event rows/inverses from actual before/after effects. Restore
   the committed live state before leaving the preparation window or starting
   SQL. A failed restore fences writes and reloads committed data. Reject
   unknown fields that would be lost, invalid nested items, silently skipped
   objects or reference/profile changes the adapter cannot represent. Preflight
   memory, resulting bytes, history quota and exact publication data before commit.
5. In one durable SQL transaction insert the pending batch, every changed file's
   complete new bytes and expected previous digest, the inverse data and terminal
   outcome, then advance counters. All affected files are captured or none are.
   No native project file is written before this commit. A logical no-op records
   only its terminal outcome, with no pending payload, change revision or history.
6. Publish captured after-state into server objects and update owner tables before
   running observers or processing another request. Preserve handles for surviving
   objects; do not reconstruct the whole graph after each scalar edit or rerun
   policy callbacks to decide effects a second time. If this
   post-commit publication fails, the edit remains committed: fence the host,
   discard live views, recover from disk under a new incarnation and return the
   stored outcome on reconnect. Never report a committed edit as rejected.
7. Queue the correlated committed outcome and typed changes for authorized
   subscribers. Persisted content is Saved at the server; the initiating client
   completes its UI/history transition after it has both the outcome and matching
   installed view. Pending file writes have a separate status; map generation is
   disposable derived work, outside the durable edit.
8. Drain the pending file batch automatically using the contract below. Only
   after its durable cleanup can the owner admit the next mutation. A write or
   cleanup failure keeps the pending batch and reports the accepted edit as saved
   with project-file publication blocked; it never becomes a rejected edit.

Validation/conflict/capacity outcomes for an admitted well-formed sequence are
terminal and recorded so retries have one meaning. Wire/authentication failures
and a request rejected before queue admission have no reserved sequence outcome.
An I/O error during commit is an unknown outcome until the store is reopened and
the request key is queried. Stop new writes during uncertainty. A transaction
known rolled back leaves native state and observer sequence unchanged; clients
may retry the exact request after recovery, not under a new ID by timeout policy.

On startup: acquire the owner lock, recover/validate SQLite and pending payloads,
finish pending file writes and their cleanup, then build the catalog/native
services and advertise a new incarnation. A pending-batch conflict or corruption
blocks readiness; never ignore it and open a mixture of file versions. A missing
unchanged project file cannot be restored from this database. No acknowledged
edit relies on graceful shutdown. Process termination tests alone do not prove
power-loss durability.

<a id="legacy-component-design-typed-operations-and-conflict-units"></a>

### Component Design: typed operations and conflict units

Keep user-facing commands and direct UI adapters. Add explicit submission metadata
to migrated registrations; command name prefixes do not choose authority. Both
the command bus and direct drag/script-widget adapters lower captured intent into
the same typed batch. `CommandContext`, callbacks, local `TypeID`, field offsets,
DOM row numbers and local handles never cross the wire. Unmigrated operations
remain read-only, even when some controls on that object become editable.

The first end-to-end family is localized text in the existing Details workbench,
covering area Name and creature First/Last Name. It exercises normal properties,
two independent fields on one object, large CAF persistence and the existing UI.
Inventory/equipment is a later coverage family, not a prerequisite or special
session for this implementation.

Version 1 advertises these homogeneous authoring batches:

| Operation | Required owned rows and meaning |
| --- | --- |
| `set_localized_texts` | Server handle, stable field enum, expected field version, supported language ID, feminine flag, presence flag and bounded UTF-8 text. `present=false` removes that language entry; an empty present string is distinct. |
| `set_text_strrefs` | Server handle, stable field enum, expected field version, desired uint32 StrRef; UINT32_MAX retains its existing meaning of no reference. Other language entries are preserved. |
| `undo_operations` / `redo_operations` | One retained operation reference per request initially, consumed through the same batch API; this preserves the existing one-history-step UI semantics. The reference selects server-recorded typed before/after data, not a client-provided arbitrary inverse. |

Field enum v1 is explicit: 1 = area Name, 2 = creature First Name, 3 = creature
Last Name. IDs are never reused. Bind them once per service generation to the
existing `area_name` storage or `nwn1.propsets.CreatureDescriptor.name_first` /
`name_last` TextRef fields. Verify expected type/field schema at binding time.
This table is a semantic schema, not inference from UI labels. Add further
fields only with their policy, conflict unit, native adapter and acceptance tests.

The server reconstructs the complete before/after LocString from current data;
the client sends the intended entry or StrRef only. Conflicts guard the entire
localized field initially, so two language edits to the same field can conflict;
First Name and Last Name can change independently. Editing one entry preserves
all other entries and the StrRef. Bad UTF-8, unsupported languages/types, stale
versions and exceeded limits reject; never silently truncate or clamp intent.

Every migrated family declares the full native read/write dependencies. Conflict
units are field/component versions on live handles, initialized for each newly
loaded graph and advanced once per committed change to that unit. Document
revisions order serialized snapshots; they are not a blanket precondition for
all field edits in an area. A value changing away and back still advances its
version, so equality alone does not erase intervening edits.

| Later family | Required conflict/publication unit before enabling it |
| --- | --- |
| Variables, feats, classes, spells, item properties | Explicit keyed value or ordered collection plus policy side effects; structural list operations use a collection version. |
| Appearance/progression | All fields read/written by the native profile policy, not just the requested selector. |
| Object transforms / regions / spawn points | Target transform/geometry, area membership and relevant navigation/door dependencies. Submit the completed gesture; preview motion stays local. |
| Inventory and equipment | Both affected owners, item membership, slots, exact pack cells, footprints, displaced items and policy effects. Cross-document transfers are one commit. |
| Tiles/lights/erase | Changed cells/groups plus affected doors and terrain constraints, with one atomic event batch. |
| Create/delete/duplicate/rename | Resource membership, namespace collision key, affected ownership/reference sets; duplication gets newly allocated live handles. Persistence continuity remains a separately gated decision. |
| Blueprint replacement/import/settings | All affected resource revisions, frozen dependency closure and catalog membership; bulk preparation has an explicit all-or-none commit. |

The complete retained command/direct-write ledger remains the checklist for those
later families. Declaring the unit here does not declare their wire schemas or
adapters implemented. Arbitrary `smalls.call` and unrestricted dynamically
registered script mutations stay outside the authoritative allowlist. Presentation
scripts and trusted native policy execution remain usable on their correct owner.

<a id="legacy-component-design-wire-contract-and-scheduling"></a>

### Component Design: wire contract and scheduling

Add a versioned `workspace` application protocol alongside the existing browsing
and gameplay messages. Common view/property/operation families are shared with
game clients; workspace envelopes add authoring persistence/history semantics.
Reuse GNS authentication, dependency-first startup, strict
JSON parsing, canonical decimal counters and chunk transfer machinery. Existing
immutable browsing v1 stays valid against read-only hosts. A mutable host requires
workspace protocol v1 capabilities; an old client receives an incompatibility
diagnostic rather than a stale immutable catalog.

After dependency readiness, advertise store token, incarnation, protocol/schema
digest, supported operation/event families, read/edit capabilities, limits and
resume support. Server resolves permissions from its trusted session/grant, never
from a client-supplied role. Initial operation is loopback under the existing
local admission model; verified remote identities and privilege administration
are not implied. Grant-generation changes invalidate new writes; already durable
effects remain durable. Disclosing old outcomes is restricted to their stream
owner, with newly forbidden resource data redacted.

Request envelope fields: protocol/version/kind, store token, origin incarnation,
stream number, sequence, grant generation, schema digest, operation-family tag
and homogeneous rows. Resource/document/subscription requests use batches too.
Reject unknown fields/tags, duplicate row targets, noncanonical counters and
unsupported versions. Hash the canonical decoded request representation (including
origin incarnation, family and row order), not arbitrary JSON formatting.
Canonical encoding uses fixed field order/types, UTF-8, no duplicate keys and
finite numeric values; all uint64 values are decimal strings. Sorting or merging
user rows after assigning a request identity is forbidden.

Wire message kinds and their responsibilities:

| Kind | Contract |
| --- | --- |
| `workspace_ready`, `open_stream`, `resume_stream` | Negotiate capabilities; create or authenticate a retry stream. Resume never means re-execute its last request. |
| `open_documents`, `close_documents`, `snapshot_begin/parts/end`, `snapshot_applied` | Establish/release document interest and an exact snapshot barrier. All bytes and handle bindings are complete before installation. |
| `edit_requests`, `edit_outcomes`, `query_outcomes`, `outcomes_applied` | Submit typed batches, return/query correlated terminal outcomes independently of live handle validity, and cumulatively acknowledge completed outcomes. Acknowledgments cannot exceed the stream's terminal sequence. |
| `changes_begin/parts/end`, `changes_applied`, `resync_required` | Ordered, atomic typed changes; bounded fragmentation and explicit resnapshot when a client falls behind. Small batches fit one complete message. |
| Catalog/resource requests and chunks | Extend existing batched transfers with resource key, revision and digest. Requests name committed content, not a server path or arbitrary hash outside the authorized catalog. |
| `saved_barrier`, `files_written_barrier` | Wait for submitted outcomes/current view, or for durable project-file completion through a specified commit sequence. Neither is a manual save/commit action. |

Use separate bounded application queues for control/outcomes/changes and bulk
snapshot/resource parts. Send control first, with at most one bulk chunk queued
to GNS per peer at a time; round-robin peers within the existing pump budget.
Reserve control capacity inside the existing 256 KiB per-peer transport bound.
Already enqueued bulk bytes cannot be reprioritized: test the effect of that one
chunk under constrained bandwidth. Slow consumers receive resync or disconnect;
never undo a durable edit because notification delivery failed. No unbounded
message backlog, retransmission thread or second network stack is needed.

Bulk projections/resources use versioned **binary payload frames** over the same
GNS connection, with codec `raw` or `zstd`; do not hex-encode their bytes inside
JSON. Existing small control/operation envelopes can retain their strict JSON
contract. Reuse the vendored Zstd dependency; the NWN:EE file-container decoder
is not the network format. Start with independently bounded 24 KiB uncompressed
frames so decoder work/window/output allocation is bounded and cancellation does
not depend on an entire resource. Compress a frame only when its complete encoded
form is smaller. No shared dictionary, cross-session compression state or new
networking library. Select the compression level from size/CPU/latency measurements
on the actual projected rows and resource chunks before implementation acceptance.

The frame contract must declare version, codec, world/subscription or resource
generation, transfer/correlation ID, sequence/offset, compressed length and exact
uncompressed length. Check both lengths and the decoder window before allocation;
reject unknown codecs, extra/trailing frames, wrong output length, corrupt or
truncated input, offset/generation mismatch and total decoded-size overflow.
Verify the complete decoded payload digest before publication. Compression never
relaxes decoded row/byte limits, subscription ordering or read authorization.
Measure projection bytes, actual framed bytes, compression/decompression time,
peak buffers and control latency separately. Do not infer performance from a
compression ratio or assume shrinking a full document makes it the right payload.

<a id="legacy-component-design-snapshots-and-gameplay-style-object-changes"></a>

### Component Design: snapshots and gameplay-style object changes

The server's objects are authoritative; clients retain only the presentation and
inspection state required by the current renderers/workbenches. The normal update contract is **what changed
on which server object**, not a UI refresh instruction or a replacement CAF.
Editor commit metadata wraps the object changes; the gameplay producer uses
the same family shapes at its action/tick boundary without performing editor
persistence. Editor and game-console requests with the same semantics share the
authoritative operation handler and validation, with explicit capability, target
scope and policy checks. Receiving updates on either client never reruns that
command execution or authoritative gameplay effects.

Initial/recovery snapshots contain the **subscribed view**, not serialized native
documents by default. Baseline area display carries tile/environment data and
server-handle-keyed spatial/visual rows comparable to gameplay replication.
Inspector/tool subscriptions add their declared editable fields, versions and
required relationships. Unrequested inventories, store stock, scripts, locals,
progression and other simulation/authoring state remain on the server. Rendering
an equipped item requires its resolved visible appearance/attachment state, not
the item's whole authored record or the creature's entire inventory.

Each view carries a schema/version, resource dependencies and exact commit/view
revision. Bindings map actual server `ObjectHandle`s to local presentation rows
or necessary local handles; no alternate live identity allocator. Full native
ownership manifests remain useful for server validation or explicit deep
inspection, but are not a prerequisite for drawing an area. Missing fields are
unloaded, never authoritative default values. Translate every replicated object
reference through the mapping; never install server-local IDs as local pointers.
The existing native snapshot checker proves graph completeness only where a
complete native graph is actually requested, not that whole graphs should cross
the network. The ordinary browser currently still loads complete selected CAFs;
replacing that path requires projection/rendering parity before activation.

Blueprint ResRef occurrences and instantiated objects are distinguished in the
snapshot. Runtime objects materialized from references get server handles when
they are actually created, with explicit owner/reference relations. They do not
automatically become inline authored items. Editing their membership/state stays
disabled until the inventory/blueprint family can preserve native serialization
and coupled resource ownership. Client-only display models have no server binding.

The owner captures the subscribed projection at commit S and registers interest
at the same boundary before later commits can pass it. It then stages immutable
bytes/bindings in bounded chunks while retaining changes after S. The client installs the view
and acknowledges S, then applies queued changes in order. If buffered changes,
snapshot lease or transfer limits expire, discard the incomplete view and issue
`resync_required`; never render half an installed graph or guess over a gap.

A change batch includes incarnation, subscription generation, delivery sequence,
workspace commit sequence, affected document before/after revisions, referenced
resources and typed row arrays. Only documents and field/visual families in the
authorized interest set are delivered. Delivery sequences are per subscription
so commits to unrelated documents do not look like packet loss. Changes spanning several subscribed
documents install together; authorization filters cannot disclose hidden objects
or leave a visible membership relation pointing to an inaccessible instance.
Unsupported visibility combinations reject the subscription/operation.

Typed rows describe authoritative after-state and exact lifecycle/membership
changes. Ordinary examples, with future families enabled only after their gates:

| Family | Example payload / client action |
| --- | --- |
| `localized_text_changed`, `text_strref_changed` | Object handle X, field ID, language/gender/presence/text or StrRef, new field version. Change that native value and invalidate affected labels/details. |
| `object_transform_changed` | X, accepted transform and transform version. Update the existing replica and spatial/render data. |
| `object_equipment_changed` | Owner X, slot Z, previous item handle and accepted item Y (or null), component version. Resolve X/Y through the replica map and update the slot/body presentation. |
| `inventory_membership_changed` | Item Y, old/new owner, exact accepted pack cell/category and collection versions. Apply together with equipment/displacement rows. |
| `objects_created`, `objects_destroyed` | New server handles with complete bounded state/bindings, or exact handles removed. Initialize/remove replicas in the same batch as their ownership links. |
| `area_tiles_changed`, `resources_changed` | Explicit affected cells/door handles or resource key/revision/digest and derived-data invalidation. Never encode “reload the editor” as the normal event. |

For “X equipped Y”, any displaced item, pack movement and visible native policy
side effects are included in that same committed batch. Emitting only the slot
assignment would leave replicas inconsistent and fails acceptance. Event rows
come from the server's prepared/committed effect set, not an echo of requested
client intent. Every migrated operation needs an event completeness test.

Client installation is a prepare/apply boundary: validate ordering/revisions,
resolve all handles, acquire referenced assets/new-object state, reserve memory,
then publish the whole batch before UI/render observers run. A partial native
apply failure invalidates those replica graphs and requests a snapshot; never
show the partial state as current. Within the bounded receive window, exact
duplicate deliveries are ignored by sequence and a different payload for that
sequence is a protocol error. Older deliveries below the retained window are
dropped as stale; they can never apply again. No unbounded digest history is kept.
No client authorization policy or random gameplay callback is rerun to derive
values the server has already decided.

Keep replicas and downloaded source bytes separate. Object events update live
objects without downloading the complete changed CAF. Catalog head revisions
mark older cached documents stale for future loads, while existing replicas stay
usable at their event revision. New opens/reference loads fetch the exact current
bytes before calling synchronous loaders. Resource/asset replacement events wait
for their dependency closure before publication. Old files/textures are released
only after their consumers finish, following the browsing cache lifecycle.

Use incarnation-scoped resource keys and server handles to retain selection, camera, active
tabs and controls while labels reorder. Sorting a renamed tree row must preserve
the selected resource, not the old row index. Scalar/name changes do not regenerate
minimaps. Terrain/tileset changes invalidate only the affected derived maps; retain
the visible-placeholder/publication behavior established by the browsing slice.

<a id="legacy-component-design-retries-pending-work-and-personal-history"></a>

### Component Design: retries, pending work and personal history

One client connection owns one durable request stream for this workspace, with
one submitted mutation in flight initially. Additional captured intents wait in
a bounded local FIFO; independent clients still submit concurrently and the host
serializes admission. Coalesce only unsent slider/drag intent for the same target.
Dependent intents wait for the previous result. Advance their unsent guards only
through the expected successful local predecessor; an intervening remote change
requires review, not silent refresh of a precondition. Never rewrite or
automatically rebase a submitted payload after a conflict.

The server allocates stream numbers monotonically and returns a random resume
secret over the authenticated connection; store only its hash at the server.
Freshly admitted local sessions use the existing local access policy. A secret
proves ownership of that retry stream, not verified remote user identity. Resume
also checks the current trusted grant. Future verified principals/roles must
replace the local admission policy before remote editing is claimed.
Allow one active connection to own a stream; a second resume receives busy until
the old attachment ends. This prevents simultaneous outbox writers from treating
the same next sequence as independent work.

Terminal sequences advance strictly. Retain up to 1,024 recent terminal outcomes
per stream; a persistent high-water mark and retained floor remain even when old
outcomes expire. Below the floor returns `outcome_expired`, never “not seen” or
permission to reapply. A sequence gap rejects. The most recent unacknowledged
outcome remains pinned while its stream lease is valid. Retired/missing streams
cannot be resurrected by replay; an explicit open allocates a new number.

Outcome queries distinguish queued/in-flight, terminal, expired, and definitely
not committed. In the same incarnation, absence from disk is not proof of failure
while the request is queued/preparing. After recovery under a new incarnation,
absence at the stream's next sequence means the old request did not commit. Its
old object handles still cannot be executed: preserve the user's intent for
review against a fresh view. An exact durable duplicate is answered before live
target resolution, so a successful request remains recognizable after deletion
or server restart. A changed payload at the same identity always rejects.
The old incarnation/grant in a retained request may identify its outcome, but
cannot authorize new execution. Outcome access still requires the currently
authorized stream owner; a new grant never silently rewrites an old request.

Before sending, the client durably writes the immutable request and resume
metadata into its ordinary per-user application-data directory, separate from
the disposable resource cache and project. Use an owner-only file per stream,
atomic replacement with checked file/directory synchronization, and a unique
session directory so two clients never write the same outbox. Failure to record
pending work stops submission. Keep the last known result until the client has
installed the matching view or a newer authoritative snapshot covering that commit.
After recording that completion, send the cumulative `outcomes_applied` watermark.
Closed documents need no replacement view: discard their replica/history scope
and reconcile the outcome without automatically opening or downloading them.
Any still-subscribed affected views must reach the committed revision first.
Do not put resume secrets in recents, logs, crash diagnostics or project exports.

Closing a tab is local; committed edits cannot be discarded. Closing/disconnecting
with unknown outcomes preserves the outbox. An owning client still stops its
server normally; the next session recovers the workspace store and queries the
outbox before offering retries. Application restart does not automatically execute
saved intents or guess an endpoint's identity. Reconcile only after reconnecting
to the matching workspace. Corrupt outbox data is retained with a diagnostic and
never sent. Best-effort unsent form/drag drafts have no Saved promise.

Personal history remains a client-owned ordered stack of its successful operation
references, labels and local presentation context. Remote changes never become
local undo entries. The server stores the bounded typed inverse/forward data and
dependency versions of accepted operations; it has no independent per-user UI
stack. Undo validates the original author/stream's authority and the full recorded
dependency set against current state, then commits a compensating operation.
Successful undo supplies the versions required for redo. New local edits clear
the relevant redo branch; remote edits do not blanket-clear history.

Example: A changes creature First Name; B changes Last Name. A's undo validates
First Name's version and preserves B's Last Name. If B changes First Name, A's
undo conflicts even if B eventually restores the same text. Conflicting undo
keeps the history entry and displays current state; it cannot silently restore a
whole saved document. History transitions wait for the outcome and committed view.

Consecutive edits by the same stream must support consecutive undo/redo. Store
each history entry's before/after values and version guards. When its conditional
compensation restores a recorded state, advance matching guards in that stream's
retained history to the new committed version: match the exact handle, conflict
unit, restored value and recorded version, never value equality alone. Include
these guard changes in the compensation transaction. Scan at most the bounded
128 history entries; do not create an unbounded lineage journal. Do not advance
another stream's guards. Example: A→B→C by one stream can undo to B then A and
redo to C despite monotonic field versions. If another stream changed the field
between those edits, its different version prevents the older guard from matching,
even if the text matches. Read-only policy dependencies still validate their
recorded guards; families with additional dependencies need explicit tests.

Retained inverse data and any family-required history payloads are bounded; eviction tells the client
which entries expired before they can be offered as executable. New operations
may evict oldest unpinned history, but never pending file payloads, protected
request outcomes or active snapshots. If required data cannot fit, reject before mutation.
Deletion/recreation undo, once migrated, creates new live handles and rewires
references with creation/membership events; it must not resurrect stale handles.
Cross-incarnation target/history remapping remains deferred with persistent
identity. Within-incarnation reconnect preserves history only for still-live
targets and retained inverse records; otherwise report explicit expiration.

<a id="legacy-component-design-file-publication-and-recovery"></a>

### Component Design: file publication and recovery

Editing readiness binds ordered dependency resolution and native schemas for the
incarnation. Retain the proposed verification of installed HAK/TLK/override and
schema digests before enabling authoring; differing rules remain read-only.
No dependency downloads are added. Startup hashing costs O(dependency bytes) and
requires measurement; it is not part of the recorded browsing startup timing.
Resource-dependent service replacement invalidates the incarnation/handles and
requires rebinding. Keep dependency files unchanged while the server owns them.

The first file publisher processes one complete pending batch on the owner:

1. Validate every pending row, payload length/hash and destination before writing.
   Check all target hashes: each must equal its recorded previous value or the
   desired value. An absent/unexpected existing-file target is a conflict.
2. For each target still at its previous value, write the captured new bytes to a
   checked temporary file on the same filesystem, preserve required permissions,
   synchronize the file, replace the target and synchronize its directory. Keep
   durable namespace creation in this contract; unchecked stream flush is not
   enough. Never rerun the original command to reconstruct the bytes.
3. For targets already at the desired value, verify and synchronize the target
   and directory again. A crash after rename but before directory synchronization
   must not cause recovery to treat a mere matching read as durable completion.
4. Once every target is durable, remove the pending batch/file rows in one durable
   database transaction and advance the file-completion watermark. Retain retry
   receipts and any still-valid bounded undo data under their own policies.
5. Allow queued file-based loads/transfers and the next mutation. Derived minimaps
   use their existing invalidation path and do not delay durable acceptance.

No per-file completion table is needed initially: desired hashes recognize
already installed files, and the entire pending batch is kept until final cleanup.
Before accepting a later edit to the same file, that cleanup must be durable.
This prevents replaying an older pending version over a later saved version.
If a failure occurs after some file replacements, finish the accepted batch on
recovery. Do not roll back a success that clients may already have observed.

| Interruption / failure | Required result |
| --- | --- |
| Preparation fails or cancellation before acceptance | Native committed state and authored files unchanged; discard prepared data. No success notification. |
| Database write/commit is uncertain | Stop writes and reopen/query the original request outcome. No success until durability is established. |
| Crash after database acceptance, before any file write | Recover the complete desired batch, write it, then advertise readiness. |
| Crash between two file replacements | Files may temporarily differ in age. Finish all recorded replacements before serving the workspace; never expose that mixture as a coherent snapshot. |
| Crash after all files, before/during pending cleanup | Verify/re-synchronize already installed files and retry cleanup. Preserve the original successful request outcome. |
| File write/sync/rename or cleanup fails | Keep the accepted batch, report publication blocked, stop new mutations. Existing live views/outcome queries remain usable; new file-based loads cannot read partial results. |
| Target contains unexpected external changes | Preserve the external file and pending bytes, stop publication/admission and report the exact path. Operator resolution is explicit; no silent overwrite or pending-record deletion. |

Multi-file replacement is recoverable as a unit for the server, not atomically
visible to an arbitrary filesystem reader. An external tool can observe a partial
batch while publication is in progress. Consistent copies and version-control
operations need the quiescence boundary below. Single-file edits use this same
batch path with one row; they do not pay for a second bespoke recovery protocol.

<a id="legacy-component-design-version-control-copies-and-history"></a>

### Component Design: version control, copies and history

The user expects projects to work with ordinary version control; Git is an example,
not a mandatory service. Track the native manifest/resources and intentionally
shared authoring settings. Keep database/rollback-journal files, owner locks,
pending temporary files, local retry secrets and derived caches out of version
control. Existing tree enumeration already excludes Git metadata and `.rollnw`
(`tools/client/project.cpp:1104`); tree hiding is not a Git ignore rule. Document
appropriate ignore entries when editable project creation is implemented. Do not
rewrite an existing user's ignore file as part of this design revision.

Automatic save and a version-control commit are separate. Every accepted edit is
durable immediately and reaches native files automatically; users choose the
meaningful changes to stage/commit. Never run `git add`, commit, checkout or merge
as an automatic consequence of editing. Preserve existing native serialization
formatting; avoid incidental rewrites of unaffected files to keep diffs useful.
Undo remains a bounded semantic operation on current server state; Git records
user-selected project history. Neither replaces the other's behavior.

The user explicitly wants multiple points of safety: pending database bytes
protect accepted edits during file publication; native files hold the durable
working project; version-control commits preserve chosen historical states.
Keep each responsibility narrow. Version control does not make it safe to drop
pending bytes before file writes succeed, and pending-write recovery need not
become a permanent archive of the whole project.

The user also suggested a possible explicit
`server.version_control.commit <message>` command. Retain this as a later design
option, not a feature required to finish autosave. The server could pause mutation
admission, drain pending writes, hold a quiescent boundary while committing the
agreed authored-file set, return the revision/result and then resume edits.
A provider-neutral command name does not require a general backend framework;
support one concrete provider first if this is pursued. Its cost is provider
integration and a write pause during capture/commit, which needs measurement.
Failure leaves auto-saved project changes intact. Before enabling it, define
tracked/untracked/staged-file selection, permissions, ignore rules and outcome
reconciliation after an interrupted provider operation. Do not steal existing
staged changes or blindly repeat a commit with an unknown result. No provider
commands or repository changes are executed by this design revision.

For an external commit, consistent copy or branch change, the simplest supported
workflow is **stop editing, drain pending writes, close the owning server, then
use the VCS/copy tool**. A successful file-completion barrier identifies the durable
commit watermark, but it is not by itself a lock against subsequent client edits.
Any later in-app integration must hold a quiescent boundary throughout capture;
no Git-specific automation is added to this foundation.

Ordinary `git diff`/status can run during editing, but it shows files written so
far, not necessarily the latest accepted batch. Never run checkout, reset, merge
or external authoring concurrently with the server's writes. If graceful shutdown
cannot drain a pending batch, report it and preserve the database; closure alone
must not claim a clean files-only snapshot. Recover/drain before branch changes,
otherwise the next open may detect a pending-file conflict. Changes made while
the server is stopped and the queue is empty are read normally on the next open.

A coherent native-file copy/export can be taken after the same drain/quiescence
boundary. It includes all authored files and a completion watermark if produced
by the application; it is not a backup of retry metadata/history. A metadata-only
SQLite backup cannot restore a project. A complete operational backup needs both
the project files and matching private metadata captured under one quiescent
boundary. Never copy only the main file of an open SQLite database.
Independent copies/restores must establish a new retry domain before editing so
old outboxes cannot replay into a different history. The exact restore/fork user
workflow is an unresolved later gate; do not infer a safe restore just from path
or content equality. No project backup/version-control UI is added now.

After durable file publication, reclaim pending payload rows. Retry receipts and
bounded inverse records can remain; immutable transfer bytes are owned by their
bounded transfer lifetimes, not a permanent full-resource archive. No vacuum on
the edit path and no lifetime create/delete quota inherited from a catalog cap.
SQLite free-page retention and physical disk pressure still require testing.
File backups and VCS are user workflows, not substitutes for acknowledged-edit
crash recovery while pending bytes have not reached the project directory.

<a id="legacy-critical-details-initial-bounds-and-cost"></a>

### Critical Details: initial bounds and cost

These are **proposed policy limits for the first property implementation**, not
measured capacity or performance claims. They do not establish acceptable limits
for whole-module blueprint jobs, which remain a separate gate. The withdrawn
full-store metadata/content caps have no authority in the revised design.
Advertise the active limits below, check before allocation and reject excess
explicitly. Bounds are fixed protocol constants until actual
measurements justify revision, not a new configuration framework.

| Boundary | Initial limit and overflow policy |
| --- | --- |
| GNS messages / peer queues | Retain 64 KiB encoded messages and 256 KiB transport queues. Application control queue 128 KiB; at most one bulk chunk enqueued to GNS, using existing 24 KiB raw chunks. Backpressure first; resync/disconnect if control cannot drain. |
| Active clients / retry streams | Eight clients; 256 retained streams per workspace. Stream lease seven days since authenticated activity; expired streams reject, never replay. One mutation in flight per stream. |
| Local unsent intents | At most 64 rows of captured intent / 256 KiB total. Coalesce before submission only; otherwise show queue-full. Submitted requests are immutable. |
| Authoring request | 1..128 homogeneous rows, 16 KiB UTF-8 per text value and 64 KiB total encoded request. Duplicate target+field rows reject. Both text and encoded-message limits apply even when JSON escaping expands a string. |
| Prepared commit | At most 16 affected documents, 16 MiB serialized editable document each, 64 MiB total new serialized bytes. The observed 4.29 MB area fits. Larger resources remain browsable under the existing 256 MiB transfer cap; their editing is unsupported until a measured bound revision. |
| Live graph admission | 64 loaded document graphs, 100,000 mapped objects, 128 MiB total serialized source bytes. Evict unsubscribed graphs or reject new interest. These are admission bounds, not a claim that native allocations equal serialized size; peak native memory is a required measurement. |
| Catalog | Retain the existing 100,000 active catalog-row bound, including synthetic maps. No complete-project SQL ingestion, 16 GiB SQL content quota or cumulative deleted-resource row cap. Catalog exhaustion rejects enumeration/admission visibly; pending capacity does not depend on past create/delete cycles. |
| Pending file writes | One accepted batch, within the prepared-commit bounds above, until all files and SQL cleanup are durable. Stop admitting new mutations while blocked; never discard pending payloads to free space. Bounds concern current outstanding bytes, not lifetime edits. |
| One assembled change batch | 1 MiB decoded owned payload and 4,096 typed rows; parts fit transport limits. Larger operation effects reject before commit. Cap buffered changes after a snapshot at 256 batches / 8 MiB; overflow requires resnapshot. |
| Snapshot/transfer retention | Snapshot content is a subscribed display/inspection projection, not a complete native document. Proposed 120-second no-progress lease; one bootstrap per peer. Retain the four-resource request batch and bounded 24 KiB decoded chunks. Exact projection/capture/decoder budgets require the field audit and measurements below; the withdrawn full-state draft's per-peer 128 MiB / global 256 MiB capture budgets are not adopted. No snapshot SQL archive. |
| Personal history | Proposed 128 entries / 32 MiB typed inverse data per client stream, 512 MiB total retained inverse data. No automatic archive of all document versions. Evict eligible history with notification or reject; never evict pending writes to satisfy this budget. |
| Durable outcomes | Up to 1,024 recent outcomes per stream, 4 KiB each and 256 MiB total. Preserve the last unacknowledged outcome within its lease; advance a persistent floor when pruning older acknowledged outcomes. Diagnostics capped at 512 UTF-8 bytes; current conflicting values come from a view, not an unbounded outcome. |
| Counters / locators | Positive stream/commit counters and incarnation-scoped resource keys/revisions; zero denotes the initial commit/terminal/acknowledgment watermark. No signed-64-bit counter wraps; exhausted writes reject. Live handles retain the existing 32/8/24-bit layout and invalid sentinel semantics. Snapshot graph nesting at most 64, structural paths at most 1 KiB; malformed/unsupported graphs reject. |

Terminal records that cannot fit the result bound are a prepare-time rejection,
not a post-commit encoding surprise. Preflight event fragmentation and outcome
encoding before entering the transaction. Reserve rollback-journal/temporary
headroom in disk checks, but regard free-space checks as advisory: every actual
write/sync/commit must still be checked.

The common path is a small field batch over an already loaded graph: indexed
handle/field lookup, validation, full affected-document serialization, one durable
transaction and a small typed event. Payload work on the server is O(changed rows +
affected document bytes), plus commit I/O. The initial store also performs bounded
SQL metadata scans for outcome/history quotas and collection; it does not read
all current resource bytes on each edit. Measure these scans before adding more
cached counters. Client normal-update cost is O(delivered rows + affected presentation work),
with no full-document download for a scalar edit. Additional logical disk retention
is the pending batch plus bounded receipts/history/transfer data and transactional
overhead, alongside ordinary project files. SQLite's allocated file can retain
free pages after deletion.

Access patterns: input/output rows and serialization buffers are contiguous linear
passes; handle/component lookup is indexed/random and cold relative to rendering.
Partition typed row arrays by family rather than dispatching an arbitrary variant
per field. Native object pointers remain necessary borrows at the existing kernel
boundary; resolve them once, never retain them across service generations, and
never send them to a worker or store them in a protocol/history record. Runtime
object layouts and scheduler architecture are not restructured by this design.

Proposed gate retained from the earlier plan: warm local small edits should reach
Saved at p95 <=100 ms; local transient gesture feedback should appear by the next
rendered frame with no client synchronous I/O in that preview path. This is a
target, not a result. Record event->preview, queueing, validation, serialization,
SQLite commit, receipt, replica install and next-present separately. Client outbox
durability occurs on submission, not every pointer movement; measure its UI cost.
If it violates the target, move owned file bytes to a bounded I/O worker after
measurement, without moving native object access or changing acceptance semantics.

<a id="legacy-batch-transform-contracts--data-flow"></a>

### Batch Transform Contracts / Data Flow

All transforms use spans/owned vectors and explicit capacities; a single request
uses the same path with count one. The workspace owner, its SQLite connection,
active UI selection and one history-step action are true singleton states, not
reasons for separate singular mutation implementations.

| Transform | Input -> output | Owner/lifetime; invalid input behavior |
| --- | --- | --- |
| `decode_workspace_messages` | Bounded wire strings -> owned versioned headers and family arrays | Transport copies before releasing GNS buffers. Output capacity mismatch leaves output untouched; malformed messages produce no actionable rows and a bounded protocol error. |
| `lower_edit_intents` | Captured UI target/field/value rows -> immutable typed server-handle requests | Client captures the replica mapping and field version at the action boundary. Unmapped/stale/unsupported targets reject locally; server validates again. No borrowed DOM/native address survives capture. |
| `resolve_edit_targets` | Trusted session indices + request rows -> dense native target/dependency rows | Server owner resolves exact live handles and authorization. Empty batches no-op; duplicates, foreign membership, bad versions or grant fail the whole operation before mutation. |
| `prepare_workspace_changes` | Validated native intents + current committed state -> owned before/after resource bytes, inverse records and object-event arrays | Kernel owner only. All changed data and side effects captured, no observer publication. Bound checks/serialization failure restore committed live state or fence the host. |
| `commit_workspace_changes` | Prepared records + request identities -> durable terminal outcomes and committed sequences | SQLite owner; one atomic transaction per admitted request initially. Unknown storage result fences writes and requires outcome lookup. No worker owns kernel objects. |
| `publish_object_changes` | Durable prepared rows -> server native state, subscription change batches and affected-query markers | Owner-thread publication, then notifications. Failed post-commit publication forces recovery/new incarnation; it cannot turn committed state into rejection. |
| `apply_replica_changes` | Complete ordered event batch + server/local handle map -> updated local native objects and typed presentation dirtiness | Client UI/kernel owner. Validate/acquire/reserve first, apply once atomically. Stale incarnation drops; gaps/invalid targets request resnapshot with affected views unavailable. |
| `serve_resource_batches` | Authorized catalog key/revision/offset rows -> bounded complete-correlated chunks | Capture immutable source bytes after the file barrier, with bounded retention/invalidation on replacement. Reject unknown, expired, oversized or invalid offsets. Never read a partial batch or serve arbitrary paths. |
| `write_pending_file_batches` | Versioned batch header + ordered unique-path rows (expected hash, desired hash, length, owned bytes) -> durable native files + file-completion watermark | Server owner; input retained until every file and cleanup transaction is durable. First version supports existing-file replacements only. Reject malformed/out-of-budget rows before admission; I/O/conflict after acceptance preserves the batch and blocks new mutations. |
| `recover_pending_file_batches` | Validated committed pending rows + existing native files -> completed writes and empty pending payload table | Startup owner, before catalog/native loads. Same publisher as normal drain; count one uses the same array path. Corruption, unexpected targets or failed sync blocks readiness with a diagnostic. |

Data flow for the first normal edit:

```text
Details field commit
  -> capture server ObjectHandle + field version
  -> persist immutable pending request -> GNS submission
  -> authenticate / deduplicate / validate full typed batch
  -> native prepare -> serialize affected documents -> atomic durable commit
  -> publish server objects -> correlated outcome + typed object changes
  -> client prepares/applies replica batch -> affected view refresh
  -> Saved/history transition; ordinary project files catch up automatically
  -> durable pending-payload cleanup -> admit the next edit
```

Client command integration must distinguish **permission to submit** from
**permission to mutate local authored state**. A connected workspace keeps the
native local-write/save guards enabled. Migrated command registrations declare
their explicit authority family and route to submission; a negotiated per-family
capability enables the corresponding controls. It must not clear a global
read-only flag and thereby enable unmigrated direct UI/script writers. Local
replica publication uses the trusted apply path, without local file saves,
command redispatch, another outbound request or local undo registration.

<a id="legacy-implementation-map"></a>

### Implementation Map

Create only the files used by each phase. Use current snake_case names, flat owned
records, span batches, RAII resources and existing GoogleTest fixtures. No RPC
registry, entity-ID wrapper framework or server dependency on RmlUi/SDL/client
command callbacks is required.

| Component / files | Responsibility and reuse |
| --- | --- |
| Rework uncommitted `lib/nw/server/workspace_store.{hpp,cpp}` | Replace complete ingestion/resource-version storage with pending batches, outcomes and bounded inverse records. Reuse reviewed owner lock, RAII SQL handling and OpenSSL helpers. Reclaim file payloads only after complete durable publication. |
| Reuse/review uncommitted `lib/nw/server/workspace_files.{hpp,cpp}` | Checked relative paths, locks, file/directory synchronization and same-filesystem replacement. Use `nw::path_to_string`; retain only helpers needed for pending writes. No new filesystem or resource-manager abstraction. |
| New `lib/nw/server/workspace_protocol.{hpp,cpp}` | Explicit v1 codecs, capabilities, limits, family row types and canonical request digest input. Reuse `protocol_json` and bounded transport/chunk patterns. |
| New `lib/nw/server/workspace_authority.{hpp,cpp}` | Owner-thread handle/document table, admission, field versions, prepared changes, commit/publication and subscriptions. Calls native semantic helpers, not client handlers. |
| New `lib/nw/objects/localized_changes.{hpp,cpp}`; modify `tools/client/object_locstring.*`, `object_edits.cpp` | Move/reuse only the kernel-side localized-string read/write and validation/application batch needed now. Keep UI labels, captured actions, history closures and native local-save adapters in client files. Existing local semantic tests must continue to pass. |
| Modify `lib/nw/server/browser_catalog.*`, `browser_protocol.*`, `transport_gns.*`, server CMake and `tools/server/main.cpp` | Add mutable-workspace mode and committed resource versions beside immutable browsing. Reuse dependency-first transport, diagnostics and sibling-server lifetime. Keep existing gameplay admission independent. |
| New `tools/client/edit_session.{hpp,cpp}`, `workspace_changes.{hpp,cpp}` | Bounded outbox/streams/outcomes, subscription state, server-to-local handle bindings, typed replica application and view dirtiness. Reuse browser session resource transfer/cache paths and existing native/render notifications. |
| Modify `tools/client/command_bus.*`, `toolset_backend.*`, `workspace.*`, workbench/frame/view files | Explicit submission capability, pending/saved/conflict state, personal history references, affected-object refresh and existing Save/Close behavior. Reuse current Details fields and tab/navigation UI. |
| Modify `tools/client/local_server.*`, `project.*`, `resource_document.*` as required | Owned editable mode, autosave/file-completion status, checked shutdown drain and project metadata ignore guidance. Preserve native files/read-only browsing. A partially successful file-write batch is never the acceptance transaction. No automatic Git commands or complete-project SQL import. |
| New `tests/server_workspace_store.cpp`, `server_workspace_protocol.cpp`, `server_workspace_authority.cpp`, `server_workspace_processes.py`, `rollnw_client_workspace_replication.cpp` | Crash/transaction, schema/limits, semantic conflicts, independent process and replica/UI tests. Extend existing local-server, object-edit and browser suites rather than duplicating their semantic fixtures. |

The store/authority/protocol remain in `nw-server`, linked with the already
available SQLite/OpenSSL dependencies. Native localized changes belong in `nw`
so server and client can reuse them without a dependency cycle. Do not link the
headless server against `rollnw_client_core` merely to reuse client undo wrappers.
Later families extract only their own audited native transforms when migrated.

<a id="legacy-build-sequence-and-acceptance-gates-1"></a>

### Build Sequence and acceptance gates

Finish these gates in order. Gate 1 now has Linux pending-write verification;
the superseded full-store results below remain historical. Passing a codec test
cannot enable editable controls before the new durable/recovery gates pass.

1. **Storage gate (Linux passed; Windows unverified).** Replace the experiment's full-resource database
   with pending-write transactions/outcomes, checked file draining, recovery and
   an owner lock. Use temporary projects. Test one-file edits and a two-file
   batch interrupted between replacements; recover before readiness, retain
   receipts after payload cleanup, and prove untouched files were never imported
   or rewritten. Repeated edits must not retain every old resource version or
   tombstone. Test startup with no pending writes, safe external changes between
   runs, blocked publication and clean shutdown. No editable UI, automatic Git
   action or UUID/object-identity migration.
2. **Live protocol gate.** Implement handle bindings, capabilities, bounded
   requests/outcomes, stream reconciliation, snapshot barriers and typed events.
   First complete the gameplay-sized display/inspection field audit below and
   compressed binary frame contract; whole native graph transfer does not pass
   this gate. Measure normal display bytes separately from editing subscriptions.
   Use native area/creature fixtures and exact live handles. Verify stale versions,
   forged types, wrong owners, revocation, duplicates, gaps and failed delivery.
   Keep read-only hosts/clients functioning and reject incompatible combinations.
3. **Normal property gate.** Extract the localized-field native transform and
   route the existing Details actions through it. Enable only the three declared
   fields on negotiated editable sessions. Two clients edit one ordinary creature
   and an area, observe typed events, undo/redo, retain selection/camera/tabs, and
   reopen persisted state after server restart. A scalar edit must not transfer
   its complete CAF or replace the whole workspace DOM on observers.
4. **Recovery/interaction gate.** Exercise concurrent independent/conflicting
   fields, dropped replies, disconnect during commit, client close with an outbox,
   restart with new handles, resource-transfer contention, caches and file-write
   failure. Existing read-only controls and unsupported authoring paths remain
   guarded. Finish source-integrity, own-versus-attached lifetime and graphical
   checks, then record Linux and Windows evidence separately.
5. **Foundation review.** Review the measured costs and complete coverage of this
   family before migrating another. Full inventory, terrain, lifecycle and
   multi-document jobs each need their family-specific design/test gate from the
   retained ledger. The next family is not automatically equipment. Tab presence,
   verified remote access, playtesting, gameplay and parallel simulation keep
   their later-stage gates.

Required acceptance matrix:

| Scenario | Required observable result |
| --- | --- |
| A changes First Name; B changes Last Name from the same snapshot | Both accepted, both views converge, whole serialized document includes both changes. No document-wide false conflict. |
| A and B change the same field | Exactly one first-version request succeeds; the other gets a durable conflict and retains intended text for review. Current value/version is obtained from the view. |
| Independent-field undo vs overlapping undo | Personal inverse preserves unrelated remote work; overlapping version conflicts including change-away-and-back. Redo uses the undo's accepted dependency versions. |
| Consecutive personal undo/redo | A→B→C can undo twice and redo twice. Only matching guards in the originating stream advance through compensation; interleaved remote writes, even back to equal text, prevent unsafe rebasing. |
| Server handle slot reused / fabricated type | Old or mismatched complete handle cannot address the new object. Validating ID alone is insufficient. Null/invalid targets and reserved versions reject before native access. |
| Snapshot and subsequent edits overlap in time | Complete state at S followed by exactly the ordered relevant changes after S, or explicit resnapshot on overflow; never a mixed graph. |
| Lost outcome before/after commit; reconnect under a new incarnation | Reconcile original request identity to committed/rejected/not-committed/expired. Exactly-once effects within retained outcomes; never re-execute old handles because a timeout occurred. |
| Same sequence with changed bytes / expired stream | Duplicate conflict or expiration, no mutation and no recreation of the old stream. |
| Client receives outcome before changes, or vice versa | One completion/history transition after both requirements are satisfied; later snapshots can cover already committed edits. Closing the tab reconciles its outcome without reopening it; acknowledgments never skip pending active views. |
| Process interruption at each storage boundary | Recovery installs the entire accepted batch before readiness or preserves the previous files if acceptance never committed. Keep all pending bytes until complete file durability; no acknowledged edit disappears. |
| Post-commit server publication failure | Durable success remains queryable; host fences/restarts its incarnation instead of broadcasting a partial graph or reporting rollback. |
| Client replica apply failure / unknown event family | Affected views become unavailable and resnapshot; no partial state displayed as current, no silent dropped event. |
| Names on large/native/nested documents | Existing serializers preserve all non-target fields and referenced/nested items. Include the 4,291,754-byte CAF, median area, native blueprint and opaque module-owned assets. |
| Queued bulk transfer with ordinary edits | Control/outcomes are scheduled before further bulk; bounded queue/memory, measured Saved latency and no rendering network lookup. |
| Disk full, permissions, failed sync/rename, external writer | No false Saved. Pending writes survive; external conflicts preserve both versions and block publication/new edits. Existing accepted edits stay saved even if project-file publication fails. Cache/minimap failure does not undo content. |
| Files, VCS and second owner | Clean drain/close leaves ordinary diffable native files; private pending metadata is excluded from VCS. No automatic Git operations. A second writer is rejected; external changes between clean runs load normally. A failed drain is explicit and blocks claims of a coherent files-only copy. |
| Retry after payload cleanup | Original outcome stays queryable after its resource bytes leave the DB; duplicate delivery cannot execute the operation again. |
| Pending capacity and untouched files | Many completed edits reuse pending storage; no cumulative tombstone/version count. Unknown/unchanged files retain exact bytes and are not copied into the database. |
| Partial feature enablement | All non-migrated command, script, drag and direct native-write paths still reject. Names/selection/navigation and shell actions remain usable. |

Crash tests terminate independent server processes before transaction, after each
resource/outcome update before COMMIT, after COMMIT before native publication,
after publication before reply, between file replacements and during cleanup. Inject SQLite write/sync
failures and use a fault-capable filesystem/VFS test for durability ordering;
SIGKILL alone tests process recovery, not sudden power failure. Cover rollback
journal recovery, corrupt pending payloads, interrupted metadata initialization,
cleanup failure and both clean and dirty shutdown. Never run destructive fault tests against the user's project.

Reuse the existing no-dependency fixtures and Awakening's 40 HAK/custom TLK,
with two independent clients that receive no source project path. Measure at
least 200 completed small edits after warmup, plus large-CAF cases, once with an
idle link and once while transferring a large resource. Record dataset hashes,
build, storage/filesystem, driver, renderer and exact workload. Report p50/p95/max,
bytes encoded/written/sent, peak native and queued memory, and file-publication lag;
do not fold warm serializer timing into a durable-latency claim. Check native
Wayland alongside the recorded user testing, AMD/X11, and a real Windows run.

<a id="legacy-decision-register-and-simplification-review"></a>

### Decision register and simplification review

| Question | Disposition |
| --- | --- |
| Live objects addressed by UUID or an editor-only entity table? | **Decided by user:** server `ObjectHandle`, scoped by incarnation; local replica mapping only. |
| Whole-document refresh for ordinary view updates? | **Decided by user:** typed object change batches, including complete coupled effects. Snapshots are for initialization/recovery. |
| Default snapshot content? | **Decided by user:** display should be comparable to a gameplay client; add only the data required by the active editing view/tool. Full native documents and container contents are not default display payloads. |
| Compression? | **Requested by user:** include compression in the design. Use existing Zstd and bounded raw/compressed binary frames; measure projected content and actual wire bytes/CPU before choosing the level. |
| Accepted edits versus manual Save? | **Decided by user:** automatic saving for every accepted edit. Durable pending bytes/outcome precede client success; native files follow automatically. Ctrl+S may wait for file completion but is not required for durability. |
| Complete workspace database? | **Rejected by user.** Keep ordinary project files, store only pending changed-resource payloads plus bounded receipts/history. One pending batch initially; recover file completion before readiness. Old full-store tests do not pass this gate. |
| Client or server discovers the impact? | **Decided by user:** client submits the operation/arguments; server collects affected objects/documents, prepares complete effects and publishes to relevant subscriptions after durable acceptance. |
| Version control? | **User expectation:** ordinary files remain suitable for VCS. Autosave does not create VCS commits; private runtime metadata is excluded. Consistent external operations require drained, quiescent files. |
| Conflict/history/retry policy? | **Specified:** field/component versions, personal conditional compensation, immutable stream requests, bounded retained outcomes and explicit expiration. |
| Persistent game-object identity / UUID usefulness? | **Decided by user, 2026-11-11:** document paths identify roots; existing UUIDs identify inline authored area descendants for recovery. Live identity remains ObjectHandle. Missing-ID bootstrap must be durable before compact edits; browsing does not stamp IDs. Copy/move/rename policy and cross-incarnation personal-history continuity remain gated. See the persistent-target decision below. |
| Full editing families, presence, remote access, gameplay/vault/travel and concurrency? | Retained later stages, not silently implemented as part of this foundation. Family-specific designs are still required. |

Simplification applied: no new live ID allocation layer; no normal full-document
view replacement; no second editor/command registry; no callback replay journal;
no per-frame durable writes; no persistent client resource cache; no eager loading
of every area; no complete-project database bootstrap; no indefinite document
version archive; no cumulative tombstone quota; no per-file progress table;
no group-commit timer or kernel worker. One pending batch removes overlap,
coalescing and older-version replay cases. Native serializers and checked file
publication are reused; approximation is inappropriate for authored bytes.
Arrays carry typed batches, and existing handles/native transforms stay at the
kernel boundary. The unresolved persistent-identity choice is isolated
instead of being silently resolved by the available UUID member.

<a id="legacy-design-verification-and-final-self-check"></a>

### Design verification and final self-check

- Source inspection confirmed handle packing/reuse, complete-handle validation
  requirements, current serializer/field schemas, native item/reference shapes,
  command/direct-write boundaries, transport limits and existing SQLite linkage.
  The 2026-10-27 read-only inspection supplied the counts/size distribution above.
  The 2026-10-28 revision re-read blueprint discovery/publication and VCS/tree
  handling; it did not run a new corpus survey.
- The design is traced against the acceptance matrix, including independent
  fields, coupled events, late outcomes, missed deltas, crash boundaries, partial
  feature enablement and pending-file conflicts. Durable bytes/outcomes and
  display publication have distinct failure semantics.
- Documentation verification passed: `git diff --check`; the existing audit
  reports all 129 static command IDs represented; all retained requirements,
  historical evidence and coverage rows are byte-for-byte unchanged from
  `a64e57aa4`. Referenced current source paths and the new design anchor were
  checked. These documentation checks were repeated for the 2026-10-28 revision.
  Only this plan was changed during that revision; earlier uncommitted code/build
  changes were preserved. No runtime verification is inferred from these checks.
- Input/output ownership, lifetime, batch shape, common path, quotas, error
  behavior, pointer-borrow justification and platform costs are stated. Limits
  are policy choices; observed data and unmeasured targets are labeled separately.
- The pending-write storage implementation now passes the Linux checks below.
  The full-store experiment has been replaced, not connected to startup. Its old
  results remain historical. The new storage API is still separate from normal
  read-only startup; live protocol/native editing/graphical gates remain next.
- Persistent object identity remains the explicit user-deferred decision above.
  It does not block live handles, complete document persistence or queryable
  outcomes; it does block promising automatic object/history continuity across
  server incarnations. Keep that distinction in implementation and UI messages.

<a id="legacy-pending-write-storage-gate--implementation-plan-2026-10-28"></a>

### Pending-write storage gate — implementation plan (2026-10-28)

Tier 2. This is the next authorized implementation gate, before live protocol or
editable controls. The current input is the existing native project manifest and
server-prepared arrays of replacement file bytes. The output is durable request
outcomes, then ordinary native files, with no remaining pending payload after a
successful drain. The 2026-10-27 corpus measurements above remain the data source;
most project files are unchanged and must never be imported into SQL.

- **Patterns & Conventions Found:** reuse the experiment's RAII SQLite statements,
  stream/outcome deduplication, owner lock, SHA-256, checked file/sync functions and
  test VFS. Existing native serializers and normal file layouts stay unchanged.
  `workspace_files.*` already uses `nw::path_to_string`; preserve snake_case,
  flat owned rows, span batches, explicit diagnostics and clang-format.
- **Architecture Decision:** one durable pending batch, one owner. First slice
  replaces existing files only. All new bytes and the receipt commit before live
  publication. Keep all pending rows through file durability and SQL cleanup;
  queries/dedup remain available while a file conflict blocks new admission.
- **Component Design:** `WorkspaceStore` owns its SQL connection/OS lock. Create
  initializes only private metadata; open recovers pending files before success.
  The publisher validates all paths/digests, writes same-filesystem private
  temporary files, preserves permissions, syncs/replaces files, then clears rows.
  Unknown/old databases are refused; missing/corrupt pending bytes fail closed.
- **Implementation Map:** rewrite `lib/nw/server/workspace_store.{hpp,cpp}` and
  `tests/server_workspace_store.cpp`; narrow `workspace_files.{hpp,cpp}` to the
  required helpers. Adjust `tests/CMakeLists.txt` only for Linux test-only OS fault
  interception. Existing server-only linkage remains. No client/server startup
  integration, project format change, VCS command or user-data migration here.
- **Data Flow:** validated replacement arrays -> SQL pending batch + terminal
  outcome -> caller publishes captured effects -> `drain_pending_files` -> native
  files + durable file watermark -> remove pending payloads. Startup reuses the
  same drain. The one owner/header lifecycle is a true singleton; files/requests
  use batch paths. Native object pointers never enter this component.
- **Build Sequence:** replace storage/schema; adapt contracts and fault tests;
  build with at most `-j2`; run temporary-project recovery tests and existing
  browsing regressions; then record measurements/evidence here before continuing.
- **Critical Details / cost:** each changed document is written to SQL and its
  native file, plus cleanup and durability syncs. At most 16 files / 64 MiB per
  prepared batch, 16 MiB each (the 4.29 MB observed area fits). These initial
  property-slice policies are not measured bulk-job capacity. Byte passes are
  linear; path/receipt lookups are cold. Repeated edits reclaim payload rows;
  physical SQLite allocation may retain free pages. Measure both acceptance and
  drain separately on local Btrfs; do not report tmpfs as persistent-disk timing.
- **Simplification / done:** remove complete ingestion, permanent resource keys,
  resource/version/blob/projection tables, full-store export/restore and tombstone
  caps. Reuse a single replayable file batch instead of per-file progress states.
  Done requires no unchanged resource import, exact one/two-file recovery, retained
  receipts after payload removal, source-conflict preservation, repeated edits,
  >4 MiB data, uncertain SQL results, OS write/sync/rename faults and interrupted
  cleanup. Changed ordinary files must remain VCS-friendly. No editing UI enabled.

ASSUMPTION: only the server writes while it owns the project — affects hash-based
publication checks. ASSUMPTION: the local filesystem honors locks/fsync — affects
power-loss durability. Fault tests verify ordering, not drive firmware; Windows
runtime durability remains unverified. No timing improvement is claimed in advance.
