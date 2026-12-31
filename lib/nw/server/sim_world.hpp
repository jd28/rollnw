#pragma once

#include "../gameplay/actions.hpp"
#include "../gameplay/visual_effects.hpp"
#include "../objects/AreaSpatialIndex.hpp"
#include "../objects/ObjectHandle.hpp"
#include "../resources/assets.hpp"
#include "../rules/Dice.hpp"
#include "../rules/combat_scheduler.hpp"
#include "../smalls/DelayedCommands.hpp"
#include "sim_clock.hpp"
#include "world.hpp"

#include <absl/container/flat_hash_map.h>
#include <glm/vec3.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>

namespace nw::server {

constexpr uint32_t sim_max_areas = 4096;
constexpr uint32_t sim_max_actors_per_area = 4096;
constexpr uint32_t sim_invalid_slot = UINT32_MAX;
constexpr uint16_t sim_invalid_area_slot = UINT16_MAX;

enum AreaActorPoseFlag : uint16_t {
    pose_flag_none = 0,
    pose_flag_dirty = 1u << 0,
    pose_flag_moving = 1u << 1,
    pose_flag_dead = 1u << 2,
    pose_flag_grounded = 1u << 3,
    // Bits 4 and 5 are viewer-specific hostility and attack target flags.
    pose_flag_lootable = 1u << 6,
    pose_flag_decayed = 1u << 7,
};

// Decayed with loot draws the profile's treasure model (high byte).
// Decayed without loot removes the visual. The creature still owns its items.
constexpr uint16_t pose_remains_mask = pose_flag_lootable | pose_flag_decayed | 0xff00u;

constexpr bool lootable_remains(uint16_t flags) noexcept
{
    return (flags & (pose_flag_dead | pose_flag_lootable)) == (pose_flag_dead | pose_flag_lootable);
}

struct SimRemains {
    ObjectHandle actor{};
    uint64_t deadline = UINT64_MAX;
    uint64_t inventory_version = UINT64_MAX;
    uint32_t delay_ticks = 0;
    int32_t treasure_model = -1; // -1 leaves the body until empty.
};

enum AreaRouteFlag : uint8_t {
    route_flag_none = 0,
    route_flag_active = 1u << 0,
    route_flag_door_approach = 1u << 1,
};

// Runtime area instance identity, distinct from template Resref and native
// ObjectHandle so multiple live instances of one template stay isolated.
struct AreaInstanceId {
    uint16_t slot = sim_invalid_area_slot;
    uint16_t _pad = 0;
    uint32_t generation = 0;

    bool operator==(const AreaInstanceId&) const = default;
    [[nodiscard]] bool valid() const noexcept
    {
        return slot != sim_invalid_area_slot && generation != 0;
    }
};
static_assert(sizeof(AreaInstanceId) == 8);
static_assert(std::is_trivially_copyable_v<AreaInstanceId>);

// Compact 32-byte hot pose row (2 rows per 64-byte cache line).
struct AreaActorPose {
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    float speed = 0.0f;
    uint32_t actor_index = sim_invalid_slot;
    uint16_t locomotion = 0;
    uint16_t flags = pose_flag_none;
    float collision_radius = 0.0f; // Derived at nav admission, never sent on the wire.
};
static_assert(sizeof(AreaActorPose) == 32);
static_assert(std::is_trivially_copyable_v<AreaActorPose>);

// Reuse canonical 24-byte SpatialEntry from lib/nw/objects/AreaSpatialIndex.hpp.
using AreaSpatialEntry = nw::SpatialEntry;

// Per-actor navigation corridor tracking inside one AreaSimState.
struct AreaRouteState {
    glm::vec3 destination{0.0f};
    uint32_t nav_agent = sim_invalid_slot;
    uint32_t corner_offset = 0;
    uint32_t corner_count = 0;
    uint32_t active_corner = 0;
    uint32_t pending_door = sim_invalid_slot;
    uint8_t pending_door_side = 0;
    uint8_t flags = route_flag_none;
    uint16_t surface = 0; // Index into the area’s fixed clearance surfaces.
};
static_assert(sizeof(AreaRouteState) == 36);
static_assert(std::is_trivially_copyable_v<AreaRouteState>);

// Indexed by World session index; binds an authenticated session to at most
// one controlled live actor in one runtime area instance.
struct SessionControlBinding {
    ObjectHandle actor{};
    AreaInstanceId area{};
    uint32_t actor_index = sim_invalid_slot;
    uint32_t _pad = 0;

