> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-selected-inventory-item-presentation--plan-2026-11-02"></a>

### Selected inventory item presentation — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** the selected grid needs each visible Item's
display name, resref and stack count. The local UI obtains those through
`nwn1.item.get_inventory_display_rows`, so the server must apply the selected
profile's rule before the client can render the same grid. Reuse the existing
named-information declaration and projection contract. Do not add NWN field names
or a profile script path to the shared inventory page or client code.

**Real data / limits:** the input is a bounded batch of full Item handles,
requested languages and game/toolset audiences from admitted selected-page
membership; native objects and loaded profile services are read on the server.
The existing NWN script resolves authored names by language, then tag/resref
fallback, and obtains stack count from `ItemStats`. Output is owned information
rows, three values per Item, in selection order. The current information batch
limit is 16 selections, each row text <=16 KiB and total owned bytes <=1 MiB;
larger pages must use consecutive batches. Stale, unsupported or malformed
selections fail atomically. ASSUMPTION: selected pages commonly have fewer than
16 occupied cells; production occupancy and network latency are unmeasured.

**Transform / cost:** collect the requested Items and languages in parallel
arrays → ask the selected profile's existing inventory display function once for
that batch → map each returned Item row back to the original information request
order → validate and publish owned rows. The host advertises a named shared
`inventory_item` view backed by the profile's `ItemStats.stack_size` field; the
name and resref come from the profile's existing Item projection. This reuses
profile manifest/admission and information codecs; it adds one bounded script
projection and at most three small strings per selected Item. Item handles are
resolved by the VM's existing native path and never persist in the client as
native pointers. The common case is one batch when a page is selected; no
per-frame script execution or resource download is added.

**Simplification / done:** reuse the existing named information mechanism and
local Item projection; no new field-schema registry or inventory-specific profile
hook. Verify the shipped NWN profile declares the view, projects two real Items
in request order for mixed audiences/languages, preserves the old output on bad
input, and does not mutate authored state. Build the relevant profile/server
tests and check formatting, profile boundary and retained ledger. Inventory
interest admission, page/summary wire correlation, icon delivery, UI installation
and graphical parity remain separate gates. If named-information batches cause
unacceptable latency, measure and fold the same profile rows into the later page
response without changing profile policy.

**Implementation / Linux evidence:** the shipped NWN profile advertises a shared
`inventory_item` information view backed by `ItemStats.stack_size`. Its projector
collects selected Items and languages, calls the existing Item display policy
once for the batch, then emits name, resref and nonnegative stack-count rows in
original request order. The local one-language editor call remains a wrapper over
that same batch policy; it now creates one parallel integer language array per
call, costing four bytes per requested Item plus array overhead. No client
resource or native Item graph is transferred by this step. The new two-Item test
checks mixed French/English and game/toolset requests, order, stale-handle atomic
failure, and unchanged blueprint serialization. The full
`rollnw_workspace_targets_test` run passed **223/225**; two optional real CAF
corpus tests were skipped. After strengthening the serialization assertion, the
focused new test passed again. Client/server/test targets built at `-j2`;
clang-format, profile-boundary, diff and retained-ledger checks passed.
Evidence: `tmp/server-client-verification/inventory-presentation-build-final.log`,
`inventory-presentation-full.log/.xml`, and
`inventory-presentation-focus.log/.xml`. UI/grid, network admission and graphical
parity have not been verified. The cost of named-information batching over a
remote connection remains unmeasured; the next step must correlate page
membership with authorized summary requests before any Item information is sent.

<a id="legacy-inventory-page-value-protocol--plan-2026-11-02"></a>

### Inventory page value protocol — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** the trusted native page capture now has flat
values, but there is no bounded receiver representation. Define its versioned
value payload before adding peer interest admission. An inventory page is scoped
to a registered Area and exact source sequence; its member handles never grant
access by themselves. This step stops at pure codec and transfer framing; server
admission, client request and normal UI installation are subsequent gates.

**Real input/output:** a batch of 1..16 `WorkspaceInventoryPage` values from the
owner-thread capture, each with a full Creature/Item/Placeable owner handle,
zero-based selected page, 1..255 page count, dimensions 1..10×1..10, 18 fixed
equipment handles and up to one page's cell count. Each cell contains full Item
handle, absolute source index, row/column, footprint and infinite bit. The
envelope adds nonzero world/subscription, source sequence and Area handle. Output
is the same owned values, with no native pointers or strings; an invalid value,
truncated payload, stale syntax or trailing bytes rejects the complete batch
without replacing prior decoded values. ASSUMPTION: a 128 KiB per-snapshot bound
accommodates 16 maximal 10×10 pages; the fixed-field upper bound is under 64 KiB
wire and roughly 64 KiB owned rows, to be checked by tests. No production page
occupancy distribution is measured.

**Transform / cost:** validate all page dimensions/selection uniqueness and
cell order/bounds → emit RNWV v1 kind 10 with explicit little-endian fields →
validate complete bytes and owned capacity before publishing decoded pages.
Single-page transfer uses the same batch path with count one. The cost is one
linear scan of requested cells, up to 16×100 rows, plus temporary encoded bytes
and staged decoded rows on the client; no resource or Item graph is copied.
The common case is one selected page and no work until that selection changes.
The native capture's handle lookups remain confined to its owner-thread call;
codec loops use indices and contiguous rows. Existing Zstd framing will carry
this payload once interest admission is added.

**Simplification / done:** share the existing view-data types, RNWV
writer/reader/budget and batch codec; do not create a second transport, cache or
profile path. Check real captured Creature/Item/Placeable pages round-trip,
reject malformed dimensions/footprints, duplicate selections, truncation and
trailing bytes atomically, and prove the upper-bound byte budget with a maximal
synthetic value. Build/test the server and client, run formatting and retained
ledger checks. Network authorization and visible grid parity are not claimed by
this codec gate.

**Implementation / Linux evidence:** the shared inventory page values now live
beside other server view values. RNWV v1 kind 10 carries a context, Area handle,
1..16 selected pages, dimensions, the 18 equipment handle slots, and selected
Item cells in source order. The decoder reconstructs each page world from the
envelope; it rejects duplicate selections, wrong owner/member categories,
malformed footprints, source-order errors, truncated or trailing bytes and
invalid booleans before publishing any decoded output. No name, icon, Item
document, resource bytes or off-page member content enters this payload.
`ViewSnapshot` and the existing RNWT sender/receiver can frame and decode it;
RNVI inventory interest is deliberately not accepted yet, so no peer can request
these values until scope and membership admission are implemented.

