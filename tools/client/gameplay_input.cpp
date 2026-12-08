#include "gameplay_input.hpp"

#include <SDL3/SDL.h>

#include <cmath>

namespace nw::toolset {

PreviewStatus acquire_gameplay_frame_sample(
    RuntimeInputState& input,
    double frame_seconds,
    PcSourceEligibility eligibility,
    PreviewInputSample& out_sample) noexcept
{
    out_sample = {};
    PcDeviceSample physical{};
    const PreviewStatus acquire_status = acquire_pc_device_sample(
        input, frame_seconds, eligibility, physical);
    if (acquire_status != PreviewStatus::ok) {
        return acquire_status;
    }
    return translate_pc_input_samples(
        std::span{&physical, 1}, std::span{&out_sample, 1});
}

PreviewFixedStepStats build_gameplay_tick_batch(
    RuntimeInputState& input,
    PreviewFixedStepState& fixed_step,
    double frame_seconds,
    const PreviewInputSample& frame_sample,
    std::span<PreviewInputSample> out_ticks) noexcept
{
    const PreviewFixedStepStats stats = build_preview_tick_samples(
        fixed_step, frame_seconds, frame_sample, out_ticks);
    if (stats.status == PreviewStatus::ok && stats.tick_count > 0) {
        consume_runtime_input_edges(input);
    }
    return stats;
}

GameplayPointerAction handle_gameplay_pointer_down(
    RuntimeInputState& input,
    ClientPointerOwner& pointer_owner,
    const ClientInputRoute& route,
    uint8_t sdl_button,
    glm::vec2 point,
    glm::vec2& last_point) noexcept
{
    (void)input;
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
        return {};
    }
    if (route.native != ClientNativeRecipient::pc || !route.sources.pointer) {
        return {};
    }
    last_point = point;
    if (sdl_button == SDL_BUTTON_LEFT) {
        return GameplayPointerAction{
            .kind = GameplayPointerActionKind::world_click,
            .cursor = nullptr,
        };
    }
    if (sdl_button == SDL_BUTTON_RIGHT || sdl_button == SDL_BUTTON_MIDDLE) {
        pointer_owner = ClientPointerOwner::pc;
        return GameplayPointerAction{
            .kind = GameplayPointerActionKind::look_drag_begin,
            .cursor = "grabbing",
        };
    }
    return {};
}

GameplayPointerAction handle_gameplay_pointer_motion(
    RuntimeInputState& input,
    ClientPointerOwner& pointer_owner,
    const ClientInputRoute& route,
    glm::vec2 point,
    glm::vec2& last_point) noexcept
{
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
        if (pointer_owner == ClientPointerOwner::pc) {
            pointer_owner = ClientPointerOwner::none;
            discard_runtime_pointer_input(input);
            return GameplayPointerAction{
                .kind = GameplayPointerActionKind::drag_cancelled,
                .cursor = "arrow",
            };
        }
        return {};
    }
    if (pointer_owner == ClientPointerOwner::pc) {
        const float dx = point.x - last_point.x;
        const float dy = point.y - last_point.y;
        last_point = point;
        if (route.native == ClientNativeRecipient::pc && route.sources.pointer) {
            input.mouse_look_pixels.x += dx;
            input.mouse_look_pixels.y += dy;
            return GameplayPointerAction{
                .kind = GameplayPointerActionKind::look_drag_update,
                .cursor = "grabbing",
            };
        }
        pointer_owner = ClientPointerOwner::none;
        discard_runtime_pointer_input(input);
        return GameplayPointerAction{
            .kind = GameplayPointerActionKind::drag_cancelled,
            .cursor = "arrow",
        };
    }
    if (route.native == ClientNativeRecipient::pc && route.sources.pointer) {
        return GameplayPointerAction{
            .kind = GameplayPointerActionKind::hover_viewport,
            .cursor = "arrow",
        };
    }
    return {};
}

GameplayPointerAction handle_gameplay_pointer_up(
    RuntimeInputState& input,
    ClientPointerOwner& pointer_owner,
    uint8_t sdl_button) noexcept
{
    (void)input;
    if (pointer_owner != ClientPointerOwner::pc) {
        return {};
    }
    if (sdl_button == SDL_BUTTON_RIGHT || sdl_button == SDL_BUTTON_MIDDLE
        || sdl_button == SDL_BUTTON_LEFT) {
        pointer_owner = ClientPointerOwner::none;
        return GameplayPointerAction{
            .kind = GameplayPointerActionKind::look_drag_end,
            .cursor = "arrow",
        };
    }
    return {};
}

GameplayPointerAction handle_gameplay_pointer_wheel(
    RuntimeInputState& input,
    const ClientInputRoute& route,
    float wheel_y) noexcept
{
    if (!std::isfinite(wheel_y) || wheel_y == 0.0f) {
        return {};
    }
    if (route.native != ClientNativeRecipient::pc || !route.sources.pointer) {
        return {};
    }
    input.wheel_zoom += wheel_y;
    return GameplayPointerAction{
        .kind = GameplayPointerActionKind::wheel_zoom,
        .cursor = nullptr,
    };
}

GameplayGamepadAction handle_gameplay_gamepad_event(
    RuntimeInputState& input,
    const SDL_Event& event,
    const ClientInputRoute& route)
{
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        return open_runtime_gamepad(input, event.gdevice.which)
            ? GameplayGamepadAction::opened
            : GameplayGamepadAction::none;
    case SDL_EVENT_GAMEPAD_REMOVED:
        return close_runtime_controller(input, event.gdevice.which)
            ? GameplayGamepadAction::disconnected
            : GameplayGamepadAction::none;
    case SDL_EVENT_JOYSTICK_ADDED:
        return open_runtime_joystick(input, event.jdevice.which)
            ? GameplayGamepadAction::opened
            : GameplayGamepadAction::none;
    case SDL_EVENT_JOYSTICK_REMOVED:
        return close_runtime_controller(input, event.jdevice.which)
            ? GameplayGamepadAction::disconnected
            : GameplayGamepadAction::none;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
        return apply_runtime_pc_controller_button(input, event, route) == PreviewStatus::ok
            ? GameplayGamepadAction::button_applied
            : GameplayGamepadAction::none;
    default:
        return GameplayGamepadAction::none;
    }
}

bool handle_gameplay_touch_event(
    RuntimeInputState& input,
    const SDL_Event& event,
    const ClientInputRoute& route) noexcept
{
    if (event.type != SDL_EVENT_FINGER_DOWN
        && event.type != SDL_EVENT_FINGER_MOTION
        && event.type != SDL_EVENT_FINGER_UP
        && event.type != SDL_EVENT_FINGER_CANCELED) {
        return false;
    }
    if (route.native != ClientNativeRecipient::pc || !route.sources.touch) {
        discard_runtime_touch_input(input);
        return false;
    }
    const float x = event.tfinger.x;
    const float y = event.tfinger.y;
    if (!std::isfinite(x) || !std::isfinite(y) || x < 0.0f || x > 1.0f || y < 0.0f || y > 1.0f) {
        discard_runtime_touch_input(input);
        return false;
    }
    if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
        discard_runtime_touch_input(input);
        return true;
    }
    input.touch_active = true;
    return true;
}

} // namespace nw::toolset
