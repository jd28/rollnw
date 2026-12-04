#include "combat_scheduler.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/EventSystem.hpp"
#include "../kernel/Kernel.hpp"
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
    auto result = smalls::Value::make_object(handle);
    result.type_id = runtime.object_subtype_for_tag(handle.type);
    return result;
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
    const smalls::CompiledFunction* resolve_aoo_attack = nullptr;
    const smalls::CompiledFunction* resolve_attack_cooldown_ticks = nullptr;
    const smalls::CompiledFunction* commit_attack_damage = nullptr;
    const smalls::CompiledFunction* resolve_initiative = nullptr;
    const smalls::CompiledFunction* resolve_cleave_target = nullptr;
    const smalls::CompiledFunction* resolve_attack_range = nullptr;
    const smalls::CompiledFunction* provoke_aoo_movement = nullptr;
    const smalls::CompiledFunction* provoke_aoo_casting = nullptr;
    const smalls::CompiledFunction* provoke_aoo_ranged = nullptr;
    AttackDataOffsetCache offsets;
};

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
    const AttackData& data, int damage_applied)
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
    });
}

constexpr uint32_t max_cleave_chain_per_tick = 16;

void maybe_schedule_cleave(CombatSchedulerState& scheduler, Creature* attacker,
    ObjectBase* target, const AttackData& data)
{
    if (!attacker || !target || !data.is_killing_blow) {
        return;
    }
    const uint64_t now_tick = kernel::events().current_tick();
    if (scheduler.cleave_chain_tick != now_tick) {
        scheduler.cleave_chain_tick = now_tick;
        scheduler.cleave_chain_counts.clear();
    }
    const uint64_t attacker_key = attacker->handle().to_ull();
    uint32_t& attacker_count = scheduler.cleave_chain_counts[attacker_key];
    if (attacker_count >= max_cleave_chain_per_tick) {
        return;
    }
    const ObjectHandle next_handle = combat::resolve_cleave_target(attacker, target);
    if (next_handle == ObjectHandle{} || next_handle == attacker->handle() || next_handle == target->handle()) {
        return;
    }
    auto* next_target = kernel::objects().get_object_base(next_handle);
    if (!next_target) {
        return;
    }
    if (auto* cre = next_target->as_creature(); cre && creature_is_dead(*cre)) {
        return;
    }
    ++attacker_count;
    combat::schedule_attack(attacker, next_target, 0);
}

// Unified commit & bookkeeping path shared by scheduled attacks, auto-attacks,
// and Attacks of Opportunity. Aborted/blocked attacks (attack_roll < 0) are
// skipped cleanly without marking has_acted, committing damage/effects,
// recording an attack event, or scheduling Cleave.
bool commit_and_bookkeep_attack(CombatSchedulerState& scheduler, Creature* attacker,
    ObjectBase* target, AttackData& data)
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
    record_attack_event(scheduler, attacker_handle, target_handle, data, applied);
    maybe_schedule_cleave(scheduler, attacker, target, data);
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
    if (!attacker || !state || !state->active || state->generation != event_generation) {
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
    AttackData data;
    if (combat::resolve_attack(attacker, target, &data)) {
        commit_and_bookkeep_attack(scheduler, attacker, target, data);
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
    kernel::events().add_custom_value(attacker_handle, &auto_attack_event_callback, delay,
        event_generation, combat_event_priority(updated));
}

} // namespace

