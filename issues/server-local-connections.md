> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="server-local-connections"></a>

<a id="legacy-retained-record-server-local-connections"></a>

### Retained record: server-local-connections

<a id="legacy-local-server-lifecycle-and-recent-connections"></a>

# Local server lifecycle and recent connections

Tier 2. User direction: filesystem recents start and own a server; endpoint
recents connect to an existing server and monitor it. Future remote endpoints
use the same attachment lifecycle. Server verification remains deferred.

Patterns & Conventions Found: project.cpp:1279 loads a maximum of 12 recent
directory rows; client_preferences.cpp:213 normalizes/deduplicates/persists them.
The real preference file contains one project, The Awakening CEP23.
client_application_release.cpp routes recent clicks to the old in-process loader.
project_import.cpp already launches SDL processes without shell interpretation.
edit_commands.cpp and EditConnection already connect/pump/recover sessions.

Architecture Decision: retain one recent list with explicit project/server kinds.
Missing kind means an existing filesystem project. Server targets are loopback
endpoints for this step, never credential files. The endpoint path owns no child.
Filesystem opens spawn the existing headless host with bypass authentication.
Do not substitute the old in-process loader if a server fails. Existing unrelated
local editing commands remain available; this does not complete catalog/workbench
migration. Fallback is an explicit error/retry, not a second ownership path.

Data / Contract: recent rows own name, target, kind and transient error/activity;
at most 12 persisted rows, no credentials or runtime activity saved. Unknown
kinds and invalid loopback endpoints reject. Batch load/refresh/remove remains
the existing span/vector path. Endpoints accept localhost or 127.0.0.1 and ports
1..65535; canonical storage is 127.0.0.1:port. Filesystem targets accept native
module archives or existing project directories. ASSUMPTION: small local sessions
are the common case; there is no measured connection/startup distribution.

Component Design / Implementation Map:
- project/preferences/browser/workspace: preserve old rows, distinguish server
  targets, render activity, route clicks by kind and retain removal/stale-click
  behavior. Persist a successful connection once, not on every frame.
- tools/client/local_server.*: one SDL-owned child per client, explicit arguments,
  log and bounded/versioned readiness file in a unique client session directory.
  Poll startup/exit without blocking the frame. Stop only the owned child on
  disconnect, replacement or normal client shutdown; bound graceful shutdown and
  terminate that child if it does not exit. Retain logs for failed startups.
- tools/server/main.cpp: standalone automatic port selection with bounded retries;
  optional atomic readiness JSON {version:1,port:1..65535}, published only after
  dependencies, world and listener succeed. Existing fixed-port startup remains.
- backend/application: recent filesystem -> child -> ready port -> existing
  handshake/loaders; recent endpoint -> existing handshake/loaders. GNS status
  drives connection activity. Live documents/pending edits reject incompatible
  target switches. Failed connections do not become successful MRU entries.

Platform / Cost: Linux working environment, SDL3 process API for Linux/Windows,
one process-global kernel per server/client, owner-thread UI/network polling.
Startup duplicates server runtime/resource state; existing kernel loading cost
dominates. Recent scans are bounded by 12. Readiness polling is throttled and stops
after startup. One process owner and one active connection are true singletons;
SDL's opaque process pointer is scoped ownership required by that API. No added
threads, network discovery, polling every recent endpoint, or performance claim.

Simplification: reuse SDL, GNS connection state, existing JSON preferences and the
dependency exchange. A stored endpoint does not cause a process spawn, including
future remote endpoints. No automatic server restart or new authentication work.

Done / Verification: test legacy/mixed recent round trips, validation and click
identity; launch the actual child, observe readiness, connect/load dependencies,
and verify child shutdown/startup failure. Build host and GUI, run relevant tests,
then launch the requested live server/client and verify the endpoint is persisted
in the user's recent list. Check visible state if desktop tooling is available.
Do not claim unsupported palette/workbench coverage or Windows runtime validation.

Open work: remote address/verification support, complete server catalog and normal
workbench integration, crash/orphan handling beyond orderly client shutdown.

Observed implementation constraint: the existing edit store holds an exclusive
database lock for its lifetime. A second owner of the same module/state fails
startup; attaching by endpoint shares the running owner instead. Client builds
without server support retain their previous filesystem project path; a failed
server-enabled open never falls back to local mutation.

Verification checkpoint (2026-10-27): Linux server, graphical client and test
runner build. Thirty focused tests pass: mixed/legacy recent persistence and
validation, endpoint removal, stale-click kind checks, Home rendering, protocol
and transport gates, real child startup/connect/shutdown, client attachment that
leaves its server alive, disconnect detection, and failed module startup.
Live graphical session verification is still being completed. Windows runtime,
remote endpoints, and the full catalog/workbench remain outside this evidence.
