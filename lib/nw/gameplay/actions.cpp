#include "actions.hpp"

#include <glm/geometric.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/equipment_changes.hpp>
#include <nw/profiles/nwn1/scriptbridge.hpp>
#include <nw/rules/combat_scheduler.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>

namespace nw::gameplay {
namespace {

static_assert(std::is_trivially_copyable_v<ActorActionState>);

constexpr float default_melee_attack_range = 2.5f;
constexpr float default_ability_cast_range = 12.0f;

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool active(const ActorActionState& state)
{
    return state.phase == ActionPhase::requested || state.phase == ActionPhase::moving
        || state.phase == ActionPhase::grabbing || state.phase == ActionPhase::recovering
        || state.phase == ActionPhase::drawing || state.phase == ActionPhase::casting
        || state.phase == ActionPhase::attacking;
}

bool valid_combat_target_type(ObjectType type) noexcept
{
    return type == ObjectType::creature || type == ObjectType::player
        || type == ObjectType::door || type == ObjectType::placeable;
}

bool creature_is_dead(ObjectHandle handle) noexcept
{
    if (handle.type != ObjectType::creature && handle.type != ObjectType::player) {
        return false;
    }
    const auto* vitals = kernel::objects().components().find_vitals(handle);
    return vitals && vitals->hp_current <= 0;
}

void stop_actor_auto_attack(ObjectHandle actor) noexcept
{
    auto& scheduler = combat::active_scheduler_state();
    if (scheduler.find(actor)) {
        bool stopped = false;
        combat::stop_auto_attacks(scheduler, std::span{&actor, 1}, std::span{&stopped, 1});
    }
}

EquipmentActionTiming equipment_timing(const ActorActionState& state)
{
    if ((state.kind != ActionKind::equip && state.kind != ActionKind::unequip)
        || state.slot < 4 || state.slot > 5) { return {}; }
    return state.hand_timings[state.slot - 4];
}

void finish(ActorActionState& state, ActorActionResult& result, ActionStatus status)
{
    state.phase = ActionPhase::finished;
    state.status = status;
    result.status = status;
    result.item = state.target;
}

bool valid_request(const ActorActionRequest& request)
{
    const auto& cell = request.inventory_cell;
    const bool automatic = cell.page == -1 && cell.row == -1 && cell.col == -1;
    const bool explicit_cell = cell.page >= 0 && cell.page < UINT8_MAX && cell.row >= 0
        && cell.row < Inventory::max_rows && cell.col >= 0 && cell.col < Inventory::max_columns;
    if (request.kind == ActionKind::move_inventory ? !explicit_cell
            : request.kind == ActionKind::unequip  ? !automatic && !explicit_cell
                                                   : !automatic) { return false; }
    switch (request.kind) {
    case ActionKind::move_to:
        return finite(request.destination);
    case ActionKind::cancel:
        return true;
    case ActionKind::equip:
    case ActionKind::unequip:
        return request.target.type == ObjectType::item && request.slot >= 0 && request.slot < 18;
    case ActionKind::pickup:
    case ActionKind::drop:
    case ActionKind::move_inventory:
        return request.target.type == ObjectType::item;
    case ActionKind::attack:
        return valid_combat_target_type(request.target.type)
            && std::isfinite(request.ability_range) && request.ability_range >= 0.0f;
    case ActionKind::use_ability:
        return request.ability_domain >= 0 && request.ability_domain <= 3
            && request.ability_id >= 0
            && std::isfinite(request.ability_range) && request.ability_range >= 0.0f
            && std::isfinite(request.ability_aoe_radius) && request.ability_aoe_radius >= 0.0f
            && ((request.ability_flags & action_ability_flag_has_point) != 0
                    ? finite(request.destination)
                    : request.target != ObjectHandle{});
    }
    return false;
}

// Runtime handles protect against destruction/reuse between ticks and script
// callbacks. They resolve into existing component storage; the action loop and
// movement protocol remain contiguous, indexed rows. No new object graph.
bool actor_in_area(ObjectHandle actor, ObjectHandle area)
{
    if ((actor.type != ObjectType::creature && actor.type != ObjectType::player)
        || !kernel::objects().valid(actor)) { return false; }
    const auto* spatial = kernel::objects().components().find_spatial(actor);
    return spatial && spatial->area == area.id && finite(spatial->position);
}

} // namespace

bool submit_actor_actions(std::span<ActorActionState> states,
    std::span<const ActorActionRequest> requests, std::span<ActorActionResult> results)
{
    std::fill(results.begin(), results.end(), ActorActionResult{.status = ActionStatus::invalid_input});
    if (requests.size() != results.size()) { return false; }
    for (size_t index = 0; index < requests.size(); ++index) {
        const auto& request = requests[index];
        auto& result = results[index];
        result.item = request.target;
        if (request.actor_index >= states.size() || !valid_request(request)) { continue; }
        auto& state = states[request.actor_index];
        if (state.kind == ActionKind::attack && request.kind != ActionKind::attack) {
            stop_actor_auto_attack(state.actor);
        }
        state.target = request.target;
        state.destination = request.destination;
        state.slot = request.slot;
        state.inventory_cell = request.inventory_cell;
        state.ability_domain = request.ability_domain;
        state.ability_id = request.ability_id;
        state.ability_source = request.ability_source;
        state.ability_modifier = request.ability_modifier;
        state.ability_range = request.ability_range;
        state.ability_aoe_radius = request.ability_aoe_radius;
        state.cast_ticks = request.cast_ticks;
        state.cast_caster_level = 0;
        state.cast_effective_level = 0;
        state.cast_save_dc = 0;
        state.cast_last_hp = 0;
        state.cast_snapshotted = 0;
        state.ability_flags = request.ability_flags;
        state.elapsed_ticks = 0;
        state.kind = request.kind;
        state.phase = ActionPhase::requested;
        state.status = ActionStatus::accepted;
        result.status = ActionStatus::accepted;
    }
    return true;
}

bool prepare_actor_actions(ObjectHandle area, std::span<ActorActionState> states,
    std::span<ActionMovement> movement, std::span<ActorActionResult> results)
{
    std::fill(movement.begin(), movement.end(), ActionMovement{});
    std::fill(results.begin(), results.end(), ActorActionResult{});
    if (states.size() != movement.size() || states.size() != results.size()) { return false; }
    const bool area_valid = area.type == ObjectType::area && kernel::objects().valid(area);
    for (size_t index = 0; index < states.size(); ++index) {
        auto& state = states[index];
        const auto timing = equipment_timing(state);
        const bool invalid_draw = state.phase == ActionPhase::drawing
            && (timing.duration_ticks == 0 || state.elapsed_ticks > timing.duration_ticks
                || (state.status != ActionStatus::accepted && state.status != ActionStatus::applied
                    && state.status != ActionStatus::profile_failed));
        if (state.phase > ActionPhase::attacking || state.kind > ActionKind::use_ability
            || timing.equip_tick > timing.duration_ticks || timing.unequip_tick > timing.duration_ticks
            || invalid_draw
            || ((state.phase == ActionPhase::grabbing || state.phase == ActionPhase::recovering)
                && state.kind != ActionKind::pickup)
            || (state.phase == ActionPhase::casting && state.kind != ActionKind::use_ability)
            || (state.phase == ActionPhase::attacking && state.kind != ActionKind::attack)
            || (state.kind == ActionKind::move_to && !finite(state.destination))) {
            movement[index].kind = ActionMovementKind::stop;
            finish(state, results[index], ActionStatus::invalid_input);
            continue;
        }
        if (!active(state)) { continue; }
        auto& motion = movement[index];
        auto& result = results[index];
        if (!area_valid || !actor_in_area(state.actor, area)) {
            if (state.kind == ActionKind::attack) {
                stop_actor_auto_attack(state.actor);
            }
            motion.kind = ActionMovementKind::stop;
            finish(state, result, ActionStatus::inactive);
            continue;
        }
        if (state.kind == ActionKind::cancel) {
            stop_actor_auto_attack(state.actor);
            motion.kind = ActionMovementKind::stop;
            finish(state, result, ActionStatus::cancelled);
        } else if (state.kind == ActionKind::attack) {
            if (!valid_combat_target_type(state.target.type)
                || !kernel::objects().valid(state.target)
                || state.target == state.actor) {
                stop_actor_auto_attack(state.actor);
                motion.kind = ActionMovementKind::stop;
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            if (creature_is_dead(state.target)) {
                stop_actor_auto_attack(state.actor);
                motion.kind = ActionMovementKind::stop;
                finish(state, result, ActionStatus::applied);
                continue;
            }
            const auto& components = kernel::objects().components();
            const auto* actor_sp = components.find_spatial(state.actor);
            const auto* target_sp = components.find_spatial(state.target);
            if (!actor_sp || !target_sp || target_sp->area != area.id || !finite(target_sp->position)) {
                stop_actor_auto_attack(state.actor);
                motion.kind = ActionMovementKind::stop;
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            const float range = state.ability_range > 0.0f ? state.ability_range : default_melee_attack_range;
            const float dist = glm::distance(actor_sp->position, target_sp->position);
            if (dist > range) {
                if (state.phase == ActionPhase::attacking) {
                    stop_actor_auto_attack(state.actor);
                }
                if (state.phase != ActionPhase::moving || target_sp->position != state.destination) {
                    state.destination = target_sp->position;
                    motion = {.destination = state.destination, .kind = ActionMovementKind::move_to};
                    state.phase = ActionPhase::moving;
                }
            } else {
                motion.kind = ActionMovementKind::stop;
            }
        } else if (state.kind == ActionKind::use_ability) {
            if (state.phase == ActionPhase::casting) {
                motion.kind = ActionMovementKind::stop;
                continue;
            }
            const bool has_point = (state.ability_flags & action_ability_flag_has_point) != 0;
            glm::vec3 target_pos = state.destination;
            if (!has_point) {
                const auto* target_sp = kernel::objects().valid(state.target)
                    ? kernel::objects().components().find_spatial(state.target)
                    : nullptr;
                if (!target_sp || target_sp->area != area.id || !finite(target_sp->position)) {
                    motion.kind = ActionMovementKind::stop;
                    finish(state, result, ActionStatus::rejected);
                    continue;
                }
                target_pos = target_sp->position;
            } else if (!finite(target_pos)) {
                motion.kind = ActionMovementKind::stop;
                finish(state, result, ActionStatus::invalid_input);
                continue;
            }
            const auto* actor_sp = kernel::objects().components().find_spatial(state.actor);
            const float range = state.ability_range > 0.0f ? state.ability_range : default_ability_cast_range;
            const float dist = actor_sp ? glm::distance(actor_sp->position, target_pos) : range + 1.0f;
            if (dist > range) {
                if (state.phase == ActionPhase::requested || target_pos != state.destination) {
                    state.destination = target_pos;
                    motion = {.destination = state.destination, .kind = ActionMovementKind::move_to};
                    state.phase = ActionPhase::moving;
                }
            } else {
                state.destination = target_pos;
                motion.kind = ActionMovementKind::stop;
            }
        } else if (state.kind == ActionKind::pickup) {
            if (state.phase == ActionPhase::recovering) {
                motion.kind = ActionMovementKind::stop;
                continue;
            }
            const auto* spatial = state.target.type == ObjectType::item && kernel::objects().valid(state.target)
                ? kernel::objects().components().find_spatial(state.target)
                : nullptr;
            if (!spatial || spatial->area != area.id || !finite(spatial->position)) {
                motion.kind = ActionMovementKind::stop;
                finish(state, result, ActionStatus::rejected);
                result.transfer_status = ItemTransferStatus::invalid_ownership;
                continue;
            }
            if (state.phase == ActionPhase::grabbing) {
                motion.kind = ActionMovementKind::stop;
            } else if (state.phase == ActionPhase::requested || spatial->position != state.destination) {
                state.destination = spatial->position;
                motion = {.destination = state.destination, .kind = ActionMovementKind::move_to};
                state.phase = ActionPhase::moving;
            }
        } else if (state.kind == ActionKind::move_to) {
            if (state.phase == ActionPhase::requested) {
                motion = {.destination = state.destination, .kind = ActionMovementKind::move_to};
                state.phase = ActionPhase::moving;
            }
        } else {
            motion.kind = ActionMovementKind::stop;
        }
    }
    return true;
}

bool complete_actor_actions(ObjectHandle area, const nav::NavWorldState& navigation,
    float pickup_reach, std::span<ActorActionState> states,
    std::span<const ActionMovementStatus> movement, std::span<ActorActionResult> results)
{
    std::fill(results.begin(), results.end(), ActorActionResult{});
    if (states.size() != movement.size() || states.size() != results.size()
        || !std::isfinite(pickup_reach) || pickup_reach <= 0.0f
        || std::ranges::any_of(movement, [](auto value) { return value > ActionMovementStatus::failed; })) { return false; }
    const auto generation = kernel::services().generation();
    for (size_t index = 0; index < states.size(); ++index) {
        auto& state = states[index];
        if (!active(state)) { continue; }
        auto& result = results[index];
        if (kernel::services().generation() != generation || area.type != ObjectType::area
            || !kernel::objects().valid(area) || !actor_in_area(state.actor, area)) {
            finish(state, result, ActionStatus::inactive);
            continue;
        }
        const auto timing = equipment_timing(state);
        const auto equipment_commit_tick = state.kind == ActionKind::unequip ? timing.unequip_tick : timing.equip_tick;
        if (state.phase == ActionPhase::drawing) {
            if (state.elapsed_ticks < timing.duration_ticks) { ++state.elapsed_ticks; }
            // The commit result is retained in the row; its side effects and
            // result are never emitted a second time during the remaining pose.
            if (state.status != ActionStatus::accepted) {
                if (state.elapsed_ticks >= timing.duration_ticks) { state.phase = ActionPhase::finished; }
                continue;
            }
            if (state.elapsed_ticks < equipment_commit_tick) { continue; }
        }
        if (state.phase == ActionPhase::recovering) {
            if (state.elapsed_ticks < state.pickup_ticks) { ++state.elapsed_ticks; }
            if (state.elapsed_ticks >= state.pickup_ticks) { state.phase = ActionPhase::finished; }
            continue;
        }
        if (state.kind == ActionKind::move_to
            || (state.kind == ActionKind::pickup && state.phase != ActionPhase::grabbing)) {
            if (movement[index] == ActionMovementStatus::failed) {
                finish(state, result, ActionStatus::movement_failed);
                continue;
            }
            if (state.kind == ActionKind::move_to) {
                if (movement[index] == ActionMovementStatus::arrived) { finish(state, result, ActionStatus::applied); }
                continue;
            }
        }
        auto* actor = kernel::objects().get<Creature>(state.actor);
        if (!actor) {
            finish(state, result, ActionStatus::inactive);
            continue;
        }
        if (state.kind == ActionKind::attack) {
            if (state.phase == ActionPhase::moving && movement[index] == ActionMovementStatus::failed) {
                stop_actor_auto_attack(state.actor);
                finish(state, result, ActionStatus::movement_failed);
                continue;
            }
            auto* target_obj = kernel::objects().get_object_base(state.target);
            if (!target_obj || state.target == state.actor) {
                stop_actor_auto_attack(state.actor);
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            if (creature_is_dead(state.target)) {
                stop_actor_auto_attack(state.actor);
                finish(state, result, ActionStatus::applied);
                continue;
            }
            const auto& components = kernel::objects().components();
            const auto* actor_sp = components.find_spatial(state.actor);
            const auto* target_sp = components.find_spatial(state.target);
            const float range = state.ability_range > 0.0f ? state.ability_range : default_melee_attack_range;
            const bool in_range = actor_sp && target_sp && target_sp->area == area.id
                && glm::distance(actor_sp->position, target_sp->position) <= range;
            if (!in_range) {
                if (movement[index] == ActionMovementStatus::moving) { continue; }
                stop_actor_auto_attack(state.actor);
                finish(state, result, ActionStatus::movement_failed);
                continue;
            }
            auto& scheduler = combat::active_scheduler_state();
            const auto* existing = scheduler.find(state.actor);
            if (!existing || !existing->active || existing->target != state.target) {
                const combat::AutoAttackStartRequest req{
                    .attacker = actor,
                    .target = target_obj,
                    .initial_delay_ticks = 0,
                    .pacing_ticks = 0,
                };
                bool started = false;
                combat::start_auto_attacks(scheduler, std::span{&req, 1}, std::span{&started, 1});
                if (!started) {
                    finish(state, result, ActionStatus::profile_failed);
                    continue;
                }
                result.attack_started = true;
                result.changed = true;
            }
            state.phase = ActionPhase::attacking;
            state.status = ActionStatus::accepted;
            result.status = ActionStatus::accepted;
            continue;
        }
        if (state.kind == ActionKind::use_ability) {
            if (state.phase == ActionPhase::moving && movement[index] == ActionMovementStatus::failed) {
                finish(state, result, ActionStatus::movement_failed);
                continue;
            }
            const bool has_point = (state.ability_flags & action_ability_flag_has_point) != 0;
            const bool is_defensive = (state.ability_flags & action_ability_flag_defensive) != 0;
            glm::vec3 target_pos = state.destination;
            if (!has_point) {
                const auto* target_sp = kernel::objects().valid(state.target)
                    ? kernel::objects().components().find_spatial(state.target)
                    : nullptr;
                if (!target_sp || target_sp->area != area.id || !finite(target_sp->position)) {
                    finish(state, result, ActionStatus::rejected);
                    continue;
                }
                target_pos = target_sp->position;
                state.destination = target_pos;
            }

            auto read_actor_hp = [](ObjectHandle h) noexcept -> int32_t {
                const auto* v = kernel::objects().components().find_vitals(h);
                return v ? v->hp_current : 0;
            };
            auto has_actor_vitals = [](ObjectHandle h) noexcept -> bool {
                const auto* v = kernel::objects().components().find_vitals(h);
                return v && v->hp_max > 0;
            };

            if (state.phase != ActionPhase::casting) {
                const auto* actor_sp = kernel::objects().components().find_spatial(state.actor);
                const float range = state.ability_range > 0.0f ? state.ability_range : default_ability_cast_range;
                const bool in_range = actor_sp && glm::distance(actor_sp->position, target_pos) <= range;
                if (!in_range) {
                    if (movement[index] == ActionMovementStatus::moving) { continue; }
                    finish(state, result, ActionStatus::movement_failed);
                    continue;
                }

                // Cast-time snapshot: capture caster_level, effective_level, save_dc
                // at the start of casting rather than at impact.
                Vector<smalls::Value> snap_args;
                snap_args.reserve(5);
                snap_args.push_back(nwn1::bridge::make_object_arg(state.actor));
                snap_args.push_back(smalls::Value::make_int(state.ability_domain));
                snap_args.push_back(smalls::Value::make_int(state.ability_id));
                snap_args.push_back(smalls::Value::make_int(state.ability_source));
                snap_args.push_back(smalls::Value::make_int(state.ability_modifier));
                const auto snap_status = nwn1::bridge::call_nwn1_module_int(
                    "nwn1.ability", "snapshot_ability_use", snap_args);
                if (kernel::services().generation() != generation || !snap_status.has_value()) {
                    finish(state, result, ActionStatus::profile_failed);
                    continue;
                }
                if (*snap_status != 1) {
                    result.ability_status = *snap_status;
                    finish(state, result, ActionStatus::rejected);
                    continue;
                }
                const auto cl = nwn1::bridge::call_nwn1_module_int("nwn1.ability", "get_last_snapshot_caster_level", {});
                const auto el = nwn1::bridge::call_nwn1_module_int("nwn1.ability", "get_last_snapshot_effective_level", {});
                const auto dc = nwn1::bridge::call_nwn1_module_int("nwn1.ability", "get_last_snapshot_save_dc", {});
                state.cast_caster_level = cl.value_or(0);
                state.cast_effective_level = el.value_or(0);
                state.cast_save_dc = dc.value_or(0);
                state.cast_last_hp = read_actor_hp(state.actor);
                state.cast_snapshotted = 1;

                // Casting in combat: defensive cast checks Concentration vs 15 + spell_level
                // (+4 DC within 4m of enemy unless Combat Casting); non-defensive provokes AoO.
                if (is_defensive) {
                    Vector<smalls::Value> def_args;
                    def_args.reserve(3);
                    def_args.push_back(nwn1::bridge::make_object_arg(area));
                    def_args.push_back(nwn1::bridge::make_object_arg(state.actor));
                    def_args.push_back(smalls::Value::make_int(state.cast_effective_level));
                    const auto passed = nwn1::bridge::call_nwn1_module_bool(
                        "nwn1.ability", "check_defensive_casting", def_args);
                    if (kernel::services().generation() != generation || !passed.has_value()) {
                        finish(state, result, ActionStatus::profile_failed);
                        continue;
                    }
                    if (!*passed) {
                        result.ability_status = -2; // interrupted
                        finish(state, result, ActionStatus::rejected);
                        continue;
                    }
                } else {
                    Vector<smalls::Value> aoo_args;
                    aoo_args.reserve(2);
                    aoo_args.push_back(nwn1::bridge::make_object_arg(area));
                    aoo_args.push_back(nwn1::bridge::make_object_arg(state.actor));
                    const auto aoo_count = nwn1::bridge::call_nwn1_module_int(
                        "nwn1.combat", "provoke_aoo_casting", aoo_args);
                    if (kernel::services().generation() != generation) {
                        finish(state, result, ActionStatus::profile_failed);
                        continue;
                    }
                    if (aoo_count.has_value() && *aoo_count > 0 && has_actor_vitals(state.actor)) {
                        const int32_t hp_now = read_actor_hp(state.actor);
                        const int32_t dmg = state.cast_last_hp - hp_now;
                        state.cast_last_hp = hp_now;
                        if (hp_now <= 0) {
                            result.ability_status = -2;
                            finish(state, result, ActionStatus::rejected);
                            continue;
                        }
                        if (dmg > 0) {
                            Vector<smalls::Value> int_args;
                            int_args.reserve(3);
                            int_args.push_back(nwn1::bridge::make_object_arg(state.actor));
                            int_args.push_back(smalls::Value::make_int(dmg));
                            int_args.push_back(smalls::Value::make_int(state.cast_effective_level));
                            const auto held = nwn1::bridge::call_nwn1_module_bool(
                                "nwn1.ability", "check_cast_interruption", int_args);
                            if (kernel::services().generation() != generation || !held.has_value()) {
                                finish(state, result, ActionStatus::profile_failed);
                                continue;
                            }
                            if (!*held) {
                                result.ability_status = -2;
                                finish(state, result, ActionStatus::rejected);
                                continue;
                            }
                        }
                    }
                }

                if (state.cast_ticks > 0) {
                    state.phase = ActionPhase::casting;
                    state.elapsed_ticks = 0;
                    continue;
                }
            } else {
                // Mid-cast damage / interruption check while ActionPhase::casting is active.
                if (has_actor_vitals(state.actor)) {
                    const int32_t hp_now = read_actor_hp(state.actor);
                    if (hp_now <= 0) {
                        result.ability_status = -2;
                        finish(state, result, ActionStatus::rejected);
                        continue;
                    }
                    if (hp_now < state.cast_last_hp) {
                        const int32_t dmg = state.cast_last_hp - hp_now;
                        state.cast_last_hp = hp_now;
                        Vector<smalls::Value> int_args;
                        int_args.reserve(3);
                        int_args.push_back(nwn1::bridge::make_object_arg(state.actor));
                        int_args.push_back(smalls::Value::make_int(dmg));
                        int_args.push_back(smalls::Value::make_int(state.cast_effective_level));
                        const auto held = nwn1::bridge::call_nwn1_module_bool(
                            "nwn1.ability", "check_cast_interruption", int_args);
                        if (kernel::services().generation() != generation || !held.has_value()) {
                            finish(state, result, ActionStatus::profile_failed);
                            continue;
                        }
                        if (!*held) {
                            result.ability_status = -2;
                            finish(state, result, ActionStatus::rejected);
                            continue;
                        }
                    } else if (hp_now > state.cast_last_hp) {
                        state.cast_last_hp = hp_now;
                    }
                }

                if (state.elapsed_ticks < state.cast_ticks) { ++state.elapsed_ticks; }
                if (state.elapsed_ticks < state.cast_ticks) { continue; }
            }

            Vector<smalls::Value> args;
            args.reserve(16);
            args.push_back(nwn1::bridge::make_object_arg(area));
            args.push_back(nwn1::bridge::make_object_arg(state.actor));
            args.push_back(smalls::Value::make_int(state.ability_domain));
            args.push_back(smalls::Value::make_int(state.ability_id));
            args.push_back(smalls::Value::make_int(state.ability_source));
            args.push_back(smalls::Value::make_int(state.ability_modifier));
            args.push_back(smalls::Value::make_object(state.target));
            args.push_back(smalls::Value::make_bool(has_point));
            args.push_back(smalls::Value::make_float(target_pos.x));
            args.push_back(smalls::Value::make_float(target_pos.y));
            args.push_back(smalls::Value::make_float(target_pos.z));
            args.push_back(smalls::Value::make_float(state.ability_aoe_radius));
            args.push_back(smalls::Value::make_bool((state.ability_flags & action_ability_flag_hostile) != 0));
            args.push_back(smalls::Value::make_int(state.cast_caster_level));
            args.push_back(smalls::Value::make_int(state.cast_effective_level));
            args.push_back(smalls::Value::make_int(state.cast_save_dc));

            const auto exec_status = nwn1::bridge::call_nwn1_module_int(
                "nwn1.ability", "execute_ability_impact", args);
            if (kernel::services().generation() != generation || !exec_status.has_value()) {
                finish(state, result, ActionStatus::profile_failed);
                continue;
            }
            const auto applied = nwn1::bridge::call_nwn1_module_int(
                "nwn1.ability", "get_last_applied_effects", {});
            const auto affected = nwn1::bridge::call_nwn1_module_int(
                "nwn1.ability", "get_last_affected_count", {});
            result.ability_status = *exec_status;
            result.applied_effects = applied && *applied > 0 ? static_cast<uint32_t>(*applied) : 0u;
            result.affected_count = affected && *affected > 0 ? static_cast<uint32_t>(*affected) : 0u;
            result.changed = (*exec_status == 1);
            finish(state, result, *exec_status == 1 ? ActionStatus::applied : ActionStatus::rejected);
            continue;
        }
        auto* item = state.target.type == ObjectType::item ? kernel::objects().get<Item>(state.target) : nullptr;
        if (!item) {
            finish(state, result, ActionStatus::rejected);
            result.transfer_status = ItemTransferStatus::invalid_ownership;
            continue;
        }
        if (state.kind == ActionKind::equip || state.kind == ActionKind::unequip) {
            const bool equip = state.kind == ActionKind::equip;
            if (state.slot < 0 || state.slot >= 18 || (equip && !actor->inventory().has_item(item))
                || (!equip && get_equipped_item(actor, static_cast<EquipIndex>(state.slot)) != item)) {
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            if (state.phase == ActionPhase::requested && timing.duration_ticks != 0) {
                state.phase = ActionPhase::drawing;
                state.elapsed_ticks = 0;
                if (equipment_commit_tick != 0) { continue; }
            }
        }
        if (state.kind == ActionKind::pickup || state.kind == ActionKind::drop) {
            if (state.kind == ActionKind::pickup && state.phase == ActionPhase::grabbing) {
                if (state.elapsed_ticks < state.pickup_ticks) { ++state.elapsed_ticks; }
                if (state.elapsed_ticks < state.pickup_ticks) { continue; }
            } else if (state.kind == ActionKind::pickup) {
                const auto& components = kernel::objects().components();
                const auto* target = components.find_spatial(state.target);
                const auto* source = components.find_spatial(state.actor);
                const bool within_reach = target && source && glm::distance(source->position, target->position) <= pickup_reach;
                if (!within_reach && movement[index] == ActionMovementStatus::moving) { continue; }
                if (within_reach && state.pickup_ticks != 0) {
                    state.phase = ActionPhase::grabbing;
                    state.elapsed_ticks = 0;
                    continue;
                }
            }
            const std::array transfers{ItemTransfer{state.target,
                state.kind == ActionKind::pickup ? ItemTransferDirection::pickup : ItemTransferDirection::drop}};
            const auto transferred = transfer_area_items(area, state.actor, navigation, pickup_reach, transfers);
            if (state.kind == ActionKind::pickup && state.phase != ActionPhase::grabbing
                && movement[index] == ActionMovementStatus::moving
                && (transferred.status == ItemTransferStatus::out_of_reach || transferred.status == ItemTransferStatus::blocked)) { continue; }
            result.transfer_status = transferred.status;
            result.changed = transferred.transferred != 0;
            finish(state, result, transferred.ok() ? ActionStatus::applied : ActionStatus::rejected);
            if (transferred.ok() && state.kind == ActionKind::pickup && state.pickup_ticks != 0) {
                state.phase = ActionPhase::recovering;
                state.elapsed_ticks = 0;
            }
        } else if (state.kind == ActionKind::move_inventory
            || (state.kind == ActionKind::unequip && state.inventory_cell.page >= 0)) {
            const bool unequip = state.kind == ActionKind::unequip;
            if (!unequip && !actor->inventory().has_item(item)) {
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            const std::array changes{EquipmentChange{state.slot, state.target, {}}};
            const std::array placements{InventoryPlacement{state.target, state.inventory_cell}};
            const auto batch = prepare_equipment_changes(state.actor,
                unequip ? std::span<const EquipmentChange>{changes} : std::span<const EquipmentChange>{}, placements);
            if (!batch || !apply_equipment_changes(*batch)) {
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            result.changed = true;
            result.equipment_changed = unequip;
            const bool notified = !unequip || nwn1::bridge::publish_equipment_changes(state.actor, batch->changes);
            finish(state, result, notified ? ActionStatus::applied : ActionStatus::profile_failed);
        } else if (state.kind == ActionKind::equip || state.kind == ActionKind::unequip) {
            const auto slot = static_cast<EquipIndex>(state.slot);
            const bool equip = state.kind == ActionKind::equip;
            const auto before = actor->equipment.equip_version;
            const bool applied = equip ? nwn1::equip_item(actor, item, slot) : nwn1::unequip_item(actor, slot) == item;
            if (kernel::services().generation() != generation || !(actor = kernel::objects().get<Creature>(state.actor))) {
                result.changed = result.equipment_changed = true;
                finish(state, result, ActionStatus::profile_failed);
                continue;
            }
            result.changed = result.equipment_changed = actor->equipment.equip_version != before;
            finish(state, result, applied ? ActionStatus::applied : result.changed ? ActionStatus::profile_failed
                                                                                   : ActionStatus::rejected);
        } else {
            finish(state, result, ActionStatus::invalid_input);
        }
        if (result.equipment_changed && state.elapsed_ticks < timing.duration_ticks) {
            state.phase = ActionPhase::drawing;
        }
    }
    return true;
}

} // namespace nw::gameplay
