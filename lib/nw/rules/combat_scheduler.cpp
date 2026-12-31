#include "combat_scheduler.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/EventSystem.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/AreaSpatialIndex.hpp"
#include "../objects/Creature.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/Array.hpp"
#include "../smalls/Bytecode.hpp"
#include "../smalls/Smalls.hpp"
#include "../smalls/runtime.hpp"
#include "combat.hpp"
#include "effects.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace nw::combat {
namespace {

bool is_int_compatible_type(const smalls::Runtime& runtime, smalls::TypeID type_id) noexcept
{
    while (true) {
        const auto* type = runtime.get_type(type_id);
        if (!type) { return false; }
        if (type->type_kind != smalls::TK_alias
            && type->type_kind != smalls::TK_newtype) {
            return type->primitive_kind == smalls::PK_int;
        }
        if (!type->type_params[0].is<smalls::TypeID>()) { return false; }
        type_id = type->type_params[0].as<smalls::TypeID>();
    }
}

bool is_array_type(const smalls::Runtime& runtime, smalls::TypeID type_id) noexcept
{
    const auto* type = runtime.get_type(type_id);
    return type && type->type_kind == smalls::TK_array;
}

const smalls::StructDef* get_value_struct_def(
    smalls::Runtime& runtime, smalls::TypeID type_id)
{
    const auto* type = runtime.get_type(type_id);
    if (!type || type->type_kind != smalls::TK_struct || !type->type_params[0].is<smalls::StructID>()) {
        return nullptr;
    }

    auto struct_id = type->type_params[0].as<smalls::StructID>();
    const auto* result = runtime.type_table_.get(struct_id);
    return result && result->is_value_type ? result : nullptr;
}

smalls::Value make_object_arg(smalls::Runtime& runtime, ObjectHandle handle)
{
    return smalls::detail::make_value(&runtime, handle);
}

void read_effects_apply_at_offset(smalls::Runtime& rt, const smalls::Value& data,
    uint32_t offset, smalls::TypeID type_id,
    absl::InlinedVector<Effect*, 8>& out)
{
    out.clear();
    if (offset == UINT32_MAX) { return; }
    auto value = rt.read_value_field_at_offset(data, offset, type_id);
    if (!value.type_id.value) { return; }
    auto* values = smalls::detail::value_cast<smalls::IArray*>(&rt, value);
    if (!values) { return; }
    out.reserve(values->size());
    smalls::Value elem;
    for (size_t i = 0; i < values->size(); ++i) {
        if (!values->get_value(i, elem, rt)) { continue; }
        auto handle = smalls::detail::value_cast<TypedHandle>(&rt, elem);
        if (!handle.is_valid()) { continue; }
        if (auto* effect = kernel::effects().get(handle)) {
            out.push_back(effect);
            kernel::runtime().set_handle_ownership(handle, smalls::OwnershipMode::ENGINE_OWNED);
        }
    }
}

void read_effects_remove_at_offset(smalls::Runtime& rt, const smalls::Value& data,
    uint32_t offset, smalls::TypeID type_id,
    absl::InlinedVector<EffectHandle, 8>& out)
{
    out.clear();
    if (offset == UINT32_MAX) { return; }
    auto value = rt.read_value_field_at_offset(data, offset, type_id);
    if (!value.type_id.value) { return; }
    auto* values = smalls::detail::value_cast<smalls::IArray*>(&rt, value);
    if (!values) { return; }
    out.reserve(values->size());
    smalls::Value elem;
    for (size_t i = 0; i < values->size(); ++i) {
        if (!values->get_value(i, elem, rt)) { continue; }
        auto handle = smalls::detail::value_cast<TypedHandle>(&rt, elem);
        if (!handle.is_valid()) { continue; }
        if (auto* effect = kernel::effects().get(handle)) {
            out.push_back(effect->handle());
        }
    }
}

struct AttackDataFieldCache {
    uint32_t offset = UINT32_MAX;
    smalls::TypeID type_id;
};

struct AttackDataOffsetCache {
    bool valid = false;
    AttackDataFieldCache attack_type;
    AttackDataFieldCache attack_result;
    AttackDataFieldCache attack_roll;
    AttackDataFieldCache attack_bonus;
    AttackDataFieldCache armor_class;
    AttackDataFieldCache nth_attack;
    AttackDataFieldCache damage_total;
    AttackDataFieldCache critical_multiplier;
    AttackDataFieldCache critical_threat;
    AttackDataFieldCache concealment;
    AttackDataFieldCache iteration_penalty;
    AttackDataFieldCache is_ranged;
    AttackDataFieldCache target_is_creature;
    AttackDataFieldCache effects_to_apply;
    AttackDataFieldCache effects_to_remove;
};

struct CombatPolicyCache {
    uint64_t service_generation = 0;
    String module;
    smalls::BytecodeModule* bytecode_module = nullptr;
    const smalls::CompiledFunction* resolve_attack = nullptr;
    const smalls::CompiledFunction* resolve_reaction_attack = nullptr;
    const smalls::CompiledFunction* resolve_attack_cooldown_ticks = nullptr;
    const smalls::CompiledFunction* resolve_attack_windup_ticks = nullptr;
    const smalls::CompiledFunction* commit_attack_damage = nullptr;
    const smalls::CompiledFunction* resolve_initiative = nullptr;
    const smalls::CompiledFunction* on_attack_committed = nullptr;
    const smalls::CompiledFunction* resolve_attack_range = nullptr;
    const smalls::CompiledFunction* on_actor_moved = nullptr;
    float movement_reaction_radius = 0;
    AttackDataOffsetCache offsets;
};

bool has_departing_creature_within(const nw::AreaSpatialIndex& spatial, ObjectID area_id,
    ObjectHandle exclude_actor, glm::vec3 from, glm::vec3 to, float radius) noexcept
{
    const auto* bucket = spatial.find_area(area_id);
    if (!bucket || bucket->dirty || bucket->needs_sync) {
        return true; // Conservative fallback when spatial bucket is unavailable.
    }
    radius *= bucket->max_creature_scale;
    const auto& entries = bucket->entries;
    const float min_x = from.x - radius;
    const float max_x = from.x + radius;
    const float r2 = radius * radius;
    auto it = std::lower_bound(entries.begin(), entries.end(), min_x,
        [](const nw::SpatialEntry& entry, float bound) noexcept {
            return entry.x < bound;
        });
    for (; it != entries.end() && it->x <= max_x; ++it) {
        if ((it->type_bit & nw::spatial_type_mask_creatures) == 0
            || it->object == exclude_actor) {
            continue;
        }
        const float fdx = it->x - from.x;
        const float fdy = it->y - from.y;
        const float fdz = it->z - from.z;
        const float from_d2 = fdx * fdx + fdy * fdy + fdz * fdz;
        if (from_d2 > r2) {
            continue;
        }
        const float tdx = it->x - to.x;
        const float tdy = it->y - to.y;
        const float tdz = it->z - to.z;
        const float to_d2 = tdx * tdx + tdy * tdy + tdz * tdz;
        if (to_d2 > from_d2) {
            return true;
        }
    }
    return false;
}

thread_local CombatPolicyCache combat_policy;

bool combat_policy_is_current() noexcept
{
    return combat_policy.bytecode_module
        && combat_policy.service_generation == kernel::services().generation()
        && combat_policy.module == kernel::config().combat_policy_module();
}

bool function_has_parameters(smalls::Runtime& runtime,
    const smalls::CompiledFunction* function,
    std::span<const smalls::TypeID> parameters)
{
    if (!function || function->param_count != parameters.size()) { return false; }
    for (size_t index = 0; index < parameters.size(); ++index) {
        if (runtime.get_function_param_type(function->function_type, index)
            != parameters[index]) {
            return false;
        }
    }
    return true;
}

bool resolve_attack_data_offsets(smalls::Runtime& runtime,
    smalls::TypeID result_type, AttackDataOffsetCache& result)
{
    const auto* definition = get_value_struct_def(runtime, result_type);
    if (!definition) { return false; }

    auto resolve = [&](StringView name,
                       bool (*accepts)(const smalls::Runtime&, smalls::TypeID)) {
        AttackDataFieldCache field;
        const uint32_t index = definition->field_index(name);
        if (index == UINT32_MAX) { return field; }
        const auto& source = definition->fields[index];
        if (!accepts(runtime, source.type_id)) { return field; }
        field.offset = source.offset;
        field.type_id = source.type_id;
        return field;
    };
    auto accepts_int = [](const smalls::Runtime& candidate_runtime,
                           smalls::TypeID type_id) {
        return is_int_compatible_type(candidate_runtime, type_id);
    };
    auto accepts_bool = [](const smalls::Runtime& candidate_runtime,
                            smalls::TypeID type_id) {
        return type_id == candidate_runtime.bool_type();
    };

    result.attack_type = resolve("attack_type", accepts_int);
    result.attack_result = resolve("attack_result", accepts_int);
    result.attack_roll = resolve("attack_roll", accepts_int);
    result.attack_bonus = resolve("attack_bonus", accepts_int);
    result.armor_class = resolve("armor_class", accepts_int);
    result.nth_attack = resolve("nth_attack", accepts_int);
    result.damage_total = resolve("damage_total", accepts_int);
    result.critical_multiplier = resolve("critical_multiplier", accepts_int);
    result.critical_threat = resolve("critical_threat", accepts_int);
    result.concealment = resolve("concealment", accepts_int);
    result.iteration_penalty = resolve("iteration_penalty", accepts_int);
    result.is_ranged = resolve("is_ranged", accepts_bool);
    result.target_is_creature = resolve("target_is_creature", accepts_bool);
    result.effects_to_apply = resolve("effects_to_apply", is_array_type);
    result.effects_to_remove = resolve("effects_to_remove", is_array_type);

    const std::array required{
        result.attack_type,
        result.attack_result,
        result.attack_roll,
        result.attack_bonus,
        result.armor_class,
        result.nth_attack,
        result.damage_total,
        result.critical_multiplier,
        result.critical_threat,
        result.concealment,
        result.iteration_penalty,
        result.is_ranged,
        result.target_is_creature,
        result.effects_to_apply,
        result.effects_to_remove,
    };
    result.valid = std::ranges::all_of(required,
        [](const AttackDataFieldCache& field) {
            return field.offset != UINT32_MAX;
        });
    return result.valid;
}

thread_local CombatSchedulerState fallback_scheduler_state;
thread_local CombatSchedulerState* bound_scheduler_state = nullptr;

CombatSchedulerState& current_scheduler_state() noexcept
{
    auto& state = bound_scheduler_state ? *bound_scheduler_state : fallback_scheduler_state;
    state.sync_service_generation(kernel::services().generation());
    return state;
}

// Same-tick ordering for one creature's combat events. Negated because the
// event queue takes the lowest priority first, and higher initiative acts
// first. A creature not in combat sorts at 0 alongside everything that does
// not care about initiative.
int64_t combat_event_priority(const AutoAttackRow* state) noexcept
{
    return state && state->active ? -static_cast<int64_t>(state->initiative) : 0;
}

int64_t combat_event_priority(const CombatSchedulerState& state, ObjectHandle attacker) noexcept
{
    return combat_event_priority(state.find(attacker));
}

bool creature_is_dead(const Creature& cre) noexcept
{
    if (const auto* vitals = kernel::objects().components().find_vitals(cre.handle())) {
        return vitals->hp_current <= 0;
    }
    return false;
}

constexpr size_t max_recent_attack_records = 4096;

void record_attack_event(CombatSchedulerState& scheduler, ObjectHandle attacker, ObjectHandle target,
    const AttackData& data, int damage_applied, uint8_t windup_ticks)
{
    if (scheduler.recent_attacks.size() >= max_recent_attack_records) {
        return;
    }
    scheduler.recent_attacks.push_back(AttackEventRecord{
        .attacker = attacker,
        .target = target,
        .damage_applied = damage_applied,
        .attack_result = static_cast<int32_t>(data.result),
        .killing_blow = data.is_killing_blow,
        .windup_ticks = windup_ticks,
    });
}

constexpr uint32_t max_immediate_attack_chain_per_tick = 16;

void notify_attack_committed(CombatSchedulerState& scheduler, Creature* attacker,
    ObjectBase* target, const AttackData& data)
{
    if (!attacker || !target || !combat_policy_is_current() || !combat_policy.on_attack_committed) {
        return;
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.reserve(3);
    args.push_back(make_object_arg(runtime, attacker->handle()));
    args.push_back(make_object_arg(runtime, target->handle()));
    args.push_back(smalls::Value::make_bool(data.is_killing_blow));

    ++scheduler.commit_notification_depth;
    const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
        combat_policy.on_attack_committed, args);
    --scheduler.commit_notification_depth;
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.on_attack_committed failed: {}",
            combat_policy.module, result.error_message);
    }
}

