# Native Narrative Architecture: Typed Plots, Structured Dialogue, and Branching Journals

Phase 4 is complete. N1 adds opt-in observers, scoped objectives and annotated replies to existing conversations. N2 and N3 remain design proposals. The N1 contract below describes what a module can use today.

## 1. Framing
- **Problem:** Phase 3 delivered the Aurora-compatible runtime baseline (`nw::Dialog`, `nw::gameplay::ConversationSystem`, `nw::gameplay::JournalState`, `core.journal`, and lifecycle event dispatch). That runs imported `.dlg`/`.jrl` content, but 2002-era dialogue trees still force authors to scatter untyped string `LocalInt` plot flags across objects, write dozens of single-use condition/action scripts, hide failed/locked choices without UI context, track quests with a single monotonic integer, and treat conversations as strictly 1-on-1.
- **Goal:** Define one cohesive, multiplayer-first native narrative architecture built directly on Smalls and `rollnw-client`—zero second scripting language or VM—where real CRPG branching decisions, skill checks, co-op observation, and modern authoring/play UI are first-class.
- **Non-goals:** Do not build a custom Ink/Yarn prose language compiler or embed a second narrative VM; do not add speculative plugin abstractions. External Ink/Markdown importers can remain offline converters targeting the flat `DialogueAsset` IR if ever desired.

## 2. The Five Building Blocks

### 2.1 Typed Plot Schemas (`[[plot(world)]]`, `[[plot(party)]]`, `[[plot(actor)]]`)
- Story state is declared as **typed Smalls structs** (`bool`, `int`, `enum` fields) instead of untyped string local variables.
- Reuses `PropsetPoolManager` dirty-bit tracking, reflection, `smalls-lsp` completion/type-checking, toolset live inspection, and Phase 4D checkpoint persistence:
  - `[[plot(world)]]`: module-scoped singleton facts (`Module` handle).
  - `[[plot(party)]]`: co-op shared group facts (`PartyID` key; single-player has one default party).
  - `[[plot(actor)]]`: personal character flags, secret factions, companion approval (reuses `[[propset(Creature)]]`).
- Explicit out-of-range behavior: missing/uninitialized plots default-construct deterministically; unknown plot/field names fail at compile/load time rather than silently returning `0`.

### 2.2 Flat `DialogueAsset` IR (Zero Raw Pointers, 80/20 Logic)
- Canonical native format is a flat, versioned JSON/binary asset with dense indexed arrays (`nodes[]`, `edges[]`, `checks[]`) and stable string labels/UUIDs for localization (`TextRef` / `LocString`), speaker tags, audio, and animation cues.
- Legacy NWN `.dlg` imports directly into the exact same flat runtime IR.
- **Built-in visited/once-only tracking:** Edges declare `once_per_conversation`, `once_per_scope`, or `repeatable`, so lore/info questions automatically dim or hide after being asked without manual flags.
- **80/20 condition & mutation model:**
  - **Common 80% (zero code):** Declarative condition rows (`and`/`or`/`not` predicates over typed Plot fields and Journal objectives/outcomes) and declarative mutation rows (set Plot field, advance/complete/fail Journal objective), validated against the compiled schema at load/authoring time.
  - **Complex 20% (inline Smalls):** Nodes and edges may carry an **inline Smalls snippet** compiled directly into the dialogue's companion Smalls module—no 50 tiny external script files (`c_has_key_01`).

### 2.3 Check-Annotated Branching Choices (`ConversationReplyView`)
- Every visible choice row carries structured UI metadata:
  - **Visibility policy:** `hide_if_failed` vs `show_locked` (displayed dimmed with explicit reason/tag, e.g. `[Missing Key]`, `[Persuasion 14]`).
  - **Choice tags:** Optional display badges (`[Persuasion]`, `[Elf]`, `[Attack]`, `[Visited]`).
  - **Active checks:** Choosing a check edge invokes the selected profile's rule/roll hook and deterministically branches to `pass_node` or `fail_node` (with explicit retry policy: `white_check` retryable vs `red_check` one-shot).
  - **Passive checks / interjections:** Evaluated automatically on node entry (e.g., companion or stat interjection when `Perception >= 12`), inserting an interjection node before continuing.

