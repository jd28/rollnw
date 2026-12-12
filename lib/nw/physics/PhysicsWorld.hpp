#pragma once

#include "../config.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace nw::physics {

// All coordinates in nw::physics are right-handed, world-space, Z-up, in meters.
// Backend types (Jolt, Box3D, etc.) never cross this header boundary.

enum class PhysicsStatus : uint8_t {
    ok,
    rejected,
    not_found,
    output_full,
};

enum class PhysicsMotionType : uint8_t {
    static_body,
    kinematic,
    dynamic,
};

enum class PhysicsShapeKind : uint8_t {
    sphere,
    box,
    capsule,
    triangle_mesh,
};

enum class PhysicsBackFaceMode : uint8_t {
    ignore,
    collide,
};

enum class PhysicsCharacterGroundState : uint8_t {
    on_ground,
    on_steep_ground,
    not_supported,
    in_air,
};

namespace PhysicsLayer {
inline constexpr uint32_t none = 0u;
inline constexpr uint32_t world_static = 1u << 0;
inline constexpr uint32_t camera_structural = 1u << 1;
inline constexpr uint32_t door = 1u << 2;
inline constexpr uint32_t placeable = 1u << 3;
inline constexpr uint32_t character = 1u << 4;
inline constexpr uint32_t dynamic = 1u << 5;
inline constexpr uint32_t projectile = 1u << 6;
inline constexpr uint32_t trigger = 1u << 7;
inline constexpr uint32_t all = 0xFFu;
} // namespace PhysicsLayer

inline constexpr uint32_t invalid_physics_index = UINT32_MAX;

struct PhysicsShapeId {
    uint32_t index = invalid_physics_index;
    uint32_t generation = 0;

    [[nodiscard]] bool valid() const noexcept { return index != invalid_physics_index; }
    bool operator==(const PhysicsShapeId&) const = default;
};

struct PhysicsBodyId {
    uint32_t index = invalid_physics_index;
    uint32_t generation = 0;

    [[nodiscard]] bool valid() const noexcept { return index != invalid_physics_index; }
    bool operator==(const PhysicsBodyId&) const = default;
};

struct PhysicsCharacterId {
    uint32_t index = invalid_physics_index;
    uint32_t generation = 0;

    [[nodiscard]] bool valid() const noexcept { return index != invalid_physics_index; }
    bool operator==(const PhysicsCharacterId&) const = default;
};

struct PhysicsBatchStats {
    size_t input_count = 0;
    size_t output_count = 0;
    size_t rejected_count = 0;
};

struct PhysicsWorldConfig {
    glm::vec3 gravity{0.0f, 0.0f, -9.81f};
    uint32_t max_bodies = 4096;
    uint32_t max_body_pairs = 8192;
    uint32_t max_contact_constraints = 8192;
    uint32_t worker_threads = 1;
    bool query_only = false;
    bool allow_sleeping = true;
};

/// Cold backend-owned physics world storage. All runtime operations execute
/// through the flat indexed batch transforms below.
struct PhysicsWorldState {
    struct Impl;

    PhysicsWorldState();
    ~PhysicsWorldState();
    PhysicsWorldState(PhysicsWorldState&&) noexcept;
    PhysicsWorldState& operator=(PhysicsWorldState&&) noexcept;
    PhysicsWorldState(const PhysicsWorldState&) = delete;
    PhysicsWorldState& operator=(const PhysicsWorldState&) = delete;

    [[nodiscard]] bool valid() const noexcept;

    std::unique_ptr<Impl> impl;
};

/// Active compile-time physics backend identifier (e.g. "jolt").
[[nodiscard]] std::string_view physics_backend_name() noexcept;

/// Initializes (or resets) one physics world with explicit bounds validation.
/// Returns rejected without mutating world on non-finite gravity or zero limits.
[[nodiscard]] PhysicsStatus initialize_physics_world(
    PhysicsWorldState& world,
    const PhysicsWorldConfig& config = {});

/// Primitive shape description (Z-up).
/// - sphere: uses radius > 0
/// - box: uses half_extents > 0 in all axes
/// - capsule: vertical along +Z, total height = 2 * half_height + 2 * radius
struct PhysicsPrimitiveShapeInput {
    PhysicsShapeKind kind = PhysicsShapeKind::sphere;
    float radius = 0.0f;
    float half_height = 0.0f;
    glm::vec3 half_extents{0.0f};
    glm::vec3 local_offset{0.0f};
};