void CombatSchedulerState::clear() noexcept
{
    rows.clear();
    attacker_index.clear();
    recent_attacks.clear();
    cleave_chain_tick = UINT64_MAX;
    cleave_chain_counts.clear();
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

    // Optional Cleave / Great Cleave follow-up target hook.
    const std::array cleave_parameters{creature_type, runtime.object_type()};
    candidate.resolve_cleave_target = candidate.bytecode_module->get_function("resolve_cleave_target");
    if (candidate.resolve_cleave_target
        && !(function_has_parameters(runtime, candidate.resolve_cleave_target,
                 cleave_parameters)
            && candidate.resolve_cleave_target->return_type == runtime.object_type())) {
        LOG_F(WARNING,
            "[combat] package policy '{}.resolve_cleave_target' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.resolve_cleave_target = nullptr;
    }

    // Optional authoritative attack reach hook.
    const std::array attack_range_parameters{creature_type};
    candidate.resolve_attack_range = candidate.bytecode_module->get_function("resolve_attack_range");
    if (candidate.resolve_attack_range
        && !(function_has_parameters(runtime, candidate.resolve_attack_range,
                 attack_range_parameters)
            && (candidate.resolve_attack_range->return_type == runtime.float_type()
                || is_int_compatible_type(runtime, candidate.resolve_attack_range->return_type)))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.resolve_attack_range' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.resolve_attack_range = nullptr;
    }

    // Optional spatial AoO hooks (movement & casting).
    const auto area_type = runtime.object_subtype_for_tag(ObjectType::area);
    const std::array move_aoo_parameters{
        area_type, creature_type,
        runtime.float_type(), runtime.float_type(), runtime.float_type(),
        runtime.float_type(), runtime.float_type(), runtime.float_type()};
    candidate.provoke_aoo_movement = candidate.bytecode_module->get_function("provoke_aoo_movement");
    if (candidate.provoke_aoo_movement
        && !(function_has_parameters(runtime, candidate.provoke_aoo_movement,
                 move_aoo_parameters)
            && is_int_compatible_type(runtime, candidate.provoke_aoo_movement->return_type))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.provoke_aoo_movement' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.provoke_aoo_movement = nullptr;
    }

    const std::array cast_aoo_parameters{area_type, creature_type};
    candidate.provoke_aoo_casting = candidate.bytecode_module->get_function("provoke_aoo_casting");
    if (candidate.provoke_aoo_casting
        && !(function_has_parameters(runtime, candidate.provoke_aoo_casting,
                 cast_aoo_parameters)
            && is_int_compatible_type(runtime, candidate.provoke_aoo_casting->return_type))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.provoke_aoo_casting' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.provoke_aoo_casting = nullptr;
    }

    candidate.provoke_aoo_ranged = candidate.bytecode_module->get_function("provoke_aoo_ranged");
    if (candidate.provoke_aoo_ranged
        && !(function_has_parameters(runtime, candidate.provoke_aoo_ranged,
                 cast_aoo_parameters)
            && is_int_compatible_type(runtime, candidate.provoke_aoo_ranged->return_type))) {
        LOG_F(WARNING,
            "[combat] package policy '{}.provoke_aoo_ranged' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.provoke_aoo_ranged = nullptr;
    }

    candidate.resolve_aoo_attack = candidate.bytecode_module->get_function("resolve_aoo_attack");
    if (candidate.resolve_aoo_attack
        && !(function_has_parameters(runtime, candidate.resolve_aoo_attack, attack_parameters)
            && candidate.resolve_aoo_attack->return_type == candidate.resolve_attack->return_type)) {
        LOG_F(WARNING,
            "[combat] package policy '{}.resolve_aoo_attack' has an unexpected signature; ignoring it",
            candidate.module);
        candidate.resolve_aoo_attack = nullptr;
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

ObjectHandle resolve_cleave_target(Creature* attacker, ObjectBase* slain_target)
{
    if (!attacker || !slain_target || !combat_policy_is_current() || !combat_policy.resolve_cleave_target) {
        return ObjectHandle{};
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.push_back(make_object_arg(runtime, attacker->handle()));
    args.push_back(make_object_arg(runtime, slain_target->handle()));

    const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
        combat_policy.resolve_cleave_target, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.resolve_cleave_target failed: {}",
            combat_policy.module, result.error_message);
        return ObjectHandle{};
    }
    return result.value.data.oval;
}

bool resolve_attack_ranges(std::span<const Creature* const> attackers,
    std::span<float> out_ranges, float fallback)
{
    if (attackers.size() != out_ranges.size() || !std::isfinite(fallback) || fallback <= 0.0f) {
        return false;
    }
    std::fill(out_ranges.begin(), out_ranges.end(), fallback);
    if (!combat_policy_is_current() || !combat_policy.resolve_attack_range) {
        return true;
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.resize(1);
    for (size_t i = 0; i < attackers.size(); ++i) {
        const Creature* attacker = attackers[i];
        if (!attacker) {
            continue;
        }
        args[0] = make_object_arg(runtime, attacker->handle());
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

float resolve_attack_range(const Creature* attacker, float fallback)
{
    float range = (std::isfinite(fallback) && fallback > 0.0f) ? fallback : 2.5f;
    resolve_attack_ranges(std::span{&attacker, 1}, std::span{&range, 1}, range);
    return range;
}

bool has_movement_aoo_policy() noexcept
{
    return combat_policy_is_current() && combat_policy.provoke_aoo_movement != nullptr;
}

int32_t provoke_aoo_movement(ObjectHandle area, ObjectHandle mover,
    glm::vec3 from, glm::vec3 to)
{
    if (!combat_policy_is_current() || !combat_policy.provoke_aoo_movement
        || area.type != ObjectType::area
        || (mover.type != ObjectType::creature && mover.type != ObjectType::player)
        || !std::isfinite(from.x) || !std::isfinite(from.y) || !std::isfinite(from.z)
        || !std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z)) {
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
        combat_policy.provoke_aoo_movement, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.provoke_aoo_movement failed: {}",
            combat_policy.module, result.error_message);
        return 0;
    }
    return result.value.data.ival > 0 ? result.value.data.ival : 0;
}

int32_t provoke_aoo_casting(ObjectHandle area, ObjectHandle caster)
{
    if (!combat_policy_is_current() || !combat_policy.provoke_aoo_casting
        || area.type != ObjectType::area
        || (caster.type != ObjectType::creature && caster.type != ObjectType::player)) {
        return 0;
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.reserve(2);
    args.push_back(make_object_arg(runtime, area));
    args.push_back(make_object_arg(runtime, caster));

    const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
        combat_policy.provoke_aoo_casting, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.provoke_aoo_casting failed: {}",
            combat_policy.module, result.error_message);
        return 0;
    }
    return result.value.data.ival > 0 ? result.value.data.ival : 0;
}

int32_t provoke_aoo_ranged(ObjectHandle area, ObjectHandle shooter)
{
    if (!combat_policy_is_current() || !combat_policy.provoke_aoo_ranged
        || area.type != ObjectType::area
        || (shooter.type != ObjectType::creature && shooter.type != ObjectType::player)) {
        return 0;
    }

    auto& runtime = kernel::runtime();
    Vector<smalls::Value> args;
    args.reserve(2);
    args.push_back(make_object_arg(runtime, area));
    args.push_back(make_object_arg(runtime, shooter));

    const auto result = runtime.execute_compiled(combat_policy.bytecode_module,
        combat_policy.provoke_aoo_ranged, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[combat] {}.provoke_aoo_ranged failed: {}",
            combat_policy.module, result.error_message);
        return 0;
    }
    return result.value.data.ival > 0 ? result.value.data.ival : 0;
}

bool execute_aoo_attack(Creature* reactor, ObjectBase* subject, AttackData* out)
{
    if (!reactor || !subject || creature_is_dead(*reactor) || !combat_policy_is_current()) {
        return false;
    }
    const auto* fn = combat_policy.resolve_aoo_attack
        ? combat_policy.resolve_aoo_attack
        : combat_policy.resolve_attack;
    const char* fn_name = combat_policy.resolve_aoo_attack ? "resolve_aoo_attack" : "resolve_attack";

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

    const auto& scheduler = current_scheduler_state();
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

        kernel::events().add_custom_value(attacker_handle, &auto_attack_event_callback,
            req.initial_delay_ticks, row->generation, combat_event_priority(row));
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
