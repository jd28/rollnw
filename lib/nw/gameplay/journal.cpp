#include "journal.hpp"

#include "../smalls/runtime.hpp"

#include <algorithm>

namespace nw::gameplay {

namespace {

const nw::JournalEntry* find_catalog_entry(const nw::JournalCategory& cat, uint32_t entry_id) noexcept
{
    for (const auto& entry : cat.entries) {
        if (entry.id == entry_id) {
            return &entry;
        }
    }
    return nullptr;
}

size_t find_row_index(const JournalState& state, ObjectHandle actor, std::string_view quest_tag) noexcept
{
    for (size_t i = 0; i < state.rows.size(); ++i) {
        if (state.rows[i].actor == actor && state.rows[i].objective.name.empty() && state.rows[i].quest_tag == quest_tag) {
            return i;
        }
    }
    return state.rows.size();
}

size_t find_objective_index(const JournalState& state, ObjectHandle actor,
    std::string_view quest, std::string_view name, JournalScope scope)
{
    const auto owner = scope == JournalScope::actor ? actor : ObjectHandle{};
    const auto party = scope == JournalScope::party ? state.party_for(actor) : 0;
    for (size_t i = 0; i < state.rows.size(); ++i) {
        const auto& row = state.rows[i];
        if (row.actor == owner && row.objective.scope == scope && row.objective.party == party
            && row.quest_tag == quest && row.objective.name == name) { return i; }
    }
    return state.rows.size();
}

} // namespace

void set_journal_catalog(JournalState& state, nw::Journal catalog)
{
    state.catalog = std::move(catalog);
    state.has_catalog = true;
    state.category_by_tag.clear();
    state.category_by_tag.reserve(state.catalog.categories.size());
    for (uint32_t i = 0; i < static_cast<uint32_t>(state.catalog.categories.size()); ++i) {
        const auto& tag = state.catalog.categories[i].tag;
        if (!tag.empty()) {
            state.category_by_tag.emplace(std::string(tag), i);
        }
    }
}

bool update_journal_entries(JournalState& state,
    std::span<const JournalUpdateRequest> requests,
    uint64_t current_tick,
    std::span<JournalUpdateResult> out_results)
{
    if (requests.size() != out_results.size()) {
        return false;
    }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        auto& res = out_results[i];
        res = JournalUpdateResult{};

        if (req.actor == ObjectHandle{} || req.quest_tag.empty()) {
            res.status = JournalStatus::invalid_input;
            continue;
        }

        uint32_t cat_idx = UINT32_MAX;
        bool entry_ends_quest = false;
        uint32_t category_xp = 0;

        if (state.has_catalog) {
            const auto it = state.category_by_tag.find(req.quest_tag);
            if (it == state.category_by_tag.end()) {
                if (!req.allow_uncataloged) {
                    res.status = JournalStatus::unknown_quest;
                    continue;
                }
            } else {
                cat_idx = it->second;
                const auto& cat = state.catalog.categories[cat_idx];
                const auto* entry = find_catalog_entry(cat, req.entry_id);
                if (!entry) {
                    if (!req.allow_uncataloged) {
                        res.status = JournalStatus::unknown_entry;
                        continue;
                    }
                } else {
                    entry_ends_quest = entry->end != 0;
                    category_xp = cat.xp;
                }
            }
        }

        const size_t existing_idx = find_row_index(state, req.actor, req.quest_tag);
        if (existing_idx < state.rows.size()) {
            auto& row = state.rows[existing_idx];
            res.previous_entry_id = row.entry_id;
            if (!req.allow_override_higher && req.entry_id <= row.entry_id) {
                res.status = JournalStatus::unchanged;
                res.current_entry_id = row.entry_id;
                res.completed = row.completed;
                continue;
            }
            const bool was_completed = row.completed;
            row.entry_id = req.entry_id;
            row.category_index = cat_idx;
            row.updated_tick = current_tick;
            if (entry_ends_quest) {
                row.completed = true;
            }
            res.status = JournalStatus::ok;
            res.current_entry_id = row.entry_id;
            res.completed = row.completed;
            res.newly_completed = !was_completed && row.completed;
            res.xp_awarded = res.newly_completed ? category_xp : 0;
            row.xp_awarded += res.xp_awarded;
            state.dirty_actors.insert(req.actor.to_ull());
        } else {
            const uint32_t xp = entry_ends_quest ? category_xp : 0;
            state.rows.push_back(ActorJournalRow{
                .actor = req.actor,
                .quest_tag = std::string(req.quest_tag),
                .category_index = cat_idx,
                .entry_id = req.entry_id,
                .xp_awarded = xp,
                .updated_tick = current_tick,
                .completed = entry_ends_quest,
            });
            res.status = JournalStatus::ok;
            res.previous_entry_id = 0;
            res.current_entry_id = req.entry_id;
            res.completed = entry_ends_quest;
            res.newly_completed = entry_ends_quest;
            res.xp_awarded = xp;
            state.dirty_actors.insert(req.actor.to_ull());
        }
    }
    return true;
}

