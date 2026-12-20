#include "live_play_hud.hpp"

#include <fmt/format.h>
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

std::string build_selected_target_label(const LivePlaySession& session, ObjectHandle target)
{
    if (target == ObjectHandle{} || target.id == object_invalid) {
        return {};
    }
    const auto id = static_cast<uint32_t>(target.id);
    if (const auto* actor = find_live_actor(session, target)) {
        if (actor->current.hp_max > 0) {
            return fmt::format("Actor #{} ({}/{} HP)", id, actor->current.hp_current, actor->current.hp_max);
        }
    }
    return fmt::format("Actor #{}", id);
}

} // namespace

bool sync_live_play_hud_state(const LivePlaySession& session, LivePlayHudState& hud,
    ObjectHandle selected_target, std::string_view startup_progress)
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
    assign(hud.loading, session.phase == LiveSessionPhase::connecting || session.phase == LiveSessionPhase::dependencies || (session.phase == LiveSessionPhase::ready && !session.area_view));
    if (session.phase == LiveSessionPhase::connecting && !startup_progress.empty()) {
        assign(hud.status_badge, startup_progress);
    } else {
        assign(hud.status_badge, build_status_badge(session));
    }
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

    const bool is_dm = session.role == server::SimSessionRole::dm;
    assign(hud.is_dm, is_dm);
    assign(hud.possessing, is_dm && session.possessing);
    assign(hud.current_area_slot, session.current_area_slot);

    std::vector<LivePlayHudAreaRow> next_dm_areas;
    if (is_dm) {
        next_dm_areas.reserve(session.dm_areas.size());
        for (const auto& area : session.dm_areas) {
            const bool is_current = (session.current_area_slot != UINT32_MAX
                                        && area.area_slot == session.current_area_slot)
                || (session.area_handle != ObjectHandle{}
                    && area.area_handle == session.area_handle);
            next_dm_areas.push_back(LivePlayHudAreaRow{
                .area_slot = area.area_slot,
                .area_resref = area.area_resref,
                .area_name = area.area_name,
                .area_document_id = area.area_document_id,
                .is_current = is_current,
            });
        }
        auto ascii_ci_less = [](std::string_view a, std::string_view b) noexcept -> bool {
            const size_t n = std::min(a.size(), b.size());
            for (size_t i = 0; i < n; ++i) {
                const unsigned char ca = static_cast<unsigned char>(a[i]);
                const unsigned char cb = static_cast<unsigned char>(b[i]);
                const int la = (ca >= 'A' && ca <= 'Z') ? (ca + ('a' - 'A')) : ca;
                const int lb = (cb >= 'A' && cb <= 'Z') ? (cb + ('a' - 'A')) : cb;
                if (la != lb) {
                    return la < lb;
                }
            }
            return a.size() < b.size();
        };
        std::sort(next_dm_areas.begin(), next_dm_areas.end(),
            [&](const LivePlayHudAreaRow& a, const LivePlayHudAreaRow& b) noexcept {
                const std::string_view na = a.area_name.empty() ? std::string_view{a.area_resref} : std::string_view{a.area_name};
                const std::string_view nb = b.area_name.empty() ? std::string_view{b.area_resref} : std::string_view{b.area_name};
                if (ascii_ci_less(na, nb)) { return true; }
                if (ascii_ci_less(nb, na)) { return false; }
                if (ascii_ci_less(a.area_resref, b.area_resref)) { return true; }
                if (ascii_ci_less(b.area_resref, a.area_resref)) { return false; }
                return a.area_slot < b.area_slot;
            });
    }
    if (hud.dm_areas != next_dm_areas) {
        hud.dm_areas = std::move(next_dm_areas);
        ++hud.dm_areas_revision;
        changed = true;
    }

    const ObjectHandle valid_target = (is_dm && selected_target != ObjectHandle{}
                                          && selected_target.id != object_invalid)
        ? selected_target
        : ObjectHandle{};
    assign(hud.selected_target, valid_target);
    assign(hud.selected_target_label, build_selected_target_label(session, valid_target));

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

bool dm_jump_area_live_play_hud(LivePlaySession& session, uint32_t area_slot)
{
    if (session.role != server::SimSessionRole::dm
        || area_slot > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
        return false;
    }
    if (!session.dm_areas.empty()) {
        const bool known_area = std::ranges::any_of(session.dm_areas,
            [area_slot](const LiveDmAreaEntry& entry) { return entry.area_slot == area_slot; });
        if (!known_area) {
            return false;
        }
    }
    const auto stats = enqueue_live_dm_jump_area(
        session, ObjectHandle{}, static_cast<int32_t>(area_slot), glm::vec3{0.0f}, 0, true);
    return stats.enqueued == 1u;
}

bool dm_toggle_pause_live_play_hud(LivePlaySession& session)
{
    if (session.role != server::SimSessionRole::dm) {
        return false;
    }
    const auto stats = enqueue_live_dm_set_paused(session, !session.paused);
    return stats.enqueued == 1u;
}

bool dm_possess_selected_live_play_hud(LivePlaySession& session, ObjectHandle target)
{
    if (session.role != server::SimSessionRole::dm
        || target.type != ObjectType::creature
        || target.id == object_invalid) {
        return false;
    }
    const auto stats = enqueue_live_dm_possess(session, target);
    return stats.enqueued == 1u;
}

bool dm_unpossess_live_play_hud(LivePlaySession& session)
{
    if (session.role != server::SimSessionRole::dm) {
        return false;
    }
    const auto stats = enqueue_live_dm_possess(session, ObjectHandle{});
    return stats.enqueued == 1u;
}

bool dm_set_vitals_live_play_hud(LivePlaySession& session, ObjectHandle target, int32_t hp_current)
{
    if (session.role != server::SimSessionRole::dm
        || target == ObjectHandle{}
        || target.id == object_invalid
        || hp_current < -1) {
        return false;
    }
    const auto stats = enqueue_live_dm_set_vitals(session, target, hp_current);
    return stats.enqueued == 1u;
}

} // namespace nw::toolset
