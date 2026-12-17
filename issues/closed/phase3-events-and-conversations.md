# Phase 3: Lifecycle Event Dispatcher, Journal Runtime, and Conversation Engine

> **Closed 2026-12-16.** The Phase 3 baseline passed all 29 CTest targets. The narrative design retains the separate plot, co-op and authoring work. See the [narrative plan](../narrative-plot-and-dialogue-architecture.md).

## Original record

Status: baseline complete (verified on `phase3-events-dialog`). Tier 2 subsystem design.

## 1. Framing
- **Problem:** `SimRuntime` already runs a 60 Hz clock, gas-bounded Smalls script dispatch (`dispatch_sim_scripts`), staggered creature/area/trigger heartbeats, and trigger enter/exit. Missing are:
  1. The rest of the **lifecycle event dispatcher** across module, area, creature, door, and placeable transitions (profile-isolated, zero `nwn1` coupling in core/gameplay/server).
  2. A **journal runtime** and **conversation engine** over `Dialog` and `Journal` formats — owned as normal game logic in `nw-gameplay` (`lib/nw/gameplay/`), not trapped behind server-only `Sim*` abstractions.
- **Why worth solving:** Turns "loaded a module and ran combat" into "played a module" — NPCs converse, quests advance, and module/area/object hooks fire on real gameplay transitions in Smalls for any profile.
- **Limit / non-goals:** No NWScript VM or nwsync compatibility; no client dialogue/journal UI widgets yet (Phase 4); no speculative pub-sub bus or plugin framework.
- **Plan B:** Keep `ConversationSystem` and `JournalState` as standalone batch-first systems in `nw-gameplay` so single-player harnesses, tests, and `rollnw-server` all drive the same game logic; server transport only adds thin `SimCommandKind` / `SimEventKind` conversation rows (RNSC/RNSE v1) without coupling rich text serialization until Phase 4.

## 2. Observed Real Data & Platform
- **Platform:** Single-process owner-thread 60 Hz tick loop (`16.67 ms` frame budget, `<= 12 ms` p99 target), Smalls VM with per-call (`50,000`) and per-tick (`500,000`) gas caps, incremental GC (`0.5 ms` budget).
- **Inputs:**
  - Native `Module::scripts` (18 `Resref` slots) and `Area::scripts` (4 `Resref` slots) on native objects.
  - Profile-owned object script & `conversation` `Resref` fields on propsets (`CreatureDescriptor`, `DoorState`, `PlaceableState`, `TriggerState`, `EncounterState`).
  - `Dialog` (`lib/nw/formats/Dialog.hpp`): GFF + JSON load/save, `starts`, `entries`, `replies`, `DialogPtr` (`script_appears`, `condition_params`), `DialogNode` (`text`, `speaker`, `quest`, `quest_entry`, `script_action`, `action_params`, `sound`, `animation`, `delay`), `script_end`, `script_abort`.
  - `Journal` (`lib/nw/formats/Journal.hpp`): GFF-only today, with an existing indexing bug (`cat["EntryList"][i]` instead of `[j]` in `Journal.cpp:23`) and no JSON serialization.
- **Common case:** Most objects have empty script slots; quiet ticks fire 0–2 lifecycle events (heartbeats are already `O(N / 360)` strided). Conversations have 0–a few concurrent active sessions and 1–8 visible replies per turn.
- **Out-of-range & error behavior:**
  - Missing scripts/modules record `SimScriptStatus::missing` without crashing.
  - Gas exhaustion / VM errors log and fail only that single invocation.
  - Invalid/stale handles, dead speakers/listeners, out-of-range reply indices, missing `Dialog` assets, and malformed `Dialog`/`Journal` indices reject explicitly with typed status codes; never dereference unvalidated indices or raw pointers across boundaries.

## 3. Cost & Hot-Path Characteristics
- **Propset script-slot lookup:** Resolved **once at profile startup** in `nw::smalls::Runtime` (cached `TypeID` + field byte offset table per `ObjectScriptSlot`). Runtime batch read is linear over requested handles with `O(1)` propset offset copy, zero string lookups, zero heap allocations.
- **Event queue:** Flat `std::vector` per tick, drained once in stage S6b through `dispatch_sim_scripts`. Zero extra work on ticks with no transitions.
- **Conversation & Journal state:** Dense flat vectors indexed by actor/session (`uint32_t` node indices, `uint32_t` category/entry indices). No raw `DialogNode*` escapes `ConversationSystem`. Pointer access into loaded `Dialog` trees is strictly internal to `ConversationSystem` because `Dialog` stores `Vector<DialogNode*>` / `Vector<DialogPtr*>` on disk parse; external views copy flat owned rows.

