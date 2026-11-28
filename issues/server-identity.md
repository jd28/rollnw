<a id="mutual-authentication-tier-2"></a>

# Mutual authentication and stable identity (Tier 2)

Status (2026-11-17): design only, nothing implemented or built yet. Supersedes
the Tier 1 deferral below for player/instance credentials; the deferral's choice
to skip GNS trust-store/cert work is kept, now for a stated reason (see
Architecture Decision). The Tier 1 server keypair/fingerprint tool is reused,
not replaced.

Goal: both players and server instances get a stable identity that survives
restarts and cannot be transferred by copying a value off the wire, closing the
Tier 1 record's own open item ("choose and implement connection proof of key
possession").

Patterns & Conventions Found

- `lib/nw/server/broker.hpp:14` (`BrokerIdentity`) and `broker.cpp:9-23`
  (`unique_credentials`/`matches`) show the actual weak point: `BrokerPlayer`
  and `BrokerInstance` both store a long-lived 32-byte shared secret
  (`AccessToken`) and are admitted by `CRYPTO_memcmp` equality — a copyable
  bearer secret is the entire proof of identity, the same shape as an NWN CD-key.
- `broker.cpp:93-135` (`issue_admissions`) and `:140-171` (`redeem_admissions`)
  show the *ticket* is already the right shape: random (`RAND_bytes`), bound to
  one world/instance, expiring (`admission_lifetime_ms`), and single-use via
  `ticket.attempt`. Tickets are a session artifact, not an identity, and do not
  need to change.
- `lib/nw/server/broker_gns.cpp:62-104` dispatches `admit`/`register_member`/
  `redeem` as one request -> one reply per message, with no connection-held
  state. `broker_gns.hpp:10-16` (`BrokerConnection`) already exists as a natural
  place to add short-lived per-connection state; `broker_gns.hpp:28` already caps
  an unauthenticated connection's lifetime at five seconds, which already bounds
  any multi-message handshake added here.
- `broker_protocol.hpp:9-11` (`BrokerMessageKind`) and `broker_protocol.cpp`'s
  JSON codec (hex-encoded fixed-size tokens via `decode_access_tokens`) are the
  pattern new message kinds and fields should follow.
- `tools/server/identity.{hpp,cpp}` already does everything a player-side key
  tool needs, one level down: unencrypted Ed25519 PKCS#8 PEM, exclusive-create,
  `SHA256:` fingerprint over DER SubjectPublicKeyInfo, no password prompt. It is
  written as a server-only singleton (`create_identity_file`/
  `read_identity_fingerprint`, one key per process); it needs generalizing to
  load-and-sign, not rewriting.
- `AccessToken = std::array<uint8_t, 32>` (`protocol.hpp:13`) already matches an
  Ed25519 public key's size exactly, so `BrokerPlayer`/`BrokerInstance.credential`
  can keep its storage type and wire codec; only what the 32 bytes *mean* and how
  they're checked changes.
- Pinned down (2026-11-17): the instance/`register_member` side is real —
  `tools/server/main.cpp:146-153,297-328` (`provision`/`--config`/`--broker`)
  has `rollnw-server` itself read a broker `port`+`token` from its config and
  connect as a member via `open_brokered_transport`. The Ed25519 swap for
  `BrokerInstance` lands on a binary that actually runs today.
  The player/`admit` side has **no production caller**: `tools/client`'s only
  connection path is `ToolsetBackend::begin_server_connection` ->
  `connect_browser` (`tools/client/browser_connection.cpp`), fed by
  `LocalServer::start` (`tools/client/local_server.cpp:66-68`), which always
  spawns its own `rollnw-server --bypass-authentication` subprocess and
  connects with an effectively-empty token. It never contacts a broker or
  redeems a ticket. `BrokerMessageKind::admit`/`issue_admissions` is exercised
  only by `tests/server_broker.cpp`. Player-side Ed25519 work in this design
  therefore has no existing client to retrofit — see Open follow-up.
- `isteamnetworkingsockets.h:791`'s certificate request/provisioning API (noted
  in the Tier 1 record) is still unused and still requires standing up a
  GNS-compatible signing authority to mean anything without Steam; nothing found
  in this pass changes that cost.

Architecture Decision

Replace the shared-secret equality check for `BrokerPlayer`/`BrokerInstance` with
Ed25519 challenge-response, and leave everything else alone:

- `credential` becomes the row's Ed25519 **public** key (same `AccessToken`
  storage; renamed in intent, not type). Operators enroll it exactly like today
  — as a static row in the table passed to `initialize_broker` — there is no new
  self-registration, certificate authority or dynamic trust store. This keeps the
  closed-roster model the broker already has.
- `admit` and `register_member` become two round trips on the same
  `BrokerConnection` instead of one: the caller's first message *claims* an
  identity (sends its public key / row id — no secrecy required, it's public);
  the broker looks the row up, generates a random nonce, stores it on that
  `BrokerConnection`, and replies with a new `challenge` reply kind; the caller
  signs the nonce with its private key and sends a new `prove` message kind
  carrying a 64-byte signature; the broker verifies with `EVP_DigestVerify`
  against the row's stored public key and only then proceeds exactly as today
  (bind instance state / issue a ticket). The existing five-second unauthenticated
  connection timeout bounds the whole exchange; a connection that never completes
  it is dropped the same way an idle one already is.
- Tickets, redemption and the player-connects-to-instance `hello`/`AccessToken`
  path in `transport_gns.cpp` do not change. They're already ephemeral bearer
  tokens scoped to one admission attempt, which is the correct shape for a
  session artifact; "stable identity" only applies to the long-lived
  player/instance rows, not the ticket riding on top of them.
- GNS's own certificate/trust-store path (`SetCertificate`/
  `GetCertificateRequest`) stays out of scope, deliberately, not by omission:
  standing up a GNS-compatible CA is a materially larger and differently-shaped
  project than this app-level handshake, and GNS's transport is already
  encrypted end-to-end regardless of peer identity — the thing missing was proof
  of *who*, which this closes without touching the transport layer at all.
- The local, broker-less loopback path (`owner_token`/`--bypass-authentication`
  in `transport_gns.cpp`) is unchanged: there is no second party to authenticate
  against in that mode, so it stays a trusted shortcut, same as Tier 1 left it.

ASSUMPTION: enrollment stays an operator action (editing the static table given
to `initialize_broker`), not a runtime "register my key" flow — consistent with
the existing closed-roster broker and avoiding a new trust-bootstrap problem
(anyone could claim an unclaimed id otherwise). If self-service enrollment is
wanted later, it is a separate, explicitly-gated addition, not part of this change.

Component Design / Implementation Map

- `lib/nw/server/protocol.hpp`: add `using Signature = std::array<uint8_t, 64>;`
  next to `AccessToken`. No change to `AccessToken` itself — it is reused as both
  the Ed25519 public key and the nonce, matching the existing 32-byte wire codec.
- `lib/nw/server/broker_protocol.hpp`: extend `BrokerMessageKind` with `claim`
  (replaces today's direct `admit`/`register_member` as the first message —
  carries the public key plus what it's claiming: admission target, or instance
  world/port) and `prove` (carries the `Signature`). Extend `BrokerReplyKind`
  with `challenge` (carries the nonce). Bump `broker_protocol_version`. Encode/
  decode follow the existing hex-string pattern in `broker_protocol.cpp`.
- `lib/nw/server/broker_gns.hpp`: add `AccessToken pending_nonce{}` and a small
  enum/row index to `BrokerConnection` recording which pending claim the nonce
  belongs to; cleared on `prove` (success or failure) or connection close.
- `lib/nw/server/broker.{hpp,cpp}`: replace `matches()`/`unique_credentials`'s
  role for players/instances with `begin_claim` (look up row by public key,
  generate a nonce via the existing `RAND_bytes` pattern) and `complete_claim`
  (Ed25519 verify via `EVP_DigestVerify`, reusing the OpenSSL EVP patterns already
  proven in `tools/server/identity.cpp`, then call today's `register_members`/
  `issue_admissions` body unchanged on success). `redeem_admissions` is untouched.
- `tools/server/identity.{hpp,cpp}`: generalize from "one server key" to also
  cover a player-side key: load-and-sign, not just generate-and-fingerprint.
  Likely split into a shared `ed25519_identity.{hpp,cpp}` (generate/load/
  fingerprint/sign/verify) used by both the existing `--generate-identity`/
  `--identity` server flags and a new player-side equivalent. There is no
  existing player-facing binary to add that equivalent to (see Patterns &
  Conventions Found) — this is new client surface, not a retrofit, and is
  scoped out of this change; see Open follow-up.
