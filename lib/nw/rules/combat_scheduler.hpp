#pragma once

#include "../objects/ObjectHandle.hpp"

#include <absl/container/flat_hash_map.h>
#include <glm/vec3.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace nw {
struct AttackData;
struct Creature;
struct ObjectBase;

namespace smalls {
struct Runtime;
}

namespace combat {

constexpr uint32_t max_auto_attack_rows = 65536;

/// Flat indexed row for one active auto-attack sequence.
struct AutoAttackRow {
    ObjectHandle attacker{};
    ObjectHandle target{};
    uint64_t generation = 0;
    uint64_t next_attack_tick = 0; // EventSystem clock, never a wall time.
    // 0 = defer to the policy's own pacing; see resolve_attack_cooldown_ticks.
    uint32_t pacing_ticks = 0;
    // Rolled once, on the transition into combat, and cleared on the way out.
    int32_t initiative = 0;
    uint8_t windup_ticks = 0;
    uint8_t policy_windup_ticks = 0; // Short cooldowns can truncate one windup.
    bool active = false;
    // Per-combat acted-yet state: starts false on entry into combat, flips true
    // on the actor's first resolved attack or explicit mark_combatants_acted().
    // Cleared when the combatant leaves combat.
    bool has_acted = false;
    bool paused = false; // Suppress contact during item use but retain initiative and cooldown.
};

/// Flat record of one resolved & committed attack swing during a simulation tick.
struct AttackEventRecord {
    ObjectHandle attacker{};
    ObjectHandle target{};
    int32_t damage_applied = 0;
    int32_t attack_result = 0;
    bool killing_blow = false;
    uint8_t windup_ticks = 0; // Immediate reactions and follow-ups have no lead.
};

// Committed HP loss during this tick. The caster can be gone by impact.
struct AbilityDamageRecord {
    ObjectHandle caster{};
    ObjectHandle target{};
    int32_t damage = 0;
    bool lethal = false;
};

/// World/simulation-owned indexed combat scheduler table.
/// Replaces thread-local vector storage and per-swing heap allocations:
/// active combatants live in dense `rows`, indexed O(1) by attacker handle,
/// and EventSystem carries `generation` by value (`EventHandle::user_value`).
struct CombatSchedulerState {
    uint64_t service_generation = 0;
    uint64_t next_generation = 1;
    std::vector<AutoAttackRow> rows;
    absl::flat_hash_map<uint64_t, uint32_t> attacker_index;
    std::vector<AttackEventRecord> recent_attacks;
    std::vector<AbilityDamageRecord> recent_ability_damage;
    // Per-attacker immediate follow-up attack cap state for the current tick
    // (reset when tick changes) to prevent unbounded same-tick attack chains.
    uint64_t immediate_chain_tick = UINT64_MAX;
    absl::flat_hash_map<uint64_t, uint32_t> immediate_chain_counts;
    uint32_t commit_notification_depth = 0;

    void clear() noexcept;
    void sync_service_generation(uint64_t generation) noexcept;

