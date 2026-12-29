#include "conversation.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../log.hpp"
#include "../objects/ObjectComponentSystem.hpp"
#include "../objects/ObjectManager.hpp"
#include "../resources/ResourceManager.hpp"
#include "../serialization/Gff.hpp"
#include "../smalls/runtime.hpp"

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <limits>

namespace nw::gameplay {

namespace {

size_t find_active_index(const ConversationSystem& system, ObjectHandle listener) noexcept
{
    for (size_t i = 0; i < system.active.size(); ++i) {
        if (system.active[i].listener == listener) {
            return i;
        }
    }
    return system.active.size();
}

void remove_active_at(ConversationSystem& system, size_t idx) noexcept
{
    if (idx + 1 < system.active.size()) {
        system.active[idx] = std::move(system.active.back());
    }
    system.active.pop_back();
}

bool is_object_alive_for_conversation(ObjectHandle h) noexcept
{
    if (h == ObjectHandle{}) {
        return false;
    }
    auto& objects = nw::kernel::objects();
    if (!objects.valid(h)) {
        return false;
    }
    if (const auto* vitals = objects.components().find_vitals(h)) {
        if (vitals->hp_current <= 0) {
            return false;
        }
    }
    return true;
}

bool are_objects_in_compatible_areas(ObjectHandle a, ObjectHandle b) noexcept
{
    const auto& components = nw::kernel::objects().components();
    const auto* sa = components.find_spatial(a);
    const auto* sb = components.find_spatial(b);
    if (!sa || !sb) {
        return true; // Objects without spatial placement remain eligible in headless tests.
    }
    if (sa->area == object_invalid || sb->area == object_invalid) {
        return true;
    }
    return sa->area == sb->area;
}

std::shared_ptr<const nw::Dialog> load_or_find_dialog(ConversationSystem& system, Resref resref)
{
    if (resref.empty()) {
        return nullptr;
    }
    const std::string key(resref.view());
    if (const auto it = system.dialog_cache.find(key); it != system.dialog_cache.end()) {
        return it->second;
    }

    auto& resman = nw::kernel::resman();
    auto data = resman.demand({resref, ResourceType::dlg});
    if (data.bytes.size() == 0) {
        return nullptr;
    }

    std::shared_ptr<nw::Dialog> parsed;
    if (data.bytes.size() >= 8 && std::string_view(reinterpret_cast<const char*>(data.bytes.data()), 3) == "DLG") {
        Gff gff(std::move(data));
        if (gff.valid()) {
            parsed = std::make_shared<nw::Dialog>(gff.toplevel());
        }
    } else {
        try {
            const auto j = nlohmann::json::parse(data.bytes.string_view());
            parsed = std::make_shared<nw::Dialog>(j);
        } catch (const std::exception& ex) {
            LOG_F(WARNING, "[gameplay/conversation] failed to parse JSON dialog '{}': {}",
                key, ex.what());
        }
    }

    if (!parsed || !parsed->valid()) {
        return nullptr;
    }
    system.dialog_cache.emplace(key, parsed);
    return parsed;
}

std::string resolve_dialog_text(const LocString& text, LanguageID language)
{
    if (const auto* strings = nw::kernel::services().get<nw::kernel::Strings>()) {
        if (text.strref() != std::numeric_limits<uint32_t>::max()) {
            const auto tlk = strings->get(text.strref());
            if (!tlk.empty()) {
                return std::string(tlk);
            }
        }
    }
    const auto direct = text.get(language, false);
    if (!direct.empty()) {
        return std::string(direct);
    }
    if (language != LanguageID::english) {
        const auto en = text.get(LanguageID::english, false);
        if (!en.empty()) {
            return std::string(en);
        }
    }
    // A module can ship only a local translation. LocString orders variants
    // by language ID, so every participant gets the same fallback.
    for (const auto& variant : text) {
        if (!variant.second.empty()) { return std::string(variant.second); }
    }
    return {};
}

bool evaluate_condition_ptr(const ConversationSystem& system,
    nw::smalls::Runtime& rt,
    const DialogPtr* ptr,
    ObjectHandle speaker,
    ObjectHandle listener)
{
    if (!ptr || !ptr->node) {
        return false;
    }
    if (ptr->script_appears.empty()) {
        return true;
    }
    const uint64_t gas = system.script_gas_limit > 0
        ? system.script_gas_limit
        : default_conversation_script_gas_limit;
    const auto res = execute_game_script(rt, ptr->script_appears.view(),
        system.default_script_entrypoint, speaker, listener, gas, ptr->condition_params);
    return res.status == GameScriptStatus::ok && res.bool_value;
}

void run_node_action_and_quest(const ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    const DialogNode& node,
    ObjectHandle speaker,
    ObjectHandle listener,
    std::vector<ConversationJournalEvent>* out_journal_events)
{
    if (!node.script_action.empty()) {
        const uint64_t gas = system.script_gas_limit > 0
            ? system.script_gas_limit
            : default_conversation_script_gas_limit;
        execute_game_script(rt, node.script_action.view(),
            system.default_script_entrypoint, speaker, listener, gas, node.action_params);
    }

    if (journal && !node.quest.empty() && node.quest_entry != std::numeric_limits<uint32_t>::max()) {
        const JournalUpdateRequest req{
            .actor = listener,
            .quest_tag = node.quest,
            .entry_id = node.quest_entry,
            .allow_override_higher = false,
            .allow_uncataloged = !journal->has_catalog,
        };
        JournalUpdateResult res{};
        if (update_journal_entries(*journal, std::span{&req, 1}, current_tick, std::span{&res, 1})
            && res.status == JournalStatus::ok
            && out_journal_events) {
            out_journal_events->push_back(ConversationJournalEvent{
                .actor = listener,
                .quest_tag = std::string(node.quest),
                .entry_id = res.current_entry_id,
                .xp_awarded = res.xp_awarded,
                .completed = res.completed,
            });
        }
    }
}

void run_dialog_terminal_script(const ConversationSystem& system,
    nw::smalls::Runtime& rt,
    Resref script_ref,
    ObjectHandle speaker,
    ObjectHandle listener)
{
    if (script_ref.empty()) {
        return;
    }
    const uint64_t gas = system.script_gas_limit > 0
        ? system.script_gas_limit
        : default_conversation_script_gas_limit;
    execute_game_script(rt, script_ref.view(),
        system.default_script_entrypoint, speaker, listener, gas);
}

uint32_t find_entry_index(const nw::Dialog& dialog, const DialogNode* target) noexcept
{
    if (!target) {
        return UINT32_MAX;
    }
    for (uint32_t i = 0; i < static_cast<uint32_t>(dialog.entries.size()); ++i) {
        if (dialog.entries[i] == target) {
            return i;
        }
    }
    return UINT32_MAX;
}

uint32_t find_reply_index(const nw::Dialog& dialog, const DialogNode* target) noexcept
{
    if (!target) {
        return UINT32_MAX;
    }
    for (uint32_t i = 0; i < static_cast<uint32_t>(dialog.replies.size()); ++i) {
        if (dialog.replies[i] == target) {
            return i;
        }
    }
    return UINT32_MAX;
}

std::string_view annotation(const DialogPtr& edge, std::string_view key)
{
    for (const auto& [name, value] : edge.condition_params) {
        if (std::string_view{name} == key) { return value; }
    }
    return {};
}

bool can_observe(ObjectHandle actor, ObjectHandle speaker)
{
    if (actor == speaker || !is_object_alive_for_conversation(actor)
        || !is_object_alive_for_conversation(speaker)) { return false; }
    const auto& components = kernel::objects().components();
    const auto* a = components.find_spatial(actor);
    const auto* b = components.find_spatial(speaker);
    if (!a || !b || a->area == object_invalid || a->area != b->area) { return false; }
    const auto delta = a->position - b->position;
    return glm::dot(delta, delta) <= conversation_observer_range * conversation_observer_range;
}

size_t find_participant(const ConversationSystem& system, ObjectHandle actor)
{
    for (size_t i = 0; i < system.active.size(); ++i) {
        const auto& turn = system.active[i];
        if (turn.listener == actor || std::ranges::find(turn.observers, actor) != turn.observers.end()) { return i; }
    }
    return system.active.size();
}

ConversationView build_view_from_entry(const nw::Dialog& dialog,
    uint64_t conversation_id,
    ObjectHandle listener,
    ObjectHandle speaker,
    Resref dialog_resref,
    uint32_t entry_index,
    std::span<const ConversationChoice> visible_reply_ptrs,
    LanguageID language,
    ConversationStatus status)
{
    ConversationView view{};
    view.status = status;
    view.conversation_id = conversation_id;
    view.listener = listener;
    view.speaker = speaker;
    view.dialog_resref = dialog_resref;
    view.entry_node_index = entry_index;

    if (entry_index >= dialog.entries.size() || !dialog.entries[entry_index]) {
        return view;
    }
    const DialogNode& entry = *dialog.entries[entry_index];
    view.entry_text = resolve_dialog_text(entry.text, language);
    view.speaker_tag = std::string(entry.speaker);
    view.sound = entry.sound;
    view.animation = entry.animation;
    view.delay = (entry.delay == std::numeric_limits<uint32_t>::max()) ? dialog.delay_entry : entry.delay;

    view.replies.reserve(visible_reply_ptrs.size());
    for (uint32_t i = 0; i < static_cast<uint32_t>(visible_reply_ptrs.size()); ++i) {
        const uint32_t ptr_idx = visible_reply_ptrs[i].edge;
        if (ptr_idx >= entry.pointers.size() || !entry.pointers[ptr_idx] || !entry.pointers[ptr_idx]->node) {
            continue;
        }
        const auto& edge = *entry.pointers[ptr_idx];
        const DialogNode& reply = *edge.node;
        view.replies.push_back(ConversationReplyView{
            .reply_index = i,
            .node_index = find_reply_index(dialog, &reply),
            .tag = std::string(annotation(edge, "rollnw.tag")),
            .check = std::string(annotation(edge, "rollnw.check")),
            .locked_reason = visible_reply_ptrs[i].locked ? std::string(annotation(edge, "rollnw.locked")) : std::string{},
            .text = resolve_dialog_text(reply.text, language),
            .speaker_tag = std::string(reply.speaker),
            .sound = reply.sound,
            .animation = reply.animation,
        });
    }
    return view;
}

void filter_visible_replies(const ConversationSystem& system,
    nw::smalls::Runtime& rt,
    const DialogNode& entry,
    ObjectHandle speaker,
    ObjectHandle listener,
    std::vector<ConversationChoice>& out_ptr_indices)
{
    out_ptr_indices.clear();
    out_ptr_indices.reserve(entry.pointers.size());
    for (uint32_t i = 0; i < static_cast<uint32_t>(entry.pointers.size()); ++i) {
        const auto* edge = entry.pointers[i];
        if (!edge || !edge->node) { continue; }
        const bool available = evaluate_condition_ptr(system, rt, edge, speaker, listener);
        if (available || !annotation(*edge, "rollnw.locked").empty()) {
            out_ptr_indices.push_back({i, !available});
        }
    }
}

} // namespace

bool register_conversation_dialog(ConversationSystem& system,
    Resref resref,
    std::shared_ptr<const nw::Dialog> dialog)
{
    if (resref.empty() || !dialog || !dialog->valid()) {
        return false;
    }
    system.dialog_cache[std::string(resref.view())] = std::move(dialog);
    return true;
}

bool observe_conversations(ConversationSystem& system,
    std::span<const ConversationStartRequest> requests, std::span<ConversationView> out_views)
{
    if (requests.size() != out_views.size()) { return false; }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        auto& view = out_views[i];
        view = ConversationView{.status = ConversationStatus::speaker_unavailable,
            .listener = req.listener,
            .speaker = req.speaker};
        auto it = std::ranges::find(system.active, req.speaker, &ActiveConversation::speaker);
        if (it == system.active.end() || it->private_conversation || !it->dialog
            || !can_observe(req.listener, req.speaker) || !is_object_alive_for_conversation(it->listener)
            || !are_objects_in_compatible_areas(it->listener, it->speaker)) { continue; }
        if (find_participant(system, req.listener) != system.active.size()) {
            view.status = ConversationStatus::already_in_conversation;
            continue;
        }
        view = build_view_from_entry(*it->dialog, it->conversation_id, req.listener,
            it->speaker, it->dialog_resref, it->current_entry_index, it->choices, req.language,
            ConversationStatus::active);
        view.observing = true;
        it->observers.push_back(req.listener);
    }
    return true;
}

