#pragma once

#include "../formats/Journal.hpp"
#include "../objects/ObjectHandle.hpp"
#include "../smalls/runtime.hpp"
#include "journal_types.hpp"

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw::gameplay {

enum class JournalStatus : uint8_t {
    ok = 0,
    unchanged = 1,
    invalid_input = 2,
    unknown_quest = 3,
    unknown_entry = 4,
    not_found = 5,
};

struct JournalUpdateRequest {
    ObjectHandle actor{};
    std::string_view quest_tag;
    uint32_t entry_id = 0;
    bool allow_override_higher = false;
    bool allow_uncataloged = false;
};

struct JournalUpdateResult {
    JournalStatus status = JournalStatus::invalid_input;
    uint32_t previous_entry_id = 0;
    uint32_t current_entry_id = 0;
    uint32_t xp_awarded = 0;
    bool completed = false;
    bool newly_completed = false;
};

struct JournalObjectiveUpdate {
    ObjectHandle actor{};
    std::string_view quest_tag;
    JournalObjective objective;
};

struct JournalRemoveRequest {
    ObjectHandle actor{};
    std::string_view quest_tag;
};

struct JournalQueryRequest {
    ObjectHandle actor{};
    std::string_view quest_tag;
};

// Owned flat snapshot row for one actor's quest progress.
struct JournalEntryView {
    ObjectHandle actor{};
    std::string quest_tag;
    uint32_t entry_id = 0;
    uint32_t xp_awarded = 0;
    uint64_t updated_tick = 0;
    uint32_t category_index = UINT32_MAX;
    bool present = false;
    bool completed = false;
    JournalObjective objective;
};

struct ActorJournalRow {
    ObjectHandle actor{};
    std::string quest_tag;
    uint32_t category_index = UINT32_MAX;
    uint32_t entry_id = 0;
    uint32_t xp_awarded = 0;
    uint64_t updated_tick = 0;
    bool completed = false;
    JournalObjective objective;
};

// Flat authoritative journal catalog + per-actor quest state table.
// Dense rows avoid pointer-chasing and require no external VM/server ownership.
struct JournalState {
    nw::Journal catalog;
    bool has_catalog = false;
    absl::flat_hash_map<std::string, uint32_t> category_by_tag;
    std::vector<ActorJournalRow> rows;
    absl::flat_hash_set<uint64_t> dirty_actors;
    bool shared_dirty = false;
    // Hosts without a roster use party 1. Explicit party 0 means ungrouped.
    absl::flat_hash_map<uint64_t, uint64_t> parties;

    uint64_t party_for(ObjectHandle actor) const
    {
        const auto found = parties.find(actor.to_ull());
        return found == parties.end() ? 1 : found->second;
    }

    void clear() noexcept
    {
        catalog = nw::Journal{};
        has_catalog = false;
        category_by_tag.clear();
        rows.clear();
        dirty_actors.clear();
        shared_dirty = false;
        parties.clear();
    }
};

// Replaces the loaded journal catalog and rebuilds the tag->category_index lookup.
void set_journal_catalog(JournalState& state, nw::Journal catalog);

// Batch transform: applies quest entry updates for one or more actors.
// When state.has_catalog is true (and !allow_uncataloged), validates quest_tag
// and entry_id against state.catalog and resolves completion/XP automatically.
// Does not regress entry_id unless allow_override_higher is true.
bool update_journal_entries(JournalState& state,
    std::span<const JournalUpdateRequest> requests,
    uint64_t current_tick,
    std::span<JournalUpdateResult> out_results);

// Absolute progress, keyed by scope, owner, quest and objective. Terminal
// rows are final. Invalid updates do not affect adjacent requests.
bool update_journal_objectives(JournalState& state, std::span<const JournalObjectiveUpdate> requests,
    uint64_t tick, std::span<JournalStatus> results);

// Batch transform: removes quest progress rows matching (actor, quest_tag).
bool remove_journal_entries(JournalState& state,
    std::span<const JournalRemoveRequest> requests,
    std::span<JournalStatus> out_status);

// Batch transform: queries current quest progress rows for (actor, quest_tag).
bool query_journal_entries(const JournalState& state,
    std::span<const JournalQueryRequest> requests,
    std::span<JournalEntryView> out_views);

// Copies all active journal rows for one actor into out_entries.
void collect_actor_journal(const JournalState& state,
    ObjectHandle actor,
    std::vector<JournalEntryView>& out_entries);

// Removes all journal rows belonging to a despawned/disconnected actor.
size_t clear_actor_journal(JournalState& state, ObjectHandle actor) noexcept;

// Drains all actors whose journal rows changed since the last drain.
size_t drain_dirty_journal_actors(JournalState& state, std::vector<ObjectHandle>& out_actors);

// RAII scope binding a JournalState to Runtime's core.journal native hooks.
struct ScopedJournalRuntimeBinding {
    nw::smalls::Runtime& runtime;

    ScopedJournalRuntimeBinding(nw::smalls::Runtime& rt, JournalState* state, uint64_t tick = 0) noexcept;
    ~ScopedJournalRuntimeBinding() noexcept;
    ScopedJournalRuntimeBinding(const ScopedJournalRuntimeBinding&) = delete;
    ScopedJournalRuntimeBinding& operator=(const ScopedJournalRuntimeBinding&) = delete;

private:
    struct Context {
        JournalState* state = nullptr;
        uint64_t tick = 0;
    };
    Context ctx_;
    nw::smalls::JournalScriptHooks prev_hooks_{};
    bool bound_ = false;
};

} // namespace nw::gameplay
