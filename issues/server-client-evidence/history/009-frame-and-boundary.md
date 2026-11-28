> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-frame-and-boundary"></a>

## Frame and boundary

Connect → validate installed dependencies → acquire server assets → populate
the existing shell/tree/resource browser/tabs/workbenches. Preserve normal input,
navigation, cancellation and close. Editing, saving, undo and collaboration are
later gates. Do not copy the complete project or change the agreed UI. If loaders
cannot consume a partial local cache without a substantial core rewrite, revise
this plan before proceeding. Plan B is a visible startup failure, never a silent
fallback to local authoritative files or missing assets.

<a id="legacy-patterns--conventions-found"></a>

## Patterns & Conventions Found

- `tools/client/toolset_backend.cpp:2214`: normal resource dispatch and tabs.
- `tools/client/project.cpp`: tree/label and project manifest conventions.
- `lib/nw/resources/ResourceManager.cpp:174`: module slot and native directory
  snapshot; preserves HAK/override precedence. No networking in this library.
- `lib/nw/server/transport_gns.cpp`: bounded GNS queues, authentication and
  dependency acknowledgement. Retain transport and gameplay admission.
- `tools/client/area_map.cpp`: CPU compositor; reuse for client-derived images.
- `tools/ui/rml_smalls_bridge.cpp:494`: service-generation-aware binding.
- Existing snake_case, flat owned message rows, span batch boundaries, explicit
  diagnostics and repository clang-format are the style baseline.

<a id="legacy-data-and-platform"></a>

## Data and platform

Linux development host, existing C++/GNS owner-thread loop, bounded 64 KiB wire
messages and 256 KiB transport queues. Client loaders are synchronous filesystem
consumers. Network completion must precede loader calls; never block in lookup.
Catalog and chunk loops are linear with predictable validation branches; resource
IDs index contiguous rows. Existing renderer/kernel borrows remain confined to
owner-thread lifetimes because those APIs use objects, not wire indices.

Observed again on 2026-10-27: The Awakening shared directory has 5,469 files /
85,034,562 bytes; largest CAF 4,291,754 bytes. Prior survey below preserves the
full distribution (609 areas, median 53,525 bytes). Authored documents dominate
bytes; support assets are the smaller startup batch. Dependencies are ordered
HAK names (40 in this fixture) plus optional TLK; installed local copies required.
Catalog is immutable for a server incarnation/generation in this milestone.
Selection and transfers vary; loaded documents remain immutable client views.
Reads: server module container and installed game/HAKs/TLK. Writes: private client
cache and ordinary local preferences only. Never project files or NWN_HOME.
ASSUMPTION: one immutable catalog per running browsing server is sufficient —
affects invalidation; reconnect/restart obtains a new session and catalog.
ASSUMPTION: loading all module runtime support assets is acceptable for milestone
one — affects startup bytes; measure actual batch and retain selected document
loading, without downloading every area/blueprint.

<a id="legacy-architecture-decision--component-design"></a>

## Architecture Decision / Component Design

Fresh browsing protocol/session; reuse GNS authentication/dependency transport,
resource containers/deserializers and the existing UI. Catalog rows own ID,
logical relative hierarchy, display name, resource type, format and byte size.
Client catalog is authoritative for the browser; cache scans never populate it.
Requests use incarnation/generation plus indexed IDs, never server paths.
Responses are correlated ordered chunks; bounds, identity, offset and complete
length are validated before atomic publication. Invalid/stale/unknown/oversized
messages fail visibly. Partial files live outside the mounted resource directory.

Session storage uses Linux `$XDG_CACHE_HOME/rollnw/client` (fallback
`~/.cache/rollnw/client`), Windows `%LOCALAPPDATA%/rollnw/client/cache`, macOS
`~/Library/Caches/rollnw/client`. Unique session directories separate resources,
incomplete files and derived minimaps. No shared writers or cross-session reuse.
Consumers must release before cache removal. Failure preserves completed files.

One process connection and its lifecycle are true singletons. Catalog and
resource APIs accept batches; size one uses the same path. Catalog/chunk records
have explicit protocol version and owned payload lifetimes. Server catalog owns
source bindings until shutdown; connection rows hold numeric cursors only.

Cost: O(resource count) catalog memory; O(acquired bytes) disk/network. Bounded
chunks pace bulk work within existing queues. Local minimap composition is paid
per client and only for requested visible thumbnails, cached for the generation.
No performance improvement is claimed without measurements.

<a id="legacy-implementation-map--build-sequence"></a>

## Implementation Map / Build Sequence

1. Consolidate these eleven issue records, retaining all unique content below;
   update links and audit references. Remove equipment editor implementation and
   server edit database startup. Gate: ordinary shell responds and exits.
2. Fresh connection lifecycle independent of actor/document; authenticate then
   load dependencies, acknowledge readiness, request catalog/support assets.
   Filesystem Open/Recents/CLI own a child; endpoint attach does not own server.
   Rebind consumers after service replacement; failures never trap an overlay.
3. Add bounded versioned catalog/chunk protocol and session cache; populate
   existing tree/Home. Stage complete support assets in module precedence slot,
   finalize services, fetch selected documents/referenced data before loaders.
4. Reuse local compositor with compact area tile data; prioritize visible maps.
5. Keep sections navigable and values inspectable; disable actual authored
   mutations including commands, scripts and direct UI/drag paths. Stop here.

<a id="legacy-selected-resource-reference-contract"></a>

### Selected-resource reference contract

Selected catalog ID batches first acquire complete files, then inspect the existing
native JSON/GFF inventory, equipment and store fields without instantiating objects.
Referenced module items use the same bounded transfer path; installed items use
existing resource lookup. `module_can_override` preserves HAK/override priority.
The client completes the dependency closure before synchronous object loading.
Missing, malformed or cyclic references reject opening with a diagnostic. Each
published module document is inspected at most once per session. This is ordinary
resource preparation; none of the deleted equipment editing protocol is reused.

Observed `pl_agent_001.utc.json` refers to `handwish`, `dk_agent_thread2` and
`pl_slam_1d2`; its referenced module item bytes were absent in the initial browsing
cache. Cost is one parse per acquired document plus closure traversal and acquired
item bytes. The transient JSON traversal borrows node pointers because nlohmann's
immutable parse tree owns the nodes; no mutation/insertion occurs while borrowed.
Persistent session references are catalog indices. Legacy store inventories are bounded to five buckets, with nested store lists rejected; no recursive traversal of potentially cyclic GFF lists is needed. Native compact map sources are
requested for the visible row range multiplied by the current grid column count.

<a id="legacy-simplification-pass"></a>

## Simplification Pass

Remove equipment session/replica/presence/history instead of adapting it. Keep
one catalog per incarnation, one transfer path, existing module precedence and
existing rendering. No persistent cache identity, downloads of dependencies,
collaboration, alternate UI, new VM or scheduler. Acquire support assets once
per session; compose only requested thumbnails. Approximation is inappropriate
for authored bytes. Bounded chunk queues remove whole-resource queue bursts.

<a id="legacy-define-done--verification-gates"></a>

