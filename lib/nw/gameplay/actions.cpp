#include "actions.hpp"

#include <glm/geometric.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/equipment_changes.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/rules/combat_scheduler.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace nw::gameplay {
namespace {

static_assert(std::is_trivially_copyable_v<ActorActionState>);

constexpr float default_melee_attack_range = 2.5f;
constexpr float default_ability_cast_range = 12.0f;
constexpr int32_t ability_status_full_health = -4; // core.combat.AbilityImpactResult

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool active(const ActorActionState& state)
{
    return state.phase == ActionPhase::requested || state.phase == ActionPhase::moving
        || state.phase == ActionPhase::grabbing || state.phase == ActionPhase::recovering
        || state.phase == ActionPhase::drawing || state.phase == ActionPhase::casting
        || state.phase == ActionPhase::attacking || state.phase == ActionPhase::drinking;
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
    // Keep the completed row intact until its owner has published the result.
    // A failed or cancelled action cannot leave a suspended scheduler entry.
    if (state.previous.kind != ActionKind::cancel && status != ActionStatus::applied
        && status != ActionStatus::full_health && status != ActionStatus::rejected) {
        if (state.previous.kind == ActionKind::attack) { stop_actor_auto_attack(state.actor); }
        state.previous = {};
    }
}

bool should_resume_action(ObjectHandle actor, const InterruptedAction& previous, const ActorActionRequest& incoming)
{
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("should_resume_action");
    if (profile.empty() || !kernel::objects().valid(actor) || creature_is_dead(actor)) { return false; }

    using smalls::Value;
    auto who = Value::make_object(actor);
    who.type_id = rt.object_subtype_for_tag(actor.type);
    const auto generation = kernel::services().generation();
    const auto point = smalls::detail::make_value(&rt, previous.destination);
    if (point.type_id != rt.vec3_type()) { return false; }
    const auto decision = rt.execute_script(profile, "should_resume_action",
        {who, Value::make_int(static_cast<int32_t>(previous.kind)), Value::make_object(previous.target),
            point, Value::make_int(static_cast<int32_t>(incoming.kind)), Value::make_object(incoming.target)});
    if (kernel::services().generation() != generation || !decision.ok() || decision.value.type_id != rt.bool_type()) {
        LOG_F(WARNING, "should_resume_action failed, discarding interrupted action");
        return false;
    }
    return decision.value.data.bval;
}

// Only repeated requests for the same interruption can carry the original
// intent forward. A different command replaces it, without stacking actions.
void interrupt_action(ActorActionState& state, const ActorActionRequest& incoming)
{
    const bool had_attack = state.kind == ActionKind::attack || state.previous.kind == ActionKind::attack;
    InterruptedAction previous;
    if (incoming.kind != ActionKind::cancel && incoming.kind != ActionKind::move_to && incoming.kind != ActionKind::attack) {
        if (active(state) && (state.kind == ActionKind::attack || (state.kind == ActionKind::move_to && state.target == ObjectHandle{}))) {
            previous = {state.target, state.destination, state.ability_range, state.kind, state.phase == ActionPhase::attacking};
        } else if (incoming.kind == state.kind) {
            previous = state.previous;
        }
        if (previous.kind != ActionKind::cancel && !should_resume_action(state.actor, previous, incoming)) {
            previous = {};
        }
    }
    if (previous.kind == ActionKind::attack) {
        if (auto* row = combat::active_scheduler_state().find(state.actor)) { row->paused = true; }
    } else if (had_attack && incoming.kind != ActionKind::attack) {
        stop_actor_auto_attack(state.actor);
    }
    state.previous = previous;
}

void resume_action(ActorActionState& state)
{
    // Submit through normal admission so route, item and cast progress are
    // reset exactly as they are for a fresh command. No script runs twice.
    const auto& previous = state.previous;
    if ((previous.kind == ActionKind::attack || previous.kind == ActionKind::move_to)
        && !creature_is_dead(state.actor)) {
        const ActorActionRequest request{
            .actor_index = 0,
            .kind = previous.kind,
            .target = previous.target,
            .destination = previous.destination,
            .ability_range = previous.attack_range,
        };
        ActorActionResult result;
        submit_actor_actions({&state, 1}, {&request, 1}, {&result, 1});
        if (result.status == ActionStatus::accepted) { return; }
    }
    if (previous.kind == ActionKind::attack) { stop_actor_auto_attack(state.actor); }
    state.previous = {};
}

bool valid_request(const ActorActionRequest& request)
{
    if (request.drop_at_point && (request.kind != ActionKind::drop || !finite(request.destination))) { return false; }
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
    case ActionKind::drop:
        return request.target.type == ObjectType::item && request.slot >= -1 && request.slot < 18;
    case ActionKind::use_item:
        return request.target.type == ObjectType::item && request.slot == -1;
    case ActionKind::pickup:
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

uint32_t hidden_equipment_slots(ObjectHandle actor)
{
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("hidden_equipment_slots");
    if (profile.empty() || !kernel::objects().get<Creature>(actor)) { return 0; }
    auto creature = smalls::Value::make_object(actor);
    creature.type_id = rt.object_subtype_for_tag(actor.type);
    const auto result = rt.execute_script(profile, "hidden_equipment_slots", {creature});
    return result.ok() && result.value.type_id == rt.int_type()
        ? static_cast<uint32_t>(result.value.data.ival) & visual_equipment_slots
        : 0;
}

void set_equipment_visibility(std::span<EquipmentVisibility> requests)
{
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("set_equipment_hidden");
    for (auto& request : requests) {
        request.applied = false;
        if (profile.empty() || request.slot < 0 || request.slot >= 18
            || !(visual_equipment_slots & (1u << request.slot))) { continue; }
        const auto* actor = kernel::objects().get<Creature>(request.actor);
        const auto* item = actor ? get_equipped_item(actor, static_cast<EquipIndex>(request.slot)) : nullptr;
        if (!item || item->handle() != request.item) { continue; }

        auto creature = smalls::Value::make_object(request.actor);
        creature.type_id = rt.object_subtype_for_tag(request.actor.type);
        const auto result = rt.execute_script(profile, "set_equipment_hidden",
            {creature, smalls::Value::make_int(request.slot), smalls::Value::make_bool(request.hidden)});
        request.applied = result.ok() && result.value.type_id == rt.bool_type() && result.value.data.bval;
    }
}

void resolve_actor_animation_timings(std::span<ActorActionState> states)
{
    std::vector<CreatureModelSelection> selections;
    std::vector<size_t> indices;
    for (size_t index = 0; index < states.size(); ++index) {
        states[index].pickup_ticks = 0;
        states[index].drink_ticks = 0;
        states[index].hand_timings = {};
        const auto actor = states[index].actor;
        const auto* visual = actor.type == ObjectType::creature && kernel::objects().valid(actor)
            ? kernel::objects().components().find_visual(actor)
            : nullptr;
        if (!visual) { continue; }
        selections.push_back({visual->appearance, visual->body_variant});
        indices.push_back(index);
    }
    std::vector<CreatureModelDisplay> displays(selections.size());
    for (size_t begin = 0; begin < selections.size(); begin += 4096) {
        const size_t count = std::min(size_t{4096}, selections.size() - begin);
        String error;
        if (!kernel::runtime().profile_creature_models(std::span{selections}.subspan(begin, count),
                std::span{displays}.subspan(begin, count), error)) {
            LOG_F(WARNING, "Creature action model projection failed: {}", error);
        }
    }
    const auto ticks = [](float seconds) {
        const double value = std::ceil(static_cast<double>(seconds) * gameplay::action_ticks_per_second);
        return std::isfinite(value) && value > 0.0 && value <= item_pose_tick_mask ? static_cast<uint32_t>(value) : 0u;
    };
    const auto& motions = creature_animations();
    for (size_t row = 0; row < displays.size(); ++row) {
        if (!displays[row].valid()) { continue; }
        const size_t index = indices[row];
        std::optional<std::string> resource;
        for (const auto& candidate : displays[row].models) {
            if (kernel::resman().contains({Resref{candidate}, ResourceType::mdl})) {
                resource = candidate;
                break;
            }
        }
        if (!resource) { continue; }
        auto* mdl = kernel::models().load(*resource);
        if (!mdl) { continue; }
        constexpr std::array actions{CreatureMotion::pickup, CreatureMotion::draw_right, CreatureMotion::draw_left, CreatureMotion::drink};
        for (size_t animation = 0; animation < actions.size(); ++animation) {
            const model::Animation* clip = nullptr;
            for (const auto& name : motions[actions[animation]].clips) {
                for (auto* source = mdl; source && !clip; source = source->model.supermodel.get()) {
                    clip = source->model.find_animation(name);
                }
                if (clip) { break; }
            }
            if (!clip || !std::isfinite(clip->length) || clip->length <= 0.0f) { continue; }
            if (actions[animation] == CreatureMotion::drink) {
                const auto duration = ticks(clip->length);
                states[index].drink_ticks = duration <= drink_pose_tick_mask + 1u ? duration : 0;
                continue;
            }
            if (animation == 0) {
                states[index].pickup_ticks = ticks(clip->length);
                continue;
            }
            auto& hand = states[index].hand_timings[animation - 1];
            hand.duration_ticks = ticks(clip->length);
            if (hand.duration_ticks == 0) { continue; }
            float marker = -1.0f;
            for (const auto& event : clip->events) {
                if (event.name == "draw_weapon" && std::isfinite(event.time)
                    && event.time >= 0.0f && event.time <= clip->length
                    && (marker < 0.0f || event.time < marker)) {
                    marker = event.time;
                }
            }
            hand.equip_tick = marker >= 0.0f ? ticks(marker) : hand.duration_ticks;
            hand.unequip_tick = marker >= 0.0f ? ticks(clip->length - marker) : hand.duration_ticks;
        }
        kernel::models().release(*resource);
    }
}

uint16_t item_action_pose(const ActorActionState& action) noexcept
{
    if (action.phase == ActionPhase::drinking) {
        if (action.elapsed_ticks > drink_pose_tick_mask) { return 0; }
        return static_cast<uint16_t>(drink_pose_start | (action.previous.in_guard ? drink_pose_guard : 0) | action.elapsed_ticks);
    }
    auto clip = ItemMotion::pickup;
    uint32_t ticks = action.elapsed_ticks;
    if (action.phase == ActionPhase::drawing && action.slot >= 4 && action.slot <= 5) {
        clip = action.slot == 4 ? ItemMotion::draw_right : ItemMotion::draw_left;
        if (action.kind == ActionKind::unequip) {
            const auto duration = action.hand_timings[action.slot - 4].duration_ticks;
            ticks = duration > ticks ? duration - ticks : 0;
        }
    } else if (action.phase == ActionPhase::recovering) {
        ticks = action.pickup_ticks > ticks ? action.pickup_ticks - ticks : 0;
    } else if (action.phase != ActionPhase::grabbing) {
        return 0;
    }
    return ticks <= item_pose_tick_mask ? static_cast<uint16_t>((static_cast<uint16_t>(clip) << 14) | ticks) : 0;
}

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
        interrupt_action(state, request);
        state.target = request.target;
        state.destination = request.destination;
        state.drop_at_point = request.drop_at_point;
        state.slot = request.slot;
        state.inventory_cell = request.inventory_cell;
        state.ability_domain = request.ability_domain;
        state.ability_id = request.ability_id;
        state.ability_source = request.ability_source;
        state.ability_modifier = request.ability_modifier;
        state.ability_range = request.ability_range;
        state.ability_aoe_radius = request.ability_aoe_radius;
        state.cast_ticks = request.cast_ticks;
        state.ability_context.fill(0);
        state.cast_last_hp = 0;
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
        if (state.phase == ActionPhase::finished && state.previous.kind != ActionKind::cancel) {
            resume_action(state);
        }
        const auto timing = equipment_timing(state);
        const bool invalid_draw = state.phase == ActionPhase::drawing
            && (timing.duration_ticks == 0 || state.elapsed_ticks > timing.duration_ticks
                || (state.status != ActionStatus::accepted && state.status != ActionStatus::applied
                    && state.status != ActionStatus::profile_failed));
        if (state.phase > ActionPhase::drinking || state.kind > ActionKind::use_item
            || (state.phase == ActionPhase::drinking && (state.kind != ActionKind::use_item || state.elapsed_ticks >= state.drink_ticks || state.drink_ticks > drink_pose_tick_mask + 1u))
            || (state.kind == ActionKind::use_item && active(state) && state.phase != ActionPhase::requested && state.phase != ActionPhase::drinking)
            || timing.equip_tick > timing.duration_ticks || timing.unequip_tick > timing.duration_ticks
            || invalid_draw
            || ((state.phase == ActionPhase::grabbing || state.phase == ActionPhase::recovering)
                && state.kind != ActionKind::pickup && state.kind != ActionKind::drop)
            || (state.phase == ActionPhase::casting && state.kind != ActionKind::use_ability)
            || (state.phase == ActionPhase::attacking && state.kind != ActionKind::attack)
            || ((state.kind == ActionKind::move_to || (state.kind == ActionKind::drop && state.drop_at_point)) && !finite(state.destination))) {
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
                // A pending swing must not land during pursuit. A paused swing
                // cannot land, so keep its cooldown while closing on the same target.
                if (state.phase != ActionPhase::moving) {
                    auto& scheduler = combat::active_scheduler_state();
                    const auto* row = scheduler.find(state.actor);
                    if (row && (!row->paused || row->target != state.target)) { scheduler.remove(state.actor); }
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
        } else if (state.kind == ActionKind::move_to || state.kind == ActionKind::drop) {
            if (state.phase == ActionPhase::moving) { continue; }
            if (state.phase != ActionPhase::requested) {
                motion.kind = ActionMovementKind::stop;
                continue;
            }
            if (state.kind == ActionKind::drop) {
                auto* actor = kernel::objects().get<Creature>(state.actor);
                auto* item = kernel::objects().get<Item>(state.target);
                const bool owns_item = actor && item
                    && (state.slot == -1 ? actor->inventory().has_item(item)
                                         : get_equipped_item(actor, static_cast<EquipIndex>(state.slot)) == item);
                if (!owns_item) {
                    motion.kind = ActionMovementKind::stop;
                    finish(state, result, ActionStatus::rejected);
                    result.transfer_status = ItemTransferStatus::invalid_ownership;
                    continue;
                }
                if (!state.drop_at_point) {
                    motion.kind = ActionMovementKind::stop;
                    continue;
                }
            }
            motion = {.destination = state.destination, .kind = ActionMovementKind::move_to};
            state.phase = ActionPhase::moving;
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
        if (state.phase == ActionPhase::drinking && ++state.elapsed_ticks < state.drink_ticks) { continue; }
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
        if (state.phase != ActionPhase::grabbing
            && (state.kind == ActionKind::move_to || state.drop_at_point || state.kind == ActionKind::pickup)) {
            if (movement[index] == ActionMovementStatus::failed) {
                finish(state, result, ActionStatus::movement_failed);
                continue;
            }
            if (state.drop_at_point && movement[index] == ActionMovementStatus::moving) {
                // Keep the item with the actor during the walk. Only stage the
                // ownership transfer once the actor can put the item down.
                const auto* source = kernel::objects().components().find_spatial(state.actor);
                if (source && glm::distance(source->position, state.destination) > std::min(0.8f, pickup_reach)) { continue; }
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
            if (!existing || !existing->active || existing->paused || existing->target != state.target) {
                const combat::AutoAttackStartRequest req{
                    .attacker = actor,
                    .target = target_obj,
                    .use_policy_windup = state.target.type == ObjectType::creature,
                };
                bool started = false;
                combat::start_auto_attacks(scheduler, std::span{&req, 1}, std::span{&started, 1});
                if (!started) {
                    stop_actor_auto_attack(state.actor);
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

                // Begin-phase lifecycle hook: the selected profile validates availability,
                // captures any cast-time state into opaque context[0..3], and resolves
                // profile-defined start-of-cast reactions/checks.
                auto& rt = kernel::runtime();
                smalls::ProfileAbilityBeginResult begin_result{};
                const bool begin_ok = rt.profile_begin_ability(
                    area, state.actor, state.ability_domain, state.ability_id,
                    state.ability_source, state.ability_modifier, state.ability_flags,
                    begin_result);
                if (kernel::services().generation() != generation || !begin_ok) {
                    finish(state, result, ActionStatus::profile_failed);
                    continue;
                }
                if (begin_result.status != 1) {
                    result.ability_status = begin_result.status;
                    finish(state, result, ActionStatus::rejected);
                    continue;
                }
                state.ability_context = begin_result.context;
                state.cast_last_hp = read_actor_hp(state.actor);

                if (state.cast_ticks > 0) {
                    state.phase = ActionPhase::casting;
                    state.elapsed_ticks = 0;
                    continue;
                }
            } else {
                int32_t damage_taken = 0;
                if (has_actor_vitals(state.actor)) {
                    const int32_t hp_now = read_actor_hp(state.actor);
                    if (hp_now <= 0) {
                        result.ability_status = -2;
                        finish(state, result, ActionStatus::rejected);
                        continue;
                    }
                    if (hp_now < state.cast_last_hp) {
                        damage_taken = state.cast_last_hp - hp_now;
                    }
                    state.cast_last_hp = hp_now;
                }

                auto& rt = kernel::runtime();
                if (rt.profile_has_continue_ability_hook()) {
                    const auto keep_going = rt.profile_continue_ability(
                        area, state.actor, state.ability_domain, state.ability_id,
                        state.ability_source, state.ability_modifier, state.ability_flags,
                        damage_taken, state.ability_context);
                    if (kernel::services().generation() != generation || !keep_going.has_value()) {
                        finish(state, result, ActionStatus::profile_failed);
                        continue;
                    }
                    if (!*keep_going) {
                        result.ability_status = -2;
                        finish(state, result, ActionStatus::rejected);
                        continue;
                    }
                }

                if (state.elapsed_ticks < state.cast_ticks) { ++state.elapsed_ticks; }
                if (state.elapsed_ticks < state.cast_ticks) { continue; }
            }

            // Report only HP actually restored to a living, direct target
            // during this release. Delayed impacts have their own reports.
            const auto hp_before = !has_point && state.target.type == ObjectType::creature
                ? read_actor_hp(state.target)
                : 0;
            smalls::ProfileAbilityImpactResult impact{};
            const bool exec_ok = kernel::runtime().profile_complete_ability(
                area, state.actor, state.ability_domain, state.ability_id,
                state.ability_source, state.ability_modifier, state.target,
                has_point, target_pos, state.ability_aoe_radius, state.ability_flags,
                state.ability_context, impact);
            if (kernel::services().generation() != generation || !exec_ok) {
                finish(state, result, ActionStatus::profile_failed);
                continue;
            }
            result.ability_status = impact.status;
            result.applied_effects = impact.applied_effects;
            result.affected_count = impact.affected_count;
            result.changed = (impact.status == 1);
            if (result.changed && hp_before > 0 && kernel::objects().valid(state.target)) {
                const auto hp_after = read_actor_hp(state.target);
                if (hp_after > hp_before) { result.healed = hp_after - hp_before; }
            }
            const auto failure = impact.status == ability_status_full_health ? ActionStatus::full_health : ActionStatus::rejected;
            finish(state, result, result.changed ? ActionStatus::applied : failure);
            continue;
        }
        auto* item = state.target.type == ObjectType::item ? kernel::objects().get<Item>(state.target) : nullptr;
        if (!item) {
            finish(state, result, ActionStatus::rejected);
            result.transfer_status = ItemTransferStatus::invalid_ownership;
            continue;
        }
        if (state.kind == ActionKind::use_item) {
            if (!actor->inventory().has_item(item) || creature_is_dead(state.actor)) {
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            const bool commit = state.phase == ActionPhase::drinking || !state.drink_ticks;
            auto& rt = kernel::runtime();
            const auto profile = rt.profile_module_for_hook("use_item");
            if (profile.empty()) {
                finish(state, result, ActionStatus::profile_failed);
                continue;
            }
            auto who = smalls::Value::make_object(state.actor);
            auto what = smalls::Value::make_object(state.target);
            who.type_id = rt.object_subtype_for_tag(state.actor.type);
            what.type_id = rt.object_subtype_for_tag(state.target.type);
            const auto used = rt.execute_script(profile, "use_item", {who, what, smalls::Value::make_bool(commit)});
            if (!used.ok() || used.value.type_id != rt.int_type() || kernel::services().generation() != generation) {
                finish(state, result, ActionStatus::profile_failed);
            } else if (used.value.data.ival <= 0) {
                finish(state, result, used.value.data.ival == 0 ? ActionStatus::full_health : ActionStatus::rejected);
            } else if (!commit) {
                state.phase = ActionPhase::drinking;
                state.elapsed_ticks = 0;
            } else {
                result.healed = used.value.data.ival;
                result.changed = true;
                // The profile detaches the final dose. Retire its identity only after the VM returns.
                if (!actor->inventory().has_item(item)) { kernel::objects().destroy(state.target); }
                finish(state, result, ActionStatus::applied);
            }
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
            const bool pickup = state.kind == ActionKind::pickup;
            if (state.phase == ActionPhase::grabbing) {
                if (state.elapsed_ticks < state.pickup_ticks) { ++state.elapsed_ticks; }
                if (state.elapsed_ticks < state.pickup_ticks) { continue; }
            } else {
                const auto* source = kernel::objects().components().find_spatial(state.actor);
                const bool within_reach = (!pickup && !state.drop_at_point)
                    || (source && glm::distance(source->position, state.destination) <= pickup_reach);
                if (!within_reach && movement[index] == ActionMovementStatus::moving) { continue; }
                if (within_reach && state.pickup_ticks != 0) {
                    state.phase = ActionPhase::grabbing;
                    state.elapsed_ticks = 0;
                    continue;
                }
            }
            const std::array transfers{ItemTransfer{state.target,
                pickup ? ItemTransferDirection::pickup : ItemTransferDirection::drop,
                state.drop_at_point ? std::optional{state.destination} : std::nullopt,
                pickup ? -1 : state.slot}};
            const auto transferred = transfer_area_items(area, state.actor, navigation, pickup_reach, transfers);
            if (state.phase == ActionPhase::moving && movement[index] == ActionMovementStatus::moving
                && (transferred.status == ItemTransferStatus::out_of_reach || transferred.status == ItemTransferStatus::blocked)) { continue; }
            result.transfer_status = transferred.status;
            if (!transferred.ok()) {
                finish(state, result, ActionStatus::rejected);
                continue;
            }
            result.changed = true;
            result.equipment_changed = !pickup && state.slot >= 0;
            const std::array changes{EquipmentChange{state.slot, state.target, {}}};
            const bool notified = !result.equipment_changed
                || kernel::runtime().profile_publish_equipment_changes(state.actor, changes);
            finish(state, result, notified ? ActionStatus::applied : ActionStatus::profile_failed);
            if (state.pickup_ticks != 0) {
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
            const bool notified = !unequip
                || kernel::runtime().profile_publish_equipment_changes(state.actor, batch->changes);
            finish(state, result, notified ? ActionStatus::applied : ActionStatus::profile_failed);
        } else if (state.kind == ActionKind::equip || state.kind == ActionKind::unequip) {
            const bool equip = state.kind == ActionKind::equip;
            auto& rt = kernel::runtime();
            if (!rt.profile_has_equipment_hooks()) {
                finish(state, result, ActionStatus::profile_failed);
                continue;
            }
            const auto before = actor->equipment.equip_version;
            bool hook_ok = false;
            bool applied = false;
            if (equip) {
                hook_ok = rt.profile_equip_item(state.actor, state.target, state.slot, applied);
            } else {
                ObjectHandle removed{};
                hook_ok = rt.profile_unequip_item(state.actor, state.slot, removed);
                applied = hook_ok && removed == state.target;
            }
            if (kernel::services().generation() != generation || !(actor = kernel::objects().get<Creature>(state.actor))) {
                result.changed = result.equipment_changed = true;
                finish(state, result, ActionStatus::profile_failed);
                continue;
            }
            result.changed = result.equipment_changed = actor->equipment.equip_version != before;
            finish(state, result, !hook_ok ? ActionStatus::profile_failed : applied ? ActionStatus::applied
                    : result.changed                                                ? ActionStatus::profile_failed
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