    [[nodiscard]] const AutoAttackRow* find(ObjectHandle attacker) const noexcept;
    [[nodiscard]] AutoAttackRow* find(ObjectHandle attacker) noexcept;
    [[nodiscard]] AutoAttackRow* upsert(ObjectHandle attacker);
    bool remove(ObjectHandle attacker) noexcept;
};

struct AutoAttackStartRequest {
    Creature* attacker = nullptr;
    ObjectBase* target = nullptr;
    uint64_t initial_delay_ticks = 0;
    uint32_t pacing_ticks = 0;
    // Actor actions start just before the current tick's event advance.
    // Explicit script schedules retain their exact delay.
    bool use_policy_windup = false;
};

/// Binds an owner-thread CombatSchedulerState for combat scheduler APIs and
/// EventSystem callbacks. Pass nullptr to restore the fallback state.
/// Returns the previously bound pointer.
CombatSchedulerState* bind_scheduler_state(CombatSchedulerState* state) noexcept;

/// Returns the currently bound CombatSchedulerState, or the fallback state.
CombatSchedulerState& active_scheduler_state() noexcept;

/// Resolves and validates the configured package combat policy for this
/// Runtime/service generation.
bool initialize_policy(smalls::Runtime& runtime);

/// Resolves one attack using the configured combat policy module.
bool resolve_attack(Creature* attacker, ObjectBase* target, AttackData* out = nullptr);

/// Ticks until the attacker may attack again, per the configured policy.
/// `pacing_ticks` is an optional budget the caller wants the policy to divide;
/// 0 means "the policy's own pacing". The engine deliberately does not define a
/// combat round -- pacing belongs to the policy, which is what lets a
/// turn-based or action-driven mode replace it without touching the scheduler.
uint32_t resolve_attack_cooldown_ticks(const Creature* attacker, uint32_t pacing_ticks = 0);

/// Rolls initiative for `attacker` via the policy's optional
/// `resolve_initiative` hook. Returns 0 if the policy has no hook, which makes
/// every creature tie and leaves same-tick ordering to insertion order -- how
/// the scheduler behaved before initiative existed.
int resolve_initiative(const Creature* attacker);

/// The initiative rolled when `attacker` entered combat, or 0 if it is not in
/// combat. Rolled once per combat: starting an auto-attack while already
/// attacking (retargeting) keeps the existing roll.
int current_initiative(const Creature* attacker);
int current_initiative(const CombatSchedulerState& state, ObjectHandle attacker) noexcept;

/// Batch query of active-combat membership and acted-yet state.
/// Contract: actors, out_in_combat, and out_has_acted must have equal length;
/// mismatched spans return false without mutating outputs. Actors not in combat
/// produce out_in_combat[i]=0, out_has_acted[i]=0.
bool query_combatants_acted(const CombatSchedulerState& state,
    std::span<const ObjectHandle> actors,
    std::span<uint8_t> out_in_combat,
    std::span<uint8_t> out_has_acted) noexcept;

/// Batch transition of active combatants to has_acted=true (e.g., on first
/// swing or ability cast). Mismatched spans return false without mutating state.
/// Inactive/unknown actors produce results[i]=false.
bool mark_combatants_acted(CombatSchedulerState& state,
    std::span<const ObjectHandle> actors,
    std::span<bool> results) noexcept;

/// Singular thin wrappers over query_combatants_acted / mark_combatants_acted (count = 1).
bool in_combat(const Creature* actor);
bool has_acted_in_combat(const Creature* actor);
bool mark_acted_in_combat(const Creature* actor);

/// Batch authoritative attack reach resolution via the policy's optional
/// `resolve_attack_range` hook. Invalid attackers, missing hooks, or non-finite/
/// non-positive hook results fall back explicitly to `fallback` (must be finite > 0).
/// Optional targets align with attackers. The two-argument hook receives an
/// invalid object when omitted. Attacker-only policies ignore the targets.
/// Mismatched span sizes or invalid fallback return false without mutating out_ranges.
bool resolve_attack_ranges(std::span<const Creature* const> attackers,
    std::span<float> out_ranges, float fallback = 2.5f, std::span<const ObjectHandle> targets = {});

/// Singular thin wrapper over resolve_attack_ranges (count = 1).
float resolve_attack_range(const Creature* attacker, float fallback = 2.5f, ObjectHandle target = ObjectHandle{});

/// Returns true when the active combat policy provides a movement reaction hook.
bool has_movement_reaction_policy() noexcept;

/// Notifies the combat policy's optional `on_actor_moved` hook when an actor
/// moves from `from` to `to`. Returns the policy's reaction count (or 0 when
/// the hook is absent or inputs are invalid).
int32_t on_actor_moved(ObjectHandle area, ObjectHandle mover,
    glm::vec3 from, glm::vec3 to);

/// Resolves and commits one immediate reaction attack through the unified attack
/// bookkeeping path (has_acted, damage/effects commit, recent_attacks, post-commit
/// hook). Uses the policy's optional `resolve_reaction_attack` hook (falling back
/// to `resolve_attack` if absent). Returns true when the reaction attack executed.
bool execute_reaction_attack(Creature* reactor, ObjectBase* subject, AttackData* out = nullptr);

/// Batch auto-attack start/stop against an explicit CombatSchedulerState.
/// Mismatched input/result sizes return false without mutating state.
bool start_auto_attacks(CombatSchedulerState& state,
    std::span<const AutoAttackStartRequest> requests, std::span<bool> results);
bool stop_auto_attacks(CombatSchedulerState& state,
    std::span<const ObjectHandle> attackers, std::span<bool> results) noexcept;

bool schedule_attack(Creature* attacker, ObjectBase* target, uint64_t delay_ticks);
bool start_auto_attack(Creature* attacker, ObjectBase* target,
    uint64_t initial_delay_ticks = 0, uint32_t pacing_ticks = 0);
bool stop_auto_attack(Creature* attacker);
bool resolve_attack_and_schedule(Creature* attacker, ObjectBase* target,
    uint32_t pacing_ticks = 0, AttackData* out = nullptr);

/// Applies/removes effect intents carried by AttackData.
/// Returns number of effects processed.
int commit_attack_effects(AttackData* data);

/// Applies the resolved damage total to the target via the policy's
/// `commit_attack_damage` hook, setting AttackData::is_killing_blow.
/// Returns the hit points actually removed; 0 if the policy has no hook.
int commit_attack_damage(AttackData* data);

/// Commits a resolved attack: damage first, then effect intents.
/// Returns hit points removed plus effects processed.
int commit_attack(AttackData* data);

} // namespace combat
} // namespace nw