- Tests: extend the existing broker fixture tests (same ones Tier 1 added
  process coverage to) with accepted/rejected signatures, nonce reuse across a
  second connection, expired/second `prove` on a stale nonce, and wrong-key-type
  rejection; existing ticket/redemption tests should pass unmodified since that
  path is untouched.

Data Flow / Cost

`admit`/`register_member` grow from one round trip to two (claim -> challenge ->
prove -> result); cost per handshake is one `RAND_bytes` call and one Ed25519
verify (microseconds), on an already-cold, rare path (one per instance startup,
one per player admission — not per-packet, not per-session-tick). No change to
ticket redemption, gameplay traffic or GNS's own per-message cost. No new
dependency: OpenSSL EVP Ed25519 sign/verify is already linked and already used
by `tools/server/identity.cpp`.

Simplification: no certificate authority, no key rotation, no revocation list,
no change to the ticket/redemption path, no GNS trust-store integration. One
nonce round trip and one signature verify replace one equality check; nothing
else about the broker's shape changes.

Build Sequence / Done

1. Add `Signature`, extend `broker_protocol.hpp`/`.cpp` with `claim`/`prove`/
   `challenge` and their codec; extend `BrokerConnection` with pending-nonce
   state.
2. Replace the player/instance halves of `broker.cpp` with challenge-issue and
   signature-verify; leave `redeem_admissions` untouched.
3. Generalize the Tier 1 identity tool for load-and-sign use by the instance
   side (`rollnw-server --broker`/`--config`), which has a real caller today.
   The player side has no caller to wire a flag into (see Open follow-up) and
   is deferred until a broker-joining client exists.
4. Update `broker_gns.cpp` dispatch for the new message kinds and check the
   5-second connection timeout's interaction with a two-step handshake.
5. Tests: valid/invalid/replayed/expired signatures, wrong key type, and a full
   regression pass on existing handshake/admission/broker fixtures, confirming
   ticket redemption is unaffected.

