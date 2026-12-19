#pragma once

#include "../formats/Dialog.hpp"
#include "../objects/ObjectHandle.hpp"
#include "../resources/assets.hpp"
#include "events.hpp"
#include "journal.hpp"

#include <absl/container/flat_hash_map.h>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw::gameplay {

constexpr uint64_t default_conversation_script_gas_limit = 50'000;
constexpr float conversation_observer_range = 6.0f;

enum class ConversationStatus : uint8_t {
    active = 0,
    ended = 1,
    aborted = 2,
    invalid_input = 3,
    already_in_conversation = 4,
    not_in_conversation = 5,
    missing_dialog = 6,
    no_valid_entry = 7,
    invalid_reply = 8,
    speaker_unavailable = 9,
};

// Immutable per turn. The original edge is the authority for actions.
struct ConversationChoice {
    uint32_t edge = 0;
    bool locked = false;
};

struct ConversationReplyView {
    uint32_t reply_index = 0; // Index to pass to select_conversation_replies
    uint32_t node_index = UINT32_MAX;
    std::string tag;
    std::string check;
    std::string locked_reason;
    std::string text;
    std::string speaker_tag;
    Resref sound{};
    DialogAnimation animation = DialogAnimation::default_;
};

// Flat owned snapshot of a conversation turn; no raw DialogNode* escapes.
struct ConversationView {
    ConversationStatus status = ConversationStatus::not_in_conversation;
    uint64_t conversation_id = 0;
    ObjectHandle listener{};
    ObjectHandle speaker{};
    Resref dialog_resref{};
    uint32_t entry_node_index = UINT32_MAX;
    std::string entry_text;
    std::string speaker_tag;
    Resref sound{};
    DialogAnimation animation = DialogAnimation::default_;
    uint32_t delay = 0;
    std::vector<ConversationReplyView> replies;
    bool observing = false;
};

struct ConversationStartRequest {
    ObjectHandle listener{};
    ObjectHandle speaker{};
    Resref dialog_override{}; // If empty, resolves speaker's profile conversation ResRef.
    LanguageID language = LanguageID::english;
};

struct ConversationReplyRequest {
    ObjectHandle listener{};
    uint32_t reply_index = 0;
    LanguageID language = LanguageID::english;
};

struct ActiveConversation {
    uint64_t conversation_id = 0;
    ObjectHandle listener{};
    ObjectHandle speaker{};
    Resref dialog_resref{};
    std::shared_ptr<const nw::Dialog> dialog;
    uint32_t current_entry_index = UINT32_MAX;
    std::vector<ConversationChoice> choices;
    // The listener above is the sole controller. Observers have no reply authority.
    std::vector<ObjectHandle> observers;
    bool private_conversation = false;
    uint64_t started_tick = 0;
};

struct ConversationExit {
    uint64_t conversation_id = 0;
    ObjectHandle actor{};
    ObjectHandle speaker{};
    bool observing = false;
};

struct ConversationJournalEvent {
    ObjectHandle actor{};
    std::string quest_tag;
    uint32_t entry_id = 0;
    uint32_t xp_awarded = 0;
    bool completed = false;
};

// Authoritative gameplay conversation engine.
// Manages cached Dialog assets and dense active conversation sessions keyed by
// listener ObjectHandle. Internal traversal of nw::Dialog pointer trees stays
// encapsulated here; callers observe only copied ConversationView rows and
// dense indices.
struct ConversationSystem {
    absl::flat_hash_map<std::string, std::shared_ptr<const nw::Dialog>> dialog_cache;
    std::vector<ActiveConversation> active;
    uint64_t next_conversation_id = 1;
    uint64_t script_gas_limit = default_conversation_script_gas_limit;
    std::string default_script_entrypoint = "main";

    void clear() noexcept
    {
        active.clear();
        dialog_cache.clear();
        next_conversation_id = 1;
    }
};

// Registers a pre-built or profile-supplied Dialog in the asset cache without
// requiring GFF or disk resources.
bool register_conversation_dialog(ConversationSystem& system,
    Resref resref,
    std::shared_ptr<const nw::Dialog> dialog);

// Batch transform: starts conversations for one or more (listener, speaker) pairs.
// Evaluates starts[] condition scripts (with condition_params), runs entry
// script_action (with action_params), applies quest journal updates, filters
// visible replies, and emits owned ConversationView rows.
// Single-node dialogs with zero visible replies run script_end and return ended.
bool start_conversations(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::span<const ConversationStartRequest> requests,
    std::span<ConversationView> out_views,
    std::vector<ConversationJournalEvent>* out_journal_events = nullptr);

// Batch transform: advances active conversations by selecting one visible reply.
// Runs reply script_action + quest update, evaluates next entry conditions,
// advances to the next entry (running its action/quest/reply filter) or ends
// cleanly (running dialog->script_end).
bool select_conversation_replies(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::span<const ConversationReplyRequest> requests,
    std::span<ConversationView> out_views,
    std::vector<ConversationJournalEvent>* out_journal_events = nullptr);

// Joins an existing public turn without firing scripts or granting reply authority.
bool observe_conversations(ConversationSystem& system,
    std::span<const ConversationStartRequest> requests, std::span<ConversationView> out_views);

// Batch transform: aborts active conversations for the specified listeners,
// running dialog->script_abort for each active session.
bool abort_conversations(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::span<const ObjectHandle> listeners,
    std::span<ConversationStatus> out_status,
    std::vector<ConversationExit>* exits = nullptr);

// Scans active conversations and automatically aborts any whose listener or
// speaker is stale/destroyed, dead (hp_current <= 0), or in different areas.
// Walk-away observers leave independently. Returns the number of conversations ended.
// A departing actor (transfer/disconnect) also leaves any controller or observer role.
size_t prune_conversations(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::vector<ConversationExit>* exits = nullptr, ObjectHandle departing = ObjectHandle{});

// Batch transform: builds read-only ConversationView snapshots for requested listeners.
bool query_conversation_views(const ConversationSystem& system,
    std::span<const ObjectHandle> listeners,
    LanguageID language,
    std::span<ConversationView> out_views);

} // namespace nw::gameplay