## Define Done / Verification Gates

- Gate 1: normal shell starts, input works, closes with no equipment session.
- Gate 2: two clients complete no-dependency and 40-HAK/custom-TLK startup without
  opening documents or reading a project directory; missing dependencies fail.
- Gate 3: complete hierarchy/search/expansion, selected normal area/creature/item/
  dialog/other views, correct module-owned textures and custom strings.
- Gate 4: >4 MiB, interrupted/invalid/stale replies and cache-write failures;
  session isolation, release-before-delete, visible minimaps.
- Gate 5: command palette/docks/pointer/keyboard/tabs/close; disconnect/reconnect/
  server restart; owned shutdown vs attached survival; no authored writes through
  any command/script/UI/drag route. Compare local fixtures and graphical output.
  Linux evidence is mandatory; explicitly record unverified Windows runtime.

Passing a handshake is not acceptance. Record completed checks and failures here
after each gate. Existing equipment-demo results below are **historical evidence,
not proof of a usable editor**. The full command/direct-write coverage ledger is
preserved for audit; stale source line numbers are historical references.

<a id="legacy-execution-evidence"></a>

## Execution evidence

- The host rebooted around 10:53 PDT on 2026-10-27 during verification. Source
  edits survived; `/tmp` screenshots, logs and the original working-tree backup
  did not. No recorded coredump, OOM or GPU fault established the freeze's cause.
  It remains unknown. Current evidence is retained under
  `tmp/server-client-verification/`, with a source checkpoint there as well.
- Equipment editor client session/replicas/presence and server edit store/protocol
  removed. Browsing startup does not instantiate areas/creatures or create an
  edit database. Ordinary inventory/gameplay equipment and the existing icon
  correction remain. No user databases or project files were removed.
- Desktop target builds its required sibling server; Windows copies the GNS DLL
  beside both executables. Linux target build succeeds. Windows runtime remains
  unverified.
- 220 relevant headless regression tests passed (`regressions-verified.json`).
  All 14 browser contract tests passed (`contracts-final.json`): >4 MiB resources,
  ordered/atomic publication, invalid offsets, stale generations, unknown/changed
  sources, interrupted transfers, cache failures/isolation, missing/invalid
  HAK/TLK, referenced item closure/cycles, bounded legacy store inventories, deferred scripts and read-only effects.
- All 129 static command IDs remain covered by the retained audit ledger
  (`python3 issues/server-editor-audit.py --check-ledger`). Direct UI/script/drag
  families remain in the same ledger. Native commit boundaries reject read-only
  contexts, as do authored and arbitrary-script commands. A direct commit regression verifies creature propset and module-variable writes leave values, mutation epoch, dirty state and history unchanged (`direct-readonly.json`).
- Native fixture: two independent clients populated 16 catalog rows and loaded
  the 30,786-byte CAF through the existing area loader. Source SHA-256 matched;
  attached server survived, caches were removed, a restarted server supplied a
  new incarnation and source files stayed unchanged (`native/result.json`).
  Its 16,478-byte startup measurement predates the script-deferral correction.
- The Awakening: two independent clients loaded 40 HAKs and `ta_tlk_v01`, received
  6,078 catalog rows / 5,488 tree nodes and **690,620 startup resource bytes**.
  They deserialized the 4,291,754-byte area, Agent creature plus referenced items,
  ILR Robe item, 26-row dialog and bookshelf placeable using existing loaders.
  Every selected byte stream matched source SHA-256. Missing dependencies failed
  before catalog transfer; restart produced a fresh incarnation; private caches
  were removed; attached server survived; source hashes were unchanged.
  Evidence: `awakening-final/result.json` and its client/server logs.
- Startup classification originally transferred 9,791,187 bytes, including
  9,061,032 bytes of compiled gameplay scripts. Actual type/size inspection showed
  these are unnecessary for browsing. NSS/NCS/NDB, journals and character files
  now stay catalog-only until selected. Smalls UI/runtime support still loads
  before consumers. The measured startup resource reduction is 9,100,567 bytes;
  catalog bytes and on-selection transfers are additional. No persistent cache
  identity/reuse machinery was added.
- Module name is the workspace and recent-entry title; endpoint remains secondary
  connection data (user clarification). Graphical Home shows “The Awakening” and
  locally composed visible area thumbnails (`gui-awakening/awakening-loaded.png`).
- Software-Vulkan graphical checks show normal native area rendering, Awakening
  creature/item models and textures, dialog tree/text and ordinary workbench
  sections. Screenshots are under `gui/` and `gui-awakening/`.
- Graphical testing caught Quit incorrectly marked as authoring. Quit is now a
  shell action; its explicit save branch still routes through guarded Save All.
  Three local-server lifecycle tests pass, including connected Quit, blocked Save,
  owned-server stop, attached-server survival and startup failure
  (`quit-regression.json`). Final connected graphical close passed with exit code 0; its session cache was removed. Pointer search/selection, folder expansion, workbench sections, tab switching/closing, palette and HAK-backed area rendering passed (`gui-awakening/final-*.png`). The harness used X11 core synthetic pointer events and confirmed `libvulkan_lvp` was loaded.
- A six-resource native fixture with a unique module-owned SET, MDL and TGA
  verifies support-asset loading independently of installed content. Cache bytes
  match source SHA-256 (`gui-assets/asset-hashes.json`); the derived 32×32 minimap
  contains exactly 512 cyan and 512 magenta pixels, and the existing 3D renderer
  displays the same checker texture on the module-owned model
  (`gui-assets/module-assets-render-final.png`). The fixture generator is retained
  as `make_asset_fixture.py`. The first fixture used an invalid zero tile-height
  step; corrected to five before acceptance. Connected close returned zero and
  removed its session cache.
- Initial graphical tests used isolated preferences/cache, software Vulkan and two
  rendering threads, separate from builds. The hardware follow-up below extends
  Linux coverage; the earlier desktop freeze is not claimed fixed.

<a id="legacy-follow-up-connection-review--tier-1"></a>

## Follow-up connection review — Tier 1

The user confirmed finishing GPU and platform validation within the browsing
milestone. Reuse the C++ architecture/review skill workflows.

- Frame: make file-based connections obey the same workspace preconditions as
  endpoint/project opens, and stop failed resource refreshes from retrying every
  frame. Plan B is an explicit rejected/failed result with the current documents
  preserved. No new protocol, UI, editing design or cache layer is required.
- Data: `connect_workspace` accepts an endpoint or a JSON file bounded to 4 KiB.
  The endpoint path checks workspace existence and dirty tabs; the file path
  currently does neither. A pending selected path is polled on the owner thread;
  refresh failures return before clearing it. Normal connections have a bound,
  clean workspace; storage/registry refresh failures are exceptional.
- Platform/cost: Linux desktop owner thread, synchronous existing resource
  registry refresh and SDL/GNS transport. Check preconditions once before file
  parsing, then retire a completed pending open before refreshing. O(1) extra
  checks per connection; no steady-frame work or persistent storage added.