bool start_conversations(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::span<const ConversationStartRequest> requests,
    std::span<ConversationView> out_views,
    std::vector<ConversationJournalEvent>* out_journal_events)
{
    if (requests.size() != out_views.size()) {
        return false;
    }
    ScopedJournalRuntimeBinding journal_scope{rt, journal, current_tick};

    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        auto& view = out_views[i];
        view = ConversationView{};
        view.listener = req.listener;
        view.speaker = req.speaker;

        if (req.listener == ObjectHandle{} || req.speaker == ObjectHandle{}) {
            view.status = ConversationStatus::invalid_input;
            continue;
        }
        if (!is_object_alive_for_conversation(req.listener)
            || !is_object_alive_for_conversation(req.speaker)
            || !are_objects_in_compatible_areas(req.listener, req.speaker)) {
            view.status = ConversationStatus::speaker_unavailable;
            continue;
        }
        if (find_participant(system, req.listener) < system.active.size()
            || std::ranges::find(system.active, req.speaker, &ActiveConversation::speaker) != system.active.end()) {
            view.status = ConversationStatus::already_in_conversation;
            continue;
        }

        Resref dlg_resref = req.dialog_override;
        if (dlg_resref.empty()) {
            resolve_conversation_resrefs(rt, std::span{&req.speaker, 1}, std::span{&dlg_resref, 1});
        }
        auto dialog = load_or_find_dialog(system, dlg_resref);
        if (!dialog) {
            view.dialog_resref = dlg_resref;
            view.status = ConversationStatus::missing_dialog;
            continue;
        }

        const DialogNode* start_entry = nullptr;
        bool private_conversation = false;
        for (const DialogPtr* ptr : dialog->starts) {
            if (evaluate_condition_ptr(system, rt, ptr, req.speaker, req.listener)) {
                start_entry = ptr->node;
                private_conversation = annotation(*ptr, "rollnw.private") == "1";
                break;
            }
        }
        const uint32_t entry_idx = find_entry_index(*dialog, start_entry);
        if (!start_entry || entry_idx == UINT32_MAX) {
            view.dialog_resref = dlg_resref;
            view.status = ConversationStatus::no_valid_entry;
            continue;
        }

        run_node_action_and_quest(system, rt, journal, current_tick, *start_entry,
            req.speaker, req.listener, out_journal_events);

        std::vector<ConversationChoice> visible_replies;
        filter_visible_replies(system, rt, *start_entry, req.speaker, req.listener, visible_replies);

        const uint64_t conv_id = system.next_conversation_id++;
        if (visible_replies.empty()) {
            run_dialog_terminal_script(system, rt, dialog->script_end, req.speaker, req.listener);
            view = build_view_from_entry(*dialog, conv_id, req.listener, req.speaker,
                dlg_resref, entry_idx, visible_replies, req.language, ConversationStatus::ended);
            continue;
        }

        view = build_view_from_entry(*dialog, conv_id, req.listener, req.speaker,
            dlg_resref, entry_idx, visible_replies, req.language, ConversationStatus::active);
        system.active.push_back(ActiveConversation{
            .conversation_id = conv_id,
            .listener = req.listener,
            .speaker = req.speaker,
            .dialog_resref = dlg_resref,
            .dialog = std::move(dialog),
            .current_entry_index = entry_idx,
            .choices = std::move(visible_replies),
            .private_conversation = private_conversation,
            .started_tick = current_tick,
        });
    }
    return true;
}

