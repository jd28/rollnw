#pragma once

#include "../kernel/EventSystem.hpp"
#include "../objects/Equips.hpp"
#include "../objects/Inventory.hpp"
#include "../objects/item_transfers.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <span>

namespace nw::gameplay {

// Alias of the engine-wide rate; kept under this name for existing callers.
constexpr uint32_t action_ticks_per_second = static_cast<uint32_t>(kernel::ticks_per_second);

// Cosmetic slot overrides never enter the action queue or alter equipment.
struct EquipmentVisibility {
    ObjectHandle actor{};
    ObjectHandle item{};
    int32_t slot = -1;
    bool hidden = false;
    bool applied = false; // output, false on unsupported, stale or failed edits
};

constexpr uint32_t visual_equipment_slots = static_cast<uint32_t>(EquipSlot::head)
    | static_cast<uint32_t>(EquipSlot::chest) | static_cast<uint32_t>(EquipSlot::righthand)
    | static_cast<uint32_t>(EquipSlot::lefthand) | static_cast<uint32_t>(EquipSlot::cloak);

uint32_t hidden_equipment_slots(ObjectHandle actor);
void set_equipment_visibility(std::span<EquipmentVisibility> requests);

enum class ActionKind : uint8_t { pickup,
    equip,
    unequip,
    drop,
    move_to,
    cancel,
    move_inventory,
    attack,
    use_ability,
    use_item };
enum class ActionPhase : uint8_t { idle,
    requested,
    moving,
    grabbing,
    recovering,
    finished,
    drawing,
    casting,
    attacking,
    drinking };
constexpr uint8_t action_ability_flag_has_point = 1u << 0;
constexpr uint8_t action_ability_flag_hostile = 1u << 1;
// Bits 2..7 are profile-defined ability option flags passed through unchanged.
constexpr uint8_t action_ability_flag_profile0 = 1u << 2;
enum class ActionStatus : uint8_t {
    none,
    accepted,
    applied,
    cancelled,
    rejected,
    invalid_input,
    inactive,
    profile_failed,
    movement_failed,
    full_health,
};
enum class ActionMovementKind : uint8_t { none,
    move_to,
    stop };
enum class ActionMovementStatus : uint8_t { moving,
    arrived,
    failed };

struct ActorActionRequest {
    uint32_t actor_index = UINT32_MAX;
    ActionKind kind = ActionKind::cancel;
    ObjectHandle target{};
    glm::vec3 destination{0.0f};
    int32_t slot = -1;
    InventorySlot inventory_cell; // all -1 means automatic placement for unequip
    int32_t ability_domain = -1;
    int32_t ability_id = -1;
    int32_t ability_source = -1;
    int32_t ability_modifier = 0;
    float ability_range = 0.0f;
    float ability_aoe_radius = 0.0f;
    uint32_t cast_ticks = 0;
    uint8_t ability_flags = 0;
    bool drop_at_point = false; // A drop with a map destination must first approach it.
};

struct EquipmentActionTiming {
    uint32_t duration_ticks = 0;
    uint32_t equip_tick = 0;
    uint32_t unequip_tick = 0;
};

// One interrupted command per actor. Only ongoing attacks and point moves
// can be reissued without replaying one-shot effects. Cancel means empty.
struct InterruptedAction {
    ObjectHandle target{};
    glm::vec3 destination{0.0f};
    float attack_range = 0.0f;
    ActionKind kind = ActionKind::cancel;
    bool in_guard = false;
};

// Version 7 in-process state. One row per actor, in stable owner-defined order.
// The owner binds actor once, retains rows between ticks, and destroys them with
// the world. All action progress is explicit data; no VM, callback or allocation
// is retained. Object handles are existing kernel identities, not portable IDs:
// reconstruction must remap them along with the world before resuming these rows.
struct ActorActionState {
    ObjectHandle actor{};
    ObjectHandle target{};
    InterruptedAction previous{};
    glm::vec3 destination{0.0f};
    int32_t slot = -1;
    InventorySlot inventory_cell;
    // Owner-resolved clip duration, rounded up to 60 Hz ticks. Zero means the
    // actor has no pickup clip and uses immediate transfer. Retained on replace.
    uint32_t pickup_ticks = 0;
    uint32_t drink_ticks = 0;
    // Owner-resolved right/left hand timing. Commit ticks must not exceed the
    // duration. Zero duration selects immediate equipment changes. Retained on replace.
    std::array<EquipmentActionTiming, 2> hand_timings;
    uint32_t elapsed_ticks = 0;
    int32_t ability_domain = -1;
    int32_t ability_id = -1;
    int32_t ability_source = -1;
    int32_t ability_modifier = 0;
    float ability_range = 0.0f;
    float ability_aoe_radius = 0.0f;
    uint32_t cast_ticks = 0;
    // Opaque profile-owned begin-state context preserved across cast ticks.
    std::array<int32_t, 4> ability_context{};
    int32_t cast_last_hp = 0;
    uint8_t ability_flags = 0;
    bool drop_at_point = false; // A drop with a map destination must first approach it.
    ActionKind kind = ActionKind::cancel;
    ActionPhase phase = ActionPhase::idle;
    ActionStatus status = ActionStatus::none;
};

// Resolve from the actor's current model and supermodels. Missing clips
// produce zero ticks. Call at admission, never while advancing a clip.
void resolve_actor_animation_timings(std::span<ActorActionState> actions);

// One item animation per action row. RNSP v3 uses the same 16-bit cursor:
// clip in the high two bits and unsigned 60 Hz sample time in the low 14.
// Zero is idle. Missing or oversized clips use the immediate fallback.
enum class ItemMotion : uint16_t { none,
    pickup,
    draw_right,
    draw_left };
constexpr uint16_t item_pose_tick_mask = 0x3fff;
// RNSP v4 uses 0x2000..0x3fff for drinking. Bit 12 preserves the combat
// stance and the low 12 bits are 60 Hz ticks. V3 clips retain all 14 timestamp bits.
constexpr uint16_t drink_pose_start = 0x2000;
constexpr uint16_t drink_pose_guard = 0x1000;
constexpr uint16_t drink_pose_tick_mask = drink_pose_guard - 1;
constexpr bool is_drink_pose(uint16_t pose) noexcept
{
    return pose >= drink_pose_start && pose <= item_pose_tick_mask;
}
constexpr float default_pickup_reach = 1.0f;
constexpr uint16_t item_pose_clip(uint16_t pose) noexcept
{
    return pose & ~(is_drink_pose(pose) ? drink_pose_tick_mask : item_pose_tick_mask);
}
uint16_t item_action_pose(const ActorActionState& action) noexcept;

struct ActionMovement {
    glm::vec3 destination{0.0f};
    ActionMovementKind kind = ActionMovementKind::none;
};

struct ActorActionResult {
    ActionStatus status = ActionStatus::none;
    ItemTransferStatus transfer_status = ItemTransferStatus::success;
    ObjectHandle item{};
    int32_t ability_status = 0;
    int32_t healed = 0;
    uint32_t applied_effects = 0;
    uint32_t affected_count = 0;
    bool changed = false;
    bool equipment_changed = false;
    bool attack_started = false;
    [[nodiscard]] bool ok() const noexcept { return status == ActionStatus::applied; }
};

// Ordered owner-thread requests index the action table. Valid requests replace
// the actor's previous action; malformed indices/tags/targets/slots/coordinates
// reject that request without changing its previous state. An optional profile
// hook can retain one interrupted attack or point move. Explicit movement,
// attacks and cancellation always replace it.
// Results parallel requests; mismatched sizes reject the entire batch unchanged.
bool submit_actor_actions(std::span<ActorActionState> states,
    std::span<const ActorActionRequest> requests, std::span<ActorActionResult> results);

// Tick protocol: submit -> prepare -> existing movement update -> complete.
// State, movement and result rows have identical actor indexing. Inputs/outputs
// are borrowed only for the call. Missing/stale actors or targets finish with an
// explicit failure and stop movement. A finished interruption resumes on the
// next prepare, after its result and any recovery pose. Other finished and
// idle rows produce empty outputs.
// Pickup owns a move_to request, reissued only when its target moves; movement
// state/path storage belongs to the movement system, never to a second mover.
bool prepare_actor_actions(ObjectHandle area, std::span<ActorActionState> states,
    std::span<ActionMovement> movement, std::span<ActorActionResult> results);

// Revalidate and commit after movement, once per 60 Hz tick, in actor-row order.
// Pickup stops within reach and enters grabbing at elapsed tick zero. Its clip
// end commits the transfer; rendering never advances authoritative progress.
// The owner clears the route immediately when completion enters grabbing;
// subsequent prepare calls also emit stop while that phase is active.
// Cancellation/replacement before commit preserves ownership. Target position
// and ownership are checked again at commit. Blocked/out-of-reach attempts continue
// only while movement is still progressing. No route/target failure is retried
// automatically. Terminal results emit once and require stopping that action's
// route. Equipment callback errors after commit carry changed=true.
// Finite positive reach and equal row counts are required; invalid batch shape
// or reach rejects before mutation. Native commit validation/allocation is reused.
// Zero pickup_ticks is the explicit no-clip fallback: commit when reachable.
// A successful grab emits its result immediately, then spends pickup_ticks in
// recovery playing the clip backward. Recovery never transfers again; replacing
// it cannot undo the committed item. Its end produces no second result.
// Hand equipment plays drawing through duration_ticks, committing once at the
// selected equip/unequip tick. status remains accepted before commit, then holds
// its commit result while the clip finishes. Replacement after commit preserves
// equipment. Missing timing and other slots retain immediate behavior.
bool complete_actor_actions(ObjectHandle area, const nav::NavWorldState& navigation,
    float pickup_reach, std::span<ActorActionState> states,
    std::span<const ActionMovementStatus> movement, std::span<ActorActionResult> results);

} // namespace nw::gameplay
