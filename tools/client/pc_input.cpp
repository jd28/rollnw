#include "pc_input.hpp"

#include <glm/common.hpp>

#include <algorithm>
#include <cmath>

namespace nw::toolset {
namespace {

bool finite(glm::vec2 value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

float zoom_pitch_offset(float distance) noexcept
{
    constexpr float standard_distance = 8.0f;
    return -0.85f * (glm::smoothstep(2.0f, 18.0f, distance) - glm::smoothstep(2.0f, 18.0f, standard_distance));
}

bool normalized_axis(float value) noexcept
{
    return std::isfinite(value) && value >= -1.0f && value <= 1.0f;
}

bool valid_scale(float value, float min_val, float max_val) noexcept
{
    return std::isfinite(value) && value >= min_val && value <= max_val;
}

bool valid_camera_controls(const PcCameraControlSettings& controls) noexcept
{
    return valid_scale(controls.controller_look_speed, pc_camera_min_speed_scale, pc_camera_max_speed_scale)
        && valid_scale(controls.controller_pitch_scale, pc_camera_min_pitch_scale, pc_camera_max_pitch_scale)
        && valid_scale(controls.mouse_look_speed, pc_camera_min_speed_scale, pc_camera_max_speed_scale)
        && valid_scale(controls.zoom_speed, pc_camera_min_speed_scale, pc_camera_max_speed_scale);
}

bool valid_devices(const PcDeviceSample& input) noexcept
{
    return finite(input.mouse_look_pixels)
        && std::isfinite(input.mouse_sample_seconds) && input.mouse_sample_seconds >= 0.0
        && std::isfinite(input.wheel_zoom)
        && valid_camera_controls(input.camera_controls)
        && (!input.controller_connected
            || (normalized_axis(input.left_stick.x) && normalized_axis(input.left_stick.y)
                && normalized_axis(input.right_stick.x) && normalized_axis(input.right_stick.y)
                && normalized_axis(input.left_trigger) && normalized_axis(input.right_trigger)))
        && (!input.touch_active
            || (normalized_axis(input.touch_move_axis.x) && normalized_axis(input.touch_move_axis.y)
                && finite(input.touch_look_pixels)
                && std::isfinite(input.touch_pinch_zoom)));
}

} // namespace

PreviewStatus translate_pc_input_samples(std::span<const PcDeviceSample> inputs,
    std::span<PreviewInputSample> outputs) noexcept
{
    const auto reject = [&outputs]() {
        std::fill(outputs.begin(), outputs.end(), PreviewInputSample{});
        return PreviewStatus::invalid_input;
    };
    if (inputs.size() != outputs.size()) { return reject(); }
    for (size_t index = 0; index < inputs.size(); ++index) {
        const auto& input = inputs[index];
        if (!valid_devices(input)) { return reject(); }
        auto sample = input.pending;
        if (!input.eligibility.pointer) { clear_preview_pointer_action(sample); }
        if (!input.eligibility.controller) { sample.flags &= ~preview_input_cancel; }
        if (!valid_preview_pointer_action(sample)) { return reject(); }
        const auto key = [&input](PcKey value) {
            return input.eligibility.keyboard
                ? static_cast<float>(input.keys[static_cast<size_t>(value)])
                : 0.0f;
        };
        glm::vec2 keyboard{key(PcKey::e) - key(PcKey::q), key(PcKey::w) - key(PcKey::s)};
        sample.turn_axis = key(PcKey::d) - key(PcKey::a);
        const glm::vec2 keyboard_look{key(PcKey::right) - key(PcKey::left), key(PcKey::down) - key(PcKey::up)};
        glm::vec2 gamepad_move{};
        glm::vec2 gamepad_look{};
        float gamepad_zoom = 0.0f;
        const bool controller_strafe = input.controller_connected
            && input.eligibility.controller
            && input.left_stick_click;
        const auto& controls = input.camera_controls;
        if (input.controller_connected && input.eligibility.controller) {
            gamepad_move = preview_radial_deadzone({input.left_stick.x, -input.left_stick.y});
            const glm::vec2 raw_look = preview_radial_deadzone(input.right_stick);
            const float look_mag = std::min(1.0f, std::sqrt(raw_look.x * raw_look.x + raw_look.y * raw_look.y));
            // Quadratic response curve keeps fine camera adjustments steady while
            // preserving full speed at stick edge. Default signs are non-inverted:
            // RS Right looks right (decreasing camera.yaw), RS Up looks up (increasing camera.pitch).
            const glm::vec2 curved_look = raw_look * look_mag;
            const float sign_x = controls.invert_controller_x ? 1.0f : -1.0f;
            const float sign_y = controls.invert_controller_y ? 1.0f : -1.0f;
            gamepad_look.x = curved_look.x * sign_x * controls.controller_look_speed;
            gamepad_look.y = curved_look.y * sign_y * controls.controller_look_speed * controls.controller_pitch_scale;
            gamepad_zoom = ((input.right_trigger - input.left_trigger)
                               + (static_cast<float>(input.right_shoulder) - static_cast<float>(input.left_shoulder)))
                * controls.zoom_speed;
            if (controller_strafe) {
                // While holding L3 to strafe, right stick X turns the character at
                // the same horizontal rate/direction as the camera (circle-strafing).
                sample.turn_axis = std::clamp(sample.turn_axis - gamepad_look.x, -1.0f, 1.0f);
            }
        }
        glm::vec2 touch_move{};
        if (input.touch_active && input.eligibility.touch) {
            touch_move = preview_radial_deadzone(input.touch_move_axis);
        }
        sample.move_axis = glm::clamp(keyboard + gamepad_move + touch_move, glm::vec2{-1.0f}, glm::vec2{1.0f});
        const bool keyboard_move_active = keyboard.x != 0.0f || keyboard.y != 0.0f || (key(PcKey::d) - key(PcKey::a)) != 0.0f;
        const bool stick_move_active = (gamepad_move.x != 0.0f || gamepad_move.y != 0.0f)
            || (touch_move.x != 0.0f || touch_move.y != 0.0f);
        if (stick_move_active && !keyboard_move_active && !controller_strafe) {
            sample.flags |= preview_input_camera_relative_move;
        } else {
            sample.flags &= ~preview_input_camera_relative_move;
        }
        const bool panning = key(PcKey::left_shift) || key(PcKey::right_shift);
        sample.pan_axis = panning ? glm::vec2{keyboard_look.x, -keyboard_look.y} : glm::vec2{0.0f};
        sample.recenter_camera = key(PcKey::home) != 0.0f;
        sample.locate_items = key(PcKey::tab) != 0.0f;
        sample.look_axis = gamepad_look + (panning ? glm::vec2{0.0f} : keyboard_look);
        constexpr float mouse_radians_per_pixel = 0.0035f;
        if (input.mouse_sample_seconds > 0.0) {
            const float look_scale = (mouse_radians_per_pixel * controls.mouse_look_speed)
                / (pc_camera_look_radians_per_second * static_cast<float>(input.mouse_sample_seconds));
            if (input.eligibility.pointer) {
                sample.look_axis += input.mouse_look_pixels * look_scale;
            }
            if (input.touch_active && input.eligibility.touch) {
                sample.look_axis += input.touch_look_pixels * look_scale;
            }
        }
        sample.zoom_axis = gamepad_zoom;
        sample.zoom_delta = ((input.eligibility.pointer ? input.wheel_zoom : 0.0f)
                                + (input.touch_active && input.eligibility.touch ? input.touch_pinch_zoom : 0.0f))
            * controls.zoom_speed;
        if (!finite(sample.look_axis) || !std::isfinite(sample.zoom_axis) || !std::isfinite(sample.zoom_delta)) { return reject(); }
        outputs[index] = sample;
    }
    return PreviewStatus::ok;
}

PreviewStatus apply_pc_pointer_actions(std::span<const PcPointerAction> inputs,
    std::span<PreviewInputSample> pending) noexcept
{
    const auto reject = [&pending]() {
        for (auto& sample : pending) {
            clear_preview_pointer_action(sample);
        }
        return PreviewStatus::invalid_input;
    };
    if (inputs.size() != pending.size()) { return reject(); }
    for (const auto& input : inputs) {
        if (input.door_interactable) {
            if (input.door_index == UINT32_MAX || !finite(input.door_bounds_min)
                || !finite(input.door_bounds_max)
                || glm::any(glm::greaterThan(input.door_bounds_min, input.door_bounds_max))) {
                return reject();
            }
        } else if (input.navigation_projected && !finite(input.navigation_position)) {
            return reject();
        }
    }
    for (size_t index = 0; index < inputs.size(); ++index) {
        const auto& input = inputs[index];
        auto& sample = pending[index];
        clear_preview_pointer_action(sample);
        if (input.door_interactable) {
            (void)set_preview_click_door(sample, input.door_index, input.door_bounds_min, input.door_bounds_max);
        } else if (input.navigation_projected) {
            (void)set_preview_click_target(sample, input.navigation_position);
        }
    }
    return PreviewStatus::ok;
}

PreviewStatus apply_pc_controller_button_edges(std::span<const PcControllerButtonEdge> inputs,
    std::span<PreviewInputSample> pending) noexcept
{
    if (inputs.size() != pending.size()
        || std::ranges::any_of(inputs, [](const auto& edge) { return edge.button > PcControllerButton::back; })) {
        for (auto& sample : pending) {
            sample.flags &= ~preview_input_cancel;
        }
        return PreviewStatus::invalid_input;
    }
    for (size_t index = 0; index < inputs.size(); ++index) {
        const auto& edge = inputs[index];
        if (edge.enabled && edge.down && (edge.button == PcControllerButton::east || edge.button == PcControllerButton::back)) {
            pending[index].flags |= preview_input_cancel;
        }
    }
    return PreviewStatus::ok;
}

float PreviewCameraState::view_pitch() const noexcept
{
    return std::clamp(pitch + zoom_pitch_offset(view_distance()), pc_camera_min_pitch, pc_camera_max_pitch);
}

PreviewStatus step_pc_follow_cameras(
    std::span<PreviewCameraState> cameras,
    std::span<const PreviewInputSample> samples,
    std::span<const double> dt_seconds) noexcept
{
    if (cameras.size() != samples.size() || cameras.size() != dt_seconds.size()) {
        return PreviewStatus::invalid_input;
    }
    for (size_t i = 0; i < cameras.size(); ++i) {
        const auto& cam = cameras[i];
        const auto& sample = samples[i];
        const double dt_raw = dt_seconds[i];
        if (!std::isfinite(cam.focus.x) || !std::isfinite(cam.focus.y) || !std::isfinite(cam.focus.z)
            || !std::isfinite(cam.yaw) || !std::isfinite(cam.pitch) || !std::isfinite(cam.distance)
            || !std::isfinite(dt_raw) || dt_raw < 0.0
            || !std::isfinite(cam.orbit_distance) || cam.orbit_distance < 0.0f || !finite(cam.pan_offset)
            || !normalized_axis(sample.pan_axis.x) || !normalized_axis(sample.pan_axis.y)
            || !finite(sample.look_axis)
            || !std::isfinite(sample.zoom_axis)
            || !std::isfinite(sample.zoom_delta)) {
            return PreviewStatus::invalid_input;
        }
    }
    for (size_t i = 0; i < cameras.size(); ++i) {
        auto& cam = cameras[i];
        const auto& sample = samples[i];
        const float dt = static_cast<float>(std::min(dt_seconds[i], pc_camera_max_dt_seconds));
        cam.yaw += sample.look_axis.x * pc_camera_look_radians_per_second * dt;
        const float previous_distance = std::clamp(cam.view_distance(), pc_camera_min_distance, pc_camera_max_distance);
        cam.distance = std::clamp(
            cam.distance
                - sample.zoom_axis * pc_camera_zoom_units_per_second * dt
                - sample.zoom_delta * pc_camera_zoom_units_per_wheel_step,
            pc_camera_min_distance, pc_camera_max_distance);
        cam.orbit_distance = cam.distance;
        if (previous_distance != cam.distance) {
            constexpr float zoom_time_seconds = 0.08f;
            const float remaining = (previous_distance - cam.distance) * std::exp(-dt / zoom_time_seconds);
            if (std::abs(remaining) >= 0.001f) { cam.orbit_distance += remaining; }
        }
        if (sample.look_axis.y != 0.0f && dt > 0.0f) {
            const float zoom_offset = zoom_pitch_offset(cam.view_distance());
            const float current = std::clamp(cam.pitch + zoom_offset, pc_camera_min_pitch, pc_camera_max_pitch);
            cam.pitch = std::clamp(current + sample.look_axis.y * pc_camera_look_radians_per_second * dt,
                            pc_camera_min_pitch, pc_camera_max_pitch)
                - zoom_offset;
        }
        cam.recenter_camera = sample.recenter_camera;
        if (cam.recenter_camera) {
            cam.pan_offset = {};
        } else if (sample.pan_axis != glm::vec2{0.0f}) {
            cam.pan_offset += project_camera_relative_move(sample.pan_axis, cam.yaw)
                * (0.8f * cam.orbit_distance * dt);
            constexpr float max_pan_metres = 15.0f;
            const float length = glm::length(cam.pan_offset);
            if (length > max_pan_metres) {
                cam.pan_offset *= max_pan_metres / length;
            }
        }
    }
    return PreviewStatus::ok;
}

PreviewStatus step_pc_follow_camera(
    PreviewCameraState& camera,
    const PreviewInputSample& sample,
    double dt_seconds) noexcept
{
    return step_pc_follow_cameras(
        std::span{&camera, 1}, std::span{&sample, 1}, std::span{&dt_seconds, 1});
}

PreviewStatus project_camera_relative_moves(
    std::span<const glm::vec2> stick_axes,
    std::span<const float> camera_yaws,
    std::span<glm::vec2> out_world_axes) noexcept
{
    if (stick_axes.size() != camera_yaws.size() || stick_axes.size() != out_world_axes.size()) {
        std::fill(out_world_axes.begin(), out_world_axes.end(), glm::vec2{0.0f});
        return PreviewStatus::invalid_input;
    }
    for (size_t i = 0; i < stick_axes.size(); ++i) {
        const glm::vec2 stick = stick_axes[i];
        const float yaw = camera_yaws[i];
        if (!finite(stick) || !std::isfinite(yaw)) {
            out_world_axes[i] = glm::vec2{0.0f};
            continue;
        }
        const float len_sq = stick.x * stick.x + stick.y * stick.y;
        if (len_sq <= 1.0e-10f) {
            out_world_axes[i] = glm::vec2{0.0f};
            continue;
        }
        const float len = std::sqrt(len_sq);
        const glm::vec2 clamped = len > 1.0f ? (stick / len) : stick;
        const float c = std::cos(yaw);
        const float s = std::sin(yaw);
        // Camera planar forward = (cos(yaw), sin(yaw)); planar right = (sin(yaw), -cos(yaw)).
        out_world_axes[i] = glm::vec2{
            c * clamped.y + s * clamped.x,
            s * clamped.y - c * clamped.x,
        };
    }
    return PreviewStatus::ok;
}

glm::vec2 project_camera_relative_move(
    glm::vec2 stick_axis, float camera_yaw) noexcept
{
    glm::vec2 out{0.0f};
    (void)project_camera_relative_moves(
        std::span{&stick_axis, 1}, std::span{&camera_yaw, 1}, std::span{&out, 1});
    return out;
}

} // namespace nw::toolset