The full `rollnw_workspace_protocol_test` run passed **125/125** tests. The full
`rollnw_workspace_targets_test` run passed **223/225**, with two opt-in real CAF
corpus tests skipped. New tests round-trip native Creature, Item and Placeable
captures, check malformed/duplicate/truncated/extra data and atomic batch
failure, and use the existing sender/receiver framing. A synthetic maximum of
16 ten-by-ten pages measured **29,804 wire bytes** and **35,128 bytes of decoded
page storage** on Linux, below the 128 KiB snapshot bound; these are structural
measurements, not production occupancy or network latency. Client/server/test
targets built at `-j2`; formatting, profile-boundary, diff and retained-ledger
checks passed. Evidence is under `tmp/server-client-verification/` in
`inventory-codec-build.log`, `inventory-codec-protocol-full.log/.xml`,
`inventory-codec-targets-full.log/.xml`, and `inventory-codec-maximal.xml`.

**Simplification / remaining gate:** the common RNWV and RNWT machinery handles
batch validation, owned decoding, compression and pull pacing. No new transport,
client cache, profile hook or native replica was added. The next step is a
versioned RNVI inventory interest: admit only selected pages of direct
Creature/Item/Placeable owners in a registered Area, pin the exact source
sequence, then grant selected Item summaries only through that live page
interest. Client receipt and read-only grid installation follow that admission.

<a id="legacy-inventory-page-interest-admission--plan-2026-11-02"></a>

### Inventory page interest admission — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** RNWV kind 10 carries bounded selected pages,
but a peer must never choose arbitrary native owners. Add an RNVI inventory
interest using the existing registered Area root, exact source sequence, grant,
pin and receipt lifecycle. The page response grants no permission to inspect its
returned Items; the separate summary grant follows.

**Observed input/output:** an RNVI open supplies one nonzero world, registered
Area handle, source sequence and 1..16 ordered `(full owner handle, zero-based
page)` selections. Each owner must be a live directly bound Creature, Item or
Placeable in that Area; a nested Item handle is not an eligible owner. The
current native capture accepts dimensions 1..10 and 1..255 pages, and outputs
only the selected cells plus Creature equipment. Control messages carry no
selection or source sequence. Syntax errors reject before allocation; denied
scope and stale sequence do not replace a previous view or pin. ASSUMPTION:
selected inventory demand usually names one owner/page; there is no production
demand-rate measurement.

