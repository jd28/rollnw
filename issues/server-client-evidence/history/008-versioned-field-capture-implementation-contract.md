> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-versioned-field-capture--implementation-contract"></a>

### Versioned field capture — implementation contract

Tier 2 continuation. Reuse workspace_intents' bounded binary readers/writers and
ObjectAssignmentBatch columns for a correlated capture exchange: RNWQ v1 query
(request/world/schema-generation, primitive selectors, named text selectors) ->
RNWC v1 reply (request, ready/denied/unavailable, epoch and captured assignment
columns). Text selectors carry full ObjectHandle, 1..256 byte declared field name,
and canonical translation ID (UINT32_MAX for StrRef). Primitive selectors use the
existing manifest IDs and contiguous ranges. No native offsets, widget tags or
NWN fields appear. A ready baseline has equal expected/desired values and current
slot versions, ready for the client to change desired values in an RNWI intent.

Input/output ownership: 0..8 independent frames, each <=64 KiB, owned vectors and
strings; <=128 primitive groups/16384 elements, <=128 text selectors and <=16
combined owners per query. Queries are nonempty, IDs/epochs nonzero. Counts and
remaining bytes checked before allocations; malformed/oversized/duplicate input
rejects the batch without partial output. Query IDs correlate capture only and
never consume durable edit sequences. Error replies contain no values. Reuse
assignment encode/decode helpers without changing RNWI identity bytes.

Server transform: authenticate/dependencies/open stream -> match host-grant epoch
-> resolve declared text names from sorted TextBindings -> check exact text and
contained primitive-range grants -> existing capture_workspace_assignments ->
bounded reply. No grant is inferred from Details metadata. Unknown/ungranted
selectors deny; stale/dead native capture or oversize output returns unavailable
without edits. Slow consumers close before capture through existing queue checks.
The application still does not grant fields automatically.

Real platform/cost: Linux owner-thread GNS 64 KiB message limit, fixed <=8 peer
workspace host. Native capture is proportional to explicitly selected values;
name resolution is binary search over <=4096 cold definitions, and bounded grant
membership checks scan <=128 selections. Baseline duplicates expected/desired
columns to reuse the actual edit contract; a 16 KiB name before/after fits, larger
multi-field replies fail explicitly (client may request smaller selections).
ASSUMPTION: first inspector captures one text field, optionally its StrRef; this
does not constrain later primitive batches. No latency claim. No extra discovery
inventory, download, UI layout instruction or native pointer mapping is added.

Implementation map: workspace_intents.hpp/.cpp capture types/codecs and shared
assignment encoding; transport_gns.cpp query dispatch; intent codec adversarial
and connected owner tests. Done: real peer captures version/value by a non-NWN
profile name, edits using that reply, receives a higher version, and cannot
capture another peer's ungranted selector. Truncation/version/limits and unchanged
RNWI identity are tested. Existing Details presentation and client pending-state
integration remain separate unfinished consumers; this is not UI acceptance.

<a id="legacy-versioned-field-capture--evidence"></a>

### Versioned field capture — evidence

Implemented RNWQ/RNWC capture query/reply codecs and authenticated host dispatch.
Queries use generic primitive selectors and profile-declared text names. The host
resolves sorted TextBindings, checks text selectors and primitive subranges against
explicit connection grants, then uses the existing typed capture path. Replies
carry current slot versions and equal before/after values, or a correlated empty
denied/unavailable result. Oversized capture output becomes unavailable without
partial data. Captures do not create durable edit outcomes or consume sequences.
The shared assignment byte helpers preserve RNWI v1 receipt identity.

Real GNS coverage: a peer captures the independent fixture profile's `label`
(unknown NWN `object_name` denies), submits RNWI using the returned assignments,
and captures the changed value with version incremented. Another peer without a
grant receives no values; StrRef capture is denied until explicitly granted;
stale schema epochs deny. Existing edit/retry/undo/revocation and checkpoint paths
also pass. Primitive selectors have codec validation and grant containment code,
but this connected fixture exercises text/StrRef, not a primitive UI edit.

Verification: workspace-authoring/build-versioned-capture.log built server and
both relevant test binaries at -j2. workspace-versioned-capture evidence records
85 executed passing tests (26 adapters, 4 peer, 2 publication, 14 owner, 39 transport).
Added a final codec boundary case, rebuilt via build-capture-bounds.log and passed
all 27 adapters in workspace-capture-bounds, with production unchanged. Coverage
includes exact original RNWI v1 fixture digest, signed-zero baseline bits, all
truncations of representative query/reply, malformed counts/version/status,
0/8/9-message batch boundaries, whole-output preservation, duplicate/overlapping
selectors, owner/name/translation limits, changed-baseline rejection and oversized
replies. The scoped headless runner command prefix is now approved persistently.
No UI/GPU or user-project execution; no measured performance claim.

Self-check: same bounded plural transform, explicit owned message lifetimes,
strict invalid-input behavior and atomic outputs; no native pointers, NWN member
names or UI arrangement instructions on the wire. Separate discovery inventory
was removed from this first path in favor of existing Details assignment hints.
Remaining delivery: BrowserConnection state that owns stream/capture/pending
intent/outcome reconciliation, normal inspector submission and undo controls,
production grant/store policy, remaining admission classification and UI checks.
The client is still read-only; the full editing goal remains incomplete.

<a id="legacy-client-authoring-session--implementation-contract"></a>

### Client authoring session — implementation contract

Tier 2 continuation. One BrowserConnection owns one explicit authoring session;
normal browsing does not start it or create storage. Inputs are decoded workspace
readiness/stream/outcome messages and RNWC captures; outputs are one bounded
outgoing control at a time, an owned captured baseline and a confirmed outcome.
Reuse WorkspaceIntent, existing stream/resume/receipt protocols and the normal
connection pump. Add a typed authoring version to readiness (1 for RNWI/RNWQ/RNWC,
0 absent); this describes protocol support, not field grants. Existing operation
bits stay reserved for legacy routes and are not reused to imply generic writes.

Data/lifetimes: one selected capture and at most one pending edit per connection,
<=64 KiB wire each with existing selector/value caps. The common inspector case
is one localized field. Capture and edit payloads own their strings/columns;
no DOM/native pointer survives processing. UI remains responsible for selection
and publication lifetime. Request IDs increase; only exact epoch/request replies
install. For named text, response owners/translations/counts must match the query
and the returned field IDs must consistently identify its declared names. Primitive
rows must match requested selectors. No stale reply installs into a newer capture.

Disconnect preserves stream secret, pending intent and exact receipt key in
memory, but invalidates captured values. Reconnect discovers current context,
resumes that stream and queries the pending outcome before permitting another edit.
Committed/rejected results advance the local sequence; a proven not-committed
result preserves it and requires recapture. Unknown/expired outcomes or changed
store stop authoring with the pending intent retained. No blind retransmission,
client disk journal or restart-undo implementation is introduced in this step.
Lost stream-open replies before any edit can start a new stream after reconnect.

Architecture/implementation: new browser_authoring.hpp/.cpp in client_core;
BrowserConnection owns it, drains bounded control bytes, routes capture/workspace
messages and suspends it on close. Extend existing protocol decoders with parsed
JSON-document batch entry points so control routing parses JSON once, not by
trying every decoder. Workspace readiness gains optional typed_version=1 only
on explicitly attached hosts; production attachment/grants remain disabled.
The existing inspector is the unfinished consumer; no global read_only flip.

Cost/platform: Linux UI thread, one session singleton with owned small vectors;
O(selected fields/values) staging and bounded <=128-row reply matching. Current
capture and pending intent are each bounded by the wire cap; no unbounded queue.
Existing GNS queue/timeout policies stay in force. ASSUMPTION: one outstanding
inspector edit is sufficient for this first UI path; multiple authoring streams
per connection are not needed. No latency claim. Simplification reuses server
contracts and a single pending request; removes trial JSON parsing and avoids a
second client identity/history model. Single-session lifecycle methods are true
singletons; codecs/message acceptance retain batch forms.