## 4. Simplification Pass
1. **Do it only once:** Cache all profile object script-slot propset `TypeID` + `Resref` field offsets once during `Runtime::start()`, extending the existing `creature_heartbeat_propset` / `trigger_scripts_propset` mechanism.
2. **Avoid re-entrant VM calls:** Queue lifecycle transitions into a flat batch and drain them in deterministic tick order under the existing per-tick gas cap.
3. **Reuse existing gameplay/server boundaries:** Put `JournalState` and `ConversationSystem` in `nw-gameplay` (`lib/nw/gameplay/`); `SimRuntime` owns instances and routes commands/events rather than inventing parallel `Sim*` game rules.
4. **Scoped read-only script params:** Pass `DialogPtr::condition_params` / `DialogNode::action_params` via a tiny RAII stack-scoped span on `Runtime` exposed as `core.object.get_script_param(key: string): string` (zero heap allocation per call, automatic cleanup on return/error).

## 5. Transform Contracts
- **Slice 3A — Lifecycle Event Dispatch:**
  - `nw::smalls::ObjectScriptSlot` enum + `Runtime::profile_object_scripts(ObjectScriptSlot, span<const ObjectHandle>, span<Resref>)` (batch, singular is count=1).
  - Profile declares optional propset schema names once at startup (`creature_scripts_propset`, `door_scripts_propset`, `placeable_scripts_propset`, `trigger_scripts_propset`; fallback to `creature_heartbeat_propset` / `door_state_propset` for backward compatibility).
  - `SimRuntime` records `module_handle`, wires `Module` (`on_load`, `on_heartbeat`, `on_client_enter`, `on_client_leave`, `on_player_death`, `on_player_equip`, `on_player_uneqiup`, `on_item_acquire`, `on_item_unaquire`), `Area` (`on_enter`, `on_exit`, `on_heartbeat`), `Creature` (`on_spawn`, `on_attacked`, `on_damaged`, `on_death`, `on_conversation`, `on_heartbeat`), `Door` (`on_open`, `on_closed`, `on_damaged`, `on_death`), `Placeable` (`on_used`, `on_open`, `on_closed`, `on_damaged`, `on_death`), and `enqueue_sim_events` (`on_user_defined` / custom).
- **Slice 3B — Journal & Conversation Engine (`nw-gameplay` + `nw-server` wiring):**
  - `nw::Journal`: fix `EntryList[j]` bug, add default ctor, `valid()`, and JSON serialize/deserialize.
  - `nw::gameplay::JournalState`: flat per-actor quest state table (`add_journal_entries`, `remove_journal_entries`, `query_journal_entries`) + Smalls native bindings in `core.journal`.
  - `nw::gameplay::ConversationSystem`: flat active conversation sessions keyed by listener `ObjectHandle` (`start_conversations`, `select_conversation_replies`, `abort_conversations`, `prune_conversations`, `query_conversation_views`). Evaluates `script_appears` (bool return + `condition_params`), runs `script_action` (`action_params`), applies `quest`/`quest_entry` to `JournalState`, runs `script_end`/`script_abort`.
  - `sim_protocol`: add `SimCommandKind::start_conversation`, `select_conversation_reply`, `abort_conversation` and `SimEventKind::conversation_started`, `conversation_advanced`, `conversation_ended`, `journal_updated`.

## 6. Done Criteria & Verification
- [x] Both NWN1 (`rollnw_test`: `JournalFormat`, `GameplayJournal`, `GameplayConversation`, `ServerLifecycleAndConversation`) and a synthetic non-NWN1 profile with zero NWN assets (`nw_core_isolation_test`: `LifecycleEventsJournalAndConversationsRunWithoutNwn1`) pass end-to-end tests covering lifecycle hooks, journal catalog/progression, `core.journal`, `core.object.get_script_param`, and multi-branch conversations (conditions, params, actions, quest journal updates, end/abort, death/disconnect pruning).
- [x] `nm -C build/tests/nw_core_isolation_test build/lib/nw/libnw-core.a build/lib/nw/gameplay/libnw-gameplay.a | rg 'nwn1::'` confirms **zero** `nwn1::` symbols.
- [x] `server_profile_display_boundary` guards all new `lib/nw/gameplay/*` and `lib/nw/smalls/native/core_journal.cpp` files.
- [x] `cmake --build --preset default` (Linux GCC Release, zero warnings in modified/added files) + `ctest --preset default -j4`: **29/29 passed (`100%`)**.
- [x] `./scripts/ci/preflight.sh --static-only`: all checks passed.
- **Unverified locally:** Windows MSVC and macOS AppleClang CI builds (branch not yet pushed).

## 7. Open Follow-ups (State-of-the-Art Narrative / Plot / Journal)
Explicitly deferred beyond this compatibility/runtime baseline so they can be designed against real authoring needs:
1. Typed **Plot / World-Fact database** (schema-declared booleans, enums, counters, actor/party tags with checkpoint persistence & live inspection, replacing ad-hoc local-int keys).
2. **Annotated & check-aware reply metadata** on `ConversationReplyView` (choice tags like `[Persuasion]`, locked-but-visible choices, active/passive skill checks, companion interjections).
3. **Multi-objective, branching journals** (parallel sub-objectives, optional goals, `completed`/`failed`/`abandoned` outcomes, party-shared vs per-actor tracking).
4. **Co-op conversation observers/voting** (Phase 6 integration) and **ergonomic native authoring** (git-diffable text DSL / flat compiled graph + ambient fact-query bark matcher).
