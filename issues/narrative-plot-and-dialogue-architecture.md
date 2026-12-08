# Native Narrative Architecture: Typed Plots, Structured Dialogue, and Branching Journals

Status: gated design spec (not permission to pull ahead of active Phase 4 live-play integration).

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

## 4. Sequencing (Gated Behind Phase 4)
1. **Now (Phase 4A–4D):** Ship live replicated play + client HUD + checkpoints over the Phase 3 baseline + `RNCV`/`RNJV` (already includes `SimConversationRole::controller | observer`).
2. **Follow-up Slice N1 (Co-op & Scoped Contracts):** Upgrade `ActiveConversation` to `participants[]` (`observe_conversations`), add `JournalScope` + multi-objective rows, and add optional choice annotation/check fields to `ConversationReplyView` / `RNCV v2`.
3. **Follow-up Slice N2 (Typed Plots & Flat `DialogueAsset`):** Add `[[plot(world|party)]]` Smalls attribute, flat `DialogueAsset` loader + `.dlg` importer + declarative Plot/Journal condition/mutation evaluator + visited-node tracking.
4. **Follow-up Slice N3 (Toolset Split Conversation Editor):** Docked outline + bottom declarative/inline-Smalls editor + one-click branch tester in `rollnw-client`.