Done: headless state tests for setup, capture correlation, submitted identity,
confirmation, disconnect/resume/query, not-committed/expired/store-change handling;
real GNS coverage through the client connection pump; client build succeeds.
General undo UI, client-process crash journals, production grant policy and final
normal-control editing acceptance remain required subsequent integration work.

<a id="legacy-client-authoring-session--verification-2026-11-11"></a>

### Client authoring session — verification (2026-11-11)

The session and normal BrowserConnection pump now implement the contract above.
Confirmed outcomes queue a structured `outcomes_applied` acknowledgment, echoed
by the server; the client retains an unconfirmed acknowledgment across disconnect.
A typed-capable attached host advertises version 1 independently of legacy edit
bits. Ordinary production startup still does not attach the authoring transport
or issue field grants, and browsing does not implicitly open an edit stream.

All 107 selected Linux headless cases passed: 9 client session, 38 workbench text,
5 authoring peer, 2 connected publication/bootstrap, 14 authoring owner/bootstrap
and 39 transport/startup/revision cases. The real BrowserConnection test captures
a profile-declared field, submits a typed edit, receives and acknowledges its
receipt, then disconnects after a second durable commit but before receipt
consumption. Reconnect resumes the original stream and queries that exact receipt;
the server does not apply the edit twice. The fixture manually advances its minimal
module session from finalize to ready; it does not mount graphical consumers or
prove inspector/view subscription updates. State tests separately cover stale
capture correlation/epoch/selection, absent typed support, denied captures,
changed stores, unknown/expired outcomes and proven not-committed reconciliation.

`rollnw_browser_test`, `rollnw_workspace_transport_test`, `rollnw-server` and
`rollnw-client` build with at most two jobs. The initial test compile failed on
an ambiguous `detail` namespace; explicit qualification fixed it. Tests ran
sequentially, at most 25 per process, with external 60-second limits. Evidence,
source/binary hashes and exact case names are in
`tmp/server-client-verification/workspace-client-session/`. No GUI/GPU, installation,
Windows execution, user-project writes or performance claims. The retained
historical suffix remains byte-identical to `04f0ccdee`; `git diff --check` passes.

**Next integration boundary:** the existing external Details/localized-string
presentation still routes actual edits through local native commands in
`toolset_backend.cpp`. Connect that existing UI to versioned named capture and
typed submission, preserving publication/selection lifetime checks and displaying
pending/confirmed/conflict states. Do not globally clear `WorkspaceState::read_only`:
unsupported commands and direct writes remain blocked. Trusted production field
grants/store activation, remaining quota/source admission classifications,
subscription updates, personal undo UI and full graphical editing acceptance
remain unfinished. This verification closes the client session prerequisite,
not the editing milestone or the overall plan.

<a id="legacy-existing-localized-string-control-integration--implementation-contract"></a>

### Existing localized-string control integration — implementation contract

Tier 2 continuation, CPU/headless verification only. Reuse `BrowserAuthoring`
for transport/receipt ownership, the existing localized-string panel and its
publication tokens, and profile-supplied `authored_assignment` names. The current
panel reads `WorkbenchTextValue` and dispatches local mutation commands; external
controls must instead capture and submit typed server values without resolving
server handles through the local ObjectManager. No change to inspector layout.

Input is one selected `(owner, declared field name, translation, Details publication)`
and one user-entered text or StrRef value. The common case is one translation;
absence versus authored-empty remains explicit. Existing <=16 KiB text and
<=64 KiB frame limits apply; invalid/stale selection or expected values reject
without submission. Selection/publication changes invalidate editability; replies
from an earlier selection cannot enable the new control. A small UI-owned editor
record tracks the selected capture request while BrowserAuthoring owns payloads.
Only a matching ready capture enables the control. Pending receipt reconciliation
keeps it disabled; confirmed results trigger recapture before another edit.

Implementation map: extend browser_authoring with the selected-text controller,
expose the connection's authoring state through ToolsetBackend, and connect the
existing per-frame workbench sync and localized-string submit handler. Keep the
workspace/command-bus read-only guard: unrelated authoring routes remain blocked.
Production session activation and trusted grants remain a separate server gate;
this consumer must be inert when the authoring session is disabled. No implicit
DB creation, new profile field enum, copied GUI or native setter is introduced.

Cost: one owned field-name string and capture/publication IDs per visible editor,
one bounded capture round trip on selection or after a completed submission,
and bounded text copies on submission, all on the UI thread. No timing claim.
Simplification reuses the existing capture/session path and controls instead of
adding a widget-specific wire protocol. The selected editor is a true singleton;
its data uses the existing batch capture/intent codecs. Done requires headless
selection replacement, denied capture, pending edits, expected-value rejection,
empty text/StrRef handling and client compilation. Graphical input, production
permission activation and subscribed title/view updates remain explicit gates.

<a id="legacy-existing-localized-string-control-integration--verification-2026-11-11"></a>

### Existing localized-string control integration — verification (2026-11-11)

The existing Details localized-string inputs now consume the typed capture/session
path. A UI-owned selection includes the exact Details publication, owner, declared
assignment name and translation. Selecting another field/publication invalidates
editability; pending captures from an earlier selection cannot enable its replacement.
Only the corresponding ready capture enables text or StrRef input. Blur submits
that captured slot version and expected value through WorkspaceIntent, never the
local native setter. Pending work disables the field; a completed receipt permits
recapture. Rejected receipts remain visible through recapture, and local stale-value
submission errors remain visible instead of silently resetting the draft.

The normal per-frame workbench sync advances this controller; ToolsetBackend exposes
its connection-owned authoring state. No production session is implicitly started,
no store is created for browsing and no workspace/command-bus read-only flag is
cleared. Unsupported external controls and native/script authoring routes retain
their guards. Existing language/gender navigation and text/StrRef controls are reused;
no widget-specific wire schema or profile-specific C++ field name was added.

All 57 selected Linux headless tests pass on the final source: 12 authoring-session,
38 workbench-text and 7 existing-template text-panel cases. The new RmlUi case uses
NullRenderInterface, supplies a captured remote field, sends an actual Blur event
through the normal listener, and verifies the queued typed intent/version, disabled
pending control, unchanged local mutation epoch/undo and preserved workspace
read-only flag. It also forces an expected-value mismatch and a rejected server
receipt, verifying visible diagnostics before and after recapture. Existing panel
cases still reject forced writes to colliding local native objects. Other new cases
cover publication replacement, denied captures without retry loops, inactive
sessions, authored-empty text and clearing StrRef. The session tests use existing
bounded codecs; the RmlUi test injects valid decoded messages, not a live socket.

`rollnw-client`, `rollnw_browser_test` and `rollnw_test` build at -j2. Rebuilding the
larger test target required 245 build steps; no tests or edits ran concurrently
with that build. Final tests were sequential, <=25/process, with 60-second external
limits. Evidence and hashes: `tmp/server-client-verification/workspace-text-control-final/`.
Earlier successful 57-case run remains in `workspace-text-control/`. No GPU/GUI
launch, install, Windows execution or user-project writes. No latency claim.
Retained historical plan text remains byte-identical to `04f0ccdee` and diff checks
pass. This is a tested control consumer, not production editing acceptance.

Remaining: explicit production session/store activation and trusted profile-field
grants; remaining admission failure classification; confirmed edits updating
subscribed titles/Details/views across clients; client personal undo/redo; graphical
input verification. Changed StrRef captures clear stale resolved text but do not
yet fetch replacement resolved text. Full connected presentation refresh must supply
it before declaring localized-string editing complete. These gaps keep production
authoring disabled and the overall goal active.

<a id="legacy-correlated-unconsumed-edit-failures--implementation-contract"></a>

### Correlated unconsumed edit failures — implementation contract