Open follow-up: this closes identity for the broker-mediated path only, and
only fully for the instance side. Confirmed (2026-11-17): `rollnw-server
--broker`/`--config` is the real `register_member` caller, so instance identity
has a shipping consumer. No binary issues `admit` today — the toolset
(`tools/client`) always runs its own local, bypassed server and never joins
through a broker; only `tests/server_broker.cpp` exercises `admit`. Player
identity in this design is therefore infrastructure ahead of its own client:
it is correct to build (the broker/ticket shape already assumes it), but
landing it has no observable effect until a broker-joining client exists, which
is a separate, larger piece of work (a multiplayer "connect to a remote
server" flow, distinct from the embedded `LocalServer` the toolset uses today)
and is explicitly out of scope here. This also does not add GNS-level peer
authentication (still deliberately out of scope — see Architecture Decision)
or self-service key enrollment (see ASSUMPTION).

> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="server-identity"></a>

<a id="legacy-retained-record-server-identity"></a>

### Retained record: server-identity

<a id="legacy-persistent-server-identity-tier-1"></a>

# Persistent server identity (Tier 1)

Current direction (2026-10-27): defer server verification, GNS trust-store changes
and user key/password authentication. Continue with the existing local, unverified
loopback connection and explicit `--bypass-authentication`. Persistent identity
generation remains optional; it does not block local editor work.

Scope: generate an Ed25519 keypair once, store its private key independently of
module files, and print a stable public-key fingerprint on startup. The user chose
keypair/fingerprint first; client verification is now deferred. This does not authenticate
the server to clients yet and does not replace world, workspace or client IDs.
Identity belongs to the server instance whose operator retains the key. It is not
hardware-bound or a server/module pair: multiple instances on one computer can
use distinct keys, moving an instance with its key preserves identity, and module
selection does not rotate it. Projects retain their separate persistent IDs.

Patterns & Conventions Found

- `tools/server/main.cpp` already owns singleton startup and CLI errors;
  `tools/server/CMakeLists.txt` already links OpenSSL::Crypto.
- `lib/nw/server/network_gns.cpp:28` initializes GNS without a persistent identity.
  Vendored `isteamnetworkingsockets.h:791` exposes certificate request/provisioning,
  which needs a trust design; a generic GNS identity string alone is not proof.
- Existing project code uses filesystem paths, bool/diagnostic outputs, RAII and
  `scope_exit`. No existing persistent key utility was found. Keep this tool-local.
- OpenSSL supports Ed25519 keys in PKCS#8 PEM via its existing EVP/PEM APIs:
  <https://docs.openssl.org/1.1.1/man7/Ed25519/>.

Architecture Decision

One explicit generation command, `--generate-identity PATH`, exclusively creates
an unencrypted private-key PEM and prints its SHA-256 public-key fingerprint.
`--identity PATH` loads that existing file before server/broker startup. Missing
or invalid keys fail startup; never silently rotate or overwrite an identity.
The path is operator-selected and independent of the selected module. Plan B is
an externally generated OpenSSL Ed25519 PKCS#8 key using the same input contract.

ASSUMPTION: unattended startup uses an unencrypted key protected by filesystem
access — affects storage and rejection of encrypted/password-prompting input.
No deployment/usage distribution is available; the common case is one existing
key read per process start, generation once per server identity. OpenSSL is
already a build/runtime dependency. Linux verification is available; Windows
file creation must use wide paths and inherited directory ACLs.

Component Design / Implementation Map

- New `tools/server/identity.hpp/.cpp`: two cold singleton operations (one server
  identity per process, not a batch of keys). Generate/load bounded PEM, validate
  Ed25519 private key, compute `SHA256:<64 lowercase hex>` over DER
  SubjectPublicKeyInfo. Public fingerprint is owned by caller; EVP/BIO/file
  resources live only inside calls. No private-key bytes logged or returned.
- Modify server CLI/CMake and development reference. Keep identity out of module
  data and the dependency message. Add process coverage to the existing dependency
  harness, which already starts/restarts a host with temporary files.

Data Flow / Cost

Generation: OpenSSL RNG -> Ed25519 private key -> PKCS#8 PEM -> exclusive file.
Load: 1..4096-byte file -> existing OpenSSL PEM decoder -> Ed25519 type/private
key check -> public SPKI DER -> SHA-256 -> fingerprint. Invalid types, encrypted
input, missing files and write failures report errors. Existing files never change.
POSIX creation uses mode 0600; Windows creation inherits the chosen directory ACL.
There is one small allocation for the bounded file and OpenSSL-owned key/BIO data,
one file read and one digest at startup. No hot path, threads, new dependency or
performance target; no speed claim. OpenSSL opaque pointers use scoped ownership
because its API requires them, not an index-heavy runtime representation.

Simplification: no new certificate authority, transport message, key cache,
automatic key rotation or cryptographic primitives. Reuse OpenSSL generation,
serialization and hashing. Compute identity once at startup.

Build Sequence / Done

1. Implement exclusive generation and bounded read/fingerprint, then wire CLI.
2. Test generated and externally generated PEMs; compare the fingerprint to
   OpenSSL's public DER digest, and compare across restarts and auth modes.
3. Verify duplicate creation preserves the original bytes, POSIX mode is 0600,
   missing/malformed/encrypted/wrong-type keys fail without prompting, and valid
   keys work with local bypass. Build host and graphical client; run existing
   handshake/admission/resource/process checks.

Open follow-up: choose and implement connection proof of key possession and
client pinning/trust. Until then the fingerprint is a stable local identity only;
it must not be described as verified peer authentication.

<a id="legacy-verification-and-final-self-check-2026-10-27"></a>

## Verification and final self-check (2026-10-27)

The headless host and graphical client build on Linux. The real process test
generates a key at a Unicode path, checks exclusive creation preserves its bytes
and mode 0600, starts/restarts the host with the same fingerprint in normal and
bypass modes, and starts with an externally generated OpenSSL key. The printed
fingerprint matches Python SHA-256 of OpenSSL's public SPKI DER. Missing, empty,
malformed, oversized, multiple, encrypted, public-only and X25519 keys all reject
before listening. The OpenSSL CLI interoperability checks ran (none skipped).

All 56 focused handshake/resource/admission tests and all three process tests
pass. Formatting and diff checks pass. The plan's input bounds, owned outputs,
singleton exception, RAII use and explicit failures were reviewed. Simplification
kept identity at startup without new handshake states or a trust framework.
No performance claim is made. Windows execution and ACL behavior are unverified;
client verification remains deliberately unimplemented as selected by the user.
No keys were written into the repository and no changes were committed or pushed.
