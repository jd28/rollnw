#pragma once

#include "PhysicsWorld.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <span>

namespace nw::physics {

// Backend-neutral, asset-format-agnostic 3D camera collision transform.
// Operates strictly on PhysicsWorldState layers so NWN tiles, glTF levels,
// heightfields, and dynamic worlds all share one deterministic solver.

enum class PhysicsCameraMode : uint8_t {
    /// Third-person over-the-shoulder boom: swept-sphere collision along
    /// focus -> desired_eye against collision_mask with instant push-in and
    /// delayed exponential ease-out.
    spring_arm,
    /// Dragon Age: Origins style CRPG camera:
    /// - Smooth wheel zoom glide (100% player-owned zoom, never wall-yanked).
    /// - Zoom-coupled minimum pitch floor (low eye-level allowed close up,
    ///   smoothly elevated tactical angle when zoomed out over rooftops).
    /// - Horizontal eye-altitude roof clearance + terrain ground clearance so
    ///   the camera never enters hollow tiles or underground without violently
    ///   snapping overhead when already above rooftops.
    dao_crpg,
    /// Tactical orbit. Sweep the moving eye against structural geometry.
    /// Ground contact lifts the eye immediately. Follow stops with the actor.
    /// An orbit or zoom can ease back to its requested framing on a clear path.
    /// Geometry farther down the sightline leaves the requested framing intact.
    crpg_free,
};

struct PhysicsCameraConfig {
    /// Active camera collision policy.
    PhysicsCameraMode mode = PhysicsCameraMode::spring_arm;
    /// Swept-sphere probe radius in meters. Kept smaller than standard character
    /// personal space (0.35m) while wide enough to bridge tile seams cleanly.
    float probe_radius = 0.22f;
    /// Margin pulled back from the impact center so near-plane frustum corners
    /// stay clear of solid structural surfaces.
    float wall_skin_width = 0.08f;
    /// Closest allowed resolved camera distance (meters) when pressed flush
    /// against a structural boundary in spring_arm mode.
    float min_collision_distance = 0.20f;
    /// Minimum vertical clearance above terrain (meters) in dao_crpg mode.
    float ground_clearance = 0.65f;
    /// Smooth zoom interpolation time constant (seconds) in dao_crpg mode.
    float zoom_tau_s = 0.08f;
    /// Smooth upward pitch lift time constant (seconds) in dao_crpg mode.
    float pitch_up_tau_s = 0.06f;
    /// Distance (meters) below which dao_crpg allows eye-level low pitch.
    float dao_close_zoom_m = 5.0f;
    /// Distance (meters) at which dao_crpg reaches full elevated tactical pitch floor.
    float dao_far_zoom_m = 18.0f;
    /// Minimum pitch (radians) allowed at close zoom in dao_crpg mode (~8 deg).
    float dao_close_min_pitch_rad = 0.13962634f;
    /// Minimum pitch (radians) floor at far zoom in dao_crpg mode (~45 deg).
    float dao_far_min_pitch_rad = 0.78539816f;
    /// Hold delay (seconds) after clearing an obstruction before easing back out
    /// toward desired_distance / desired_pitch, preventing corner ping-pong.
    float ease_out_delay_s = 0.14f;
    /// Exponential ease-out time constant (seconds) when recovering back toward
    /// desired_distance (spring_arm) or desired pitch (dao_crpg).
    float ease_out_tau_s = 0.25f;
    /// PhysicsLayer bitmask for solid structural geometry (buildings/walls/ground).
    uint32_t collision_mask = PhysicsLayer::camera_structural | PhysicsLayer::world_static;
    /// PhysicsLayer bitmask probed vertically for ground clearance in dao_crpg mode.
    uint32_t ground_mask = PhysicsLayer::world_static;
    /// Double-sided hit testing prevents single-sided walls from letting a
    /// grazing camera escape into exterior/interior void.
    PhysicsBackFaceMode back_face_mode = PhysicsBackFaceMode::collide;
};

struct PhysicsCameraInput {
    glm::vec3 focus{0.0f};
    glm::vec3 desired_eye{0.0f};
    float desired_distance = 0.0f;
    float dt_seconds = 0.0f;
    PhysicsBodyId ignored_body{};
    bool reset_smoothing = false;
    bool recenter = false; // tactical view: sweep from the current eye to the requested orbit
};

struct PhysicsCameraState {
    float current_distance = 0.0f;
    float current_pitch_rad = 0.0f;
    float clear_elapsed_s = 0.0f;
    bool collided = false;
    bool initialized = false;
    bool settling_orbit = false;            // finish a clear return after turning or zooming, never after walking
    glm::vec3 previous_requested_eye{0.0f}; // tactical eye before wall and terrain clearance
    glm::vec3 previous_focus{0.0f}; // follow distance available for sliding toward the viewing ray
    glm::vec3 wall_offset{0.0f};  // residual wall clearance in world space (metres)
    float ground_lift = 0.0f; // residual eye elevation in crpg_free (metres)
};

struct PhysicsCameraResult {
    glm::vec3 resolved_eye{0.0f};
    float resolved_distance = 0.0f;
    float resolved_pitch_rad = 0.0f;
    glm::vec3 hit_normal{0.0f};
    uint32_t hit_layer = PhysicsLayer::none;
    bool collided = false;
    PhysicsStatus status = PhysicsStatus::rejected;
};

/// Batch transform: resolves 3D camera boom collisions against world using
/// swept-sphere casts with instant push-in and smooth exponential ease-out.
/// Never mutates inputs; rejects invalid config, invalid world, mismatched
/// spans, or non-finite rows explicitly without partial state corruption.
PhysicsBatchStats resolve_physics_cameras(
    const PhysicsWorldState& world,
    const PhysicsCameraConfig& config,
    std::span<const PhysicsCameraInput> inputs,
    std::span<PhysicsCameraState> states,
    std::span<PhysicsCameraResult> results);

/// Singular wrapper (count = 1) over resolve_physics_cameras.
[[nodiscard]] PhysicsCameraResult resolve_physics_camera(
    const PhysicsWorldState& world,
    const PhysicsCameraConfig& config,
    const PhysicsCameraInput& input,
    PhysicsCameraState& state);

} // namespace nw::physics
