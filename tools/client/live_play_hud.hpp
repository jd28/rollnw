#pragma once

#include "live_session.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nw::toolset {

using LivePlayHudReplyRow = server::SimConversationReplyRow;
using LivePlayHudJournalRow = server::SimJournalEntryRow;

// Projected per frame, independently of the persistent HUD revision.
struct LiveDamageNumber {
    glm::vec2 pixel{}; // Relative to the live viewport, origin at top left.
    float progress = 0.0f;
    int32_t amount = 0;
    bool incoming = false;
    bool critical = false;
};

struct LivePlayHudAreaRow {
    uint32_t area_slot = UINT32_MAX;
    std::string area_resref;
    std::string area_name;
    uint32_t area_document_id = 0;
    bool is_current = false;

    bool operator==(const LivePlayHudAreaRow&) const = default;
};

// Pure headless presentation snapshot for the single active live-play HUD.
// Zero RmlUi, SDL, or GPU dependencies; DOM sync reads this flat snapshot only
// when revision advances.
struct LivePlayHudState {
    // Top status & vitals bar
    std::string area_resref;
    int32_t hp_current = 0;
    int32_t hp_max = 0;
    bool has_vitals = false;
    bool defeated = false;
    bool show_respawn = false;
    LiveRespawnState respawn = LiveRespawnState::ready;
    std::array<server::SimEventRow, 3> outcomes{};
    ObjectHandle controlled_actor{};
    int32_t opponent_hp = 0;
    int32_t opponent_max = 0;
    size_t actor_count = 0;
    LiveSessionPhase session_phase = LiveSessionPhase::disconnected;
    bool loading = false;
    bool resync_in_progress = false;
    bool paused = false;
    std::string status_badge;
    std::string diagnostic;

    // Conversation panel
    bool conversation_visible = false;
    uint64_t conversation_id = 0;
    uint64_t conversation_revision = 0;
    std::string speaker_tag;
    std::string conversation_role_badge;
    bool can_select_reply = false;
    std::string entry_text;
    std::string observed_reply;
    std::vector<LivePlayHudReplyRow> replies;

    // A frozen copy while reading. New lines never move the page under the reader.
    std::vector<LiveDialogueLine> history;
    ObjectHandle history_actor{};

    // Journal panel (toggleable via J or HUD button)
    bool journal_open = false;
    std::vector<LivePlayHudJournalRow> journal_entries;

    // Minimal DM control bar (visible only when is_dm == true)
    bool is_dm = false;
    bool possessing = false;
    uint32_t current_area_slot = UINT32_MAX;
    std::vector<LivePlayHudAreaRow> dm_areas;
    uint64_t dm_areas_revision = 0;
    ObjectHandle selected_target{};
    std::string selected_target_label;

    uint64_t revision = 0;
};

// Synchronizes the single live-play HUD snapshot from authoritative replicated
// LivePlaySession state. Returns true and bumps hud.revision if any displayed
// field changed. Singleton exception: one local window displays one HUD.
bool sync_live_play_hud_state(const LivePlaySession& session, LivePlayHudState& hud,
    ObjectHandle selected_target = ObjectHandle{}, std::string_view startup_progress = {});

// Queues SimCommandKind::select_conversation_reply for the active conversation.
// Explicitly rejects when conversation is not visible, role is observer
// (!hud.can_select_reply), reply_index is not in hud.replies, or session is unbound.
bool select_live_play_hud_reply(LivePlaySession& session, const LivePlayHudState& hud,
    uint32_t reply_index);

// Controllers abort. Observers detach only themselves, without running scripts.
bool leave_live_play_hud_conversation(LivePlaySession& session, const LivePlayHudState& hud);

bool toggle_live_play_hud_history(const LivePlaySession& session, LivePlayHudState& hud);

// Toggles the live-play journal drawer visibility and bumps hud.revision.
// Returns the updated journal_open state.
bool toggle_live_play_hud_journal(LivePlayHudState& hud) noexcept;

// Headless DM HUD actions. Each validates DM role and parameter bounds explicitly
// before queueing an authoritative RNSC command via LivePlaySession.
bool dm_jump_area_live_play_hud(LivePlaySession& session, uint32_t area_slot);
bool dm_toggle_pause_live_play_hud(LivePlaySession& session);
bool dm_possess_selected_live_play_hud(LivePlaySession& session, ObjectHandle target);
bool dm_unpossess_live_play_hud(LivePlaySession& session);
bool dm_set_vitals_live_play_hud(LivePlaySession& session, ObjectHandle target, int32_t hp_current);

} // namespace nw::toolset