bool select_conversation_replies(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::span<const ConversationReplyRequest> requests,
    std::span<ConversationView> out_views,
    std::vector<ConversationJournalEvent>* out_journal_events)
{
    if (requests.size() != out_views.size()) {
        return false;
    }
    ScopedJournalRuntimeBinding journal_scope{rt, journal, current_tick};

    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        auto& view = out_views[i];
        view = ConversationView{};
        view.listener = req.listener;

        if (req.listener == ObjectHandle{}) {
            view.status = ConversationStatus::invalid_input;
            continue;
        }
        const size_t active_idx = find_active_index(system, req.listener);
        if (active_idx >= system.active.size()) {
            view.status = ConversationStatus::not_in_conversation;
            continue;
        }

        // Snapshot metadata locally before scripts run (in case active[] reallocates).
        const uint64_t conv_id = system.active[active_idx].conversation_id;
        const ObjectHandle speaker = system.active[active_idx].speaker;
        const Resref dlg_resref = system.active[active_idx].dialog_resref;
        const auto dialog = system.active[active_idx].dialog;
        const uint32_t cur_entry_idx = system.active[active_idx].current_entry_index;

        view.conversation_id = conv_id;
        view.speaker = speaker;
        view.dialog_resref = dlg_resref;

        if (!is_object_alive_for_conversation(req.listener)
            || !is_object_alive_for_conversation(speaker)
            || !are_objects_in_compatible_areas(req.listener, speaker)) {
            remove_active_at(system, active_idx);
            run_dialog_terminal_script(system, rt, dialog->script_abort, speaker, req.listener);
            view.status = ConversationStatus::aborted;
            continue;
        }

        if (req.reply_index >= system.active[active_idx].choices.size()
            || !dialog || cur_entry_idx >= dialog->entries.size() || !dialog->entries[cur_entry_idx]) {
            view.status = ConversationStatus::invalid_reply;
            continue;
        }

        const DialogNode* cur_entry = dialog->entries[cur_entry_idx];
        const auto choice = system.active[active_idx].choices[req.reply_index];
        if (choice.locked) {
            view.status = ConversationStatus::invalid_reply;
            continue;
        }
        const uint32_t reply_ptr_idx = choice.edge;
        if (reply_ptr_idx >= cur_entry->pointers.size()
            || !cur_entry->pointers[reply_ptr_idx]
            || !cur_entry->pointers[reply_ptr_idx]->node) {
            view.status = ConversationStatus::invalid_reply;
            continue;
        }

        const DialogNode* chosen_reply = cur_entry->pointers[reply_ptr_idx]->node;
        run_node_action_and_quest(system, rt, journal, current_tick, *chosen_reply,
            speaker, req.listener, out_journal_events);

        const DialogNode* next_entry = nullptr;
        for (const DialogPtr* ptr : chosen_reply->pointers) {
            if (evaluate_condition_ptr(system, rt, ptr, speaker, req.listener)) {
                next_entry = ptr->node;
                break;
            }
        }
        const uint32_t next_entry_idx = find_entry_index(*dialog, next_entry);
        const size_t refreshed_idx = find_active_index(system, req.listener);

        if (!next_entry || next_entry_idx == UINT32_MAX) {
            if (refreshed_idx < system.active.size()) {
                remove_active_at(system, refreshed_idx);
            }
            run_dialog_terminal_script(system, rt, dialog->script_end, speaker, req.listener);
            view.status = ConversationStatus::ended;
            continue;
        }

        run_node_action_and_quest(system, rt, journal, current_tick, *next_entry,
            speaker, req.listener, out_journal_events);

        std::vector<ConversationChoice> next_replies;
        filter_visible_replies(system, rt, *next_entry, speaker, req.listener, next_replies);

        if (next_replies.empty()) {
            const size_t idx_now = find_active_index(system, req.listener);
            if (idx_now < system.active.size()) {
                remove_active_at(system, idx_now);
            }
            run_dialog_terminal_script(system, rt, dialog->script_end, speaker, req.listener);
            view = build_view_from_entry(*dialog, conv_id, req.listener, speaker,
                dlg_resref, next_entry_idx, next_replies, req.language, ConversationStatus::ended);
            continue;
        }

        const size_t idx_now = find_active_index(system, req.listener);
        if (idx_now < system.active.size()) {
            system.active[idx_now].current_entry_index = next_entry_idx;
            system.active[idx_now].choices = next_replies;
        }
        view = build_view_from_entry(*dialog, conv_id, req.listener, speaker,
            dlg_resref, next_entry_idx, next_replies, req.language, ConversationStatus::active);
    }
    return true;
}