Tier 1 correction within Tier 2 admission. `process_intent` currently sends flat
status=unavailable when preparation fails without fencing, causing the normal
BrowserConnection to disconnect while retaining an ambiguous intent. Input is an
authenticated, dependency-ready peer's exact store/stream/sequence/digest; output
must be the existing correlated WorkspaceOutcomeReply. On acceptance failure,
retain the full local contextual log, then query storage for that exact key. Only
storage's proven `not_committed` result may clear the pending client intent without
advancing its sequence. A fenced owner or failed proof query still requires
reconciliation; never infer non-commit from an exception or parse a reason string.

Reuse the existing outcome codec and receipt lookup, with a <=512-byte UTF-8 public
reason stripped of local error-context frames. Retained terminal outcomes pass
through unchanged. Client accepts exact correlated not_committed in both submitting
and reconnect reconciliation phases; it requires a new capture, does not acknowledge
or consume the sequence, and never automatically retransmits. Show the public reason
in the existing text panel. No new wire kind or widget-specific retry machinery.

Cost: one additional SQLite receipt lookup only on failed admission; the common
successful edit path is unchanged. One bounded diagnostic copy on Linux's server
owner thread. This does not replace required typed semantic/capacity classification.
Done: loopback source-preparation failure returns a correlated proof, preserves
native/durable state and connection, and permits an explicit same-sequence retry
after source restoration. Client tests cover direct not-committed handling and
unchanged unknown/expired/mismatched-key behavior; rebuild client/server and run
focused CPU/loopback checks. Production activation/grants remain disabled.

<a id="legacy-production-name-editing--immediate-integration-user-direction"></a>

### Production name editing — immediate integration (user direction)

Enable the existing typed text path on the normal local-owner host now. This is
Tier 2 integration, not completion of all editing gates. Host policy explicitly
permits profile-declared text fields on directly bound objects in live, granted
CAF area scopes; other objects/fields remain unavailable. Resolve requested names
against the compiled profile table; never infer policy from a UI label or NWN name.
One selected field starts discovery. Only that explicit authoring request may
create a missing workspace store, after module/dependency startup; browsing alone
still does not. Attach storage/authoring between pump iterations before any edit
stream exists. Existing configured/brokered hosts retain their prior policy.

The UI uses the tested control path, durable compact acceptance and clean-shutdown
checkpoint. Server scope checks run again at submission so a closed/replaced view
cannot retain authority through a stale field grant. Cost is bounded by 64 root
slots and 32 subscriptions at capture/submit, not per frame per object. One selected
capture installs exact grants through existing validation. A failed setup reports
a diagnostic instead of inventing a successful session. Existing cold checkpoint
and view resync behavior remain visible integration rough edges; follow actual
editing through both clients and restart rather than declaring helpers complete.

<a id="legacy-production-name-editing--verification-and-usage-2026-11-11"></a>

### Production name editing — verification and usage (2026-11-11)

Production activation is implemented in the real server main and normal client:
local-owner directory hosts explicitly enable toolset text policy. Selecting the
existing Edit localized string control starts discovery; the host creates a missing
store only on that request, attaches it between pump iterations before any edit
stream exists, and advertises typed support. Ordinary browsing still creates no
editor database. Configured hosts retain read-only policy; requesting editing there
leaves browsing connected with an unavailable diagnostic. Scope/field declarations
are server-owned, not inferred from UI labels. Grants require a live granted Area
and exact native binding membership, and submission rechecks the scope. No native
client setter or workspace-wide authoring flag is enabled.

Failure handling uses the existing exact receipt protocol: after non-fenced
preparation failure the server queries storage before reporting not_committed.
That result preserves sequence and requires recapture; unknown/fenced results
retain the pending intent for reconciliation. Bounded public reasons omit local
context frames while full contextual logs remain server-side. The local-policy
loopback case verifies another peer without a live scope is denied, source drift
is unconsumed without disconnect/native changes, a restored source permits the
same-sequence edit, and an invalidated scope cannot keep granting fields.

The real `rollnw-server` subprocess test starts with no editor metadata, opens a
native CAF through the normal BrowserConnection/view transfer path, explicitly
begins editing, captures `area_name`, submits a changed value, receives its durable
receipt, closes cleanly, restarts the executable and captures the saved name from
the new incarnation. It verifies database absence before authoring and creation
afterwards. This is an NWN-profile fixture testing production wiring; the separate
policy fixture uses an unrelated profile field named `label`. No rendered/native
client replica is required. The RmlUi null-renderer tests exercise the existing
input and actual Blur listener separately; no GUI/GPU run has been performed.

104 final Linux checks pass: 6 authoring-peer, 13 client-authoring, 7 existing
text-panel, 38 workbench-text and 40 transport/startup/revision cases. Client/server
and CPU test targets build at -j2. The initial raw peer test did not drain an
expected resync control before its capture reply and was corrected. An older test
combined ordinary browsing with explicit authoring discovery and expected disabled
editing; ordinary-browsing no-database assertions remain, and the new real-host
case verifies the explicit activation transition. All runs are retained, including
those failures. Final cases and source/binary hashes are in
`tmp/server-client-verification/workspace-live-name-editing/`. Runs remained
sequential, <=25 tests/process, external timeout 60s; no install, Windows execution
or user-project writes. No performance claim. Historical suffix matches `04f0ccdee`.

Try the built client at `build/tools/client/rollnw-client`: open a local project,
open an area, enter Properties/Details and the Name localized-string control,
change the inline text, then blur the input. The existing typed path also supports
profile-declared names on directly placed objects and StrRef edits. Accepted edits
autosave to the server journal; clean shutdown checkpoints native JSON for version
control. The build-tree client locates the sibling server build automatically.
The installed `bin` copy has not been promoted by this work.

**Known live rough edges, not additional activation blockers:** existing sequence
invalidation causes affected open-area consumers to reopen via the normal pipeline;
this currently rebuilds the scene and can lose selection. It is a repair fallback,
not fulfillment of sparse deltas or measured collaborative responsiveness. Actual
two-window graphical updating, capture latency and pointer/keyboard behavior remain
unverified. Standalone blueprints, Module names, nested inventory descendants,
non-text edits and client undo/redo remain read-only/unimplemented. These are still
requirements of the overall plan; this first usable edit is not goal completion.

<a id="legacy-connected-publication--implementation-work-order-2026-11-11"></a>

### Connected publication — implementation work order (2026-11-11)

Implement the agreed revision barrier across protocol/catalog, real GNS transport
and normal browser session/backend now. Production agents own those three disjoint
surfaces; director owns integration, existing fixture updates, CMake and checks.
Add `server_catalog_revisions.cpp`, `server_browser_revisions.cpp` and
`server_browser_revision_transport.cpp` for codec/metadata, client state/cache,
and real connected-store publication coverage. Reuse the current resource/cache
paths and bounded networking helpers; no alternate editor or resource manager.
The common projected-area path does not download CAF; unexpected published cache
consumers must explicitly release before acknowledgment, never be overwritten.

This work is part of the integrated authoring lifecycle, not completion of edit
admission: host acceptance/UUID bootstrap will invoke the prepared publication
around their durable drain. Verification must demonstrate actual file publication
with two connected clients, revision-safe partial transfers, cache preservation,
and no namespace/mount invalidation. Build at -j2 only after all source edits freeze;
run CPU/headless cases sequentially, <=25 per process with a 60-second external
limit. No graphical runs, installation or user-project writes. Record omissions
and failures explicitly before claiming this connected-publication gate complete.

Review correction: final connected publication consumes both the prepared catalog
and prepared transport tokens together, comparing their exact pre-encoded patch
before the first metadata write. Separately publishing two alternative tokens at
the same next revision could otherwise announce metadata different from the
catalog actually installed. The combined boundary performs catalog filesystem
observations first, then metadata swaps and broadcast installation without another
fallible step. No extra digest/identity allocator is needed for token pairing.
Catalog preparation retains an 8-byte local lifecycle epoch solely to reject
moved/reset receiver borrows while preserving existing aggregate initialization;
it is independent of namespace and content revision and poisons on exhaustion.