**Transform / cost / ownership:** decode and validate the bounded RNVI v9
selection batch → verify capability, Area grant, direct binding, live handles
and exact sequence → capture all pages as one atomic native batch → register a
normal receiving subscription and pin the Area → send the existing paced RNWV
value transfer. Existing receipt/applied/close and sequence-change reconciliation
release the pin. The owner thread pays O(sum of each selected owner's flat pack)
for capture, at most 16 pages × 100 returned cells plus 18 equipment slots/page.
The network/client cost is the bounded value payload, paid on demand. No native
pointer crosses the boundary.

**Simplification / done:** reuse `ViewInterestMessage`, `ViewReadGrant`,
`ViewSubscription`, `capture_workspace_inventory_pages` and RNWT; no second
session or descendant grant table. Prove RNVI encode/decode and malformed-input
atomicity, direct-owner and page bounds, denied nested/foreign owners, stale
sequence, two independent peer scopes, receipt/applied/close and invalidation.
Build server/client/protocol targets and run focused and relevant full tests.
Summary permission, client BrowserViews request/receipt and existing grid remain
unverified until their later gates.

**Implementation / Linux evidence:** RNVI v9 carries 1..16 ordered owner/page
selections. The server requires the advertised inventory capability, granted
registered Area, exact source sequence, direct native owner binding and live
handle before capturing the batch. Invalid page or native cell data fails the
capture without creating a subscription. Accepted pages use the existing
receiving/applied/close lifecycle and pin the Area; selected owner and returned
Item handles are observed for stale replacement, never added as descendant
inspection grants. Normal Area opens advertise the new capability. The browser
capability parser accepts the new bit and rejects bits beyond it.

Focused RNVI syntax/atomicity and native admission tests passed. Full Linux
runs passed `rollnw_workspace_protocol_test` **126/126**,
`rollnw_workspace_targets_test` **224/226** (two optional CAF corpus tests
skipped), and `rollnw_workspace_test` **33/34** (one optional project corpus
test skipped). Client and server executables built at `-j2`; `git diff --check`
passed. The focused native test exercises two independent peers, receipt,
application, close, nested-owner denial, stale sequence, invalid page and
member-replacement resync. Evidence logs are in
`tmp/server-client-verification/inventory-interest-{protocol,protocol-full,native,targets-full,workspace-full}.log`.
This is native two-peer admission evidence; a GNS inventory request and visible
client grid have not been verified. The next gate is live-page-scoped Item
summary permission, followed by owned client page reception and presentation.

<a id="legacy-selected-item-summary-permission--plan-2026-11-02"></a>

### Selected Item summary permission — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** the inventory page carries Item handles but
not display policy. A peer needs the profile's declared named information for
those Items, and must not use a returned handle as general inspection authority.
Permit a nested Item information request only while the same peer has one live,
applied inventory page interest in the same Area containing every nested Item in
that request. Directly bound objects keep the existing admission path. No profile
view name is hardcoded in the shared protocol or admission code.

**Observed data / limits:** RNVI named information already supplies 1..16 full
handles, view names, language and audience, with a live manifest and exact source
sequence. A peer has at most 32 interests; each inventory interest observes its
selected owners, at most 16×100 page members and 16×18 equipment handles, as
sorted full handles. The output remains the existing bounded named-inspection
snapshot. An unbound non-Item, foreign Area Item, missing/receiving/stale page,
lost inventory capability, or request spanning independent page interests is
denied or resynced without replacing an old snapshot. ASSUMPTION: a summary
batch is grouped by one selected page interest; the later client can split a
larger grid into consecutive batches of at most 16 selections.

**Transform / cost:** validate the declared view/audience and manifest → test
direct Area binding → for unbound Items, find one same-peer live page interest
covering every requested handle → capture the existing profile-owned information
batch → record that page subscription as an internal dependency. Closing,
revoking or invalidating the page makes dependent summaries stale. The owner
thread scans at most 32 interests and 16 selected handles on demand, with
binary search in the existing bounded observed array; each summary row stores
one additional 64-bit parent ID. No extra member table, profile-specific
protocol field, persistent grant, or per-frame lookup is added.

**Simplification / done:** reuse RNVI v8, declared presentation audiences,
`ViewSubscription::observed`, the existing named snapshot/transfer and parent
receipt lifecycle. Do not materialize descendant grants. Prove direct behavior
is unchanged, nested selected Item succeeds only after page application, mixed
or foreign selections fail atomically, peers are isolated, and page close,
capability loss and sequence/handle replacement revoke dependent summaries.
Build and run focused/full server tests; client grid remains a later gate.

**Implementation / Linux evidence:** named information keeps its existing RNVI
v8 syntax, manifest and audience checks. An unbound Item must occur in the
sorted observed handles of one live inventory-page subscription for the same
peer and Area. The server records that subscription ID on the named row; page
close, capability revocation and source/member invalidation resync dependent
rows. A directly bound Item still uses the prior native Area admission path.
No NWN view name or extra descendant grant is in the shared admission code.

The focused native test passed after the simplification pass. It verifies
pre-page denial, the receiving/installing barriers, unselected mixed-batch
denial, peer isolation, correct projected rows, direct Item access, page-close
resync, inventory-capability revocation and member-handle replacement. The full
`rollnw_workspace_targets_test` run passed **225/227** with two optional CAF
corpus tests skipped. The loopback `rollnw_workspace_transport_test` run passed
**48/48** after updating older capability and profile-manifest expectations;
it provides regression evidence, not a new GNS Item-summary request. Client,
server, native and transport targets built at `-j2`; `git diff --check` passed.
Evidence logs are `tmp/server-client-verification/inventory-summary-{native-final,targets-full,transport-final}.log`.
The browser receiver, selected-page/summary correlation and visible grid still
need their own gate. No network latency or production page occupancy was
measured.

<a id="legacy-inventory-page-gns-verification--plan-2026-11-02"></a>

### Inventory page GNS verification — plan (2026-11-02)

**Tier 1 within Tier 2 / frame and data:** native admission and the RNWV codec
pass separately; verify their joined GNS path. The input is two authenticated,
dependency-ready peers with a registered Area containing one directly placed
Item and one selected nested Item cell. Each peer sends the same RNVI page
request at the exact source sequence. Output is one correlated RNWV page per
peer, independently received/applied or closed, with no general inspection
grant for the nested handle. A stale sequence or missing scope must reject.
ASSUMPTION: the existing loopback fixture represents this protocol boundary;
real WAN delay is not measured by it.

**Transform / cost / simplification:** reuse the existing GNS harness, RNVI
encoder, paced RNWT receiver and native Area fixture. No new production state
or transport path is needed. The test pays two one-page transfers and a handful
of control messages on loopback; production page cost remains bounded by the
selected RNWV rows. Done when both peers decode the selected cell, one can
close without revoking the other, the nested handle is denied by ordinary
inspection, and source invalidation releases the final pin. Run focused and
full transport tests with loopback socket access.

**Implementation / Linux evidence:** the new `NativeViewTransport` loopback
case sends RNVI v9 from two independent authenticated clients, receives and
decodes one selected RNWV Item cell for each, applies one page, denies an
ordinary inspection of the nested Item, closes one interest without releasing
the other, then advances the source sequence and observes final resync/pin
release. It also checks default denial before the Area grant and stale-sequence
rejection. The focused case passed **1/1** and the full
`rollnw_workspace_transport_test` passed **49/49** with loopback socket access.
The test target built at `-j2`; no production transport or profile code changed
in this gate. Evidence: `tmp/server-client-verification/inventory-gns-{focused,full}.log`.
BrowserViews selected-page reception, summary correlation and UI rendering
remain open; this test does not claim WAN latency or graphical parity.

<a id="legacy-browserviews-selected-inventory-pages--plan-2026-11-02"></a>

### BrowserViews selected inventory pages — plan (2026-11-02)

**Tier 1 within Tier 2 / frame and data:** the server now supplies selected
RNWV inventory pages, but the browser receiver has no slot or request path for
kind 10. Input is a live Area request, advertised inventory capability, and
1..16 ordered `(full owner handle, page)` selections. The output is an owned,
correlated `InventoryPageSnapshot` for later read-only presentation. Accept only
the same world, Area, source sequence and exact requested selection order;
invalid, stale or partial data never replaces a prior complete page. ASSUMPTION:
one selected page batch per visible inventory view is the common demand; its
rate has not been measured.

**Transform / cost:** use two replacement slots in the existing `BrowserViews`
array (14 → 16) → encode RNVI v9 from the live Area sequence → receive RNWT
through the common paced receiver → validate the completed owned snapshot →
publish it only after the receipt barrier → let the caller copy the bounded
pages and explicitly acknowledge installation. The client holds at most two
staged page batches, each <=16×100 cells plus equipment, under the existing
snapshot byte cap. Copying a page for the caller costs one bounded linear pass.
No local native object or document lookup occurs.

**Simplification / done:** reuse current Area parent cancellation, transfer,
lease, replacement and close logic. No new transport or UI state machine. Prove
capability/parent/syntax refusal without consuming request IDs, exact selection
matching, partial/malformed transfer refusal, owned replacement, and parent
close/resync cleanup. Build the client/server and run browser/transport tests.
Named Item summary correlation and widget installation follow this receiver gate.

**Implementation / Linux evidence:** `BrowserViews` now has two inventory page
replacement slots in its existing 16-row lifecycle. An explicit request uses
the live Area handle and exact source sequence; the normal RNWT receiver accepts
only a complete snapshot with matching context, Area and ordered selections.
The caller can copy owned pages while ready/applying/live and acknowledges
installation separately. Parent close/resync releases staged pages; an older
live batch survives replacement until the new batch is installed. No local
native Item lookup, automatic open or second transfer state machine was added.

The focused browser cases passed **5/5** after adding exact mismatch and
parent-resync checks. The full `rollnw_browser_test` run passed **152/152**;
the GNS transport regression suite passed **49/49** with loopback access.
Client/server and test targets built at `-j2`; formatting and diff checks
passed. Evidence: `tmp/server-client-verification/inventory-browser-{focused-final,full-final,transport-full}.log`.
No widget is wired to these pages yet. A later gate must request and correlate
selected Item summaries, icons and labels, then install the existing read-only
grid. Graphical parity and production latency remain unverified.

<a id="legacy-client-selected-item-information-correlation--plan-2026-11-02"></a>

### Client selected-Item information correlation — plan (2026-11-02)

**Tier 1 within Tier 2 / frame and data:** the server admits nested Item
information only through a live page, while the browser's named-presentation
path currently names an Area or Module parent. Add an explicit page-parent
request path. Input is one live Area page snapshot, its full Item handles,
1..16 requested named selections, and a live manifest declaration. Every
selection must be an Item present in that page's cells or equipment. Output
remains the existing owned named-inspection rows and RNVI v8 request. Unknown,
partial, cancelled, stale or foreign page demand rejects before consuming a
request ID. ASSUMPTION: one requested summary batch belongs to one page
interest; the later grid can split larger pages into batches of 16.

**Transform / cost:** validate one page/Area/manifest generation and its exact
sequence → scan selected page cells/equipment for each requested full handle →
reuse `open_browser_presentations` → record the page request as an extra local
parent → reuse the existing receiver and owned presentation builder. Page close
or resync closes dependent summaries. The on-demand lookup costs at most 16
selections × (16×100 cells + 16×18 equipment handles) comparisons in the
maximal batch; the common one-page path scans at most 100 cells plus 18 slots.
One 64-bit parent ID is stored per selected summary row. No additional wire
field, replicated Item graph or profile name enters shared client code.

**Simplification / done:** use the current named inspection slots, manifest
validation and transfer codec; no new profile hook or cache. Prove alternate
declared view names work, only page members are selectable, malformed demand
does not consume identity, complete rows remain owned, and page close/resync
cleans up the child. Run focused/full browser and transport checks.

**Evidence (2026-11-02):** `open_browser_inventory_presentations` validates the
live page, complete snapshot and full selected Item handles before reusing the
existing named request. Its BrowserViews row records the page as a local parent;
close and resync discard the child snapshot. The focused test covers an
alternate declared name, foreign ID, stale version, wrong type, unknown or
non-live page, missing view, owned received text, and close/resync cleanup.
The client and transport targets build. BrowserViews passes 153/153; GNS
transport passes 49/49; the final focused test passes 1/1 after adding the
error-context boundary and stale-version assertion. Logs:
`tmp/server-client-verification/selected-item-browser.log`,
`selected-item-transport.log`, `selected-item-focused-final.log` in that
directory. Graphical inventory presentation and production latency are not yet
verified.

<a id="legacy-selected-item-icon-payload-and-paced-transfer--plan-2026-11-02"></a>

### Selected Item icon payload and paced transfer — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** the existing inventory renderer composes
icons from materialized layer rows and installed game/HAK resources, while the
selected page currently carries only handles and positions. The next transform
is a bounded, versioned icon snapshot over the existing RNWV/RNWT path. This
gate establishes the payload and paced transfer; peer admission and client grid
installation follow as separate checks. If a complete icon batch exceeds the
bound, reject it and request smaller selected batches after admission exists.

**Observed inputs and platform:** `capture_workspace_item_icons` in
`lib/nw/server/workspace_views.cpp` returns 1..128 ordered full Item handles,
0..6 indexed layers each, one variant in [0,2), and owned resource/fallback
names. The real focused capture has two Items and one layer; production page
occupancy and layer-name distribution are unmeasured. Each name can legally
reach `Resref::maximum_size` (4096 bytes); colors have ten bytes and a part is
in [0,19). Layers change when the authoritative Item/icon state changes, while
game/HAK resource bytes remain installed on the client. The server owner thread
captures values; a client receives complete immutable snapshots and later
resolves local resources. No source project or native Item graph is read by the
client. ASSUMPTION: a single visible page is the common icon request; this
affects request batching, not the wire schema.

**Transform, contract and cost:** move the already-owned flat Item/range/layer
rows into shared view data → encode a context, Area handle, variant, ordered
Items/ranges and contiguous layers as RNWV kind 11 → send through the current
compressed, pull-paced RNWT state machine → decode into an owned snapshot only
after complete validation. Use an 8 MiB per-snapshot wire/owned bound: even
128×6 layers with two maximum-size names consume about 6.4 MiB before vector
and string overhead; the explicit 8 MiB cap rejects any excess. At most 16
snapshots share the existing 16 MiB batch budget. This costs a linear pass over
selected rows and their names at each encode/decode, plus bounded per-peer
staging; transfer frames remain paced. The hot pass is contiguous ranges with
indexed offsets, no retained native pointers or virtual per-layer dispatch.
Invalid context, scope, handle, variant, range, name, flags, part, count,
truncation or trailing bytes reject atomically and preserve old output.

**Reuse and simplification:** extend `view_data`, `view_protocol` and
`view_transfer` beside inventory pages; reuse their budget, error-context,
compression and receipt machinery. No new socket message, image codec, cache,
profile-specific name or resource download is needed. The variant-choice policy
belongs to the requesting profile/consumer, not the core payload. One request
is a batch of one; an empty batch is valid, but an empty icon snapshot is not.

**Done / counterevidence:** a maximal legal flat batch round-trips within the
bound; two real captured Items retain order, names, colors and zero-layer rows;
bad inputs and incomplete frames never publish; the transfer uses multiple
paced frames at its bound. Build protocol, transfer and client/server targets.
A resource fetch, native client Item lookup, or profile name in the shared codec
would disprove this approach. Peer authority, receiver binding, graphical icon
parity and production latency remain unverified at this gate.

**Implementation / Linux evidence (2026-11-02):** the already-owned flat icon
rows now live in `view_data.hpp`. RNWV kind 11 serializes Area/context, variant,
ordered full Item handles/ranges and contiguous resource/fallback/color/part/
flag layers. The shared decoder rejects invalid identity, range, variant, flags,
part, resource presence, size, truncated and trailing payloads before publishing.
RNWT reuses the existing compressed pull/receipt machine. A real two-Item native
capture round-trips with its zero-layer row, resource names and PLT color.
The maximal 128-Item/six-layer fixture with two 4096-byte names per layer
measured **6,311,217 wire bytes** and **6,362,720 owned bytes**, below the
8 MiB per-snapshot budget; it used multiple paced frames. Protocol tests pass
129/129, workspace target tests pass 225/227 with two optional real CAF corpus
tests skipped, and the final focused protocol/transfer tests pass 3/3. Client,
server and both test targets build. The profile boundary and diff checks pass.
Evidence: `tmp/server-client-verification/icon-wire-{focused-final,protocol-full,targets-full,capture,maximal}.log`
and `icon-wire-maximal.xml`. The kind remains unavailable to peers until its
selected-page admission contract is implemented; the client has no icon view
binding or graphical proof yet.

<a id="legacy-selected-item-icon-interest-admission--plan-2026-11-02"></a>

### Selected Item icon interest admission — plan (2026-11-02)

**Tier 1 within Tier 2 / frame/data:** RNWV kind 11 is encoded but peers cannot
request it. Admit one ordered batch of 1..128 full Item handles and variant 0/1
only when a live same-peer Area inventory-page interest observed every Item as a
cell or equipped member. Input is an Area root at an exact source sequence, the
selected handles/variant, a separately granted icon-read capability and that
peer's installed page subscriptions. Output is the existing accepted RNVI,
captured icon snapshot and paced RNWT sender. Direct Area binding alone must not
authorize icon transfer; a page is the specific source of membership. Invalid
kind, count, type, scope or variant rejects before request identity is consumed;
ungranted, stale, receiving, foreign or changed membership rejects without a
new pin or snapshot. ASSUMPTION: the requesting consumer chooses a materialized
0/1 variant using its profile; the shared host validates the range and uses the
trusted `capture_workspace_item_icons` without interpreting that choice.

**Transform/cost:** parse RNVI v10 (source sequence, variant, ordered handles) →
check capability/Area root/exact sequence → find one live same-peer page whose
member set contains every handle → capture the selected flat layer batch → pin
the root until receipt/apply/close or resync. Record sorted member handles
separately from the existing sorted observed owner+member handles so an Item
which is only a page owner cannot be treated as a cell. At most 16 pages ×
(100 cells + 18 equipment slots) add 1,888 full handles, about 15 KiB of member
storage per maximal page interest, paid on the server. Membership lookup is a
bounded sorted search per selected Item, never a native graph walk at request
time. Page close/revoke/replacement and source/member changes invalidate the
icon child via its parent subscription. The common explicit one-page request
uses the same path as a larger batch; no image/resource bytes are sent.

**Simplification / done:** reuse `ViewSubscription.inventory_parent`, native
capture, existing grants and RNWT. No new authority table, image transport or
profile string. Prove two peers cannot borrow each other's page, receiving pages
grant nothing, owner-only and foreign Items are denied, variant/order survive,
receipt/apply and pin lifecycle work, and page close/revoke/member change resync
the icon child. Protocol, native and GNS checks must pass. Production timing is
unmeasured; measure request/capture and framed bytes on a real selected page
before claiming latency.

**Implementation and verification (2026-11-03):** RNVI v10 now carries one
selected Item batch and the materialized variant. The host checks exact Area
source sequence, a separately granted icon capability and membership in one
installed page belonging to the same peer. Page members are stored separately
from observed owners so an Item that owns a page cannot qualify as a cell. Icon
children inherit page close/revoke/resync and native handle invalidation; receipt
and apply use the existing transfer barrier. The browser capability decoder now
accepts the new bit. Protocol tests pass 130/130, workspace targets 226/228
(two optional real CAF corpus tests skipped), GNS transport 50/50 and browser
tests 153/153. Focused native and two-peer GNS cases cover membership, variant,
order, denial, control identity, receipt/apply and resync. Client and server
targets build, and the profile boundary/diff checks pass. Evidence:
`tmp/server-client-verification/icon-admission-{protocol-full,targets-full,gns-full-final,browser-full,catalog-focused-final}.log`.
Graphical icon binding, real selected-page latency, GPU and Windows checks remain
unverified. A full GNS run first exposed an old 2047-bit browser capability
limit; the final run above followed the decoder and expectation correction.

<a id="legacy-selected-item-icon-client-reception--plan-2026-11-03"></a>

### Selected Item icon client reception — plan (2026-11-03)

**Tier 1 within Tier 2 / frame and data:** The host can deliver 1..128 selected
Item icon rows (0..6 layers each) for a live page, but `BrowserViews` has no
icon slots or owned output. Add an explicit client request and complete snapshot
builder tied to one installed inventory page and its live Area. The input is an
ordered full-handle batch, variant 0/1, one page request and an Area sequence;
the output is the existing owned `WorkspaceItemIcons` batch. The browser manager
keeps at most two icon rows for replacement. No native Item lookup, implicit
request or image composition occurs here. ASSUMPTION: icon requests are made
when a selected grid needs them; this affects when the later UI binding calls
the new entry point.

**Transform/contracts/cost:** validate the selected handles against the complete
installed page → encode one RNVI v10 request with that Area's exact sequence →
receive paced RNWT and validate context, variant and ordered Items → copy the
owned layer batch only after complete receipt and while both parents are live →
acknowledge installation or close. Keep the source page request as a second
parent so page replacement, close and resync release the icon child. Existing
bounded RNWT/codec limits cap a selected snapshot at 8 MiB; two replacement
rows can temporarily hold two decoded snapshots (up to 16 MiB), alongside
transfer staging and any caller-owned copy, paid in client memory. The common
one-page selection uses the same batch path as 128 Items; the 6.31 MB maximal
wire fixture is an upper bound, not a measured typical transfer. Out-of-range
variant/count/type or out-of-page Item rejects before queueing; stale/mismatched
replies fail visibly and never publish a partial batch.

**Simplification / done:** reuse `BrowserView`, `inventory_member`, RNWT receiver
and parent close logic. Extend the fixed slot array by two; no new client cache,
protocol or UI surface. Test exact request/response correlation, page and Area
lifetimes, order/variant, malformed and interrupted replies, replacement, and
atomic output. Build client/server targets and run browser/protocol/GNS checks.
Real UI composition, texture availability, frame timing and graphical parity
remain a separate acceptance gate.

**Capability representation review (2026-11-03):** Browser messages already
carry a version, while the 32-bit view capability set describes which optional
generic views this host can supply at this time. A version cannot express
per-host/profile availability or scoped grants. Keep the existing four-byte
capability field, but replace duplicated numeric acceptance limits with one
named mask beside the capability declarations. Input is an advertised `u32`;
unknown bits reject explicitly. This removes the decoder/grant drift that the
icon bit exposed without adding another wire shape. The cost is one shared
compile-time declaration and a browser decoder include; no runtime allocation.

**Implementation and verification (2026-11-03):** `BrowserViews` now has two
selected-icon replacement slots. It admits only ordered Items present in one
live installed page, receives a complete RNWT snapshot, checks exact Area,
source sequence, variant and Item order, and copies owned layers only while both
parents remain live. Parent close/resync releases the child; interrupted and
mismatched transfers never publish partial layers. The capability declarations
and one allowed-bit mask now live beside RNVI, shared by the browser decoder and
host grant validator. Linux client/server and protocol/browser/transport targets
build. Protocol tests pass 130/130, browser tests 157/157, focused native grant
1/1 and focused GNS 2/2. The complete GNS suite passed 50/50 before the
header-only capability-mask relocation. Profile boundary and diff checks pass.
Evidence: `tmp/server-client-verification/icon-client-{focused-final,browser-full-final,protocol-final,native-final,gns-full,gns-focused-final}.log`.
The icon client path has synthetic-wire tests, not a two-peer end-to-end icon
request or graphical grid check. Real page latency and frame timing remain
unmeasured; GPU and Windows remain unverified.

<a id="legacy-selected-item-icon-compositor-adapter--plan-2026-11-03"></a>

### Selected Item icon compositor adapter — plan (2026-11-03)

**Tier 1 within Tier 2 / input and output:** The owned client snapshot is an
ordered `WorkspaceItemIcons` batch: up to 128 Item ranges over up to 768 flat
layers, with resource/fallback names, PLT colors, part and flags. The existing
`build_item_icon_images` compositor accepts ordered layer counts and native
`ObjectItemIconLayer` values and returns image-source strings plus a texture
cache. Convert the complete selected batch once at publication, then call that
existing compositor. The real local fixture has one `bioRGBA` layer; the maximal
wire fixture has 128 Items, six layers each and 4096-byte names. ASSUMPTION:
selected pages usually have fewer layers than the wire maximum — affects
expected memory and latency; measure real selected pages before optimizing.

**Transform/cost/contracts:** validate variant, Item type, contiguous ranges,
layer count and resource-name representability → allocate one count vector and
one converted layer vector → call the existing batch compositor, whose resource
lookups use installed game/HAK assets. Reject malformed input before touching
the cache or output; a missing local texture remains the compositor's existing
per-row missing result. Conversion is linear in selected layer/name bytes and
temporarily copies at most 768 layer values on the client owner thread;
previously unseen names also enter the existing string service. No native Item
lookup, model transfer, new image decoder or profile rule runs.
The lower bound is one selected batch; no separate singular path.

**Simplification / done:** reuse the resolved-layer compositor and its
generation-aware cache. Do not add a second compositor or an image wire format.
Verify pixel/source parity with the local fixture, zero-layer behavior,
malformed-range rejection without replacing a prior image, and client build.
Grid integration and real-page frame measurements remain separate.

**Implementation and verification (2026-11-03):** The UI compositor now accepts
the complete owned server-selected batch, checks variant, Item identity,
contiguous ranges and name representability, converts names and layers once,
then calls the existing resolved-layer batch path. Invalid structure preserves
the previous image cache/output; a zero-layer Item keeps the existing missing
icon diagnostic. Linux `rollnw-client` and `rollnw_test` build, and focused
pixel parity, malformed-input and existing compositor tests pass 3/3.
Evidence: `tmp/server-client-verification/icon-adapter-focused.log`.
No graphical grid publication or real selected-page latency measurement has
been run; those remain the next gate.

<a id="legacy-selected-inventory-presentation-assembly-2026-11-03"></a>

### Selected inventory presentation assembly (2026-11-03)

**Tier 1 / Patterns & Conventions Found:**
`tools/ui/smalls_creature_inventory.cpp:153` builds the existing flat grid rows;
`tools/ui/smalls_item_icons.cpp` now consumes owned server layers;
`tools/client/workbench_information.cpp:13` selects installed UI view names.
The NWN information producer already emits ordered name/resref/stack values.
Reuse these data contracts, owned strings, batch spans, ERRARE diagnostics and
repository formatting. No new wire schema is needed for the existing widget.

**Architecture Decision / Component Design:** extend the local workbench binding
to inventory Item information and add a selected-page batch assembler beside the
existing local assembler. The local inventory UI contract consumes three ordered
values (name, resource name, nonnegative decimal stack count); profile labels and
groups are not interpreted. Alternative profiles can choose their own declared
view name and supply these display columns. The shared protocol continues to
carry generic named information. The output is one existing InventoryViewSnapshot
per requested page, with absolute source indices, full Item handles and owned
text. Only decoded complete snapshots at the same world/Area/sequence qualify.

**Data / platform / cost:** Linux owner-thread CPU assembly reads at most 16
selected pages, at most 128 unique visible Items and their icon layer batch.
Each actual native page has at most 100 cells plus 18 equipment slots; no
production occupancy distribution is known. ASSUMPTION: the active widget asks
for one page — affects normal batch size, not validation. Selection/sequence
changes replace the presentation; stable frames do no assembly. Matching uses
bounded sorted handle/index rows, and output/text work is linear in displayed
cells/bytes. Existing full ObjectHandles are necessary for server identity;
indices join contiguous presentation rows without native pointer lookup.
CPU texture creation remains the existing compositor's cost. No performance
claim is made; real page/network/frame latency remains an explicit gate.

**Implementation Map / Data Flow / Build Sequence:** modify workbench binding
validation and shipped toolset declaration, then add the batch assembler in
smalls_creature_inventory.hpp/.cpp. Validate page/icon codecs and cross-snapshot
identity, unique complete member coverage and three-column numeric values before
building owned grid rows and calling the compositor. Reject malformed, missing,
extra or mismatched data without replacing caller outputs or the existing cache.
Empty pages need no Item summaries or icon request. Verify local fixture parity,
nonzero page/source indices, full-handle joins, malformed batches and alternate
UI view binding. Build client and focused tests; inspect generated grid markup
when the application publication stage is connected.

**Simplification / done / critical details:** retain the same InventoryViewSnapshot
and image compositor, one plural path for single/multiple pages, and existing
server snapshot validators. No inventory replica or native client Item is created.
The required result of this step is a complete owned grid presentation with the
existing pixel sources and labels. Application demand/publication and read-only
input routing remain explicit work after this assembler; no claim of graphical
acceptance follows from its headless tests.

**Implementation / verification:** the installed UI now declares both Classes
and inventory information bindings. The new plural assembler preserves full
handles, absolute source indices, footprints, page numbers and icon sources,
without querying or creating native Items. It validates complete unique Item
coverage before composition; codec validation is sequenced before reading its
error string so malformed-input diagnostics remain intact. Empty pages need no
summary/icon payload. Existing native inventory builders are unchanged.

Linux client/test builds pass at `-j2`. The six focused tests and all 62 inventory,
area-presentation and Creature-workbench regression tests pass. The profile
display boundary and `git diff --check` pass. Logs:
`tmp/server-client-verification/inventory-assembly-build-final.log`,
`inventory-assembly-focused-final.log` and `inventory-assembly-regression.log`.
The fixture exposed an existing name-resolution difference: requested-language
server information produces the authored name `Gauntlet of Fury`; the legacy
local inventory helper (language -1) produces `pl_agent_guant`. The new rows
preserve the server's authored name; tests compare that value to its actual
server summary and compare layout/identities/icon sources to the local grid.
No full text parity, application publication, graphical parity or measured
page/frame latency is claimed. Remaining work: read-only grid input and scoped
publication, followed by selected-page request/summary/icon orchestration.

<a id="legacy-selected-inventory-widget-publication-and-input-2026-11-03"></a>

### Selected inventory widget publication and input (2026-11-03)

**Tier 1 / Frame / Patterns & Conventions Found:** the assembled page cannot yet
be safely displayed in the existing grid: `inventory_workbench_view.cpp:440`
assumes dense local indices, and its release/drag paths query native objects.
`creature_workbench_view.cpp:744` already marks server Classes rows read-only.
Reuse that presentation policy, existing grid markup, captured click protocol and
the selected-page batch assembler. Native nested-item navigation in
`object_workbench_view.cpp:3124` also needs a source guard. No new network family
or replicated native inventory is needed.

**Architecture Decision / Component Design:** mark assembled snapshots read-only
with their exact selected page. A singleton widget handoff calls the batch
assembler with count one, owns the grid/text, resets pending gestures and advances
a local presentation generation. Captured clicks retain that generation. Common
tab/owner checks precede separate local and server input paths; server clicks only
select a visible source index or request a page. Never send server handles to the
native item edit/remove/equip/drag paths. Refreshes leave server rows intact until
an explicit clear/publication; native activation clears first.

**Data / platform / cost:** one active UI widget on the Linux owner thread consumes
one complete page (at most 100 cells and 18 equipment rows), selected page number,
owned display strings and its existing texture cache. Sparse source indices are
not array indices. ASSUMPTION: most frames retain the same page — affects how often
publication/composition is paid. Source/selection changes are volatile; stable
frames use existing markup. A click scans at most 100 contiguous rows; publication
retains the preceding assembler's costs. No latency claim or speculative index
table. RmlUI node borrows end with synchronous event capture; retained identities
and generations are values. Readiness/failure comes from the existing snapshot;
invalid/stale clicks are consumed and rejected without backend calls.

**Implementation Map / Data Flow / Build Sequence:** extend InventoryViewSnapshot
and InventoryWorkbenchViewState/Click, mark the selected assembler's outputs,
and add a one-widget handoff in inventory_workbench_view.hpp/.cpp. Render the same
grid with disabled mutation controls and a read-only explanation. A requested
uncached page displays loading while keeping page buttons navigable; the demand
controller will later replace it. Reject old clicks after publication/clear,
preserve prior output/cache on invalid input, and guard native nested navigation.
Update object workbench activation to explicitly switch sources. Test existing
RmlUI markup/input with absent server objects and colliding local handles, sparse
indices, paging, stale events, source switches, disabled edits and drags. Run the
native inventory/workbench regression suites and build the client at `-j2`.

**Simplification / done / critical details:** reuse one owned snapshot, one local
generation, the existing DOM/event path and the batch assembler; do not add a
second grid or per-frame copying. Native input retains its existing checks.
Done is a tested read-only widget handoff with navigable pages and no native
mutation path. Upstream world/session/subscription reconciliation and selected
page/summary/icon request orchestration remain the next required step; this
widget handoff alone is not normal application activation or graphical acceptance.

**Implementation / verification:** the widget handoff now calls the existing
batch assembler with one page, retains owned strings/textures and advances its
presentation generation only on successful publication. Native rebuilds leave
server rows untouched; explicit native activation clears the source first.
Remote item selection uses full handles and sparse source indices, and paging
keeps controls available with an unloaded-page message. Native dense-index
lookup remains direct; only the selected server page uses a bounded row scan.
Temporary row pointers borrow contiguous vectors for the synchronous call;
no object pointers or DOM nodes survive capture. Stale clicks after source
replacement/clear are rejected. Both capture and release reject native nested
Item navigation, remove/equip/place and drag operations for a server page.
Mutation controls are visibly disabled. Nested Item inspection still needs its
server request route before the existing Edit Item controls can be enabled.

Client and test builds pass at `-j2`. The 121-test inventory, object/Creature
workbench and area-presentation run initially passed 119. The new collision test
needed the existing `load_placed_item_fixture` setup to restore toolset scripts
after module load; its corrected focused rerun passes. Thus 120 distinct tests
pass across these runs, including absent native handles for all three grid owner
types, sparse indices, paging, source switches and colliding-handle mutation
rejection. The one remaining failure is the already-recorded
`ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves` fixture: after the
sandbox cache restriction was removed, it again failed canonicalizing the
unconfigured `build/tests/rollnw-client` executable, before inspection assertions.
Its obsolete synchronous project-open/save setup remains an authoring-gate test
migration; it was neither disabled nor counted as passing.

Logs under `tmp/server-client-verification/`:
`inventory-widget-build-final.log`, `inventory-widget-fixture-build.log`,
`inventory-widget-regression.log`, `inventory-widget-collision-final.log` and
`inventory-widget-module-recheck.log`. The profile display boundary and
`git diff --check` pass. The retained evidence suffix remains unchanged.
No network-family/bitmask change, native inventory replica or alternate UI was
added. Live request/asset orchestration, session/sequence reconciliation, normal
application activation, graphical/GPU/Windows checks and page/frame latency
measurement remain open; these headless tests do not close those gates.

<a id="legacy-selected-inventory-demand-lifecycle--plan-2026-11-03"></a>

### Selected inventory demand lifecycle — plan (2026-11-03)

**Tier 1 within gate 2 / Frame / Patterns & Conventions Found:** connect the new
grid consumer to real bounded requests; merely assigning fixture rows is not
application integration. `browser_sheet.cpp` supplies explicit begin/advance/
cancel, scope validation and release-before-close. `browser_views.cpp` already
receives selected inventory pages, named Item summaries and icon layers.
`browser_assets.cpp` resolves installed-vs-module precedence and paced acquisition;
`smalls_item_icons.cpp:20` consumes PLT or DDS-before-TGA layers and the first
eligible fallback. Reuse those APIs and the existing widget publisher. A small
inventory demand owner is necessary because Sheet has one reply, while this
consumer joins a page with multiple summary batches, layers and downloaded images.

**Architecture Decision / Component Design:** add browser_inventory.hpp/.cpp
beside BrowserSheet, with the same explicit singleton lifecycle. The caller
provides the current captured Area selection, an installed connection manifest,
the installed inventory UI binding, language, page and materialized icon variant.
The controller owns one decoded page, sorted unique member handles, accumulated
summary rows and resolved layers until publication. Page receipt installs this
owned staging before applied; its live subscription admits nested requests.
Summary batches install into owned staging before applied, with one replacement
at a time. Earlier batches remain tied to the live page's exact source sequence;
the latest summary subscription remains live to observe presentation revocation.
No per-item subscription objects or local Item replicas are created.

**Input / output / ranges:** one explicitly selected Creature/Item/Placeable page,
up to 100 cells plus 18 equipment rows, at most 128 unique Items, summaries in
existing 16-owner batches, and at most six layers per Item. All replies require
the exact world, Area, sequence, page, manifest and ordered selection. Reject
foreign/stale/malformed data and clear the matching consumer on failure; do not
close a reused request from a different session. Cancellation releases consumers
before closing this page and its dependent requests. Service/scene/selection or
manifest invalidation ends the demand without an automatic reopen. An explicit
page-button change can replace the demand while keeping known page navigation
available through an empty read-only loading presentation.

**Platform / cost / assumptions:** Linux owner-thread advance performs no network
wait. Stable installed frames reuse Area membership validation (linear in received
Area object count), scan the fixed BrowserViews slots and compare at most 128
icon identities; they never compose images again. ASSUMPTION: most selected pages contain fewer than 16 Items —
affects expected request count, not bounds; no production distribution is known.
The maximum 118-member page needs eight serial summary requests with the current
shared 16-owner contract; latency must be measured before changing that contract.
Owned staging costs O(displayed cells + summary text + layer names). Resource
lookup indexes the session catalog once per demand; image keys deduplicate and
queue in batches of at most 128, using existing byte and queue bounds. No keys
retain Strings-service borrows across frames. Resource generation changes during
acquisition fail explicitly. Pointer borrows into BrowserViews/ResourceManager
end within an advance call; persisted state is owned vectors and request IDs.

**Implementation Map / Data Flow / Build Sequence:** add the controller to the
client and headless UI test targets; extend the existing inventory status with
read-only loading so paging survives replacement. Sequence: validate demand →
own/install page → own/install summary batches → receive layers → select image
keys through existing precedence → acquire complete files → publish registry →
compose/publish grid → applied. Image format/fallback decisions match the existing
compositor; missing optional images retain its established fallback/diagnostic.
PLT palette support remains part of startup resource readiness. Cancellation may
leave already queued assets completing in the session cache, never in the widget.

**Simplification / done / critical details:** reuse all existing wire families,
capabilities, serializers, transport pacing, asset publication and grid rendering.
No protocol flags, parallel connection, synchronous network-backed loader or
per-frame reconstruction. One active widget is a true singleton; requests and
assembly use the existing plural paths. Verify encoded reply/cancellation flow,
multiple summary batches, empty pages, publication-before-applied, exact handle
matching, missing dependencies, scope/manifest invalidation, reconnect and stale
request IDs. Verify module icon acquisition and installed-resource precedence;
build at `-j2`. Normal application surface activation, nested Item inspectors and
graphical/platform/latency acceptance remain required after this controller.

<a id="legacy-selected-inventory-demand-lifecycle--implementation-and-evidence-2026-11-03"></a>

### Selected inventory demand lifecycle — implementation and evidence (2026-11-03)

Implemented explicit begin/advance/cancel in `tools/client/browser_inventory.*`.
The controller owns each page/summary batch before acknowledging installation,
retains the live page and latest summary as invalidation guards, acquires the
resolved icon assets, then publishes the existing read-only grid before icon
installation acknowledgment. No new message kind or capability was introduced.
The caller supplies the installed profile's information binding; C++ does not
select an NWN view name or derive icons from base-item rules.

Read-only loading retains known page buttons and receives grid dimensions as
soon as the page arrives. Page changes replace the demand explicitly. Invalid
selection, scope, manifest, resource generation, timeout and transfer failures
clear the matching widget; a newer widget consumer is preserved. Canceling a
request before acceptance still closes its eventual server identity. Changing
session directories prevents cleanup from closing reused request numbers.

The image acquisition pass deduplicates names/formats before resource lookup and
reads installed bytes only when DDS emptiness determines whether TGA is needed.
Empty module DDS files are published to shadow lower-priority local DDS bytes;
the existing loader can then select TGA. Installed overrides are never downloaded.
Missing optional primary images use the existing declared fallback. Decoded
images remain in the existing owned cache after rows are invalidated; the revoked
presentation no longer references them. No ResourceManager or Strings borrows
survive an advance call.

**Verification:** `rollnw-client` and `rollnw_test` built at `-j2`. The five
relevant headless suites cover 99 distinct tests: 14 ClientBrowserInventory,
15 ClientBrowserSheet, 19 ClientInventoryWorkbench, 11
ClientSmallsCreatureInventory and 40 BrowserAreaPresentations. The broad run
passed 98; the remaining new assertion incorrectly required invalidation to
discard reusable decoded images. After checking cache ownership, that assertion
was corrected to verify that revoked rows/icons disappear from the markup, and
its focused recheck passed. The initial fixture also failed manifest validation
because it declared a view without members; it now uses a valid alternate-profile
schema. Neither failure was bypassed in production validation.

The new tests exercise encoded RNVI/RNWT replies, a 17-Item page requiring two
summary requests, empty pages, sparse indices, publication-before-applied,
page navigation during loading, installed-resource precedence, empty DDS/TGA
fallback, cancel before acceptance, summary and manifest revocation, changed
ready summaries, missing applied acknowledgment, transfer failure, reconnect,
resource-generation changes, selection replacement and capacity timeout. The
module fixture downloads only needed image assets, leaving its Area and unused
Item document unacquired; it creates no native Item replicas. The profile display
boundary check and `git diff --check` pass.

Evidence: `tmp/server-client-verification/inventory-demand-build-validation.log`,
`inventory-demand-build-final.log`, `inventory-demand-regressions.log` and
`inventory-demand-final-recheck.log` in the same directory. These are headless
encoded-message tests, not a new real-host/GNS or graphical acceptance run.

**Simplification / self-check / remaining gate:** reuse the existing page,
presentation, icon, asset and grid APIs; keep one explicit widget owner and batch
all Item work. Deduplication removes repeated resource reads for repeated icons;
no latency or frame-time improvement is claimed. Catalog indexing and image
composition still run on the client owner thread, and decoded image cost depends
on actual asset dimensions. Real-area frame-budget/latency measurement, normal
application activation, nested Item inspection, graphical parity and prepared-route
GPU/Windows acceptance remain open. The retained requirements below are unchanged.