bool abort_conversations(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::span<const ObjectHandle> listeners,
    std::span<ConversationStatus> out_status,
    std::vector<ConversationExit>* exits)
{
    if (listeners.size() != out_status.size()) {
        return false;
    }
    ScopedJournalRuntimeBinding journal_scope{rt, journal, current_tick};

    for (size_t i = 0; i < listeners.size(); ++i) {
        const ObjectHandle listener = listeners[i];
        if (listener == ObjectHandle{}) {
            out_status[i] = ConversationStatus::invalid_input;
            continue;
        }
        const size_t idx = find_active_index(system, listener);
        if (idx >= system.active.size()) {
            out_status[i] = ConversationStatus::not_in_conversation;
            continue;
        }
        const auto& turn = system.active[idx];
        const ObjectHandle speaker = turn.speaker;
        const auto dialog = turn.dialog;
        if (exits) {
            exits->push_back({turn.conversation_id, listener, speaker, false});
            for (auto observer : turn.observers) {
                exits->push_back({turn.conversation_id, observer, speaker, true});
            }
        }
        remove_active_at(system, idx);
        if (dialog) {
            run_dialog_terminal_script(system, rt, dialog->script_abort, speaker, listener);
        }
        out_status[i] = ConversationStatus::aborted;
    }
    return true;
}