    [[nodiscard]] bool bound() const noexcept
    {
        return actor != ObjectHandle{} && area.valid() && actor_index != sim_invalid_slot;
    }
};
static_assert(sizeof(SessionControlBinding) == 24);
static_assert(std::is_trivially_copyable_v<SessionControlBinding>);

// Cold inputs last accepted by simulation, parallel to the dense actor table.
struct AreaActorDimensions {
    glm::vec3 scale{1.0f};
    int32_t appearance = -1;
};

// Area-local simulation shard. Hot actor arrays are parallel and dense over
// [0, actor_handles.size()), maintained via O(1) swap-remove on despawn.
struct AreaSimState {
    AreaInstanceId instance_id{};
    ObjectHandle area_handle{};
    Resref template_resref{};
    uint64_t dirty_revision = 0;
    DiceRng rng{};

    std::vector<ObjectHandle> actor_handles;
    std::vector<AreaActorPose> poses;
    std::vector<AreaActorDimensions> dimensions;
    uint64_t dimension_revision = 0;
    std::vector<gameplay::ActorActionState> actions;
    // Last announced impact in EventSystem ticks, zero outside a windup.
    std::vector<uint64_t> announced_impacts;
    std::vector<SimRemains> remains; // Only NPCs awaiting decay or collection.
    std::vector<AreaRouteState> routes;
    std::vector<uint64_t> dirty_pose_bits;
    std::vector<AreaSpatialEntry> spatial_x;
    absl::flat_hash_map<uint64_t, uint32_t> actor_index_by_handle;

    bool occupied = false;
    bool spatial_dirty = false;
};

struct SimAreaRegistration {
    ObjectHandle area_handle{};
    Resref template_resref{};
};

struct SimActorSpawn {
    AreaInstanceId area{};
    ObjectHandle actor{};
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
};

struct SimActorDespawn {
    AreaInstanceId area{};
    ObjectHandle actor{};
};

struct SimSessionControlRequest {
    uint32_t session_index = sim_invalid_slot;
    AreaInstanceId area{};
    ObjectHandle actor{}; // Invalid handle unbinds the session.
};

// Authoritative single-process simulation owner for one module instance.
// Owns the singleton SimClock, deterministic RNG, indexed combat scheduler
// state, area shards, and session-to-actor control bindings.
struct SimWorld {
    RunMode mode = RunMode::live_game;
    uint64_t incarnation = 0;
    uint64_t service_generation = 0;
    uint64_t seed = 0;
    SimClock clock;
    DiceRng world_rng;
    combat::CombatSchedulerState combat_scheduler;
    std::vector<VisualCue> visual_cues;
    std::unique_ptr<smalls::DelayedCommands> delayed_commands;

    std::vector<AreaSimState> areas;
    std::vector<uint32_t> area_generations;
    absl::flat_hash_map<uint64_t, uint16_t> area_slot_by_handle;
    std::vector<SessionControlBinding> session_controls;