struct PhysicsMeshShapeInput {
    std::span<const glm::vec3> vertices;
    std::span<const uint32_t> indices;
    bool weld_vertices = false;
    float weld_tolerance = 0.001f;
};

struct PhysicsShapeResult {
    PhysicsShapeId id{};
    PhysicsStatus status = PhysicsStatus::rejected;
};

PhysicsBatchStats create_primitive_shapes(
    PhysicsWorldState& world,
    std::span<const PhysicsPrimitiveShapeInput> inputs,
    std::span<PhysicsShapeResult> results);

PhysicsBatchStats create_mesh_shapes(
    PhysicsWorldState& world,
    std::span<const PhysicsMeshShapeInput> inputs,
    std::span<PhysicsShapeResult> results);

PhysicsBatchStats destroy_shapes(
    PhysicsWorldState& world,
    std::span<const PhysicsShapeId> ids);

struct PhysicsBodyCreateInput {
    PhysicsShapeId shape{};
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    PhysicsMotionType motion = PhysicsMotionType::static_body;
    /// Exactly one single layer bit from PhysicsLayer.
    uint32_t layer = PhysicsLayer::world_static;
    /// Bitmask of PhysicsLayer bits this body collides against.
    uint32_t collision_mask = PhysicsLayer::all;
    uint64_t user_data = 0;
    float friction = 0.5f;
    float restitution = 0.0f;
    float linear_damping = 0.05f;
    float angular_damping = 0.05f;
    float gravity_factor = 1.0f;
    /// If > 0 for dynamic bodies, overrides automatic mass from shape volume.
    float mass = 0.0f;
    bool is_sensor = false;
    bool enabled = true;
};

struct PhysicsBodyCreateResult {
    PhysicsBodyId id{};
    PhysicsStatus status = PhysicsStatus::rejected;
};

struct PhysicsBodyToggleInput {
    PhysicsBodyId id{};
    bool enabled = true;
};

struct PhysicsBodyTransformInput {
    PhysicsBodyId id{};
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    bool wake = true;
};

struct PhysicsBodyTransformResult {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 linear_velocity{0.0f};
    bool active = false;
    PhysicsStatus status = PhysicsStatus::rejected;
};

PhysicsBatchStats create_bodies(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyCreateInput> inputs,
    std::span<PhysicsBodyCreateResult> results);

PhysicsBatchStats destroy_bodies(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyId> ids);

/// Enables or disables bodies in a single batch (e.g. door open/close) and
/// optimizes static broadphase once at batch completion.
PhysicsBatchStats set_bodies_enabled(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyToggleInput> inputs,
    std::span<PhysicsStatus> results);

PhysicsBatchStats set_body_transforms(
    PhysicsWorldState& world,
    std::span<const PhysicsBodyTransformInput> inputs,
    std::span<PhysicsStatus> results);

PhysicsBatchStats read_body_transforms(
    const PhysicsWorldState& world,
    std::span<const PhysicsBodyId> ids,
    std::span<PhysicsBodyTransformResult> results);

struct PhysicsRayInput {
    glm::vec3 origin{0.0f};
    glm::vec3 displacement{0.0f};
    uint32_t layer_mask = PhysicsLayer::all;
    PhysicsBackFaceMode back_face_mode = PhysicsBackFaceMode::ignore;
    PhysicsBodyId ignored_body{};
};

struct PhysicsRayHit {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    float fraction = 1.0f;
    PhysicsBodyId body{};
    uint64_t user_data = 0;
    uint32_t layer = PhysicsLayer::none;
    bool hit = false;
    PhysicsStatus status = PhysicsStatus::rejected;
};

struct PhysicsSphereCastInput {
    glm::vec3 origin{0.0f};
    glm::vec3 displacement{0.0f};
    float radius = 0.30f;
    uint32_t layer_mask = PhysicsLayer::all;
    PhysicsBackFaceMode back_face_mode = PhysicsBackFaceMode::ignore;
    PhysicsBodyId ignored_body{};
};