bool update_journal_objectives(JournalState& state, std::span<const JournalObjectiveUpdate> requests,
    uint64_t tick, std::span<JournalStatus> results)
{
    if (requests.size() != results.size()) { return false; }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        const auto& objective = req.objective;
        results[i] = JournalStatus::invalid_input;
        if (req.actor == ObjectHandle{} || req.quest_tag.empty() || req.quest_tag.size() > journal_objective_limit
            || objective.name.empty() || !objective.valid()
            || (objective.scope == JournalScope::party && objective.party != state.party_for(req.actor))) {
            continue;
        }
        const auto owner = objective.scope == JournalScope::actor ? req.actor : ObjectHandle{};
        const auto index = find_objective_index(state, req.actor, req.quest_tag, objective.name, objective.scope);
        if (index < state.rows.size()) {
            auto& row = state.rows[index];
            const auto& before = row.objective;
            if (before == objective) {
                results[i] = JournalStatus::unchanged;
                continue;
            }
            if (before.outcome != JournalOutcome::active || objective.target != before.target
                || objective.optional != before.optional || objective.progress < before.progress
                || tick < row.updated_tick) { continue; }
            row.objective = objective;
            row.updated_tick = tick;
            row.completed = objective.outcome == JournalOutcome::completed;
        } else {
            state.rows.push_back({.actor = owner, .quest_tag = std::string(req.quest_tag), .updated_tick = tick, .completed = objective.outcome == JournalOutcome::completed, .objective = objective});
        }
        if (objective.scope == JournalScope::actor) {
            state.dirty_actors.insert(req.actor.to_ull());
        } else {
            state.shared_dirty = true;
        }
        results[i] = JournalStatus::ok;
    }
    return true;
}

bool remove_journal_entries(JournalState& state,
    std::span<const JournalRemoveRequest> requests,
    std::span<JournalStatus> out_status)
{
    if (requests.size() != out_status.size()) {
        return false;
    }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        if (req.actor == ObjectHandle{} || req.quest_tag.empty()) {
            out_status[i] = JournalStatus::invalid_input;
            continue;
        }
        const size_t idx = find_row_index(state, req.actor, req.quest_tag);
        if (idx >= state.rows.size()) {
            out_status[i] = JournalStatus::not_found;
            continue;
        }
        if (idx + 1 < state.rows.size()) {
            state.rows[idx] = std::move(state.rows.back());
        }
        state.rows.pop_back();
        state.dirty_actors.insert(req.actor.to_ull());
        out_status[i] = JournalStatus::ok;
    }
    return true;
}

bool query_journal_entries(const JournalState& state,
    std::span<const JournalQueryRequest> requests,
    std::span<JournalEntryView> out_views)
{
    if (requests.size() != out_views.size()) {
        return false;
    }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        auto& view = out_views[i];
        view = JournalEntryView{};
        view.actor = req.actor;
        view.quest_tag = std::string(req.quest_tag);
        if (req.actor == ObjectHandle{} || req.quest_tag.empty()) {
            continue;
        }
        const size_t idx = find_row_index(state, req.actor, req.quest_tag);
        if (idx < state.rows.size()) {
            const auto& row = state.rows[idx];
            view.entry_id = row.entry_id;
            view.xp_awarded = row.xp_awarded;
            view.updated_tick = row.updated_tick;
            view.category_index = row.category_index;
            view.present = true;
            view.completed = row.completed;
        }
    }
    return true;
}

void collect_actor_journal(const JournalState& state,
    ObjectHandle actor,
    std::vector<JournalEntryView>& out_entries)
{
    out_entries.clear();
    if (actor == ObjectHandle{}) {
        return;
    }
    const auto party = state.party_for(actor);
    for (const auto& row : state.rows) {
        if ((row.objective.scope == JournalScope::actor && row.actor != actor)
            || (row.objective.scope == JournalScope::party && row.objective.party != party)) {
            continue;
        }
        out_entries.push_back(JournalEntryView{
            .actor = row.actor,
            .quest_tag = row.quest_tag,
            .entry_id = row.entry_id,
            .xp_awarded = row.xp_awarded,
            .updated_tick = row.updated_tick,
            .category_index = row.category_index,
            .present = true,
            .completed = row.completed,
            .objective = row.objective,
        });
    }
}

size_t clear_actor_journal(JournalState& state, ObjectHandle actor) noexcept
{
    if (actor == ObjectHandle{}) {
        return 0;
    }
    const size_t before = state.rows.size();
    std::erase_if(state.rows, [actor](const ActorJournalRow& row) noexcept {
        return row.actor == actor;
    });
    const size_t removed = before - state.rows.size();
    state.parties.erase(actor.to_ull());
    state.dirty_actors.erase(actor.to_ull());
    return removed;
}