    uint32_t active_area_count = 0;
    uint32_t active_actor_count = 0;
    bool initialized = false;
};

// Owner-thread RAII scope binding SimWorld's deterministic DiceRng and
// CombatSchedulerState for legacy/script callbacks executed during a tick.
class SimExecutionScope {
public:
    explicit SimExecutionScope(SimWorld& sim) noexcept;
    ~SimExecutionScope() noexcept;
    SimExecutionScope(const SimExecutionScope&) = delete;
    SimExecutionScope& operator=(const SimExecutionScope&) = delete;

private:
    DiceRng* previous_rng_ = nullptr;
    combat::CombatSchedulerState* previous_scheduler_ = nullptr;
    std::vector<VisualCue>* previous_visuals_ = nullptr;
    smalls::ScopedDelayedCommands delayed_scope_;
};

// Cold singleton setup for one module instance. Rejects an already initialized
// SimWorld, uninitialized/stale World, area_capacity outside 1..sim_max_areas,
// invalid SimClock parameters, or edit_workspace mode. Failure leaves sim untouched.
bool initialize_sim_world(SimWorld& sim, const World& world, RunMode mode,
    uint64_t seed, uint64_t initial_wall_ns,
    uint32_t area_capacity = 64,
    uint32_t max_catchup_ticks = sim_default_max_catchup_ticks);

// Batch area registration. Mismatched span sizes reject without mutating sim.
// Per-row failures reject non-area handles, duplicate handles, exhausted
// generations, or full area capacity while succeeding valid rows in input order.
bool register_sim_areas(SimWorld& sim, std::span<const SimAreaRegistration> inputs,
    std::span<AreaInstanceId> out_ids, std::span<Status> results);

// Batch area retirement. Rejects occupied areas (must despawn/transfer actors
// first) and unknown/stale AreaInstanceIds. Empty areas clear and release their slot.
bool retire_sim_areas(SimWorld& sim, std::span<const AreaInstanceId> ids,
    std::span<Status> results);

// Batch actor spawn into registered area shards. Rejects non-finite coordinates
// or yaw, unknown/stale areas, invalid/non-creature-or-player handles,
// duplicate actors within an area, or exceeded sim_max_actors_per_area.
bool spawn_sim_actors(SimWorld& sim, std::span<const SimActorSpawn> inputs,
    std::span<uint32_t> out_actor_indices, std::span<Status> results);

// Batch actor despawn. Uses O(1) swap-remove inside the area shard, keeps
// actor_index_by_handle, dirty_pose_bits, and session_controls consistent, and
// stops any active AutoAttackRow owned by the despawned actor.
bool despawn_sim_actors(SimWorld& sim, std::span<const SimActorDespawn> inputs,
    std::span<Status> results);

// Batch session control binding. Invalid actor handle unbinds the session;
// valid handles must belong to the specified live AreaInstanceId.
bool bind_sim_sessions(SimWorld& sim, std::span<const SimSessionControlRequest> inputs,
    std::span<Status> results);

// Direct indexed area lookup; returns nullptr for invalid/stale AreaInstanceId.
[[nodiscard]] AreaSimState* find_sim_area(SimWorld& sim, AreaInstanceId id) noexcept;
[[nodiscard]] const AreaSimState* find_sim_area(const SimWorld& sim, AreaInstanceId id) noexcept;

// Batch area-instance-scoped tag lookup. Resolves strictly within `area_id`'s
// live Area handle (never crossing into sibling instances of the same template).
// Mismatched spans or invalid/stale `area_id` return false without mutating output.
bool find_sim_area_objects_by_tag(const SimWorld& sim, AreaInstanceId area_id,
    std::span<const StringView> tags, std::span<ObjectHandle> out_first_matches);

// Marks one dense actor pose row dirty in its area bitset and bumps dirty_revision.
void mark_sim_actor_pose_dirty(AreaSimState& area, uint32_t actor_index) noexcept;
void clear_sim_area_dirty_poses(AreaSimState& area) noexcept;

// Deterministic canonical state hash for replay and seed-determinism verification.
// Covers logical tick, RNG states, active area/actor pose/action/route state,
// and active combat scheduler rows; excludes wall-clock diagnostic timestamps.
[[nodiscard]] uint64_t compute_sim_world_hash(const SimWorld& sim);

} // namespace nw::server