// Unified commit & bookkeeping path shared by scheduled attacks, auto-attacks,
// and reaction attacks. Aborted/blocked attacks (attack_roll < 0) are skipped
// cleanly without marking has_acted, committing damage/effects, recording an
// attack event, or firing post-commit hooks.
bool commit_and_bookkeep_attack(CombatSchedulerState& scheduler, Creature* attacker,
    ObjectBase* target, AttackData& data, uint8_t windup_ticks = 0)
{
    if (!attacker || !target || data.attack_roll < 0) {
        return false;
    }

    const ObjectHandle attacker_handle = attacker->handle();
    const ObjectHandle target_handle = target->handle();
    if (auto* row = scheduler.find(attacker_handle); row && row->active) {
        row->has_acted = true;
    }

    const int applied = combat::commit_attack_damage(&data);
    combat::commit_attack_effects(&data);
    if (!data.is_killing_blow) {
        if (auto* cre = target->as_creature(); cre && creature_is_dead(*cre)) {
            data.is_killing_blow = true;
        }
    }
    record_attack_event(scheduler, attacker_handle, target_handle, data, applied, windup_ticks);
    notify_attack_committed(scheduler, attacker, target, data);
    return true;
}

void scheduled_attack_event_callback(const kernel::EventHandle& ev)
{
    const ObjectHandle target_handle = ObjectHandle::from_ull(ev.user_value);
    auto* attacker = kernel::objects().get<Creature>(ev.object);
    auto* target = kernel::objects().get_object_base(target_handle);
    if (!attacker || !target || creature_is_dead(*attacker)) {
        return;
    }

    auto& scheduler = current_scheduler_state();
    AttackData data;
    if (combat::resolve_attack(attacker, target, &data)) {
        commit_and_bookkeep_attack(scheduler, attacker, target, data);
    }
}