Connected-publication review also identified two integration corrections. The
normal asynchronous workspace refresh now uses the existing active-control
preservation path, rather than rebuilding an appearance inspector without saving
its scroll position. Native controls need the same queue-pressure protection as
resource replies: a bounded owned-wire FIFO replaces the single deferred native
pull, preserving applied/close/open ordering and cancellation without borrowing
native objects. It is capped at 128 messages and 256 KiB per peer, with an oldest
120-second lease; excess traffic is explicitly rejected. Four controls drain per
peer/pump when two maximum-frame slots are free, leaving room for the bounded
native response batch. Common-path controls do not incur another wire copy;
deferred controls decode again only when drained. Verify actual pressured control
traffic, not only raw chunks, before recording this gate as passed.

<a id="legacy-connected-publication--verification-2026-11-11"></a>

### Connected publication — verification (2026-11-11)

The four targets `rollnw_browser_test`, `rollnw_workspace_transport_test`,
`rollnw-client` and `rollnw-server` build with at most two jobs. All 230 selected
Linux headless tests pass: 134 browser/catalog/cache cases and 96 transport cases.
The runner uses at most 25 cases per process (one for transport), each with an
external 60-second timeout. The 14 new transport cases cover two clients across
repeated shrinking-file checkpoints, old replies and offsets, enumeration prefixes,
new peers, pending/failed drains, paired publication tokens, acknowledgment leases,
queue pressure, ordered native controls/cancellation and bounded deferred storage.

Verification found and corrected stale protocol-version/retry expectations, an
expired test stream timestamp, and a production admission regression: an early
catalog request again receives `invalid_input` while dependency startup can
continue. Deferred-control allocation failure now reports a diagnostic and closes
only the affected connection. Failed attempts and corrected runs are retained
under `tmp/server-client-verification/connected-publication/`.

Limits: connected-store fixtures exercise actual compact-store checkpoint/drain
and GNS/browser-cache paths, but use synthetic opaque recovery operations; they
do not prove typed native edit acceptance. The minimal two-client module fixture
skips resource-service finalization and rendering. Active-control preservation is
compiled, not graphically verified. Published cache consumers still require the
explicit release barrier; generic consumer release is not automatically wired.
No GPU/GUI, Windows, installation, user-project writes or performance claims.
The 129-command ledger is registration coverage only. Live authoring ownership,
UUID-bootstrap admission, logical personal history and sparse native publication
remain required before enabling writes.