- Contracts: unbound/dirty workspace rejects without disconnecting or deleting
  state. Invalid connection settings leave the current workspace unchanged.
  Resource acquisition stays batched; connection and pending selection are
  genuine singleton state. Once preparation completes, a failed refresh reports
  once; a new user selection can retry. Disconnect drops an unconsumed recent
  notification from the previous session.
- Simplification: use the existing checks and state instead of introducing a
  retry timer or another error phase. Existing session/cache ownership remains.
- Done: tests cover connection-file/endpoint parity, preserved dirty documents,
  and a selected-resource refresh failure that emits only one diagnostic across
  subsequent polls. Rebuild and run the affected suites. Hardware GPU and Windows
  remain separately recorded validation tasks.

<a id="legacy-connection-review-results"></a>

### Connection review results

- Connection files now reject unbound or dirty workspaces before parsing or
  disconnecting, matching endpoint/project opens. Invalid settings preserve the
  current clean tab. Disconnect clears a previous, unconsumed recent notification.
- Completed pending opens are retired before registry refresh; a failure produces
  one diagnostic rather than retrying every frame. Explicit selection can retry
  successfully once the registry is available. No timer or new phase was added.
- Release build passed. All 18 `ClientBrowserWorkspace` tests passed in
  `connection-review-final.json`; all six `ClientLocalServer` tests passed in
  `connection-review-local-final.json`, including three new regressions. The first
  two runs exposed test-fixture mistakes (a bridge-only area listing, then a
  project-relative rather than catalog-relative path), corrected before passing.
  The command audit still covers all 129 static command IDs; diff whitespace
  checks pass. Evidence is under `tmp/server-client-verification/`.

<a id="legacy-hardware-and-platform-follow-up"></a>

### Hardware and platform follow-up

Linux graphical validation uses the same Release binary at 1280×800, one client
at a time, separate from builds/tests. The harness selects Mesa RADV explicitly;
both captured process maps contain `libvulkan_radeon` and no `libvulkan_lvp`.
The kernel reports `amdgpu`, PCI ID `1002:150E`. This covers the X11 SDL path;
native Wayland and other GPUs are not inferred from this result.

