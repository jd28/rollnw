# rollnw Roadmap

**Current focus — Phase 5 combat.** In [The Missing Patrol](tools/client/docs/playtests.md#playing-the-missing-patrol),
players can aim Fireball between wolves and cast Mage Armor on the scout
or themselves.

Jump to [upcoming abilities](#upcoming-abilities), [gameplay audio](#gameplay-audio)
or [weather and water](#area-weather-and-water--done-baseline).
The phases show dependencies. Detailed designs and test results live in
[local issues](issues/README.md).

```text
[DONE]    0. Variable Authoring
   ↓
[DONE]    1. Authoring Bar ("Done Enough")
   ↓
[DONE]    2. Isolate Core from NWN Profile
   ↓
[DONE*]   3. Event Loop & Conversation Engine  (*modern plot/check/DSL authoring deferred)
   ↓
[DONE]    4. Shared Live Replication (Server + Client)
   ↓
[PARTIAL] 5. Multi-Genre Combat & Rule Policies
   ↓
[EARLY]   6. Multi-Player Co-op Sessions

[DONE]      Area weather and water (presentation baseline, independent)
[PARTIAL]   Gameplay audio (spell and potion sounds work, spatial playback planned)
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
- *Ref:* [nwn-profile-core-isolation.md](issues/closed/nwn-profile-core-isolation.md)

### Phase 3 — Event Loop & Conversation Engine · `Done (Baseline)`
- **Done:**
  - 60 Hz `SimClock`, gas-bounded Smalls script execution, startup-cached
    profile script-slot resolution (`Runtime::profile_object_scripts`), and
    scoped script parameters (`core.object.get_script_param`).
  - Profile-isolated lifecycle event dispatcher (`nw::gameplay::events` +
    `SimRuntime` wiring) covering module (`on_load`, `on_heartbeat`,
    `on_client_enter`/`leave`, `on_player_death`, `on_player_equip`/`unequip`,
    `on_item_acquire`/`unacquire`, `on_user_defined`), area (`on_enter`/`exit`,
    `on_heartbeat`), creature (`on_spawn`, `on_attacked`, `on_damaged`,
    `on_death`, `on_conversation`, `on_heartbeat`), door (`on_open`/`closed`,
    `on_damaged`), placeable (`on_used`, `on_damaged`), and triggers.
  - Fixed `nw::Journal` GFF multi-entry parsing + added JSON round-trip; built
    `nw::gameplay::JournalState` + `core.journal` Smalls bindings and
    `nw::gameplay::ConversationSystem` (branching conditions, params, actions,
    automatic quest updates, end/abort, death/disconnect pruning) wired into
    `sim_protocol` (`RNSC`/`RNSE`) and `SimRuntime`.
- **N1 playable draft** supports nearby co-op observers, private
  conversations, reply labels and lock reasons. Personal, party and world
  objectives appear in the live journal and survive checkpoints. The
  [scout encounter](tools/client/docs/playtests.md#replaying-the-scout-conversation)
  exercises walking up to a speaker, facing, confirmed dialogue history
  and a second visit that unlocks a reply.
- **Deferred (narrative/plot upgrades):** Typed Plot/World-Fact store,
  profile-driven checks and interjections, native dialogue assets and the
  split toolset dialogue editor.
- *Refs:* [phase3-events-and-conversations.md](issues/closed/phase3-events-and-conversations.md),
  [narrative-plot-and-dialogue-architecture.md](issues/narrative-plot-and-dialogue-architecture.md)

### Phase 4 — Shared Live Replication · `Done`
- **Done (server + Slices 4A–4D):** `SimRuntime`, `SimWorld`, Detour nav, `AreaSpatialIndex`,
  `rollnw-server` module bootstrap, `RNSC`/`RNSP`/`RNSE`/`RNCV`/`RNJV` codecs,
  live `SimArea` registration in `ViewAuthority` (exact `ObjectHandle` parity
  between `AreaViewSnapshot` and `RNSP`/`RNSE`), enriched `session_ready`,
  configurable join player template, GNS loopback with loss/resync recovery,
  crowded AOI, 60 Hz capacity baselines (`10/10` scenarios `<= 12 ms` p99),
  headless client `LivePlaySession` (2-snapshot shortest-arc interpolation,
  `PreviewInputSample` / discrete actions → sequenced `RNSC` with `move_axis`
  coalescing, `RNSP`/`RNSE`/`RNCV`/`RNJV` batch ingestion), headless GNS
  `LiveConnection` (handshake + `AreaViewSnapshot` over `RNVI`/`RNWT`),
  `LocalServer` `--mode edit|preview|live` launch with 2-client co-op tests,
  client `--play` / `--play-mode` mode (`ClientMode::live_play` +
  `ClientControlRole::player`), external gameplay-mode `PreviewScene` multi-actor
  live driver (`LivePlayRuntime`, dynamic AOI membership, batch spatial/locomotion/door
  updates, follow camera, world-click → `SimCommand`), minimal RmlUi play HUD
  (vitals/status bar, controller/observer conversation panel, toggleable journal),
  and **Slice 4D** periodic async frozen-cut `RNLC v1` live-world checkpoints
  (XXH3-64 checksum, single background writer thread with bounded 1-slot handoff,
  atomic temp-file + fsync + rename, `LiveCheckpointScheduler` strictly gated to
  `RunMode::live_game`, and `rollnw-server --checkpoint-dir / --checkpoint-interval-sec / --resume-checkpoint`),
  plus **Basic DM Mode & Cross-Area Transfer (Slices DM-A/DM-B)**: server DM role
  negotiation, batch cross-area actor transfer (`area_changed`/`control_changed`),
  core DM commands (`dm_jump_area`, `dm_set_paused`, `dm_possess`, `dm_set_vitals`),
  client `--dm` mode, seamless live `AreaViewSnapshot` reload & scene hot-swap,
  `ClientControlRole::dm` input routing, and minimal RmlUi DM HUD bar.
- *Refs:* [server-simulation-plan.md](issues/closed/server-simulation-plan.md),
  [server-simulation-baselines.md](issues/server-simulation-baselines.md),
  [server-checkpoint-scheduling.md](issues/server-checkpoint-scheduling.md)

### Phase 5 — Multi-Genre Combat & Rule Policies · `Partial`
- **Done:** Profile-agnostic combat/ability scheduler + near-complete NWN1 rules
  (reach, AoO, flanking, Cleave, two-phase casting with AoE/SR/Concentration/ASF,
  conditions, disease, 24 on-hit handlers).
- **Playable encounter** — [The Missing Patrol](tools/client/docs/playtests.md#playing-the-missing-patrol)
  combines scout dialogue, Smalls-directed pursuit, hostile cursors, melee feedback,
  live inventory, equipment and a journal-gated return. [Combat notes](issues/live-patrol-combat.md).
- **[Creature targeting](tools/client/docs/gameplay.md#target-a-spell)** — In F9, Direct
  and Play, cast Magic Missile at a wolf or Cure Light Wounds on the scout
  or yourself. The NWN1 profile controls prepared uses, damage and healing.
- **[Ground targeting](issues/fireball-ground-targeting.md)** — Fireball
  previews a 5 m circle clipped by walls, doors and solid placeables.
  The NWN1 profile checks which enemies are exposed at impact.
  Plot objects provide cover and take no damage.
- **[Linked effects](issues/persistent-effects.md)** — Mage Armor links
  four AC bonuses and its ending cue. One dispel removes them together.
  The rings fade after impact. An icon tracks the remaining duration
  and a flash marks the end of protection.
- **[Animated spell indicators](issues/functional-gameplay-ui.md#animated-spell-indicators) · Planned**
  — Let profiles and modules style each spell's preview. Keep the blast
  boundary steady and offer a static option with the same targeting cues.
- **Remaining rules work**
  - Turn-based, initiative-ordered scheduling mode alongside real-time ticks.
  - One non-NWN genre profile played end-to-end on its own policy.
  - Small NWN1 tail (`LevelDrain`, `Called Shot`, `Defensive Roll`).
- *Refs:* [nwn1-combat-blocked-subsystems.md](issues/nwn1-combat-blocked-subsystems.md),
  [server-ability-use-pipeline.md](issues/server-ability-use-pipeline.md)

#### Upcoming abilities

Each step should be playable in F9, Direct and Play. The profile sets the
rules. The Watch gives each step a small, repeatable test.

| Order | First playtest | What to verify |
| --- | --- | --- |
| 1. Spellbook | Prepare a spell | Browse known spells, prepare one and bind it to a chosen quickbar slot. Remaining casts stay in sync. |
| 2. Combat feats | Knockdown | Select an enemy, approach and attempt the feat. Show the outcome in the log and the target's reaction in the world. |

### Phase 6 — Multi-Player Co-op Sessions · `Early`
- **Done:** Session-to-actor binding, per-session command admission,
  multi-peer AOI replication, DM role sessions, and cross-area actor transfer.
- **Remaining:**
  - Tier 2 mutual authentication & stable Ed25519 identity.
  - Disconnected player-character policy (pause / AI / idle).
  - Multi-human turn coordination for turn-based modes.
  - Interactive multi-client play (blocked on Phase 4 client integration).
- *Ref:* [server-identity.md](issues/server-identity.md)

---

## Independent Tracks

### Gameplay audio

**Playable today.** Spell chants, gestures, projectiles, impacts and potion
sounds play through SDL. These cues have no spatial positioning yet.

1. **Spatial playback.** Pan sounds as the listener turns and reduce volume
   with distance. Follow moving sources such as missiles. Keep UI sounds
   independent of camera movement.
2. **World sounds.** Let authors place ambient loops and trigger sounds
   from scripts. Match weather, footsteps, weapon strikes and doors to the
   action on screen.
3. **Occlusion and mixing.** Muffle sources behind walls or closed doors.
   Give players separate volume controls for speech, effects, ambience
   and UI. Keep dialogue audible during a fight.

[Audio playtests and open decisions](issues/gameplay-audio.md)

### Area weather and water · `Done (Baseline)`

- **Weather** follows the server clock in live play. [Native tracks](lib/nw/render/docs/weather.md)
  and forecasts from imported areas drive clouds, lighting, wind and wet
  surfaces. The [scout encounter](tools/client/docs/playtests.md#replaying-the-scout-conversation)
  cycles through rain, snow and clearing skies in 26 seconds.
  [Local previews](tools/client/docs/editing.md#local-weather-commands) leave the area unchanged.
- **Water** reflects the sky and nearby banks. Wind drives waves and
  whitecaps. Rain adds ripples.
  [Shoreline foam](lib/nw/render/docs/weather.md#waves-and-shoreline)
  follows hulls and bridge piers. Raised decks no longer create foam below them.
- **The [liquid editor](tools/client/docs/editing.md#change-a-pool)** lets
  authors tint connected pools and choose from seven materials. Both lava
  styles light nearby surfaces when area lights are enabled.

Weather affects presentation only. [Exterior shelter](issues/weather-exposure.md),
snow accumulation and [water quality checks](issues/water-quality.md) for
areas with multiple water levels remain open.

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