void auto_attack_event_callback(const kernel::EventHandle& ev)
{
    auto& scheduler = current_scheduler_state();
    const ObjectHandle attacker_handle = ev.object;
    const uint64_t event_generation = ev.user_value;

    auto* attacker = kernel::objects().get<Creature>(attacker_handle);
    auto* state = scheduler.find(attacker_handle);
    if (!attacker || !state || !state->active || state->paused || state->generation != event_generation) {
        return;
    }

    if (creature_is_dead(*attacker)) {
        scheduler.remove(attacker_handle);
        return;
    }

    const ObjectHandle target_handle = state->target;
    auto* target = kernel::objects().get_object_base(target_handle);
    if (!target) {
        scheduler.remove(attacker_handle);
        return;
    }

    if (auto* cre = target->as_creature(); cre && creature_is_dead(*cre)) {
        scheduler.remove(attacker_handle);
        return;
    }

    const uint32_t pacing_ticks = state->pacing_ticks;
    const auto windup = state->windup_ticks;
    AttackData data;
    if (combat::resolve_attack(attacker, target, &data)) {
        commit_and_bookkeep_attack(scheduler, attacker, target, data, windup);
    }

    if (creature_is_dead(*attacker)) {
        scheduler.remove(attacker_handle);
        return;
    }

    // Re-resolve after script callbacks: target death, stop_auto_attack, or
    // retargeting may have removed or advanced this row.
    auto* updated = scheduler.find(attacker_handle);
    if (!updated || !updated->active || updated->generation != event_generation) {
        return;
    }

    const auto delay = combat::resolve_attack_cooldown_ticks(attacker, pacing_ticks);
    updated = scheduler.find(attacker_handle);
    if (!updated || updated->generation != event_generation) { return; }
    updated->next_attack_tick = kernel::events().current_tick() + delay;
    updated->windup_ticks = static_cast<uint8_t>(std::min<uint32_t>(delay, updated->policy_windup_ticks));
    kernel::events().add_custom_value(attacker_handle, &auto_attack_event_callback, delay,
        event_generation, combat_event_priority(updated));
}

} // namespace

