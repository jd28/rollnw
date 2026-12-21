#pragma once

#include "pc_input_eligibility.hpp"
#include "preview_session.hpp"

#include <array>
#include <span>

namespace nw::toolset {

// Physical keys, with their meaning defined only in the PC map below.
enum class PcKey : uint8_t { w,
    s,
    q,
    e,
    a,
    d,
    left,
    right,
    up,
    down,
    left_shift,
    right_shift,
    home,
    tab,
    count };

// Authoritative gameplay/preview follow-camera parameters shared across
// toolset Play Preview, Live Gameplay, and Live DM modes.
constexpr float pc_camera_look_radians_per_second = 2.5f;
constexpr float pc_camera_zoom_units_per_second = 8.0f;
constexpr float pc_camera_zoom_units_per_wheel_step = 1.25f;
constexpr float pc_camera_min_pitch = -1.45f;
constexpr float pc_camera_max_pitch = -0.05f;
constexpr float pc_camera_min_distance = 2.0f;
constexpr float pc_camera_max_distance = 40.0f;
constexpr double pc_camera_max_dt_seconds = 0.1;
constexpr double pc_fixed_step_seconds = 1.0 / 60.0;
constexpr size_t pc_max_ticks_per_frame = 6;

constexpr float pc_camera_min_speed_scale = 0.1f;
constexpr float pc_camera_max_speed_scale = 4.0f;
constexpr float pc_camera_min_pitch_scale = 0.1f;
constexpr float pc_camera_max_pitch_scale = 2.0f;
constexpr float pc_camera_default_controller_look_speed = 0.85f;
constexpr float pc_camera_default_controller_pitch_scale = 0.5f;

// User-tunable camera speed and inversion settings shared identically across
// toolset Play Preview, Live Gameplay, and Live DM modes.
struct PcCameraControlSettings {
    float controller_look_speed = pc_camera_default_controller_look_speed;
    float controller_pitch_scale = pc_camera_default_controller_pitch_scale;
    float mouse_look_speed = 1.0f;
    float zoom_speed = 1.0f;
    bool invert_controller_x = false;
    bool invert_controller_y = false;
};

struct PcDeviceSample {
    std::array<bool, static_cast<size_t>(PcKey::count)> keys{};
    glm::vec2 left_stick{0.0f};
    glm::vec2 right_stick{0.0f};
    float left_trigger = 0.0f;
    float right_trigger = 0.0f;
    bool left_shoulder = false;
    bool right_shoulder = false;
    bool left_stick_click = false;
    bool controller_connected = false;
    PreviewInputSample pending;
    glm::vec2 mouse_look_pixels{0.0f};
    double mouse_sample_seconds = 0.0;
    float wheel_zoom = 0.0f;
    // Flat touch source payload for future touch controls on the same explicit
    // gameplay/preview input path. Ignored unless touch_active && eligibility.touch.
    glm::vec2 touch_move_axis{0.0f};
    glm::vec2 touch_look_pixels{0.0f};
    float touch_pinch_zoom = 0.0f;
    bool touch_active = false;
    PcCameraControlSettings camera_controls{};
    PcSourceEligibility eligibility;
};

// Caller-owned, equal-length contiguous buffers, consumed before reacquisition.
// Connected controller axes are finite and in [-1,1]; elapsed time is finite
// and nonnegative. Invalid rows or mismatched sizes clear all outputs and
// return invalid_input. Inactive pointer payload fields retain the existing
// unspecified values; flags alone determine whether they are consumed.
// Missing/claimed sources contribute zero; movement
// clamps to [-1,1], combined look/zoom retain the existing unclamped values.
// This map has no role, SDL/DOM pointers, actor ownership or preview lifecycle.
PreviewStatus translate_pc_input_samples(std::span<const PcDeviceSample> inputs,
    std::span<PreviewInputSample> outputs) noexcept;

// One row per ordered world click. The current consumer supplies dense door
// interaction facts or a projected navigation point from its own world/session.
// No lifecycle or role policy enters this shared pointer map.
struct PcPointerAction {
    glm::vec3 door_bounds_min{0.0f};
    glm::vec3 door_bounds_max{0.0f};
    glm::vec3 navigation_position{0.0f};
    uint32_t door_index = UINT32_MAX;
    bool door_interactable = false;
    bool navigation_projected = false;
};

// Replaces pending pointer actions while preserving other sample fields.
// Missing projection drops the action. Invalid rows/sizes drop all output
// pointer actions and return invalid_input, following the existing setters.
PreviewStatus apply_pc_pointer_actions(std::span<const PcPointerAction> inputs,
    std::span<PreviewInputSample> pending) noexcept;

enum class PcControllerButton : uint8_t { other,
    east,
    back };
// Schema 1. Physical edge and eligibility from the current routing authority.
// Caller owns independent contiguous pending rows for this call. Eligible down
// on East/Back cancels navigation; other/up/disabled edges retain pending state.
struct PcControllerButtonEdge {
    PcControllerButton button = PcControllerButton::other;
    bool down = false;
    bool enabled = false;
};
// Malformed tags or unequal spans clear only cancellation in every output row
// and reject all; pointer/movement payloads remain owned by their existing paths.
PreviewStatus apply_pc_controller_button_edges(std::span<const PcControllerButtonEdge> inputs,
    std::span<PreviewInputSample> pending) noexcept;

// Authoritative batch follow-camera transform shared by toolset Play Preview,
// Live Gameplay, and Live DM modes. Equal-length contiguous spans required.
// Rejects non-finite inputs or negative dt without mutating any camera row.
[[nodiscard]] PreviewStatus step_pc_follow_cameras(
    std::span<PreviewCameraState> cameras,
    std::span<const PreviewInputSample> samples,
    std::span<const double> dt_seconds) noexcept;

// Singular wrapper (count = 1) over step_pc_follow_cameras.
[[nodiscard]] PreviewStatus step_pc_follow_camera(
    PreviewCameraState& camera,
    const PreviewInputSample& sample,
    double dt_seconds) noexcept;

// Batch projection of camera-relative directional sticks ({right, forward})
// using each row's camera yaw into planar world movement vectors ({world_x, world_y})
// clamped to unit length. Non-finite rows write {0, 0}. Mismatched spans clear
// outputs and return invalid_input.
[[nodiscard]] PreviewStatus project_camera_relative_moves(
    std::span<const glm::vec2> stick_axes,
    std::span<const float> camera_yaws,
    std::span<glm::vec2> out_world_axes) noexcept;

// Singular wrapper (count = 1) over project_camera_relative_moves.
[[nodiscard]] glm::vec2 project_camera_relative_move(
    glm::vec2 stick_axis, float camera_yaw) noexcept;

} // namespace nw::toolset
