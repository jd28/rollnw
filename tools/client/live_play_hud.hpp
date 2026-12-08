#pragma once

#include "live_session.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nw::toolset {

struct LivePlayHudReplyRow {
    uint32_t reply_index = 0;
    std::string text;
    std::string speaker_tag;

    bool operator==(const LivePlayHudReplyRow&) const = default;
};

struct LivePlayHudJournalRow {
    std::string quest_tag;
    uint32_t entry_id = 0;
    uint32_t xp_awarded = 0;
    bool completed = false;

    bool operator==(const LivePlayHudJournalRow&) const = default;
};

struct LivePlayHudAreaRow {
    uint32_t area_slot = UINT32_MAX;
    std::string area_resref;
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
    size_t actor_count = 0;
    LiveSessionPhase session_phase = LiveSessionPhase::disconnected;
    bool resync_in_progress = false;
    bool paused = false;
    std::string status_badge;
    std::string diagnostic;

    // Conversation panel
    bool conversation_visible = false;
    uint64_t conversation_id = 0;
    std::string speaker_tag;
    std::string conversation_role_badge;
    bool can_select_reply = false;
    std::string entry_text;
    std::vector<LivePlayHudReplyRow> replies;

    // Journal panel (toggleable via J or HUD button)
    bool journal_open = false;
    std::vector<LivePlayHudJournalRow> journal_entries;

    // Minimal DM control bar (visible only when is_dm == true)
    bool is_dm = false;
    bool dm_areas_open = false;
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
    ObjectHandle selected_target = ObjectHandle{});

// Queues SimCommandKind::select_conversation_reply for the active conversation.
// Explicitly rejects when conversation is not visible, role is observer
// (!hud.can_select_reply), reply_index is not in hud.replies, or session is unbound.
bool select_live_play_hud_reply(LivePlaySession& session, const LivePlayHudState& hud,
    uint32_t reply_index);

// Queues SimCommandKind::abort_conversation for the active conversation.
// Explicitly rejects when conversation is not visible, role is observer, or
// session is unbound.
bool abort_live_play_hud_conversation(LivePlaySession& session, const LivePlayHudState& hud);

// Toggles the live-play journal drawer visibility and bumps hud.revision.
// Returns the updated journal_open state.
bool toggle_live_play_hud_journal(LivePlayHudState& hud) noexcept;

// Toggles the DM area-picker drawer visibility and bumps hud.revision.
// Rejects (keeps closed) when hud.is_dm is false.
bool toggle_live_play_hud_dm_areas(LivePlayHudState& hud) noexcept;

// Headless DM HUD actions. Each validates DM role and parameter bounds explicitly
// before queueing an authoritative RNSC command via LivePlaySession.
bool dm_jump_area_live_play_hud(LivePlaySession& session, uint32_t area_slot);
bool dm_toggle_pause_live_play_hud(LivePlaySession& session);
bool dm_possess_selected_live_play_hud(LivePlaySession& session, ObjectHandle target);
bool dm_unpossess_live_play_hud(LivePlaySession& session);
bool dm_set_vitals_live_play_hud(LivePlaySession& session, ObjectHandle target, int32_t hp_current);

} // namespace nw::toolset