void CombatSchedulerState::clear() noexcept
{
    rows.clear();
    attacker_index.clear();
    recent_attacks.clear();
    recent_ability_damage.clear();
    immediate_chain_tick = UINT64_MAX;
    immediate_chain_counts.clear();
    commit_notification_depth = 0;
}

void CombatSchedulerState::sync_service_generation(uint64_t generation) noexcept
{
    if (service_generation != generation) {
        clear();
        service_generation = generation;
    }
}

const AutoAttackRow* CombatSchedulerState::find(ObjectHandle attacker) const noexcept
{
    const auto it = attacker_index.find(attacker.to_ull());
    if (it == attacker_index.end() || it->second >= rows.size()) {
        return nullptr;
    }
    return &rows[it->second];
}

AutoAttackRow* CombatSchedulerState::find(ObjectHandle attacker) noexcept
{
    const auto it = attacker_index.find(attacker.to_ull());
    if (it == attacker_index.end() || it->second >= rows.size()) {
        return nullptr;
    }
    return &rows[it->second];
}

AutoAttackRow* CombatSchedulerState::upsert(ObjectHandle attacker)
{
    if (auto* existing = find(attacker)) {
        return existing;
    }
    if (rows.size() >= max_auto_attack_rows) {
        return nullptr;
    }
    const uint32_t index = static_cast<uint32_t>(rows.size());
    rows.push_back(AutoAttackRow{.attacker = attacker});
    attacker_index.emplace(attacker.to_ull(), index);
    return &rows[index];
}

bool CombatSchedulerState::remove(ObjectHandle attacker) noexcept
{
    const auto it = attacker_index.find(attacker.to_ull());
    if (it == attacker_index.end()) {
        return false;
    }
    const uint32_t index = it->second;
    attacker_index.erase(it);
    if (index >= rows.size()) {
        return false;
    }
    const uint32_t last = static_cast<uint32_t>(rows.size() - 1);
    if (index != last) {
        rows[index] = rows[last];
        attacker_index[rows[index].attacker.to_ull()] = index;
    }
    rows.pop_back();
    return true;
}

CombatSchedulerState* bind_scheduler_state(CombatSchedulerState* state) noexcept
{
    CombatSchedulerState* previous = bound_scheduler_state;
    bound_scheduler_state = state;
    return previous;
}

CombatSchedulerState& active_scheduler_state() noexcept
{
    return current_scheduler_state();
}