size_t drain_dirty_journal_actors(JournalState& state, std::vector<ObjectHandle>& out_actors)
{
    out_actors.clear();
    if (state.dirty_actors.empty()) {
        return 0;
    }
    out_actors.reserve(state.dirty_actors.size());
    for (const uint64_t bits : state.dirty_actors) {
        out_actors.push_back(ObjectHandle::from_ull(bits));
    }
    state.dirty_actors.clear();
    return out_actors.size();
}

ScopedJournalRuntimeBinding::ScopedJournalRuntimeBinding(
    nw::smalls::Runtime& rt, JournalState* state, uint64_t tick) noexcept
    : runtime(rt)
    , ctx_{.state = state, .tick = tick}
{
    if (!state) {
        return;
    }
    nw::smalls::JournalScriptHooks hooks{};
    hooks.userdata = &ctx_;
    hooks.add_entry = +[](void* ud, ObjectHandle actor, StringView tag, int32_t entry_id, bool allow_override) -> bool {
        auto* c = static_cast<Context*>(ud);
        if (!c || !c->state || entry_id < 0) {
            return false;
        }
        const JournalUpdateRequest req{
            .actor = actor,
            .quest_tag = tag,
            .entry_id = static_cast<uint32_t>(entry_id),
            .allow_override_higher = allow_override,
            .allow_uncataloged = false,
        };
        JournalUpdateResult res{};
        return update_journal_entries(*c->state, std::span{&req, 1}, c->tick, std::span{&res, 1})
            && (res.status == JournalStatus::ok || res.status == JournalStatus::unchanged);
    };
    hooks.remove_entry = +[](void* ud, ObjectHandle actor, StringView tag) -> bool {
        auto* c = static_cast<Context*>(ud);
        if (!c || !c->state) {
            return false;
        }
        const JournalRemoveRequest req{.actor = actor, .quest_tag = tag};
        JournalStatus st = JournalStatus::not_found;
        return remove_journal_entries(*c->state, std::span{&req, 1}, std::span{&st, 1})
            && st == JournalStatus::ok;
    };
    hooks.get_entry = +[](void* ud, ObjectHandle actor, StringView tag) -> int32_t {
        auto* c = static_cast<Context*>(ud);
        if (!c || !c->state) {
            return 0;
        }
        const JournalQueryRequest req{.actor = actor, .quest_tag = tag};
        JournalEntryView view{};
        if (!query_journal_entries(*c->state, std::span{&req, 1}, std::span{&view, 1}) || !view.present) {
            return 0;
        }
        return static_cast<int32_t>(view.entry_id);
    };
    hooks.is_completed = +[](void* ud, ObjectHandle actor, StringView tag) -> bool {
        auto* c = static_cast<Context*>(ud);
        if (!c || !c->state) {
            return false;
        }
        const JournalQueryRequest req{.actor = actor, .quest_tag = tag};
        JournalEntryView view{};
        return query_journal_entries(*c->state, std::span{&req, 1}, std::span{&view, 1})
            && view.present && view.completed;
    };

    hooks.set_objective = +[](void* ud, ObjectHandle actor, StringView quest, StringView name,
                               int32_t scope, int32_t progress, int32_t target, int32_t outcome, bool optional) -> bool {
        auto& ctx = *static_cast<Context*>(ud);
        if (scope < 0 || scope > int32_t(JournalScope::world) || outcome < 0 || outcome > int32_t(JournalOutcome::abandoned)
            || progress < 0 || target < 1) { return false; }
        const JournalObjectiveUpdate req{actor, quest, {.name = std::string(name), .scope = JournalScope(scope), .outcome = JournalOutcome(outcome), .party = JournalScope(scope) == JournalScope::party ? ctx.state->party_for(actor) : 0, .progress = uint32_t(progress), .target = uint32_t(target), .optional = optional}};
        JournalStatus result{};
        return update_journal_objectives(*ctx.state, {&req, 1}, ctx.tick, {&result, 1})
            && (result == JournalStatus::ok || result == JournalStatus::unchanged);
    };
    hooks.objective_progress = +[](void* ud, ObjectHandle actor, StringView quest, StringView name, int32_t scope) -> int32_t {
        if (actor == ObjectHandle{} || name.empty() || scope < 0 || scope > int32_t(JournalScope::world)) { return -1; }
        const auto& journal = *static_cast<Context*>(ud)->state;
        const auto index = find_objective_index(journal, actor, quest, name, JournalScope(scope));
        return index < journal.rows.size() ? int32_t(journal.rows[index].objective.progress) : -1;
    };
    prev_hooks_ = runtime.set_journal_script_hooks(hooks);
    bound_ = true;
}

ScopedJournalRuntimeBinding::~ScopedJournalRuntimeBinding() noexcept
{
    if (bound_) {
        runtime.set_journal_script_hooks(prev_hooks_);
    }
}

} // namespace nw::gameplay
