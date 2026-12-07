# rollnw Roadmap

A bird's-eye sequence of how rollnw grows from NWN-compatible tools into a
server-first, multi-genre RPG engine. This is a dependency order, not a
schedule. Detailed designs, contracts, and test evidence stay in
[issues/](issues/README.md).

**Current focus:** **Phase 2 complete** (`nw-core` vs `nw-compat-nwn1`, legacy
shims deleted, `lib/nw/profiles/` removed); next choice is **Phase 3** (event
loop & conversation engine) or **Phase 4** client live-play integration.

```text
[DONE]    0. Variable Authoring
   ↓
[DONE]    1. Authoring Bar ("Done Enough")
   ↓
[DONE]    2. Isolate Core from NWN Profile
   ↓
[PARTIAL] 3. Event Loop & Conversation Engine
   ↓
[PARTIAL] 4. Shared Live Replication (Server + Client)
   ↓
[PARTIAL] 5. Multi-Genre Combat & Rule Policies
   ↓
[EARLY]   6. Multi-Player Co-op Sessions

[UNSTARTED] Track T (independent): Multi-Tileset Areas → Seam Blend → Paintable Terrain
[ACTIVE]    Platform Track (independent): Linux/Windows Vulkan · macOS Metal · iPadOS
```

---

## Dependency Chain

### Phase 0 — Finish Variable Authoring · `Done`
- Server persistence, versioning, history, single-v1 wire protocols, and connected
  client UI controls all pass end-to-end.

### Phase 1 — Draw the Line on Authoring · `Done`
- Completed server-owned authoring across Sound, Appearance, Item Properties,
  Inventory/Store, Area/Blueprint lifecycle, spatial/tile edits, and full Details
  field coverage across all 11 object types (`130/130` ledger checks).
- Remaining desktop GPU/Wayland/Windows sign-off is non-blocking.
- *Refs:* [server-client-plan.md](issues/server-client-plan.md),
  [server-editor-coverage.md](issues/server-editor-coverage.md)

### Phase 2 — Isolate Core from the NWN Profile · `Done`
- **Done:**
  - Core and viewer targets (`nw-core`, `nw-nav`, `nw-gameplay`, `nw-server`,
    `nw-render`, `nw-render-viewer`, `smalls`, `smalls-lsp`) build and link with
    zero NWN1 code (`nm` verified zero `nwn1::` symbols).
  - Generic tiled-area/terrain utilities promoted to `nw-core`; `Item`
    preparation, `NavGeometry` door state, marker/sound display reads, sound
    radius mutation, and authoring equip checks run via selected-profile hooks.
  - All C++ profile shims (`item_materialization`, `animation`, `toolset_visual`,
    `scriptbridge`) deleted and `lib/nw/profiles/` removed completely.
  - Legacy NWN1 GFF↔propset & asset adapters isolated in `lib/nw/compat/nwn1/`
    (`nw-compat-nwn1`) behind a flat function-pointer registry
    (`ProfileNativeSupport`); standalone `nw_core_isolation_test` boots an
    alternate profile with zero NWN assets.
- **Deferred (non-blocking):** Generalize `ProfileBlueprintInitialization` and
  audit `kernel/Rules.hpp` catalogs when a second authored genre needs custom
  blueprint forms.
- *Ref:* [nwn-profile-core-isolation.md](issues/nwn-profile-core-isolation.md)

### Phase 3 — Event Loop & Conversation Engine · `Partial`
- **Done:** 60 Hz `SimClock`, gas-bounded Smalls script execution, creature
  heartbeats, trigger enter/exit/heartbeat, and repeating tick effects.
- **Remaining:**
  - Full lifecycle event dispatch across module, area, creature, door, and
    placeable hooks (`on_load`, `on_client_enter`/`leave`, `on_spawn`,
    `on_death`, `on_used`, etc.).
  - Runtime conversation/dialogue and journal engine (`Dialog` and `Journal`
    currently parse/serialize only).

### Phase 4 — Shared Live Replication · `Partial`
- **Done (server):** `SimRuntime`, `SimWorld`, Detour nav, `AreaSpatialIndex`,
  `rollnw-server` module bootstrap, `RNSC`/`RNSP`/`RNSE` codecs, GNS loopback
  with loss/resync recovery, crowded AOI, and 60 Hz capacity baselines (`10/10`
  scenarios `<= 12 ms` p99).
- **Remaining:**
  - Client live-play integration in `tools/client/` (`RNSC`/`RNSP`/`RNSE`
    consumer, actor interpolation, input-to-command wiring, play HUD).
  - Live-world periodic checkpoints / savegames (autosave, area transition,
    manual save, vault flush).
- *Refs:* [server-simulation-plan.md](issues/closed/server-simulation-plan.md),
  [server-simulation-baselines.md](issues/server-simulation-baselines.md)

### Phase 5 — Multi-Genre Combat & Rule Policies · `Partial`
- **Done:** Profile-agnostic combat/ability scheduler + near-complete NWN1 rules
  (reach, AoO, flanking, Cleave, two-phase casting with AoE/SR/Concentration/ASF,
  conditions, disease, 24 on-hit handlers).
- **Remaining:**
  - Turn-based, initiative-ordered scheduling mode alongside real-time ticks.
  - One non-NWN genre profile played end-to-end on its own policy.
  - Small NWN1 tail (`LevelDrain`, `Called Shot`, `Defensive Roll`).
- *Refs:* [nwn1-combat-blocked-subsystems.md](issues/nwn1-combat-blocked-subsystems.md),
  [server-ability-use-pipeline.md](issues/server-ability-use-pipeline.md)

### Phase 6 — Multi-Player Co-op Sessions · `Early`
- **Done:** Session-to-actor binding, per-session command admission, and
  multi-peer AOI replication.
- **Remaining:**
  - Tier 2 mutual authentication & stable Ed25519 identity.
  - Disconnected player-character policy (pause / AI / idle).
  - Multi-human turn coordination for turn-based modes.
  - Interactive multi-client play (blocked on Phase 4 client integration).
- *Ref:* [server-identity.md](issues/server-identity.md)

---

## Independent Tracks

### Track T — Paintable Terrain · `Unstarted`
- Single-tileset terrain brush exists; multi-tileset areas, narrow seam blend
  buffers, and arbitrary paintable terrain run on their own schedule with no
  dependency on Phases 0–6.
- *Ref:* [terrain-painter-primary-rules.md](issues/terrain-painter-primary-rules.md)

### Platform & Toolchain · `Active`
- **Done:** Slang 2026.22.1 shader compiler, Linux/Windows Vulkan, macOS Apple
  Silicon native Metal 3 + `rollnw-server` + notarized Developer ID signing.
- **Remaining:** iPadOS touch-adapted toolset.
- *Ref:* [macos-ios-metal-port-plan.md](issues/macos-ios-metal-port-plan.md)

---

## Working Rules
- Keep **one** chain phase active at a time.
- Close completed specs into `issues/closed/` with verification evidence rather
  than letting finished design docs accumulate.
- Write new ideas down in `issues/` as gated specs instead of quietly pulling
  them ahead of the active phase.