bool initialize_policy(smalls::Runtime& runtime)
{
    CombatPolicyCache candidate;
    candidate.service_generation = kernel::services().generation();
    candidate.module = kernel::config().combat_policy_module();
    if (candidate.module.empty()) {
        LOG_F(ERROR, "[combat] no package combat policy module is configured");
        combat_policy = {};
        return false;
    }

    auto* script = runtime.load_module(candidate.module);
    if (!script || script->errors() != 0) {
        LOG_F(ERROR, "[combat] failed to load package combat policy '{}'",
            candidate.module);
        combat_policy = {};
        return false;
    }
    candidate.bytecode_module = runtime.get_or_compile_module(script);
    if (!candidate.bytecode_module) {
        LOG_F(ERROR, "[combat] failed to compile package combat policy '{}'",
            candidate.module);
        combat_policy = {};
        return false;
    }

    candidate.resolve_attack = candidate.bytecode_module->get_function("resolve_attack");
    candidate.resolve_attack_cooldown_ticks = candidate.bytecode_module->get_function("resolve_attack_cooldown_ticks");
    const auto creature_type = runtime.object_subtype_for_tag(ObjectType::creature);
    const std::array attack_parameters{creature_type, runtime.object_type()};
    const std::array cooldown_parameters{creature_type, runtime.int_type()};
    if (!function_has_parameters(runtime, candidate.resolve_attack,
            attack_parameters)
        || !function_has_parameters(runtime,
            candidate.resolve_attack_cooldown_ticks, cooldown_parameters)
        || !candidate.resolve_attack_cooldown_ticks
        || !is_int_compatible_type(runtime,
            candidate.resolve_attack_cooldown_ticks->return_type)) {
        LOG_F(ERROR,
            "[combat] package policy '{}' has invalid required function signatures",
            candidate.module);
        combat_policy = {};
        return false;
    }

    // Optional hook: a policy without it resolves attacks without applying
    // damage, which is how every profile behaved before this existed. An
    // unexpected signature is ignored rather than fatal, for the same reason.
    const std::array commit_damage_parameters{runtime.object_type(), runtime.int_type()};
    candidate.commit_attack_damage = candidate.bytecode_module->get_function("commit_attack_damage");
    if (candidate.commit_attack_damage
        && !(function_has_parameters(runtime, candidate.commit_attack_damage,
                 commit_damage_parameters)
            && is_int_compatible_type(runtime,
                candidate.commit_attack_damage->return_type))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.commit_attack_damage' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.commit_attack_damage = nullptr;
    }

    // Optional hook, same contract as commit_attack_damage: without it every
    // creature's initiative is 0, which ties and leaves same-tick ordering to
    // insertion order.
    const std::array initiative_parameters{creature_type};
    candidate.resolve_initiative = candidate.bytecode_module->get_function("resolve_initiative");
    if (candidate.resolve_initiative
        && !(function_has_parameters(runtime, candidate.resolve_initiative,
                 initiative_parameters)
            && is_int_compatible_type(runtime,
                candidate.resolve_initiative->return_type))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.resolve_initiative' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.resolve_initiative = nullptr;
    }

    // Optional post-commit attack notification hook (e.g., follow-up attacks on kill).
    const std::array committed_parameters{creature_type, runtime.object_type(), runtime.bool_type()};
    candidate.on_attack_committed = candidate.bytecode_module->get_function("on_attack_committed");
    if (candidate.on_attack_committed
        && !(function_has_parameters(runtime, candidate.on_attack_committed,
                 committed_parameters)
            && candidate.on_attack_committed->return_type == runtime.void_type())) {
        LOG_F(WARNING,
            "[combat] package policy '{}.on_attack_committed' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.on_attack_committed = nullptr;
    }

    // An absent hook preserves immediate auto-attack admission.
    const std::array attacker_parameters{creature_type};
    candidate.resolve_attack_windup_ticks = candidate.bytecode_module->get_function("resolve_attack_windup_ticks");
    if (candidate.resolve_attack_windup_ticks
        && (!function_has_parameters(runtime, candidate.resolve_attack_windup_ticks, attacker_parameters)
            || !is_int_compatible_type(runtime, candidate.resolve_attack_windup_ticks->return_type))) {
        LOG_F(WARNING, "[combat] {}.resolve_attack_windup_ticks has an unexpected signature; ignoring it", candidate.module);
        candidate.resolve_attack_windup_ticks = nullptr;
    }

    // Optional authoritative attack reach hook.
    candidate.resolve_attack_range = candidate.bytecode_module->get_function("resolve_attack_range");
    if (candidate.resolve_attack_range
        && !((function_has_parameters(runtime, candidate.resolve_attack_range, attacker_parameters)
                 || function_has_parameters(runtime, candidate.resolve_attack_range, attack_parameters))
            && (candidate.resolve_attack_range->return_type == runtime.float_type()
                || is_int_compatible_type(runtime, candidate.resolve_attack_range->return_type)))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.resolve_attack_range' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.resolve_attack_range = nullptr;
    }

    // Optional movement reaction and reaction-attack resolution hooks.
    const auto area_type = runtime.object_subtype_for_tag(ObjectType::area);
    const std::array move_reaction_parameters{
        area_type, creature_type,
        runtime.float_type(), runtime.float_type(), runtime.float_type(),
        runtime.float_type(), runtime.float_type(), runtime.float_type()};
    candidate.on_actor_moved = candidate.bytecode_module->get_function("on_actor_moved");
    if (candidate.on_actor_moved
        && !(function_has_parameters(runtime, candidate.on_actor_moved,
                 move_reaction_parameters)
            && is_int_compatible_type(runtime, candidate.on_actor_moved->return_type))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.on_actor_moved' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.on_actor_moved = nullptr;
    }

    // A policy may opt into a departure-distance filter. With no bound,
    // every movement reaches the policy, including non-melee reactions.
    if (const auto* bound = candidate.bytecode_module->get_function("movement_reaction_radius");
        candidate.on_actor_moved && bound && bound->param_count == 0 && bound->return_type == runtime.float_type()) {
        const auto result = runtime.execute_compiled(candidate.bytecode_module, bound, {});
        if (result.ok() && std::isfinite(result.value.data.fval) && result.value.data.fval > 0) {
            candidate.movement_reaction_radius = result.value.data.fval;
        }
    }

    candidate.resolve_reaction_attack = candidate.bytecode_module->get_function("resolve_reaction_attack");
    if (candidate.resolve_reaction_attack
        && !(function_has_parameters(runtime, candidate.resolve_reaction_attack, attack_parameters)
            && candidate.resolve_reaction_attack->return_type == candidate.resolve_attack->return_type)) {
        LOG_F(WARNING,
            "[combat] package policy '{}.resolve_reaction_attack' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.resolve_reaction_attack = nullptr;
    }

    if (!resolve_attack_data_offsets(runtime,
            candidate.resolve_attack->return_type, candidate.offsets)) {
        LOG_F(ERROR,
            "[combat] package policy '{}.resolve_attack' has an invalid result layout",
            candidate.module);
        combat_policy = {};
        return false;
    }

    combat_policy = std::move(candidate);
    return true;
}

namespace {

bool resolve_attack_with_fn(const smalls::CompiledFunction* fn, const char* fn_name,
    Creature* attacker, ObjectBase* target, AttackData* out)
{
    if (!attacker || !target || !fn) { return false; }

    auto& rt = kernel::runtime();
    if (!combat_policy_is_current()) {
        LOG_F(ERROR,
            "[combat] package combat policy is unavailable for the current service generation");
        return false;
    }

    Vector<smalls::Value> args;
    args.push_back(make_object_arg(rt, attacker->handle()));
    args.push_back(make_object_arg(rt, target->handle()));

    auto exec_result = rt.execute_compiled(combat_policy.bytecode_module, fn, args);

    if (!exec_result.ok()) {
        LOG_F(WARNING, "[combat] {}.{} failed: {}",
            combat_policy.module, fn_name, exec_result.error_message);
        return false;
    }
    if (exec_result.value.type_id != combat_policy.resolve_attack->return_type) {
        LOG_F(ERROR, "[combat] {}.{} returned an invalid result type",
            combat_policy.module, fn_name);
        return false;
    }

    // Decode using pre-cached byte offsets.
    const auto& c = combat_policy.offsets;
    auto read_int = [&](const AttackDataFieldCache& fc) -> int32_t {
        return rt.read_value_field_at_offset(exec_result.value, fc.offset, fc.type_id).data.ival;
    };
    auto read_bool = [&](const AttackDataFieldCache& fc) -> bool {
        auto v = rt.read_value_field_at_offset(exec_result.value, fc.offset, fc.type_id);
        return (fc.type_id == rt.bool_type()) ? v.data.bval : (v.data.ival != 0);
    };

    AttackData scratch;
    auto* data = out ? out : &scratch;
    data->attacker = attacker;
    data->target = target;
    data->type = AttackType::make(read_int(c.attack_type));
    data->target_is_creature = read_bool(c.target_is_creature);
    data->is_ranged_attack = read_bool(c.is_ranged);
    data->nth_attack = read_int(c.nth_attack);
    data->result = static_cast<AttackResult>(read_int(c.attack_result));
    data->attack_roll = read_int(c.attack_roll);
    data->attack_bonus = read_int(c.attack_bonus);
    data->armor_class = read_int(c.armor_class);
    data->damage_total = read_int(c.damage_total);
    data->multiplier = read_int(c.critical_multiplier);
    data->threat_range = read_int(c.critical_threat);
    data->concealment = read_int(c.concealment);
    data->iteration_penalty = read_int(c.iteration_penalty);

    read_effects_apply_at_offset(rt, exec_result.value,
        c.effects_to_apply.offset, c.effects_to_apply.type_id, data->effects_to_apply);
    read_effects_remove_at_offset(rt, exec_result.value,
        c.effects_to_remove.offset, c.effects_to_remove.type_id, data->effects_to_remove);

    return true;
}

} // namespace

bool resolve_attack(Creature* attacker, ObjectBase* target, AttackData* out)
{
    if (!combat_policy_is_current()) {
        LOG_F(ERROR,
            "[combat] package combat policy is unavailable for the current service generation");
        return false;
    }
    return resolve_attack_with_fn(combat_policy.resolve_attack, "resolve_attack",
        attacker, target, out);
}

uint32_t resolve_attack_cooldown_ticks(const Creature* attacker, uint32_t pacing_ticks)
{
    if (!attacker || !combat_policy_is_current()) { return 1; }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.push_back(make_object_arg(runtime, attacker->handle()));
    const auto bounded_pacing_ticks = std::min<uint32_t>(pacing_ticks,
        static_cast<uint32_t>(std::numeric_limits<int32_t>::max()));
    args.push_back(smalls::Value::make_int(
        static_cast<int32_t>(bounded_pacing_ticks)));

    const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
        combat_policy.resolve_attack_cooldown_ticks, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.resolve_attack_cooldown_ticks failed: {}",
            combat_policy.module, result.error_message);
        return 1;
    }

    return result.value.data.ival > 0
        ? static_cast<uint32_t>(result.value.data.ival)
        : 1;
}