size_t prune_conversations(ConversationSystem& system,
    nw::smalls::Runtime& rt,
    JournalState* journal,
    uint64_t current_tick,
    std::vector<ConversationExit>* exits, ObjectHandle departing)
{
    std::vector<ObjectHandle> to_abort;
    for (auto& conv : system.active) {
        if (conv.listener == departing || conv.speaker == departing
            || !is_object_alive_for_conversation(conv.listener)
            || !is_object_alive_for_conversation(conv.speaker)
            || !are_objects_in_compatible_areas(conv.listener, conv.speaker)) {
            to_abort.push_back(conv.listener);
            continue;
        }
        std::erase_if(conv.observers, [&](ObjectHandle observer) {
            if (observer != departing && can_observe(observer, conv.speaker)) { return false; }
            if (exits) { exits->push_back({conv.conversation_id, observer, conv.speaker, true}); }
            return true;
        });
    }
    if (to_abort.empty()) {
        return 0;
    }
    std::vector<ConversationStatus> statuses(to_abort.size(), ConversationStatus::not_in_conversation);
    abort_conversations(system, rt, journal, current_tick, to_abort, statuses, exits);
    return to_abort.size();
}

bool query_conversation_views(const ConversationSystem& system,
    std::span<const ObjectHandle> listeners,
    LanguageID language,
    std::span<ConversationView> out_views)
{
    if (listeners.size() != out_views.size()) {
        return false;
    }
    for (size_t i = 0; i < listeners.size(); ++i) {
        const size_t idx = find_participant(system, listeners[i]);
        if (idx >= system.active.size() || !system.active[idx].dialog) {
            out_views[i] = ConversationView{};
            out_views[i].listener = listeners[i];
            out_views[i].status = ConversationStatus::not_in_conversation;
            continue;
        }
        const auto& conv = system.active[idx];
        out_views[i] = build_view_from_entry(*conv.dialog, conv.conversation_id,
            listeners[i], conv.speaker, conv.dialog_resref, conv.current_entry_index,
            conv.choices, language, ConversationStatus::active);
        out_views[i].observing = listeners[i] != conv.listener;
    }
    return true;
}

} // namespace nw::gameplay
