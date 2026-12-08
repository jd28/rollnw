#include "live_play_hud.hpp"

#include <nw/gameplay/conversation.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <utility>

namespace nw::toolset {
namespace {

std::string build_status_badge(const LivePlaySession& session)
{
    switch (session.phase) {
    case LiveSessionPhase::failed:
        return "Disconnected (Error)";
    case LiveSessionPhase::disconnected:
        return "Disconnected";
    case LiveSessionPhase::connecting:
        return "Connecting...";
    case LiveSessionPhase::dependencies:
        return "Loading...";
    case LiveSessionPhase::ready:
        if (session.resync_in_progress) {
            return "Resyncing...";
        }
        if (session.paused) {
            return "Paused";
        }
        if (!session.area_view.has_value()) {
            return "Loading Area...";
        }
        return "Connected";
    }
    return "Disconnected";
}

} // namespace

bool sync_live_play_hud_state(const LivePlaySession& session, LivePlayHudState& hud)
{
    bool changed = false;
    auto assign = [&changed](auto& target, auto value) {
        if (target != value) {
            target = std::move(value);
            changed = true;
        }
    };

    assign(hud.area_resref, session.area_resref);
    assign(hud.actor_count, session.actors.size());
    assign(hud.session_phase, session.phase);
    assign(hud.resync_in_progress, session.resync_in_progress);
    assign(hud.paused, session.paused);
    assign(hud.status_badge, build_status_badge(session));
    assign(hud.diagnostic, session.diagnostic);

    if (const auto* self = find_live_actor(session, session.controlled_actor)) {
        assign(hud.has_vitals, true);
        assign(hud.hp_current, self->current.hp_current);
        assign(hud.hp_max, self->current.hp_max);
    } else {
        assign(hud.has_vitals, false);
        assign(hud.hp_current, int32_t{0});
        assign(hud.hp_max, int32_t{0});
    }

    const bool conv_active = session.active_conversation.has_value()
        && session.active_conversation->status
            == static_cast<uint8_t>(gameplay::ConversationStatus::active);
    assign(hud.conversation_visible, conv_active);
    if (conv_active) {
        const auto& conv = *session.active_conversation;
        const bool is_controller
            = conv.role == static_cast<uint8_t>(server::SimConversationRole::controller);
        assign(hud.conversation_id, conv.conversation_id);
        assign(hud.speaker_tag, conv.speaker_tag.empty() ? std::string{"Speaker"} : conv.speaker_tag);
        assign(hud.conversation_role_badge,
            is_controller ? std::string{"Controller"} : std::string{"Observing"});
        assign(hud.can_select_reply, is_controller);
        assign(hud.entry_text, conv.entry_text);

        std::vector<LivePlayHudReplyRow> next_replies;
        next_replies.reserve(conv.replies.size());
        for (const auto& reply : conv.replies) {
            next_replies.push_back(LivePlayHudReplyRow{
                .reply_index = reply.reply_index,
                .text = reply.text,
                .speaker_tag = reply.speaker_tag,
            });
        }
        assign(hud.replies, std::move(next_replies));
    } else {
        assign(hud.conversation_id, uint64_t{0});
        assign(hud.speaker_tag, std::string{});
        assign(hud.conversation_role_badge, std::string{});
        assign(hud.can_select_reply, false);
        assign(hud.entry_text, std::string{});
        if (!hud.replies.empty()) {
            hud.replies.clear();
            changed = true;
        }
    }

    std::vector<LivePlayHudJournalRow> next_journal;
    if (session.active_journal.has_value()) {
        next_journal.reserve(session.active_journal->entries.size());
        for (const auto& entry : session.active_journal->entries) {
            next_journal.push_back(LivePlayHudJournalRow{
                .quest_tag = entry.quest_tag,
                .entry_id = entry.entry_id,
                .xp_awarded = entry.xp_awarded,
                .completed = entry.completed,
            });
        }
    }
    assign(hud.journal_entries, std::move(next_journal));

    if (changed) {
        ++hud.revision;
    }
    return changed;
}

bool select_live_play_hud_reply(LivePlaySession& session, const LivePlayHudState& hud,
    uint32_t reply_index)
{
    if (!hud.conversation_visible || !hud.can_select_reply
        || reply_index > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
        return false;
    }
    const bool valid_reply = std::ranges::any_of(hud.replies,
        [reply_index](const LivePlayHudReplyRow& row) { return row.reply_index == reply_index; });
    if (!valid_reply) {
        return false;
    }
    const std::array actions{LiveActionRequest{
        .kind = server::SimCommandKind::select_conversation_reply,
        .param0 = static_cast<int32_t>(reply_index),
    }};
    const auto stats = enqueue_live_actions(session, actions);
    return stats.enqueued == 1u;
}

bool abort_live_play_hud_conversation(LivePlaySession& session, const LivePlayHudState& hud)
{
    if (!hud.conversation_visible || !hud.can_select_reply) {
        return false;
    }
    const std::array actions{LiveActionRequest{
        .kind = server::SimCommandKind::abort_conversation,
    }};
    const auto stats = enqueue_live_actions(session, actions);
    return stats.enqueued == 1u;
}

bool toggle_live_play_hud_journal(LivePlayHudState& hud) noexcept
{
    hud.journal_open = !hud.journal_open;
    ++hud.revision;
    return hud.journal_open;
}

} // namespace nw::toolset