int resolve_initiative(const Creature* attacker)
{
    if (!attacker || !combat_policy_is_current() || !combat_policy.resolve_initiative) {
        return 0;
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.push_back(make_object_arg(runtime, attacker->handle()));

    const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
        combat_policy.resolve_initiative, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.resolve_initiative failed: {}",
            combat_policy.module, result.error_message);
        return 0;
    }
    return result.value.data.ival;
}

int current_initiative(const CombatSchedulerState& state, ObjectHandle attacker) noexcept
{
    const auto* row = state.find(attacker);
    return row && row->active ? row->initiative : 0;
}

int current_initiative(const Creature* attacker)
{
    if (!attacker) { return 0; }
    return current_initiative(current_scheduler_state(), attacker->handle());
}

bool query_combatants_acted(const CombatSchedulerState& state,
    std::span<const ObjectHandle> actors,
    std::span<uint8_t> out_in_combat,
    std::span<uint8_t> out_has_acted) noexcept
{
    if (actors.size() != out_in_combat.size() || actors.size() != out_has_acted.size()) {
        return false;
    }
    for (size_t i = 0; i < actors.size(); ++i) {
        const auto* row = state.find(actors[i]);
        const bool active = row && row->active;
        out_in_combat[i] = active ? 1u : 0u;
        out_has_acted[i] = (active && row->has_acted) ? 1u : 0u;
    }
    return true;
}

bool mark_combatants_acted(CombatSchedulerState& state,
    std::span<const ObjectHandle> actors,
    std::span<bool> results) noexcept
{
    if (actors.size() != results.size()) {
        return false;
    }
    state.sync_service_generation(kernel::services().generation());
    for (size_t i = 0; i < actors.size(); ++i) {
        auto* row = state.find(actors[i]);
        if (row && row->active) {
            row->has_acted = true;
            results[i] = true;
        } else {
            results[i] = false;
        }
    }
    return true;
}

bool in_combat(const Creature* actor)
{
    if (!actor) { return false; }
    const ObjectHandle handle = actor->handle();
    uint8_t active = 0;
    uint8_t acted = 0;
    return query_combatants_acted(current_scheduler_state(),
               std::span{&handle, 1}, std::span{&active, 1}, std::span{&acted, 1})
        && active != 0;
}

bool has_acted_in_combat(const Creature* actor)
{
    if (!actor) { return false; }
    const ObjectHandle handle = actor->handle();
    uint8_t active = 0;
    uint8_t acted = 0;
    return query_combatants_acted(current_scheduler_state(),
               std::span{&handle, 1}, std::span{&active, 1}, std::span{&acted, 1})
        && acted != 0;
}

bool mark_acted_in_combat(const Creature* actor)
{
    if (!actor) { return false; }
    const ObjectHandle handle = actor->handle();
    bool marked = false;
    return mark_combatants_acted(current_scheduler_state(),
               std::span{&handle, 1}, std::span{&marked, 1})
        && marked;
}