- `gui-hardware-assets/`: normal Home, module-owned checker minimap/model/texture,
  pointer selection and command palette. Close returned zero and removed the
  private rollnw session cache (the GPU driver's separate shader cache remains).
- `gui-hardware-awakening/`: 609-area Home with visible thumbnails and module-name
  title, tree search, Abandoned Factory area, Agent creature and ILR Robe preview,
  26-row dialog, tab switching/keyboard close, command palette, output dock and
  explicit read-only save rejection. Close returned zero; the client exited,
  owned-server listener closed and private session cache was removed. All 5,470
  source files match their hashes from before the read-only control check.
  `hardware-result.json` records cleanup and source-integrity results. Screenshots
  preserve observed state rather than relying on handshake success.
- Captured overlay samples are 62.4 FPS for the asset fixture, 61.8 FPS for
  Abandoned Factory and 62.3 FPS for Agent. The existing loop paces frames to
  16 ms; these are individual functional-check samples, not throughput benchmarks
  or proof of what caused the earlier low FPS or desktop freeze.

User-reported platform check (2026-10-27): the user has also manually tested the
client on Wayland. This adds Wayland coverage to the agent's X11 checks above;
the specific hardware, compositor and individual test cases were not recorded.

Windows source review confirms `.exe` discovery, SDL argument-array child launch,
versioned readiness, owned-child shutdown, `%LOCALAPPDATA%` cache selection, and
GNS DLL copying/install rules. There is no Windows executable/toolchain available
for runtime verification here; source review does not close that gate. Outstanding
Windows acceptance, using the same fixtures and test suites:

1. Build `rollnw-client`, `rollnw_test`, and `rollnw_browser_test` in Release;
   verify sibling server and all transitive runtime DLLs in build/install trees.
2. Run browser contracts, `ClientLocalServer.*`, and `ClientBrowserWorkspace.*`
   from the test-data working directory; run the two-client process harness with
   the no-dependency and 40-HAK/custom-TLK fixtures.
3. Exercise project/executable/cache paths containing spaces and non-ASCII text,
   unavailable/full cache storage, missing dependencies, reconnect/server restart,
   and file-lock-sensitive release-before-cache-deletion behavior.
4. Perform graphical checks on Windows GPU drivers: module title, tree/minimaps,
   area/creature/item/dialog views, read-only controls, input/docks/tabs/close;
   confirm owned server exits while an attached server survives.

Follow-up self-check: connection guards and terminal refresh failures satisfy the
written contracts; the existing batched resource path is unchanged. No new state,
protocol, retry machinery or editing work was introduced. Regression tests and
Linux/AMD graphical checks pass; the platform gaps above remain explicit.

<a id="legacy-installed-client-library-lookup--tier-1-follow-up"></a>

## Installed client library lookup — Tier 1 follow-up

- Frame/data: the user's `cmake --install` manifest contains
  `lib/libGameNetworkingSockets.so` (1,177,304 bytes), while the installed
  `bin/rollnw-client` has only `$ORIGIN` in RUNPATH. With `LD_LIBRARY_PATH` unset,
  `ldd` reports GNS missing and `--version` exits 127. The first fix added sibling
  `lib/` lookup; the user then explicitly chose all runtime files in `bin/`.
- Pattern/decision: follow the existing SDL/DXC runtime layout beside the client.
  `cmake/GameNetworkingSockets.cmake` installs its existing platform-specific
  `gns_library` into `bin/` on every platform. Both client and server use only
  their own directory for installed runtime lookup (`$ORIGIN` on Linux,
  `@loader_path` for the macOS server). CMake owns installation; install prefixes
  vary, while this relative layout is stable.
- Cost/contract: move one 1,177,304-byte runtime library; no duplicate copy or
  per-frame work. Missing runtime libraries still produce a loader error. No
  performance improvement is claimed. Each executable's loader configuration is
  a true singleton, not a batch API.
- Simplification/build sequence: use one existing `install(FILES ...)` rule for
  all platforms, update RPATHs, rebuild, install to an isolated prefix, then move
  `bin/` alone and run client/server `--version` with loader environment overrides
  removed. No custom installer or wrapper. Refresh the user's installation and
  remove only the verified obsolete GNS library from the previous layout.
- Done: both executables resolve GNS beside themselves before/after moving `bin/`,
  with no GNS installed under `lib/`. Preserve unrelated working-tree files.
- Historical verification of the superseded sibling-lib fix: Release build and
  full `cmake --install` passed. Client and server
  `--version` both exit zero from an unrelated working directory with
  `LD_LIBRARY_PATH`/`LD_PRELOAD` removed, before and after moving the install to a
  path containing spaces. `ldd` resolves GNS inside each install with no missing
  libraries. The existing repository-prefix installation was refreshed and both
  installed version commands pass. Evidence: `install-rpath-result.json` and
  `install-rpath*.log` under `tmp/server-client-verification/`. This verifies
  loader/installation behavior; graphical acceptance was not repeated for the
  RPATH-only change.
- Bin-only verification: Release build and full fresh install passed on Linux.
  GNS is installed only in `bin/`; both executables have `$ORIGIN` RUNPATH and
  resolve it beside themselves. All four `--version` checks pass before and after
  moving `bin/` alone into a path containing spaces, from `/tmp` with loader
  environment overrides removed. The user's existing installation was refreshed;
  its obsolete `lib/` copy was removed after checking that its bytes match the
  new runtime. Both installed version commands pass. Evidence:
  `install-bin-result.json` and `install-bin*.log`. Self-check: done criteria
  passed, one common install rule replaces platform branching, no runtime copy
  is duplicated, and no unmeasured performance claim or new abstraction was added.

<a id="legacy-area-list-flicker--tier-1-follow-up"></a>

## Area-list flicker — Tier 1 follow-up

- Frame: incoming minimaps must fill their own cards without recreating the Home
  list, losing scroll/focus, or rebuilding another active resource view. Reuse the
  existing compositor, cache and RmlUI cards. A generation failure remains a
  visible diagnostic with the existing placeholder.
- Observed data: Awakening has 609 areas, with only visible/overscan tile records
  requested. Each completed resource currently raises the same `changed` bit as
  connection and tab changes. `poll_client_jobs` consequently rebuilds the whole
  workspace on map completion. Completed IDs are already cached and excluded from
  repeat requests. ASSUMPTION: this broad invalidation explains the reported
  flicker — verify against idle and scrolling captures before claiming resolution.
- Platform/cost: Linux AMD/X11, one UI owner thread, synchronous CPU composition
  only after complete tile transfers. Replace full workspace/tree reconstruction
  with O(completed maps × filtered areas + rendered cards) matching on completion.
  Scrolling updates only newly visible thumbnails inside an unchanged virtual
  window; unchanged frames add no scanning. One pending flag per area distinguishes
  loading from failure. No unmeasured FPS or latency improvement is claimed.
- Contract/design: poll returns a workspace-change flag and an owning batch of
  resref/path map results, valid until consumed by the caller. Only lifecycle or
  completed document opening invalidates the workspace. Empty/unknown resrefs and
  malformed DOM indices are ignored; an empty result path marks map failure.
  Update cached filtered rows and only matching visible image containers, retaining
  search, card nodes, scroll and generation. Borrowed DOM pointers stay inside
  the UI-thread call; card nodes are not replaced by this transform.
- Simplification: separate notifications at their existing boundary; no debounce,
  timer, duplicate minimap cache, new renderer or whole-list patching framework.
  Keep the existing batched acquisition/compositor paths and explicit errors.
- Verify/done: record baseline regeneration/invalidation counts; test one-time
  map generation, idle stability and no workspace invalidation for downloads;
  test preserved visible cards/search/scroll across completion batches and filtered
  or offscreen maps. Run affected suites, graphical idle/scroll checks, then refresh
  the installed client. Stop within the read-only milestone.
- User refinement: retain a fixed-size loading placeholder during asynchronous
  downloads and replace only thumbnails in the viewport, including when overscan
  cards already exist outside it. Cache offscreen results and apply them on entry
  into view, even if the virtual row range does not change. A failed map switches
  to unavailable and retains the existing diagnostic. Completed batches carry
  resref plus path (empty path means failure), and each area tracks whether its
  preview is pending. This avoids inferring loading state from filesystem probes.
  Existing network loading is asynchronous. The compositor uses live kernel
  resources and remains on its existing owner thread; moving it to a worker would
  require separately owned inputs and is not needed for the measured invalidation.
- Baseline evidence: `gui-minimap-before/samples.json` records 20 identical idle
  frames with 15 cached PNGs, then 30 stable post-scroll frames with 21 PNGs; no
  cached PNG was rewritten. `minimap-baseline.json` reproduces one full workspace
  invalidation for one completed map. The PNG timestamp stayed unchanged over 60
  repeat requests. The defect is unnecessary UI invalidation, not repeated map
  generation in these checks.
- Verification: Release build passes; 15 browser contracts and 27 browser/local
  server tests pass (`minimap-contracts.json`, `minimap-visible-regressions.json`).
  Map completion now causes zero full workspace invalidations. Tests retain card
  nodes, search focus and scroll, avoid image installation in an offscreen overscan
  card, then install its cached image when a ten-pixel scroll reveals it without
  changing the virtual window. Failure results show unavailable; hidden views and
  duplicate completion batches stay unchanged. All 129 audited command IDs remain
  covered. Evidence is under `tmp/server-client-verification/`.
- Final graphical check: AMD RADV/X11 with Awakening's 609-area list; 20 identical
  idle samples and 30 identical settled post-scroll samples, with 15 then 33 cached
  PNGs and zero rewrites. These samples check settled stability, not every transfer
  transition. Search and opening Abandoned Factory (1) still work; closing exits
  zero and removes the session cache. Captures and sample counts are in
  `gui-minimap-visible/`; the combined result is `minimap-result.json`.
- Installation refreshed in the existing `bin/`. Client and server launch from
  `/tmp` without loader overrides, retain exactly `$ORIGIN` RUNPATH, and resolve
  GameNetworkingSockets beside their executables. No Windows runtime claim.
- Final self-check: fixed-size placeholders and viewport-only image publication
  preserve the existing UI; completed maps are cached once, error results end the
  loading state, and idle frames add no map scan. Batch results own their strings
  and paths; DOM borrows remain local to the owner-thread call. No background
  compositor, new cache layer, or authoring behavior was introduced. Done criteria
  above pass; the original desktop-freeze cause remains unverified.

<a id="legacy-connection-progress-and-area-selection--tier-1-follow-up"></a>

## Connection progress and area selection — Tier 1 follow-up

- Frame: restore the prior loading/progress popup when opening a recent server,
  and let an area open while thumbnails remain pending. Limit the change to the
  existing loading view, browser queue and owner-thread polling. If individual
  map composition still causes unacceptable stalls, measure it before designing
  owned worker inputs; do not move live kernel/resource access onto a thread.
- Data/patterns: `loading_view.cpp` already owns the progress panel and updates its
  stage; recent opens bypass that presentation. `BrowserSession` has eight phases,
  one pending request, batches of at most four chunks, and a FIFO of resource IDs.
  Selected documents currently join behind visible/overscan tile downloads;
  `poll_server_workspace` composes every completed map in that poll. Awakening has
  609 areas; the current visible/overscan batch is typically 15 cards at 1280×800.
  Actual composition duration is not yet measured. ASSUMPTION: FIFO ordering and
  batched composition explain the reported selection delay — test both boundaries.
- Platform/cost: Linux AMD/X11; UI and kernel resources have one owner, network
  requests already run asynchronously. Partition each requested chunk batch into
  authored resources first and tile data second; this uses two passes over queued
  IDs per request and keeps the existing four-chunk bound. Compose at most one map
  per poll, and none while an authored resource is waiting to open. This adds no
  worker, resource copies, or second queue; individual map cost remains unchanged.
- Contract/design: loading visibility derives from backend startup phases, never
  pending minimaps. The existing popup displays name/path and changing startup
  status, offers a standard Cancel button (ordinary disconnect), and disappears
  on ready/failure/disconnect. The user explicitly requested no Hide control.
  The desktop is a true singleton; presentation borrows and
  backend phase reads stay on its UI thread. Preserve normal loading behavior for
  builds without server support. Invalid IDs/replies retain existing rejection;
  failed maps produce the existing unavailable result.
- Implementation map: extend `loading_view` presentation, backend startup query,
  and existing command/frame/input coordination; keep the current popup CSS and
  event listener. Change `next_browser_request` ordering and bound map draining in
  `browser_commands.cpp`. Add protocol priority, loading presentation/lifecycle,
  and real-server selection regressions in existing test suites.
- Simplification: derive progress from existing state instead of another job or
  state machine; no synthetic percentages or per-frame DOM reconstruction. Keep
  batch requests and map result batches (a poll can publish a batch of one).
- Done/verification: capture pre-change queue ordering, prove selected documents
  finish before queued thumbnails, verify one-map polling and startup-only popup
  lifetime, then run affected tests and a graphical recent-server click, cancel,
  failure and successful open. Refresh the installed client. Report individual
  composition timing and any remaining runtime/platform gaps without an FPS claim.
- Baseline: the selected-resource regression still had not received its document
  after 20 thumbnail reply batches (`selection-baseline.json`). With priority it
  completes on the next reply, before any of the eight queued thumbnails finish.
  In-flight replies retain their original request/offset validation.
- Verification: 16 browser contracts and 47 loading/browser/local-server/command
  tests pass (`progress-contracts.json`, `progress-cancel-regressions.json`). A real
  server opens the selected area before any of eight queued maps are published;
  subsequent polls produce at most one map. The maximum thumbnail poll in that
  DockerDemo-derived fixture was 3.182 ms; this includes polling/composition and
  is not an Awakening worst-case bound or an FPS improvement measurement.
- Graphical verification on AMD RADV/X11: recent-server click displays the existing
  progress panel, Cancel is a normal styled button and disconnects, and no Hide
  control remains. Popup input is forwarded through the command context, preventing
  clicks from falling through to the workspace. Connection failure clears the
  panel; successful Awakening startup clears it and allows search and opening
  Abandoned Factory (1). Close exits zero and removes the session cache.
  Evidence: `gui-progress-cancel/`, `gui-progress-selection/after-failure.png`, and
  `progress-cancel-result.json` under `tmp/server-client-verification/`.
- Final self-check: existing popup/compositor/transport reused; no extra loading
  state machine, worker, cache, or protocol. Hide's provisional dismissal state
  was removed at the user's request. Selection requests retain bounded batches;
  map publication remains viewport-only. Installed `bin/rollnw-client` refreshed
  and launches without loader overrides. Linux checks pass; Windows runtime and
  worst-case individual map latency remain unverified.
- Home presentation cleanup (Tier 1): the user identified the duplicate Server /
  module name / startup status block behind the popup. Remove its markup from the
  existing Home renderer; progress stays in the popup and diagnostics stay in
  output/recent rows. Input is the current workspace target; output omits three
  redundant static elements on the UI owner thread. No new state, allocation,
  polling, or error policy is needed. Verify with the existing Home tests and a
  graphical popup check, then refresh the installed client.
- Cleanup verification: six existing Home/loading tests pass
  (`home-cleanup-tests.json`). AMD/X11 screenshot `gui-home-cleanup/loading.png`
  confirms the standalone Server block is absent behind the popup; closing during
  connection exits zero. Release build and installation refreshed successfully.
  Self-check: only redundant markup removed; no behavioral or protocol additions.

<a id="legacy-tree-sorting--tier-1-follow-up"></a>

## Tree sorting — Tier 1 follow-up

- Frame/data: the server catalog preserves enumeration order, and
  `browser_project_tree` currently inserts rows in that order. Existing
  `project.cpp:sort_project_tree_children` sorts local siblings with directories
  first, then ASCII case-folded labels and relative paths. Awakening's observed
  6,078 catalog rows include 609 areas; displayed names differ from filenames.
  The common case is a complete in-memory catalog, rebuilt when the query or
  resource generation changes, not every frame.
- Design/cost: promote the existing sorter to a shared recursive batch over
  `span<ProjectTreeNode>` and invoke it once after either tree is assembled.
  Each sibling array sorts once: O(sum(k log k)) comparisons, retaining the
  existing temporary lowercase-string cost on the UI CPU. It uses the existing
  owned tree layout and stack depth proportional to directory depth; no network
  reads, resource downloads, cache writes, or new sorting policy.
- Contract/simplification: caller owns nodes throughout this synchronous pass;
  only sibling order changes, preserving IDs/paths/labels and descendants. Empty
  batches are no-ops; invalid catalog/path handling remains upstream. Move the
  local scan's per-directory call to the completed-tree boundary so neither path
  sorts descendants repeatedly. Reuse the comparator instead of maintaining two.
- Done: test deliberately scrambled catalog rows, nested folders, mixed-case
  display labels, equal-label path ties, and filtered results. Run existing local
  tree/browser checks, inspect Awakening graphically, and refresh the installed
  client. No new comparator options or unmeasured performance claims.
- Verified 2026-10-27: all 17 browser contract tests and all 23 selected local
  tree/RmlUi browser tests pass. AMD/RADV X11 screenshots show display-name
  ordering, directories before resources, collapse/re-expand, and sorted
  "Aleutians" search results on Awakening. Reports are
  `tmp/server-client-verification/tree-sort-contracts.json` and
  `tree-sort-home-press-tests.json`; screenshots are in
  `tmp/server-client-verification/gui-tree-sort-home-press/`.

<a id="legacy-home-scrollbar-releases--tier-1-follow-up"></a>

## Home scrollbar releases — Tier 1 follow-up

- Frame/data: Home actions currently inspect only the release hit in
  `browser_view.cpp:capture_home_workspace_click`. A left-button press on the
  area scrollbar followed by release over a card therefore opens that area.
  The input is one UI-thread pointer gesture over the existing virtualized card
  batch; the output must be either one matching Home action or no action.
  Ordinary same-card clicks are the common case. Catalog rows are stable during
  browsing; visible map children and the virtualized window can change mid-press.
- Design/reuse: RmlUi's `Element::ProcessDefaultAction` sets `active` on the
  pressed ancestry; `Context::ProcessMouseButtonUp` clears it after release.
  Require the matched Home control to be active before capturing its owning
  action snapshot. Preserve the existing release-before-consume ordering and
  generation/index checks. Null hits remain unmatched; unpressed, malformed,
  replaced, or stale controls produce no action. Image-only replacements retain
  the card and its press. No pointers survive release callbacks.
- Cost/simplification: one existing pseudo-class lookup per matched Home release
  on the desktop UI CPU; no added allocations, gesture state, frame work, network
  reads, or writes. Reuse the SDK's press lifecycle instead of duplicating it.
  One pointer release is a genuine singleton; catalog/map transforms remain
  batches. No performance requirement or speed claim is introduced.
- Implementation/done: update `browser_view.cpp/.hpp` and the existing RmlUi
  fixture tests. Check scrollbar-to-card and other-card releases reject, normal
  clicks still work, map completion preserves a click, and virtualized card
  replacement rejects it. Run affected browser/local-tree checks, then verify
  both this gesture and restored sorting on Awakening using AMD/X11 after the
  build finishes. Record evidence and install the verified client.
- Verified 2026-10-27: the SDK fixture covers a real scrollbar thumb press,
  release without a press, release on a different card, thumbnail replacement,
  virtual-window replacement, normal clicks, and consume-once behavior. All 23
  selected browser/local-tree tests pass. The graphical session dragged the
  scrollbar down the 609-area list, released over a card, and stayed on Home;
  a subsequent normal click opened Château Ivre: Jardin with its rendered area
  and properties. Close exited 0 and removed the session cache. The initial
  fixture failures were corrected by keeping its sidebar clear of Home and
  keeping the thumb-release target inside its rendered window.
- Final self-check: reuse removed the need for another press tracker; no new
  persistent state, pointer ownership, or per-frame work. Invalid and replaced
  controls remain no-ops, and existing release callbacks still precede action
  consumption. Both fixes built with two jobs, passed the 129-command ledger
  audit and whitespace check, and were installed into `bin/`. The installed
  client runs `--version` from `/tmp` without loader environment overrides.
  Evidence: `tmp/server-client-verification/tree-sort-home-press-result.json`.
  Windows and other GPUs remain unverified. Wayland has subsequently been
  manually tested by the user, as recorded in the platform follow-up above.

<a id="legacy-milestone-review-and-final-self-check"></a>

## Milestone review and final self-check

- Gates 1–4 passed on Linux: normal shell without equipment sessions; independent
  dependency startup; catalog/selected views; complete transfers/private caches;
  local visible minimaps and module-owned support assets.
- Gate 5 Linux acceptance covers software-rendered UI/input/navigation/close,
  read-only command/script/native commits, source integrity, disconnect/reconnect,
  server restart and owner-versus-attached lifetime, plus the AMD/X11 graphical
  follow-up above. The user also reports manual Wayland testing. Windows runtime
  and other GPUs remain unverified. The desktop freeze's cause remains unknown;
  this work does not claim to repair it.
- Data framing, observed volumes, cost, lifetime/error and batch contracts are
  recorded above. Catalog IDs index owned arrays; borrowed archive keys and
  immutable JSON nodes have explicit reasons/lifetimes. A process connection,
  module startup and session-cache lifecycle are genuine singleton operations.
- Simplification removed the prototype and unnecessary startup script transfers;
  no editing protocol, persistent cache, dependency downloads or core-library
  networking was introduced. Format decoding uses existing resource categories.
- Boundaries reject invalid/stale/oversized replies, cache write failures,
  changed sources, item-reference cycles and malformed nested store lists.
  No performance improvement is inferred from software-renderer FPS; measured
  startup resource bytes are reported separately from catalog/selection traffic.
- The read-only slice is committed in `a64e57aa4`. The revised editing foundation,
  pending-write implementation and live protocol work follow; live editing remains disabled. The complete
  migration ledger and unresolved later-stage decisions remain below.

<a id="authoritative-editing-design"></a>

<a id="legacy-authoritative-editing-foundation--revised-design"></a>

## Authoritative editing foundation — revised design

Tier 2 design revised, 2026-10-28. The user requires automatic saving and ordinary
project files, with pending database contents retained until file writes succeed.
The previous complete-workspace database decision is withdrawn. Gate 1 was
reopened and the replacement now passes the Linux checks recorded below. The
old full-store results remain historical; no user project data was migrated. The user's
clarifications require server-owned `ObjectHandle`s and gameplay-style typed
object events for ordinary view updates; snapshots bootstrap or repair replicas.
Persistent object identity, including the usefulness of UUIDs, is deliberately
undecided. Do not assign UUIDs or introduce another live object-ID system.

<a id="legacy-framing-and-completion-method"></a>

### Framing and completion method

This records the current design and the remaining implementation gates. The
superseded storage experiment is retained separately as historical evidence.

1. Frame: implement the smallest complete editing authority beneath the existing
   UI, with durable acceptance and recovery of pending file batches. The user has
   authorized implementation through the gates below; do not revive the equipment prototype. Plan B for
   unsupported schemas, excessive batches or unreliable storage is explicit
   read-only/rejection, never partial acceptance.
2. Inspect data: existing command/direct-write ledger, native UUID serializers,
   project save/publication paths, GNS bounds, real Awakening documents and
   previously measured save costs. Separate observed facts from policy limits.
3. Choose ownership/storage: native files hold the project; one kernel owner
   records complete changed-resource bytes and request outcomes before publishing
   edits. Retain one pending batch until all of its file writes are durable.
   Account for affected-document serialization, duplicate writes and sync latency;
   no complete-project ingestion or permanent resource tombstone table.
4. Specify transforms: typed request batches -> validated native changes ->
   durable records/outcomes -> typed object event batches -> local replicas.
   Include subscription barriers, retries, undo, caches and publication failures.
5. Simplify: reuse ObjectHandle, native policies, JSON serializers, vendored
   SQLite, existing GNS/chunk transport and current views. No general RPC,
   field-offset protocol, replay of UI callbacks, new editor, or VM rewrite.
6. Define done: settle the live-handle foundation contracts, explicitly isolate
   the user-deferred persistent-identity decision, enumerate limits and error
   cases, map files/build stages, trace representative successful/failed
   edits, and retain tests/measurements as implementation gates rather than
   claiming design review proves runtime behavior.

<a id="legacy-patterns--conventions-found-1"></a>

### Patterns & Conventions Found

The current source, rather than the deleted equipment implementation, establishes
the following reuse boundaries:

| Source | Observed contract and design consequence |
| --- | --- |
| `lib/nw/objects/ObjectHandle.hpp:61`, `ObjectHandle.cpp:39` | The handle contains a 32-bit ID, 8-bit type and 24-bit version. `to_ull` explicitly packs them; do not transmit a C++ bitfield's memory image. |
| `lib/nw/objects/ObjectManager.cpp:99` | Destruction increments the version; exhausted slots are not recycled. A server incarnation is still needed across process/service restarts. |
| `lib/nw/objects/ObjectManager.cpp:180` | `get` selects a pool and checks the version, but does not compare every supplied type against the returned object's handle. Network resolution must additionally compare the complete actual handle, then check document membership and permissions. |
| `lib/nw/objects/ObjectBase.hpp:42`, `serialization/component_propset_json.cpp:54` | UUID storage exists and some serializers preserve it. It is not a reason to select UUIDs for this system. The area compatibility serializer does not preserve it today. Keep existing data intact; persistent-identity policy remains open. |
| `tools/client/command_bus.cpp:166`, `object_edits.cpp:5471` | The command bus owns local callbacks/history; the localized-text batch already validates before applying. Extract reusable native value transforms, leaving presentation/history adapters in the client. |
| `tools/client/object_document.cpp:418`, `resource_document.cpp:387` | Existing serializers produce whole native documents; existing publishers replace individual files. Neither establishes a multi-document durable commit. |
| `lib/nw/objects/equipment_changes.hpp:10` | Gameplay already has explicit changed-slot rows and pack placements with prepare/apply boundaries. Reuse these semantics when inventory migrates; do not reuse the removed equipment editor session or its storage. |
| `lib/nw/server/browser_protocol.hpp:12`, `transport_gns.hpp:99` | Bounded JSON, batched chunk transfers, 64 KiB messages, 256 KiB peer queues. Extend these transport patterns; keep network code out of resource loaders and native policies. |
| `tools/client/client_application_frame.cpp:51` | Current workspace refresh is broad. Authoritative object events must feed affected-object/query invalidation, not trigger a full workspace refresh for each accepted field edit. |
| `CMakeLists.txt:134`, `lib/nw/CMakeLists.txt:199` | SQLite 3.45.2 is already vendored/linked. Reuse the dependency, not a second storage engine. |
| `tools/client/blueprint_reference_commands.cpp:64`, `:223` | Existing Update Blueprint References offers Whole Module scope. It can change multiple authored documents; this is a real later migration family, not a reason to enable it with the first property slice. |
| `tools/client/area_creation.cpp:429` | Native area creation publishes CAF files and derived maps. A map is disposable derived output, not another authored file that must join a transaction. Do not assume every area action changes module metadata. |
| `lib/nw/server/workspace_store.cpp:240`, `workspace_files.hpp` | The uncommitted experiment has SQLite durability setup, an owner lock and checked file helpers worth reviewing for reuse. Its complete-resource schema/bootstrap/read API is incompatible with this revision. |

Reinspection of Awakening on 2026-10-27 confirms 5,469 shared files /
85,034,562 bytes and 609 areas; median CAF is 53,525 bytes, p95 is 238,925,
maximum is 4,291,754. A structural JSON survey found 20,706 `object` records,
only four containing UUIDs, all distinct. This survey is not an identity mapping
and does not select a UUID policy. The largest area contains nine stores and
628 item records. Native blueprint inventories may serialize ResRef references,
whereas area instances contain nested item objects; these are different data.

The existing measured warm save p95 is 0.619 ms for the median-size area and
24.279 ms for the largest payload, with a 73.683 ms maximum in that sample.
Those measurements exclude fsync, network, replica application and map generation.
They establish that full-document encoding is a real cost, not a Saved latency.

ASSUMPTION: completed property edits dominate this first implementation, with
eight or fewer simultaneous local clients — affects initial admission/queue caps.
Actual gesture rates and concurrent-editor distributions have not been measured.
ASSUMPTION: editable storage is a local filesystem with reliable locks and sync
operations — affects the durability claim. Network shares are not supported by
this foundation. Windows durability remains an implementation acceptance gate.

<a id="legacy-architecture-decision"></a>

### Architecture Decision

One server process owns the workspace's kernel objects and accepts typed intent.
The existing UI holds local replicas and presentation state. All successful
authoring goes through one prepare/commit/publish path; normal object updates are
typed change events. The protocol carries the server's actual `ObjectHandle`,
scoped by an incarnation, rather than allocating an editor-only entity ID.

Keep the ordinary native project directory as the project representation. Use a
server-side SQLite database to retain pending file writes, request outcomes and
bounded editing history. Unchanged resource bytes are not imported. While a batch
is pending, its database payload contains the newer accepted versions; once the
files are durable, remove those payloads. The database alone is not a project
backup and cannot reconstruct unrelated missing files.

Every accepted edit is automatically saved. There is no manual commit/discard
stage. Preparation validates and serializes the changed resources; one durable
transaction records their complete new bytes and the request outcome; then the
server publishes captured native effects and typed client updates. File writes
follow automatically. A database commit must be durable before success is sent;
delaying file publication never means delaying that database durability.

Use the experiment's single owner/connection and checked SQLite DELETE/EXTRA
setup as reuse candidates, subject to new integration tests. Start with **one
pending batch at a time**. Finish its file writes and durable removal before
admitting another mutation. Do not introduce a background worker, timer, merge of
accepted batches or cross-batch version-retention machinery. This is an initial
implementation constraint, not a measured latency result. Outcome queries and
existing live views remain available if file publication fails.

One ordinary property edit normally changes one resource; the same storage API
accepts a bounded array for operations that change several. Whole-module blueprint
replacement is an observed multi-document family, but its preparation, limits and
UI migration stay behind their own gate. The first property family does not need
a new multi-document editor feature to exercise a two-file storage recovery test.

Cost on the server: full serialization of affected resources, a durable database
write, then durable native file writes and a database cleanup transaction. Live
pending payload size scales with that batch, not the entire project or the number
of past edits. SQLite may retain allocated free pages for reuse; deleting pending
rows does not promise that its file immediately shrinks. Receipt/history retention
is separately bounded. Measure acceptance latency and time until files catch up;
no throughput or memory improvement is claimed from this design change.

<a id="legacy-component-design-ownership-and-identity"></a>

### Component Design: ownership and identity

| Identity/data | Owner, representation and lifetime |
| --- | --- |
| Workspace storage identity | Opaque 32-byte random store token created once with the database; persisted in its header. Identifies the workspace and retry domain, not a game object. A deliberate independent fork gets a new token. |
| Server incarnation | Existing nonzero random 64-bit process/service incarnation. Any kernel replacement invalidates it and all live subscriptions/handles. Never reconstruct an old incarnation from disk. |
| Live object identity | Complete server `ObjectHandle`. JSON uses a canonical unsigned decimal string of `to_ull()`; zero is not assumed invalid because object slot zero can be live. Null optional references use JSON null; required targets must resolve exactly. |
| Local replica identity | Client `ObjectHandle`, indexed by the server handle in a client-owned table. It may have different ID/version values. Never submit it as a server target or force the client's allocator to reproduce server slots. |
| Resource/document key | Server catalog key scoped by incarnation/catalog generation, stable while that catalog entry lives. Revision identifies its current bytes within that scope. Pending file rows use server-validated relative paths and before/after digests, not persistent game-object IDs. After restart, rebuild the catalog from recovered files; old keys in outcomes are historical correlation only. |
| Request identity | Store token + host-issued stream number + monotonically increasing sequence. Independent of current selection, tabs, handle reuse, connection and server incarnation. |
| Change ordering | Persistent workspace commit sequence plus per-subscription delivery sequence. Object/component conflict versions are owner-thread state for the current incarnation. |

Server runtime tables contain dense rows for live handles, owning resource keys,
subscribed/pinned counts and component versions, with flat handle-to-row lookup.
Resolve once per operation batch, validate actual handle equality, type, lifetime,
owner membership and current permission before touching native objects. A handle
is an addressable identity, not a capability. Presentation-only mannequins and
uncommitted client previews have no authoritative mapping and cannot be targets.

Load document graphs on demand; keep them while subscribed or an operation uses
them. Background open tabs retain subscriptions. Eviction after the last interest
ends destroys the graph; reopening establishes fresh handles. An undo entry for
an evicted target expires rather than guessing a replacement. Closing an editor
tab already ends its local history scope; no hidden history pin loads every area.
Check loaded-document/handle limits before loading; decline new interest if the
limit cannot be met by evicting unsubscribed graphs.

On server restart, clients acquire new snapshots and mappings. Already committed
request outcomes can still be recovered, but old handles cannot address new
objects. Same-incarnation reconnect can preserve handles/history if the server
still owns the graph and a subscription resumes successfully. Do not promise
history or selection remapping across restart until persistent identity is
decided. Do not stamp UUIDs, serialize live handles as durable object identities,
or infer matches from tags, ResRefs, names or reordered arrays.

<a id="legacy-component-design-server-commands-and-affected-data"></a>

### Component Design: server commands and affected data

The client sends a recognized operation and typed arguments, plus the existing
request identity/preconditions. For example, the user-facing
`blueprint.update_all_references <resref>` would lower to a versioned blueprint
reference-update request with resource type, ResRef and explicit scope. This is
an illustrative future command, not a newly implemented command name. It is not
an arbitrary server command interpreter; only migrated/authorized families run.
The server discovers and validates the complete affected set. The client does
not supply an authoritative list of objects or destination files.

There are two related batches:

- **Object effects:** exact changed values, membership and lifecycle effects on
  server-owned objects. Live `ObjectHandle`s address objects the server currently
  owns. Subscriptions determine which clients receive the resulting typed events.
- **Resource writes:** group all changes by containing authored document, then
  serialize each changed document once for that operation. Persist these complete
  bytes and their expected original digests as the pending file batch.

An operation on a loaded area prepares against its current authoritative objects.
Unloaded documents can be inspected/prepared through native serializers without
making every client load them or keeping every graph live. Frozen document
positions used during preparation identify data within those exact input bytes;
they are not a replacement persistent object identity. On publication, keep
surviving live handles and emit explicit creation/destruction where native policy
replaces objects. Send object changes to interested clients only. Other clients
receive authorized catalog/revision invalidation as needed and fetch current
bytes if they later open the resource.

For blueprint references, reuse the discovery and prepare/apply semantics in
`tools/client/blueprint_references.hpp:8` and `:89` and the frozen before/after
file workflow in `blueprint_operations.cpp:170`. Move only the necessary native
transforms to a shared module when that family migrates; do not link client UI
callbacks into the server. Matching must inspect actual typed references and
ownership, not guess from filenames. A module-wide scan costs O(eligible document
bytes) unless a measured need later justifies an index. Ordinary property edits
already know their owning document and need no module scan.

Storing original inputs may help a future large preparation job, but original
bytes alone do not establish a saved result. The required ordering is: discover
and freeze inputs -> prepare/validate all effects -> durably store complete new
resource bytes plus outcome -> publish native effects and subscribed updates ->
write project files -> clear pending payloads. Do not acknowledge or broadcast
final changes midway through preparation. Revalidate source/resource versions
before accepting the batch; cancellation before acceptance leaves no authored
changes. After acceptance, recovery completes it rather than cancelling it.

The first property family uses bounded preparation in memory. Large module-wide
jobs need a separate staging/cancellation/size design before being enabled; do
not silently split one promised all-or-none operation into independent commits.
The batch storage contract supports several files without claiming that every
existing bulk command already fits its initial limits.

<a id="legacy-component-design-project-files-and-pending-writes"></a>

### Component Design: project files and pending writes

Editable mode remains an explicit later capability of `rollnw-server --workspace
PROJECT` and normal owned-project opens. Read-only `--module`/archive browsing
requires no edit database. Legacy archives use the existing project importer
before editing; automatic saving never silently changes the archive format.

One server owns a canonical project root and an OS-held
`.rollnw/workspace.lock` for its lifetime. The server-side database remains
`.rollnw/workspace.sqlite3`; its schema must distinguish this pending-write
format from the superseded full-store experiment. Never adopt/reset an unknown
or old database automatically. No user project has been migrated into that
experiment, and this design revision does not delete any existing database.

The first storage slice accepts replacement of existing files. It does not enable
create/delete/rename; those lifecycle families need their own namespace, absence,
reference and recovery contracts. Replacement rows contain complete serialized
bytes, never callbacks or a replay log of live ObjectHandles. Recovery does not
require a decision about UUIDs or persistent nested-object identity.

Logical schema responsibilities (exact DDL belongs to the implementation):

| Records | Required contents and lifetime |
| --- | --- |
| Workspace header, one row | Schema/version, retry-domain token, next stream and commit counters; no bootstrap-complete inventory or permanent resource table. Positive counters never wrap; zero is an initial watermark only. |
| Pending batch, zero or one | Commit sequence and originating request identity. Insert atomically with all pending files and the terminal outcome; retain until the complete batch is durably installed. |
| Pending files, ordered array | Batch sequence, ordinal, validated relative path, expected previous SHA-256, desired SHA-256, byte count and complete new bytes. The batch header records exact file count and total payload bytes so a missing tail row cannot pass recovery. Unique paths, valid digests and verified lengths; no references to uncaptured external data. |
| Streams and outcomes | Authentication binding, resume-secret hash, terminal/acknowledged sequences, outcome digest/status/commit and expiration floor. Retain by retry policy independently of file-payload cleanup. |
| Personal history | Bounded typed inverse/forward data and conflict guards, independent of pending writes. No indefinite full-resource history or tombstone retention is implied. |

On first editable open, acquire the owner lock, validate the manifest/root and
initialize only the private header/metadata. Synchronize creation before serving
writes. Build the browser catalog from project files using existing enumeration;
do not read all resource bytes merely to populate the database. O(resource count)
catalog enumeration remains required; O(workspace bytes) SQL ingestion does not.
On later open, recover any pending batch before catalog population, native object
loading or readiness. A malformed/newer/foreign store fails visibly.

For each changed file, resolve its catalog key to a trusted relative destination,
verify its current bytes against the loaded source revision, and capture that
digest as the expected previous value. Reuse native serializers, browser path
rules, SHA-256 and checked file helpers. All paths remain inside declared authored
roots. Reject traversal, symlink/hardlink escapes, private metadata paths,
unsupported filesystem aliases, duplicate paths and case collisions. Preserve
non-ASCII names with `nw::path_to_string` and the existing native conversion
utilities; no `u8path`, `u8string` or `char8_t` path API.

After recovery/draining, native loaders keep reading the ordinary module directory
through existing resource APIs and precedence rules. No database-backed resource
manager or complete runtime copy is introduced. While a batch is pending, new
file-based loads and snapshots wait; existing live objects already reflect the
accepted edit. Do not expose partly written files through resource transfers.
An in-progress transfer must retain its selected immutable bytes or be invalidated
before a replacement proceeds; exact bounded transfer retention is a protocol gate.

ASSUMPTION: the server is the only writer while an editable workspace is open —
affects safe publication. An OS owner lock prevents a second cooperating server,
not an external editor. Hash checks detect observed conflicts, not a race-proof
filesystem compare-and-swap. External tools may edit files with the server stopped
and no pending writes; the next open reads those files normally.