**Current direction (2026-11-10):** [native server documents and import cleanup](039-legacy-equipment-retirement-implementation-and-evidence-2026-11-10.md#legacy-modern-server-document-formats--user-steering-2026-11-10)
supersede the legacy project/GFF acceptance recorded below; only installed
HAK/base legacy reads remain permitted. The next authoring design follows the
[user-directed priorities](039-legacy-equipment-retirement-implementation-and-evidence-2026-11-10.md#legacy-authoring-priorities--user-directed-design-revision-2026-11-10):
schema-driven mutation batches, slot conflicts/personal undo, compact durable
commits with coalesced file checkpoints, sparse area deltas, then bounded presence.
These are explicit design gates, not implemented authoring capabilities.
The [native primitive mutation prerequisite](039-legacy-equipment-retirement-implementation-and-evidence-2026-11-10.md#legacy-native-primitive-mutations--implementation-and-evidence-2026-11-10)
now passes 65 Linux headless checks across alternate and NWN profiles. It updates
existing typed propset selections atomically. Subsequent prerequisites below add
explicit eligibility, slot versions and in-memory personal history; durable
operation logging remains open.
The [profile assignment declaration gate](040-slot-version-design-findings-retained-for-the-next-gate.md#legacy-profile-assignment-declarations--implementation-and-evidence-2026-11-10)
now passes 89 headless checks. Startup compiles explicit raw-assignment eligibility
against existing exported fields; this supplies neither permission nor mutation
admission, and production NWN fields remain undeclared.
The [versioned assignment authority gate](040-slot-version-design-findings-retained-for-the-next-gate.md#legacy-versioned-primitive-assignments--implementation-and-evidence-2026-11-10)
now passes 106 headless checks. Explicit host ranges, per-field/element conflict
versions and owned sparse effects compose atomically with the native applier.
This remains an in-memory prerequisite: no client edit route, durable acceptance
or personal undo is enabled; dynamic arrays still require structural tracking.
The [prepared publication gate](040-slot-version-design-findings-retained-for-the-next-gate.md#legacy-prepared-primitive-publication--implementation-and-evidence-2026-11-10)
now passes 116 headless checks. Native/server validation and owned effects can be
prepared without live mutation, then published once through a nonthrowing path.
This supplies the boundary needed for later durable acceptance; storage remains
unchanged and client writes remain disabled.
The [mixed server admission gate](041-declared-text-and-mixed-server-admission-verification-2026-11-11.md#legacy-declared-text-and-mixed-server-admission--verification-2026-11-11)
now passes explicit profile text declarations, selector versions and atomic mixed
publication. The [sparse compensation gate](041-declared-text-and-mixed-server-admission-verification-2026-11-11.md#legacy-sparse-mixed-compensation--verification-2026-11-11)
now passes 198 headless checks: every accepted primitive effect batch can be
repacked and applied atomically with text, without touching unselected gaps.
The [personal mixed history gate](041-declared-text-and-mixed-server-admission-verification-2026-11-11.md#legacy-personal-mixed-history--verification-2026-11-11)
now passes 220 headless checks: bounded per-stream records compose conditional
undo/redo with native publication, preserving independent edits and stale-slot
conflicts. Compact durable logging, all-writer participation and client authoring
remain open.
**Application integration (2026-11-04–07):** native CAF and legacy ARE tabs now
use the prepared server scene and selected read-only workbench controllers.
Opening an Area tab does not download its authored document. Details and section
demand, explicit retry, resource release and frame ordering are composed in the
normal application. The [application composition evidence](028-application-viewport-preparation-boundary-evidence-2026-11-04.md#legacy-normal-prepared-area-application-composition--implementation-and-evidence-2026-11-04)
records 252 distinct passing checks and the bounded software-rendered normal-shell
Properties/Variables/navigation/disconnect check. The normal placed-object list
now also passes its [controller/UI and graphical checks](028-application-viewport-preparation-boundary-evidence-2026-11-04.md#legacy-server-placed-object-list--implementation-and-evidence-2026-11-04).
Equipped/grid Item Details and Back now pass the [inventory navigation checks](029-factory-lightning-targets-tier-1-plan-2026-11-04.md#legacy-inventory-item-navigation--implementation-and-evidence-2026-11-04).
Selected nested Item Variables also pass the [page-scoped inspection checks](029-factory-lightning-targets-tier-1-plan-2026-11-04.md#legacy-nested-item-variables--implementation-and-evidence-2026-11-04).
Assigned Item Properties now pass the [nested collection checks](029-factory-lightning-targets-tier-1-plan-2026-11-04.md#legacy-nested-item-properties--implementation-and-evidence-2026-11-04).
Nested Item icons now pass the [retained-icon checks](029-factory-lightning-targets-tier-1-plan-2026-11-04.md#legacy-nested-item-icon-preview--implementation-and-evidence-2026-11-04).
Selected Item Appearance parts and colors now pass the [profile/controller/UI and graphical checks](029-factory-lightning-targets-tier-1-plan-2026-11-04.md#legacy-server-item-appearance--implementation-and-evidence-2026-11-05).
The server parent-context prerequisite for armor previews now passes the [runtime and two-client checks](029-factory-lightning-targets-tier-1-plan-2026-11-04.md#legacy-item-preview-parent-context--implementation-and-evidence-2026-11-05).
Resolved Item preview record producers now pass the [native parity and two-client checks](030-resolved-item-preview-producers-implementation-and-evidence-2026-11-05.md#legacy-resolved-item-preview-producers--implementation-and-evidence-2026-11-05).
Their client decoder now passes [owned-value, alternate-layout and shared body regression checks](030-resolved-item-preview-producers-implementation-and-evidence-2026-11-05.md#legacy-received-item-preview-consumption--decoder-evidence-2026-11-05).
Paced Item asset acquisition, prepared scenes and standalone viewer handoff now pass
[native parity and software-renderer checks](030-resolved-item-preview-producers-implementation-and-evidence-2026-11-05.md#legacy-item-preview-assets-and-prepared-scenes--evidence-2026-11-05);
normal Item viewport integration now passes the [lifecycle and graphical checks](030-resolved-item-preview-producers-implementation-and-evidence-2026-11-05.md#legacy-normal-item-preview-lifecycle--implementation-and-evidence-2026-11-05),
including armor variants, camera input, Appearance coexistence and inventory Back.
Toolset titles and Details now share the user-selected inline-first authored-name
policy, and Item Details resolves base-item labels; both pass the
[name and label checks](030-resolved-item-preview-producers-implementation-and-evidence-2026-11-05.md#legacy-consistent-authored-names-and-item-type-labels--evidence-2026-11-05).
Nested grid and Store-item admission now pass the
[server prerequisite checks](030-resolved-item-preview-producers-implementation-and-evidence-2026-11-05.md#legacy-nested-inventories-and-store-item-navigation--server-prerequisite-evidence-2026-11-05).
The server uses existing installed-page membership, full ObjectHandles and bounded
subscriptions. Client page-chain admission, ancestor retention and transitive
cleanup now pass the [client lifecycle checks](031-client-retained-inventory-pages-tier-2-design-2026-11-05.md#legacy-client-retained-inventory-pages--evidence-2026-11-06);
multi-level grid workbench navigation now passes the
[controller and graphical checks](031-client-retained-inventory-pages-tier-2-design-2026-11-05.md#legacy-nested-grid-workbench-navigation--implementation-and-evidence-2026-11-06).
Ancestor-aware graphical preview validation remains required before promoting
the complete nested-browsing build. Selected Store-row reacquisition now passes
its [controller prerequisite checks](031-client-retained-inventory-pages-tier-2-design-2026-11-05.md#legacy-selected-store-row-navigation--reacquisition-evidence-2026-11-06);
normal Store inspection and Back now pass their
[controller, DOM and software-GUI checks](031-client-retained-inventory-pages-tier-2-design-2026-11-05.md#legacy-store-inspection-and-back--implementation-and-evidence-2026-11-06).
Selected Store Item icons pass controller and normal-shell software-rendered checks.
The [artifact audit](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-selected-store-item-icons--artifact-correction-and-acceptance-2026-11-07)
corrects the earlier mistaken blank-pane report: the original, hash-matched captures
show complete early/final icons and Back. Trusted-ancestor previews now pass the
[headless native/transport checks](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-trusted-inventory-root-context--implementation-and-evidence-2026-11-07);
graphical parity remains open. A desktop freeze required a user restart on November 7; its cause is unknown,
and further diagnosis/implementation uses headless checks without live-desktop GUI runs.
Installed applications remain at `2730ba0cf`.
Missing native grid
components now publish explicit absence without creating authored state. The
[empty-inventory checks](030-resolved-item-preview-producers-implementation-and-evidence-2026-11-05.md#legacy-empty-inventory-capture-and-presentation--evidence-2026-11-05)
cover equipped-item inspection/Back, populated grids and normal close. This resolves
the previous checkpoint's interim missing-grid failure and permits promoting its
server prerequisite with the updated client.
Exact legacy source acquisition now passes the [bounded batch checks](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-exact-legacy-area-source-batches--implementation-and-evidence-2026-11-07);
legacy host admission now passes the [ownership and two-client checks](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-legacy-gff-ownership-admission--implementation-and-evidence-2026-11-07).
Legacy client routing now passes the [headless client/host checks](032-three-probe-result-and-draw-boundary-follow-up-2026-11-07.md#legacy-legacy-area-client-projection--implementation-and-evidence-2026-11-07).
CAF and ARE tabs share the server snapshot route; browser protocol v3 requires
coordinated client/server upgrades. Selected real legacy Areas now pass
[CPU asset acquisition/publication checks](033-real-legacy-area-asset-acquisition-implementation-and-evidence-2026-11-07.md#legacy-real-legacy-area-asset-acquisition--implementation-and-evidence-2026-11-07),
including Awakening with its 40 HAKs/custom TLK and no authored Area downloads.
Non-Area legacy resources now share the same atomic cache publication as JSON;
[normal command/loader checks](033-real-legacy-area-asset-acquisition-implementation-and-evidence-2026-11-07.md#legacy-remaining-document-publication--implementation-and-evidence-2026-11-07)
cover Creature, Item and Dialog bytes plus explicit failure/retry. That historical document route is superseded for standalone blueprints by the
normal server-owned preview routing recorded below. The [standalone graph prerequisite](033-real-legacy-area-asset-acquisition-implementation-and-evidence-2026-11-07.md#legacy-standalone-blueprint-graph-roots--evidence-2026-11-07)
now validates their existing native ownership without enabling network loading.
The [source preflight transforms](033-real-legacy-area-asset-acquisition-implementation-and-evidence-2026-11-07.md#legacy-blueprint-source-admission--evidence-2026-11-07)
now extract JSON/GFF references and reject invalid or over-budget dependency graphs
before native allocation. [Frozen source acquisition](033-real-legacy-area-asset-acquisition-implementation-and-evidence-2026-11-07.md#legacy-frozen-blueprint-source-acquisition--evidence-2026-11-07)
now reads exact roots and dependency winners with shared parser budgets.
[Expanded admission](033-real-legacy-area-asset-acquisition-implementation-and-evidence-2026-11-07.md#legacy-blueprint-materialization-admission--evidence-2026-11-08)
now charges decoded payload, structural work and current profile layouts per use.
[Native blueprint ownership](034-frozen-blueprint-native-ownership-evidence-2026-11-08.md#legacy-frozen-blueprint-native-ownership--evidence-2026-11-08)
now loads captured bytes with resident budgets and rollback verified headlessly;
[standalone authority registration](034-frozen-blueprint-native-ownership-evidence-2026-11-08.md#legacy-standalone-authority-roots--evidence-2026-11-08)
now binds explicit roots without descendant grants and preserves foreign roots
during Area cleanup. [Standalone subscription admission](034-frozen-blueprint-native-ownership-evidence-2026-11-08.md#legacy-standalone-subscription-scope--evidence-2026-11-08)
now passes versioned wire, native/profile and two-client transport checks.
[Catalog object lifetime](034-frozen-blueprint-native-ownership-evidence-2026-11-08.md#legacy-catalog-object-lifetime--evidence-2026-11-08) now composes
explicit opens, independent readers and last-reader cleanup under shared native
limits. [Standalone client scopes](034-frozen-blueprint-native-ownership-evidence-2026-11-08.md#legacy-standalone-client-scopes--evidence-2026-11-08)
now retain independent roots and request selected values through the existing
client controller; two-client transport checks acquire no authored object files.
[Standalone workbench identity](034-frozen-blueprint-native-ownership-evidence-2026-11-08.md#legacy-standalone-workbench-identity--evidence-2026-11-08)
now binds retained roots and supplies Details, Classes and Variables without an
Area scene. [Standalone sections](035-standalone-section-composition-evidence-2026-11-08.md#legacy-standalone-section-composition--evidence-2026-11-08)
now use the same selected-data controllers and read-only inspection controls;
Sheet uses profile-declared named information. [Standalone preview boundaries](035-standalone-section-composition-evidence-2026-11-08.md#legacy-standalone-preview-boundaries--evidence-2026-11-08)
now accept existing standalone scopes and install external object scenes;
Item preview lifetimes pass headless standalone/inventory checks.
[Resolved object visual records](035-standalone-section-composition-evidence-2026-11-08.md#legacy-resolved-object-visual-records--evidence-2026-11-08)
now expose current equipped models, palettes, attachments and lights through the
same selected-record protocol for game and toolset clients. Native/profile parity,
owned copies, bounded metadata and two-client transport pass headlessly.
[Received object visuals](035-standalone-section-composition-evidence-2026-11-08.md#legacy-received-object-visuals--evidence-2026-11-08) now decode
those records into owned visual/rig inputs using installed field bindings, with
real native parity and alternate-schema checks. [Received object asset acquisition](035-standalone-section-composition-evidence-2026-11-08.md#legacy-received-object-asset-acquisition--evidence-2026-11-08)
now supplies the existing paced dependency graph from those owned inputs, with
local-asset and module-precedence checks. [Standalone scene composition](035-standalone-section-composition-evidence-2026-11-08.md#legacy-standalone-object-scene-composition--evidence-2026-11-08)
now assembles full Creature and supplied static-object visuals with external identity,
neutral Placeable pose and existing light behavior. [Standalone helper records](035-standalone-section-composition-evidence-2026-11-08.md#legacy-standalone-helper-records--evidence-2026-11-08)
now supply server-resolved Sound/Store/Waypoint models, placement and Sound values
through selected toolset records without materializing components on reads. Their
[received helper inputs](036-received-helper-inputs-evidence-2026-11-08.md#legacy-received-helper-inputs--evidence-2026-11-08) now decode
through installed bindings and feed the existing paced asset graph.
[Received helper scenes](036-received-helper-inputs-evidence-2026-11-08.md#legacy-received-helper-scenes--evidence-2026-11-09) now match
native Sound/Store/Waypoint model, overlay and light data in CPU checks, retain
external identity and reject stale/unpublished inputs.
[Resource-root ownership](036-received-helper-inputs-evidence-2026-11-08.md#legacy-resource-root-blueprint-ownership--evidence-2026-11-09)
now acquires referenced preview blueprints through resource precedence and retains
their native graphs without catalog files or source rereads.
[Profile preview-source selection](036-received-helper-inputs-evidence-2026-11-08.md#legacy-profile-preview-source-selection--evidence-2026-11-09)
now supplies ordered sources through a generic optional hook; NWN Encounter policy
stays in its profile. [Parent-owned preview graphs](036-received-helper-inputs-evidence-2026-11-08.md#legacy-parent-owned-preview-graphs--evidence-2026-11-09)
now share catalog admission limits, survive independent readers and release before
their parent. [Selected-record preview context](036-received-helper-inputs-evidence-2026-11-08.md#legacy-selected-record-preview-context--evidence-2026-11-09)
now delivers bounded, host-admitted gallery-entry metadata through the existing
record protocol, with alternate-profile and two-client checks.
[Typed record references](036-received-helper-inputs-evidence-2026-11-08.md#legacy-object-references-in-selected-records--evidence-2026-11-09)
now preserve full server ObjectHandles through native capture, versioned metadata,
compressed transfer and client bindings.
[Gallery visual records](037-gallery-visual-records-evidence-2026-11-09.md#legacy-gallery-visual-records--evidence-2026-11-09) now deliver
resolved child setups/models/lights, decode them without native client objects,
and permit the full 16-child asset batch. [Received gallery composition](037-gallery-visual-records-evidence-2026-11-09.md#legacy-received-gallery-composition--evidence-2026-11-09)
now constructs the native grid through the existing renderer and preserves child
poses through viewer installation. [Normal standalone tab routing](037-gallery-visual-records-evidence-2026-11-09.md#legacy-standalone-application-routing--evidence-2026-11-09)
now connects those received previews to the existing application tabs and viewer,
with CPU lifecycle and real-server command-route checks. Graphical parity remains
required. [Authored localized-text reads](037-gallery-visual-records-evidence-2026-11-09.md#legacy-authored-localized-text-inspection--native-read-evidence-2026-11-10)
now preserve selected inline/TLK source values through the shared native batch
API. [Profile text records](037-gallery-visual-records-evidence-2026-11-09.md#legacy-authored-localized-text-records--profile-evidence-2026-11-10)
now associate Details fields and expose selected translations through the existing
record protocol. [Client text consumption](037-gallery-visual-records-evidence-2026-11-09.md#legacy-authored-localized-text-client-consumption--evidence-2026-11-10)
now decodes owned Details fields and selected translations with alternate-schema,
real-profile and read-only regression checks. BrowserDetails and the existing
Name/Description panel integration remain open at that checkpoint. The
[normal Details integration](038-normal-authored-text-workbench-tier-2-integration-contract-2026-11-10.md#legacy-normal-authored-details-integration--evidence-2026-11-10)
now publishes title, properties and authored-field keys through one record batch.
[Selected-text panel integration](038-normal-authored-text-workbench-tier-2-integration-contract-2026-11-10.md#legacy-selected-text-panel--evidence-2026-11-10) now
passes CPU controller and null-renderer template/input checks, including source,
gender and Back. [Server Home integration](038-normal-authored-text-workbench-tier-2-integration-contract-2026-11-10.md#legacy-server-home-integration--evidence-2026-11-10)
now routes Module title, Details, selected text and Variables through server-owned
identity, with a real-server normal-panel check. The
[independent panel-client check](038-normal-authored-text-workbench-tier-2-integration-contract-2026-11-10.md#legacy-independent-panel-clients--evidence-2026-11-10)
now verifies separate processes, caches, translations and reconnect lifecycles
through the normal headless Home/text panel. Full desktop and graphical/platform
acceptance remain open. The [unused fixed Name read protocol](038-normal-authored-text-workbench-tier-2-integration-contract-2026-11-10.md#legacy-retire-fixed-name-views--evidence-2026-11-10)
is now retired; selected authored text uses profile-declared records. The earlier
remaining nested Item text-section note is superseded by the shared Details/text
integration. Other document routes, legacy graphical parity, worst-case area
measurements, hardware GPU and Windows remain open. This is
partial gate 2 integration, not completion of the plan. Earlier prerequisite
checkpoints in the overview below are superseded by this operational status.

Current work: implement the authorized [authoritative editing foundation](009-frame-and-boundary.md#authoritative-editing-design)
with automatic saving to pending-write records, followed by ordinary project
file writes. The complete-project SQLite experiment is superseded; its evidence
is retained below. The pending-write gate passes Linux verification (`547885a11`),
and real-host recovery/stream reconciliation is checkpointed in `13f0e1bf6`.
Native graph traversal and replica binding pass the checks recorded below.
**User correction:** normal display transfers should be comparable to a gameplay
client, with additional editing data acquired on demand. Full native document /
inventory graphs are not the default client snapshot. Compression is part of the
transfer design. The uncommitted full-state transfer draft has been withdrawn.
Gate 2 now requires a measured visual/tile projection and inspection contract,
bounded compressed transfer/install, reference translation, subscription barriers
and client integration before normal property editing can begin.
The first renderer adapter now builds creature scenes directly from prepared
visual rows; bounded Zstd frames, owned area/name capture (`96a2d92bb`) and common
area/name wire codecs pass the Linux checks below. Paced snapshot delivery now
passes common receiver and two-peer GNS checks, with bounded memory/queues.
Handle-scoped subscription admission, capture/receipt/install barriers and pin
cleanup now pass native and GNS checks for registered server areas. Catalog-to-
native loading, selected-profile display producers, bounded client asset
acquisition/publication, source-only model discovery, model dependency closure,
generation-aware model leases, selected tile asset preparation and profile-owned
startup model residency, profile-resolved creature rigs and complete area asset
composition now pass their headless checks below. Prepared area scene construction
and server-handle picking now pass headless and bounded software-renderer checks.
The opt-in client receive/cancel/install-acknowledgment lifecycle now passes
headless and two-client GNS checks. Selected-profile Details/Creature sheet
projection and the owned read-only Details adapter now pass the Linux checks
below. Common selected-inspection wire/receipt and explicit native/GNS grant
admission also pass. BrowserViews inspection selection/correlation/discovery and
the existing read-only Details presentation now pass headless and two-client
GNS checks. Prepared ViewerSession installation, owned scene/Details handoff,
server-identity selection and invalidation cleanup now pass headless checks.
The first bounded collection producer (Store inventory) and existing-list adapter
now pass native/profile/browser checks. Collection wire, exact source-sequence
admission, native member validation and paced receipt/install barriers are
verified on Linux; evidence is recorded in the 2026-10-30 continuation below.
BrowserViews list request/correlation, owned list installation and selection/area
cleanup now pass headless and two-client GNS checks. Module-root registration,
scoped grants and bounded title/Details delivery now pass native, alternate-profile,
two-client GNS and actual-host checks. Independent BrowserViews module reception
and owned Home/title/Details/HAK presentation now pass headless and two-client GNS
checks. Typed scalar Variables capture, versioned compressed transfer, scoped
subscriptions and owned read-only BrowserViews presentation now pass native,
alternate-profile, headless and two-client GNS checks. Explicit Module/Area
opens grant the advertised Variables capability; no pages open automatically.
Encounter/Sound value-list pages now pass native, alternate-profile, browser and
two-client GNS checks, preserving ordered duplicate entries without member objects.
Applied item-property pages now pass native/profile, protocol, owned browser
and two-client GNS checks, preserving existing labels and cell availability
without transferring tags or catalogues. Numeric Classes capture, bounded compressed
wire delivery, exact-sequence subscriptions and local-profile rule presentation now
pass protocol, native, browser and two-client GNS checks. **User correction,
2026-10-31:** the next boundary is selective replication of profile-defined
propsets, alongside generic native RPG components. Do not extend the wire with
separate Feats/Spells families or invent a second profile collection-schema system.
The [propset replication design revision](017-server-error-context-integration-design-2026-10-30.md#legacy-selective-propset-replication--design-revision-2026-10-31)
supersedes that next-step proposal and includes migration of the dedicated Classes
route. The first non-mutating, in-process propset capture gate now passes Linux
checks with the NWN and alternate profiles. Canonical structural manifests, local
binding and explicit per-object field grants now pass headless checks too. Bounded
loaded-script provenance now passes Linux checks, including compaction and reload
rejection. Provenance for materialized structured config arrays also passes the
Linux checks below, using their actual loaded inputs. Native table-cache observations
now preserve successful and failed demands and reject conflicting histories.
Script-config arrays now retain their original membership, assigned indices and
actual compiled input closure through the same bounded inspection API. The native
interpretation audit removed a game-version dependency from Smalls raw-string
syntax; it is now a language-wide feature. Build-time native artifact observations
now ship in existing tool metadata, with unresolved links explicitly retained;
Linux build, configuration isolation and package checks pass below. Dynamic
initializer inputs, mutable config values, scalar config consumers, the remaining
native ABI/interpretation contract, complete consumer/domain declarations and the live
invalidation contract remain open for optional local rule execution. **User correction,
2026-10-31: the server drives ordinary replication and rule-dependent results.**
The server-described baseline revision below supersedes local rule/native equality
as a prerequisite for receiving and displaying server state. Server-described
manifest/baseline envelopes and an owned selected-page mirror now pass protocol,
native, browser and two-client GNS checks. Live connection-manifest negotiation,
exact field grants and Module/Area-scoped propset admission now pass native,
alternate-profile and two-client GNS checks. The profile information declaration
prerequisite below adds named shared/game/toolset field needs. Named membership
now travels through existing manifest subscriptions and drives receiver selections
without a local profile. Native registration, owned discovery and independent
two-client GNS selection/reconnect checks pass. Host startup registration, catalog
advertisement, scoped named-audience admission and BrowserViews metadata/selected
value lifecycles now pass native, browser, two-client GNS and actual-host checks.
Named server-profile presentation and the existing read-only Classes widget adapter
now pass native/profile, browser and headless RmlUI checks. Named presentation
advertisement, explicit admission, versioned inspection delivery and BrowserViews
cleanup now pass protocol, alternate-profile, browser and two-client GNS checks.
Prepared-area Classes handoff, selection cancellation and rendering owned server
text through the existing widget now pass headless checks. Application/native
renderer accessors now exclude external handles; scoped prepared selection and
scene-replacement invalidation pass headless checks. Normal remote widget
dispatch remains gated on application server-handle selection and profile-owned
widget bindings. The dedicated test-only Classes transport is retired under
the 2026-11-04 gate below; local class editing and native/profile type separation
remain distinct work.
Explicit area demand now drives discovery, receipt, referenced-asset acquisition
and scene installation through one tested lifecycle, exposed through the existing
ClientViewerViewport/renderer. Cancellation, retained-area replacement and terminal
failure cleanup pass headless checks. Normal area commands still use the working
document route until the remaining native-reading workbench sections are bound
to server data; the new renderer entry point has build coverage only.
The installed toolset package now declares the Classes-to-information binding;
the prepared-area request path resolves that declaration without an NWN view
name in C++. Alternate local declarations, scoped named requests and the shipped
read-only widget pass headless checks. Other workbench consumers and normal
application dispatch remain pending.
The existing Creature Sheet now accepts complete server inspection rows through
the installed Smalls UI model. Exact owner/surface/language lookup, scoped lifetime,
native-refresh isolation, malformed-batch rejection and local/server template parity
pass headless checks. Only display strings enter the UI; server handles remain in
client selection state. Bridge lifetime and model synchronization now cover explicit
publication, native source switches, clearing, disconnect and service replacement.
Explicit selected-Sheet request/receipt-to-widget dispatch now passes headless
checks: publication precedes applied, and selection changes, cancellation,
invalidation, disconnect and service replacement release the owned rows. Normal
application activation remains gated on the other workbench consumers.
The inventory icon compositor now accepts resolved layer batches without local
item lookup; its native adapter uses the same path. Server delivery of selected
inventory rows, icon wire/receipt, grids and appearance remain open. Trusted
server capture of selected, materialized icon rows now passes its focused checks.
Trusted selected-page inventory capture now passes its focused native checks for
Creature, Item and Placeable owners, without materializing other pages.
The shipped NWN profile now produces selected Item name/resref/stack information
through the existing named-information contract. The host now requires a live
same-peer page for nested Item summaries; the client binding remains open.
The bounded selected inventory page value codec and existing paced transfer path
now pass Linux protocol and native-capture checks. RNVI v9 admits only selected
pages of directly bound Creature/Item/Placeable owners at the exact Area source
sequence, with native and GNS two-peer receipt/invalidation checks. Nested Item
summaries are admitted only through a live same-peer page. Client page reception
now passes the owned BrowserViews path. Selected Item information can now be
requested from a live page using the server's declared view name; client
correlation closes the summary on page close or resync. Selected icon layers
now have a bounded RNWV/RNWT payload and RNVI v10 same-peer, live-page
admission. Owned client icon reception, exact page/Area/variant correlation,
replacement and cleanup now pass headless checks. The received-layer adapter
matches local icon pixels on the fixture without a client Item object. Selected
inventory assembly now joins complete page, named summary and icon batches into
the existing grid rows; native layout, sparse indices, empty/multiple pages,
alternate bindings and malformed-input preservation pass headless checks. The
existing grid now accepts these pages as read-only presentations, with sparse
selection/paging, exact-owner matching, source-generation checks and native
input isolation. Its headless checks include absent and colliding native handles.
Selected inventory request orchestration now passes headless checks: explicit
page demand, accumulated named summaries, resolved icon layers, paced module
image acquisition and publication into the existing read-only grid. Normal
application surface dispatch remains open.
The normal workbench now builds Details at activation and demands Variables,
Classes, Feats, Spells and Inventory on section entry. Mutations refresh only
Details and the displayed section; server-owned child rows retain their source.
This supplies the selection boundary for remote consumers without changing the UI.
The [shared rule catalogue design direction](023-workbench-surface-demand-plan-2026-11-03.md#legacy-shared-server-rule-catalogues--design-direction-2026-11-03)
now examines server-supplied resolved rule data for the remaining consumers;
its first strict typed record/string copy boundary now passes Linux checks.
Frozen generation ownership and admitted page reads now pass native Linux checks,
including loaded-profile parity and ownership after VM shutdown. Versioned
manifest/page delivery through the existing paced transfer and an owned page cache
now pass protocol/native checks. Selected-profile export hooks and actual host
startup now pass with NWN and an unrelated profile; malformed declarations fail
before readiness. Live catalogue admission/invalidation and two independent GNS
clients now pass headless checks, including cache installation, generation change
and reconnect. Explicit BrowserViews catalogue demand, receipt/install barriers,
connection cache reuse, cancellation and capability refresh now pass headless and
two-client GNS checks. Complete selected-catalogue acquisition now also passes
headless and two-client GNS checks, reusing cached pages across demands. Object
state now carries its authoritative rules generation through capture, transfer and
owned reads; complete-catalogue joins reject mismatches and stale demands. These
checks pass native, browser and two-client GNS verification. Normal application
activation of these consumers remains open. The first profile-declared Feats catalogue
consumer now passes complete-data key joins, local presentation parity, search/sort
and read-only widget checks. Its selected-object request lifecycle now passes
encoded-receiver/headless checks, including complete bounded assignment paging,
shared catalogue reuse, query publication and safe cancellation/invalidation.
Normal application activation remains required; these checks do not enable it.
The next Spells prerequisite now passes native producer verification: optional
profile-declared typed information records, batched selected-object evaluation,
owned page capture and parity across every offered fixture class/modifier choice.
Its typed metadata now travels through the existing information manifest and
passes actual-host transfer checks. Complete selected record values now pass
bounded codecs, native admission/lifetime checks and independent two-client GNS
transfer, receipt and application checks. BrowserViews now validates and installs
owned selected records. The Spells adapter and explicit demand controller now pass
encoded lifecycle and real RmlUi checks: server choices/state, shared definitions,
read-only publication, selection replacement and cancellation, with local search
and level filtering. The application's shared workbench mouse dispatcher now
accepts these read-only filters without native/script object ownership and rejects
changed snapshot/source/intent; absent and colliding handles, keyboard navigation
and native editor regressions pass headless checks. Normal application activation
remains open.
Received Details and titles now have explicit external ownership in the normal
workbench. Refresh and section navigation preserve them without native lookup;
resource replacement in the reused Area tab clears stale children. Old native edit
events reject the external source even when handle bits collide. Headless checks
cover the actual templates and shared input handlers; Appearance, managed lists,
nested-item navigation/preview and application controller composition remain open.
The existing managed-list host now accepts atomic batches of received rows and
protects them from native refresh, callbacks and reorder while preserving local
selection/scroll. Store, Encounter, Sound and applied item-property widgets pass
headless presentation/input checks through that boundary. Explicit selected-list
acquisition now stages complete bounded prefixes, publishes before final applied,
and releases only its own host publication/session interest. Encoded lifecycle
checks cover paging, invalidation, timeouts, capacity failure and recreated list
IDs. Installed collection policy now selects the existing list IDs, limits and
empty text; explicit workbench entry/advance adapters cover section/owner/tab and
language replacement without native lookup. Root application composition remains
open; the normal application route is not enabled by these adapter tests.
Selected-object titles now use shared profile-declared typed records and an
installed UI column binding. Local naming parity, owned client publication,
malformed/stale reply rejection and two-client game/toolset transport pass Linux
checks. Explicit selected title/Details acquisition now publishes matching pairs
before applied and retires temporary interests while preserving root rows through
child navigation. Source replacement and scoped cleanup pass encoded lifecycle
checks; normal application composition remains open.
Normal application startup now owns capability discovery and acquisition of the
advertised information/rule manifests. Connected status waits for installation
and live acknowledgments; disconnect resets metadata with the connection. This
loads declarations only, without opening objects or acquiring rule pages. The
existing document route remains active while selected-object dispatch is completed.
Selected Creature/Placeable/Door Appearance fields, Creature colors and visible
body parts now use profile-declared records. Local fixture parity, custom-TLK
resolution, atomic rejection and independent game/toolset GNS delivery pass Linux
checks. Existing Appearance widgets now accept owned selected records through
installed source/column bindings, retaining native markup with read-only controls.
Body-part rows use protected list publication; absent/colliding native handles,
stale input, atomic rejection and cleanup pass headless checks. Explicit selected
Appearance acquisition now uses one common record batch, publishes before applied,
retains its interest for invalidation and releases only its own request/widget
publication. Cancellation, stale/invalid replies, timeouts and visible errors pass
encoded-receiver and headless widget checks. Prepared body-only preview and normal
application composition remain open.
Unequipped Creature setup/model records now provide the body-preview input without
rewriting the authoritative visual component. Native-preview parity, preserved
equipment/authored state, rejected invalid inputs and game/toolset two-client GNS
delivery pass Linux checks. Received body-preview decoding, paced asset acquisition
and prepared scene assembly now pass alternate-name, native parity, precedence,
stale-input and bounded offscreen rendering checks. Scenes own their render data
and keep server handles external, including collisions with local objects. Viewer
installation/restoration now preserves the existing area, camera, selection and
displaced visual playback in headless and bounded software-renderer checks.
Exact scene/publication fencing rejects stale restoration. The selected-body
request/acquire/install/restore lifecycle now passes encoded-receiver and bounded
offscreen checks, retaining an independent Appearance record interest explicitly.
The actual client viewport now separates preparation from draw recording, allowing
received consumers to update visuals between them. Preparation, visual exchange,
stale-draw rejection and cleanup pass bounded offscreen checks through this API.
Selected Classes now requests its installed profile-named view, publishes owned
read-only rows before applied, and retains/cleans up its exact source interest.
Cancellation, stale generations, alternate names, collisions and the existing
Classes mouse/keyboard controls pass Linux checks. Selected Variables now uses
the existing scalar-page protocol for Module Home and Area/member roots, stages
incomplete pages privately and publishes complete read-only tables before final
applied. Paging, rejection, cancellation, storage bounds and existing Variables
controls pass Linux checks. Details now uses installed profile-named bindings for
both placed selections and Items in one retained inventory page. Owned nested
title/rows, exact page lifetime, independent server admission, native-handle
collision isolation and unchanged authored data pass Linux checks. Presentation-only
declarations use explicit RNPS v5; earlier valid encodings remain unchanged.
Nested Item click/back navigation, child panels and preview remain required for
complete application parity. Normal CAF area opening and selected-section
dispatch are now connected to these codecs through the application composition
checkpoint below. Large-area frame-budget measurement remains gate 2 work.
The user reports the earlier client looks good on the GPU; full prepared-route
hardware GPU/Windows and graphical parity remain unverified.
**Shared-client rule:** gameplay, game-console and toolset consumers share object
identity, display/update families and operations with the same meaning. A
character edit is not inherently toolset-only. Server capabilities, target scope
and validation determine who can request it; workspace durability/history and
toolset overlays remain explicit additions to the common contract.
The client remains read-only. **No automatic document opening.**
The user's correction explicitly removes the equipment editor prototype;
its session, replicas, presence, commands and edit database startup are not the
foundation for this implementation. Ordinary inventory/gameplay equipment stays.