bool resolve_attack_ranges(std::span<const Creature* const> attackers,
    std::span<float> out_ranges, float fallback, std::span<const ObjectHandle> targets)
{
    if (attackers.size() != out_ranges.size() || (!targets.empty() && targets.size() != attackers.size())
        || !std::isfinite(fallback) || fallback <= 0.0f) {
        return false;
    }
    std::fill(out_ranges.begin(), out_ranges.end(), fallback);
    if (!combat_policy_is_current() || !combat_policy.resolve_attack_range) {
        return true;
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.resize(combat_policy.resolve_attack_range->param_count);
    for (size_t i = 0; i < attackers.size(); ++i) {
        const Creature* attacker = attackers[i];
        if (!attacker) {
            continue;
        }
        args[0] = make_object_arg(runtime, attacker->handle());
        if (args.size() == 2) {
            args[1] = make_object_arg(runtime, targets.empty() ? ObjectHandle{} : targets[i]);
        }
        const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
            combat_policy.resolve_attack_range, args);
        if (!result.ok()) {
            LOG_F(WARNING, "[combat] {}.resolve_attack_range failed: {}",
                combat_policy.module, result.error_message);
            continue;
        }
        float resolved = 0.0f;
        if (result.value.type_id == runtime.float_type()) {
            resolved = result.value.data.fval;
        } else if (is_int_compatible_type(runtime, result.value.type_id)) {
            resolved = static_cast<float>(result.value.data.ival);
        }
        if (std::isfinite(resolved) && resolved > 0.0f) {
            out_ranges[i] = resolved;
        }
    }
    return true;
}

float resolve_attack_range(const Creature* attacker, float fallback, ObjectHandle target)
{
    float range = (std::isfinite(fallback) && fallback > 0.0f) ? fallback : 2.5f;
    resolve_attack_ranges(std::span{&attacker, 1}, std::span{&range, 1}, range, std::span{&target, 1});
    return range;
}

bool has_movement_reaction_policy() noexcept
{
    return combat_policy_is_current() && combat_policy.on_actor_moved != nullptr;
}

int32_t on_actor_moved(ObjectHandle area, ObjectHandle mover,
    glm::vec3 from, glm::vec3 to)
{
    if (!combat_policy_is_current() || !combat_policy.on_actor_moved
        || area.type != ObjectType::area
        || (mover.type != ObjectType::creature && mover.type != ObjectType::player)
        || !std::isfinite(from.x) || !std::isfinite(from.y) || !std::isfinite(from.z)
        || !std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z)) {
        return 0;
    }

    if (combat_policy.movement_reaction_radius > 0
        && !has_departing_creature_within(kernel::objects().components().spatial_index(), area.id,
            mover, from, to, combat_policy.movement_reaction_radius)) {
        return 0;
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.reserve(8);
    args.push_back(make_object_arg(runtime, area));
    args.push_back(make_object_arg(runtime, mover));
    args.push_back(smalls::Value::make_float(from.x));
    args.push_back(smalls::Value::make_float(from.y));
    args.push_back(smalls::Value::make_float(from.z));
    args.push_back(smalls::Value::make_float(to.x));
    args.push_back(smalls::Value::make_float(to.y));
    args.push_back(smalls::Value::make_float(to.z));

    const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
        combat_policy.on_actor_moved, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.on_actor_moved failed: {}",
            combat_policy.module, result.error_message);
        return 0;
    }
    return result.value.data.ival > 0 ? result.value.data.ival : 0;
}

bool execute_reaction_attack(Creature* reactor, ObjectBase* subject, AttackData* out)
{
    if (!reactor || !subject || creature_is_dead(*reactor) || !combat_policy_is_current()) {
        return false;
    }
    const auto* fn = combat_policy.resolve_reaction_attack
        ? combat_policy.resolve_reaction_attack
        : combat_policy.resolve_attack;
    const char* fn_name = combat_policy.resolve_reaction_attack ? "resolve_reaction_attack" : "resolve_attack";

    AttackData scratch;
    AttackData* data = out ? out : &scratch;
    if (!resolve_attack_with_fn(fn, fn_name, reactor, subject, data)) {
        return false;
    }
    return commit_and_bookkeep_attack(current_scheduler_state(), reactor, subject, *data);
}

bool schedule_attack(Creature* attacker, ObjectBase* target, uint64_t delay_ticks)
{
    if (!attacker || !target) {
        return false;
    }

    auto& scheduler = current_scheduler_state();
    if (delay_ticks == 0 && scheduler.commit_notification_depth > 0) {
        const uint64_t now_tick = kernel::events().current_tick();
        if (scheduler.immediate_chain_tick != now_tick) {
            scheduler.immediate_chain_tick = now_tick;
            scheduler.immediate_chain_counts.clear();
        }
        uint32_t& attacker_count = scheduler.immediate_chain_counts[attacker->handle().to_ull()];
        if (attacker_count >= max_immediate_attack_chain_per_tick) {
            return false;
        }
        ++attacker_count;
    }
    kernel::events().add_custom_value(attacker->handle(), &scheduled_attack_event_callback, delay_ticks,
        target->handle().to_ull(), combat_event_priority(scheduler, attacker->handle()));
    return true;
}