### 2.4 Multi-Participant Co-op Conversations
- **Never singleplayer-only:** Each `ActiveConversation` owns a flat `participants` list of `{ ObjectHandle actor, ConversationRole role }` (`controller` vs `observer`, plus `private_conversation` flag).
- **Observers** receive live `RNCV` `SimConversationSnapshot` updates (current speaker, text, animation/audio cues, visible choices, and selected reply feedback) without reply authority unless promoted or governed by a future co-op voting policy.
- **Mid-conversation join & graceful leave:** Players clicking an NPC already in dialogue (or party members in range) subscribe as `observer` at the current turn; if an observer walks away, dies, or disconnects, only that observer leaves while the conversation continues. If the `controller` leaves/dies, policy is explicit (abort by default).

### 2.5 Multi-Objective Branching Journals
- Extends `nw::gameplay::JournalState` with explicit scope (`{ JournalScope::world | party | actor, uint64_t scope_id }`).
- Native quests support **parallel sub-objectives** (required and optional), progress counters, and explicit outcomes (`active`, `completed`, `failed`, `abandoned`).
- Legacy NWN `.jrl` imports cleanly as a single-track quest (one active monotonic stage, `end != 0` maps to `completed`).

## 3. Authoring & In-Game UI Targets
- **Toolset authoring (`rollnw-client`):** Split pane—keyboard-navigable dialogue outline/tree (or graph overview) on top, docked bottom inspector for the selected node/edge with autocompleted Plot/Journal/Check rows, an **inline Smalls editor** with `smalls-lsp` diagnostics, and a one-click **"Test from here"** runner over the live `ConversationSystem` with editable mock plot flags.
- **In-game conversation HUD (Phase 4C+):** Consumes `SimConversationSnapshot` (`RNCV`) directly—transcript scrollback, speaker portrait/tag, dimmed visited lore choices, clear `[Tag]` / check / locked badges, and co-op "Observing" indicator.

## 4. Sequencing
1. **Phase 4A–4D** delivered server replication, the live client HUD, and checkpoints.
2. **N1** adds co-op listening, scoped journal objectives, and reply metadata. See the contract below.
3. **Follow-up Slice N2 (Typed Plots & Flat `DialogueAsset`):** Add `[[plot(world|party)]]` Smalls attribute, flat `DialogueAsset` loader + `.dlg` importer + declarative Plot/Journal condition/mutation evaluator + visited-node tracking.
4. **Follow-up Slice N3 (Toolset Split Conversation Editor):** Docked outline + bottom declarative/inline-Smalls editor + one-click branch tester in `rollnw-client`.

## N1 runtime and wire contract

The server owns active turns and journal rows for one simulation. A turn keeps the original listener as its sole controller and a dense list of observers. Each actor can participate in one conversation at a time. Click an occupied NPC within six metres to join. The server checks life, placement, area, range and privacy. Joining and resynchronizing reuse the controller's visible edges without running predicates or actions again. Leaving, walking away, death or disconnect removes an observer independently. Losing the controller or speaker ends the conversation. Active turns and subscriptions are transient.

### Walking up to a speaker

Clicking a distant speaker starts a server route. The player stops and turns to speak within 2.25 metres, matching the default door and placeable range. Joining a public conversation uses the six-metre listening radius. The server retains one pending command per session during the walk. Each tick it rechecks the speaker and range, requesting a new route if the speaker has moved more than half a metre horizontally from the destination. Superseding input, lost control, death, an invalid target or failed navigation cancels the request. Greetings, scripts and journal effects wait until arrival.

On a successful greeting, an idle NPC turns once toward the controller. A moving speaker or one controlled by another player keeps its own facing. Observers can turn toward the speaker without redirecting the conversation. Staging uses replicated yaw and normal pose interpolation. Camera position and zoom stay under player control.

### Existing dialog authoring

Use condition parameters on the indicated DLG edge. These keys work in the JSON representation and the in-memory Dialog builder.

| Edge | Parameter | Behavior |
| --- | --- | --- |
| Selected start | `rollnw.private` | A value of 1 closes the whole conversation to observers. |
| Reply | `rollnw.tag` | A short label such as Scout or Lore. |
| Reply | `rollnw.check` | A display label such as Insight 12. The author supplies the condition script. |
| Reply | `rollnw.locked` | A nonempty reason keeps an unavailable choice visible and disabled. Omit it to keep hiding failed choices. |

Availability is fixed when a turn opens. Reopening a turn reevaluates conditions. The server rejects locked choices before running their actions. Active rolls, retry policies and passive interjections remain future work.

### Scoped journal objectives