struct PhysicsSphereCastHit {
    glm::vec3 center_at_hit{0.0f};
    glm::vec3 contact_point{0.0f};
    glm::vec3 normal{0.0f};
    float fraction = 1.0f;
    PhysicsBodyId body{};
    uint64_t user_data = 0;
    uint32_t layer = PhysicsLayer::none;
    bool hit = false;
    PhysicsStatus status = PhysicsStatus::rejected;
};

struct PhysicsSphereOverlapInput {
    glm::vec3 center{0.0f};
    float radius = 0.30f;
    uint32_t layer_mask = PhysicsLayer::all;
    PhysicsBodyId ignored_body{};
};

struct PhysicsOverlapHit {
    PhysicsBodyId body{};
    uint64_t user_data = 0;
    uint32_t layer = PhysicsLayer::none;
};

struct PhysicsSphereOverlapResult {
    uint32_t hit_offset = 0;
    uint32_t hit_count = 0;
    PhysicsStatus status = PhysicsStatus::rejected;
};

PhysicsBatchStats cast_rays(
    const PhysicsWorldState& world,
    std::span<const PhysicsRayInput> inputs,
    std::span<PhysicsRayHit> results);

PhysicsBatchStats cast_spheres(
    const PhysicsWorldState& world,
    std::span<const PhysicsSphereCastInput> inputs,
    std::span<PhysicsSphereCastHit> results);

/// Clears hit_arena on entry and writes contiguous overlap hits indexed by results.
/// Respects hit_arena's caller capacity when max_hits_per_arena > 0 (optional cap),
/// otherwise grows hit_arena to hold all hits for the batch.
PhysicsBatchStats overlap_spheres(
    const PhysicsWorldState& world,
    std::span<const PhysicsSphereOverlapInput> inputs,
    Vector<PhysicsOverlapHit>& hit_arena,
    std::span<PhysicsSphereOverlapResult> results);

struct PhysicsCharacterCreateInput {
    glm::vec3 position{0.0f};
    float radius = 0.35f;
    float height = 1.80f;
    float max_slope_radians = 0.78539816f; // 45 degrees
    float max_step_height = 0.40f;
    float stick_to_floor_step_down = 0.50f;
    uint32_t collision_mask = PhysicsLayer::world_static
        | PhysicsLayer::camera_structural
        | PhysicsLayer::door
        | PhysicsLayer::placeable
        | PhysicsLayer::dynamic;
    uint64_t user_data = 0;
};

struct PhysicsCharacterCreateResult {
    PhysicsCharacterId id{};
    PhysicsStatus status = PhysicsStatus::rejected;
};

struct PhysicsCharacterMoveInput {
    PhysicsCharacterId id{};
    glm::vec3 desired_velocity{0.0f};
    float dt = 0.0f;
};

struct PhysicsCharacterMoveResult {
    glm::vec3 position{0.0f};
    glm::vec3 linear_velocity{0.0f};
    glm::vec3 ground_normal{0.0f, 0.0f, 1.0f};
    PhysicsCharacterGroundState ground_state = PhysicsCharacterGroundState::in_air;
    PhysicsStatus status = PhysicsStatus::rejected;
};

PhysicsBatchStats create_characters(
    PhysicsWorldState& world,
    std::span<const PhysicsCharacterCreateInput> inputs,
    std::span<PhysicsCharacterCreateResult> results);

PhysicsBatchStats destroy_characters(
    PhysicsWorldState& world,
    std::span<const PhysicsCharacterId> ids);

PhysicsBatchStats move_characters(
    PhysicsWorldState& world,
    std::span<const PhysicsCharacterMoveInput> inputs,
    std::span<PhysicsCharacterMoveResult> results);

struct PhysicsStepInput {
    PhysicsWorldState* world = nullptr;
    float dt = 0.0f;
    uint32_t collision_steps = 1;
};

PhysicsBatchStats step_physics_worlds(
    std::span<const PhysicsStepInput> inputs,
    std::span<PhysicsStatus> results);

[[nodiscard]] PhysicsStatus step_physics_world(
    PhysicsWorldState& world,
    float dt,
    uint32_t collision_steps = 1);

} // namespace nw::physics