bool start_auto_attacks(CombatSchedulerState& state,
    std::span<const AutoAttackStartRequest> requests, std::span<bool> results)
{
    if (requests.size() != results.size()) {
        return false;
    }
    state.sync_service_generation(kernel::services().generation());
    for (size_t i = 0; i < requests.size(); ++i) {
        results[i] = false;
        const auto& req = requests[i];
        if (!req.attacker || !req.target || state.next_generation == UINT64_MAX) {
            continue;
        }
        const ObjectHandle attacker_handle = req.attacker->handle();
        uint8_t windup = 0;
        if (req.use_policy_windup && combat_policy_is_current() && combat_policy.resolve_attack_windup_ticks) {
            auto& runtime = kernel::runtime();
            const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
                combat_policy.resolve_attack_windup_ticks, {make_object_arg(runtime, attacker_handle)});
            if (result.ok() && result.value.data.ival >= 0 && result.value.data.ival <= UINT8_MAX) {
                windup = static_cast<uint8_t>(result.value.data.ival);
            } else {
                LOG_F(WARNING, "[combat] {}.resolve_attack_windup_ticks failed or returned a value outside 0..255", combat_policy.module);
            }
        }
        AutoAttackRow* existing = state.find(attacker_handle);
        const bool entering_combat = !existing || !existing->active;
        int32_t initiative = existing ? existing->initiative : 0;
        if (entering_combat) {
            if (!existing && state.rows.size() >= max_auto_attack_rows) {
                continue;
            }
            // Once per combat, not once per call: retargeting mid-fight keeps
            // the existing roll. stop_auto_attack ends combat and clears it.
            initiative = resolve_initiative(req.attacker);
        }

        AutoAttackRow* row = state.upsert(attacker_handle);
        if (!row) {
            continue;
        }
        row->target = req.target->handle();
        // 0 is meaningful here -- it defers to the policy -- so it is not clamped.
        row->pacing_ticks = req.pacing_ticks;
        row->active = true;
        row->initiative = initiative;
        if (entering_combat) {
            row->has_acted = false;
        }
        row->generation = ++state.next_generation;

        const auto now = kernel::events().current_tick();
        uint64_t delay = windup ? uint64_t{windup} + 1 : req.initial_delay_ticks;
        // Begin a fresh windup, never advancing a swing that was already scheduled.
        if (row->paused && row->next_attack_tick > now) {
            delay = std::max(delay, row->next_attack_tick - now);
        }
        row->paused = false;
        row->windup_ticks = row->policy_windup_ticks = windup;
        row->next_attack_tick = now + delay;
        kernel::events().add_custom_value(attacker_handle, &auto_attack_event_callback,
            delay, row->generation, combat_event_priority(row));
        results[i] = true;
    }
    return true;
}

bool stop_auto_attacks(CombatSchedulerState& state,
    std::span<const ObjectHandle> attackers, std::span<bool> results) noexcept
{
    if (attackers.size() != results.size()) {
        return false;
    }
    state.sync_service_generation(kernel::services().generation());
    for (size_t i = 0; i < attackers.size(); ++i) {
        results[i] = state.remove(attackers[i]);
    }
    return true;
}

bool start_auto_attack(Creature* attacker, ObjectBase* target,
    uint64_t initial_delay_ticks, uint32_t pacing_ticks)
{
    const AutoAttackStartRequest request{
        .attacker = attacker,
        .target = target,
        .initial_delay_ticks = initial_delay_ticks,
        .pacing_ticks = pacing_ticks,
    };
    bool started = false;
    return start_auto_attacks(current_scheduler_state(), std::span{&request, 1}, std::span{&started, 1})
        && started;
}

bool stop_auto_attack(Creature* attacker)
{
    if (!attacker) {
        return false;
    }
    const ObjectHandle handle = attacker->handle();
    bool stopped = false;
    return stop_auto_attacks(current_scheduler_state(), std::span{&handle, 1}, std::span{&stopped, 1})
        && stopped;
}

bool resolve_attack_and_schedule(Creature* attacker, ObjectBase* target,
    uint32_t pacing_ticks, AttackData* out)
{
    if (!combat::resolve_attack(attacker, target, out) || !attacker || !target) {
        return false;
    }

    auto delay = combat::resolve_attack_cooldown_ticks(attacker, pacing_ticks);
    combat::schedule_attack(attacker, target, delay);
    return true;
}

// Applies the resolved damage total to the target through the policy's
// commit_attack_damage hook. Returns the hit points actually removed.
int commit_attack_damage(AttackData* data)
{
    if (!data || !data->target || data->damage_total <= 0) {
        return 0;
    }
    if (!combat_policy_is_current() || !combat_policy.commit_attack_damage) {
        return 0;
    }

    auto& rt = kernel::runtime();
    Vector<smalls::Value> args;
    args.push_back(make_object_arg(rt, data->target->handle()));
    args.push_back(smalls::Value::make_int(data->damage_total));

    const auto result = rt.execute_compiled(combat_policy.bytecode_module,
        combat_policy.commit_attack_damage, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.commit_attack_damage failed: {}",
            combat_policy.module, result.error_message);
        return 0;
    }

    const int applied = result.value.data.ival;
    if (auto* cre = data->target->as_creature()) {
        data->is_killing_blow = creature_is_dead(*cre);
    }
    return applied;
}

int commit_attack(AttackData* data)
{
    if (!data || !data->target) {
        return 0;
    }

    // Damage lands before effects so that an effect keyed off the target being
    // dead (or alive) sees the post-damage state.
    const int applied = commit_attack_damage(data);
    return applied + commit_attack_effects(data);
}

int commit_attack_effects(AttackData* data)
{
    if (!data || !data->target) {
        return 0;
    }

    nw::Vector<nw::Effect*> to_apply;
    to_apply.reserve(data->effects_to_apply.size());
    for (auto* eff : data->effects_to_apply) {
        if (eff) {
            to_apply.push_back(eff);
        }
    }

    nw::Vector<nw::Effect*> apply_failed;
    kernel::effects().apply_to(data->target, to_apply, &apply_failed);
    for (auto* eff : apply_failed) {
        kernel::effects().destroy(eff);
    }

    nw::Vector<nw::Effect*> to_remove;
    to_remove.reserve(data->effects_to_remove.size());
    for (const auto& handle : data->effects_to_remove) {
        auto* eff = handle.effect ? handle.effect : kernel::effects().get(handle.runtime_handle);
        if (!eff) {
            continue;
        }

        to_remove.push_back(eff);
    }

    kernel::effects().remove_from(data->target, to_remove, true);

    data->effects_to_apply.clear();
    data->effects_to_remove.clear();
    return static_cast<int>(to_apply.size() + to_remove.size());
}

} // namespace nw::combat