`core.journal.set_objective(actor, quest, name, scope, progress, target, outcome, optional)` writes absolute progress. Scope 0 belongs to the actor, 1 to their party, and 2 to this world. A host without a roster uses party 1. The host can supply explicit party IDs, with 0 meaning ungrouped. Legacy stages continue to use the original catalog and XP path.

The key is scope, owner, quest and objective name. Both names must contain 1–128 bytes. Target is 1 through INT32_MAX. Progress runs from zero through target. Outcomes are 0 active, 1 completed, 2 failed and 3 abandoned. Completion requires reaching the target. Progress cannot regress and terminal results cannot change. Repeating an identical write succeeds without dirtying the journal. Invalid writes return false. `objective_progress(actor, quest, name, scope)` returns -1 for absent objectives. An objective never awards XP by itself.

### Transport and lifetime

* RNSC retains the existing commands. Talking to a busy NPC requests observation. Abort with param0 equal to 1 detaches the requesting observer only.
* RNCV v2 uses the former reserved u16 for the controller's confirmed choice on the previous turn, one-based with zero for none. Both controller and observers receive it. Each reply adds three u16-length-prefixed labels in tag, check, lock-reason order. Labels are bounded to 128 bytes each. The server limits output to 64 replies and 60 KiB. Clients resolve the previous choice from the previous turn of the same conversation.
* RNJV v2 and RNLC v2 share a suffix per journal row. A zero u8 name length denotes a legacy stage. Otherwise the name bytes precede u8 scope, u8 outcome, u8 optional, u64 party, u32 progress and u32 target, all integers little endian. Only party rows carry a nonzero party ID. Shared rows have no actor identity in checkpoints. Personal rows use existing authored actor remapping. Live checkpoints exclude transient player avatars and their personal state.
* Plain messages and checkpoints still emit v1. Readers accept both versions and reject unknown versions, invalid bounds, malformed rows and trailing bytes before publishing output. Extended content requires updated peers. The journal HUD receives up to 256 visible entries within 60 KiB, ordered by quest, scope and objective.
* Gameplay takes spans of requests and matching output spans. Mismatched sizes fail before mutation. Active turns retain the immutable Dialog asset because legacy edges and localization live there. New turn state uses indices and handles. The owner thread traverses participants each tick and copies turn data on changes. The checkpoint writer receives owned rows without live references. The HUD compares projected rows before replacing them.

### Conversation history

Each live client retains up to 48 nonempty lines in receipt order for the current actor. The client resolves a confirmed index against the preceding visible choices from the same world, conversation, speaker, listener and role. Without a matching choice it records only the incoming speech. This includes terminal lines. No other player's past turns are sent on join. Duplicate snapshots and unchanged resyncs add no lines. A session reset or change of character clears the history.

**H** opens a snapshot of those lines at the most recent one and suspends local reply selection. Further turns can arrive while reading. **Escape** closes the history first. At the existing wire limits the FIFO holds at most 48 × (8192 + 128) bytes of text before string and container overhead. An open reader adds one bounded copy plus the layout below. The log stays local and outside checkpoints.

### Text layout in the live client

The client walks the ordered rows on a changed turn, escaping plain UTF-8 for RmlUi and preserving the server's reply indices. Unrelated HUD updates keep the current turn and scroll position. A new turn opens at the top. The server resolves dialogue conditions and text. It uses the talk table, then the requested language, English, and finally the first nonempty authored variant in language ID order. A single translated variant can therefore stand on its own.

ASCII uses the bundled font path. With PangoCairo, each non-ASCII paragraph gets one RmlUi element that owns the shaped lines for its current width and font size. Invalid UTF-8 displays a replacement character. RmlUi calls layout and render once per element and owns the element lifetime. Its texture callback needs the live layout and is released before the layout. Width is bounded at 4096 pixels and font size at 1–128 pixels. The renderer uploads visible slices of at most 512 rows, four bytes per pixel, and retains visited slices until relayout or element destruction. Tint changes reuse these textures. Names, annotations and replies wrap independently. One scroll region keeps the entire turn reachable.

The distribution still needs a font coverage and PangoCairo packaging decision for each supported client platform. Per-player language preferences, translated interface labels and mirroring the rest of the interface remain open.

### Evidence and open questions

`GameplayNarrative.ScoutAtTheGate` writes a [replayable project](../tools/client/docs/playtests.md#replaying-the-scout-conversation). The gameplay, loopback, codec, HUD and checkpoint suites exercise the same contracts. Later work needs to settle party membership across reconnects, profile-driven check resolution and how the native editor represents choice annotations.
