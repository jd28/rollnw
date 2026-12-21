#include "runtime_input.hpp"
#include "client_input_routes.hpp"

#include <SDL3/SDL.h>
#include <nw/log.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace nw::toolset {
namespace {

constexpr int k_max_inspected_joystick_axes = 16;

float normalize_signed_axis(Sint16 value) noexcept
{
    return value < 0 ? static_cast<float>(value) / 32768.0f
                     : static_cast<float>(value) / 32767.0f;
}

float normalized_gamepad_axis(SDL_Gamepad* gamepad, SDL_GamepadAxis axis) noexcept
{
    return normalize_signed_axis(SDL_GetGamepadAxis(gamepad, axis));
}

float normalized_joystick_stick_axis(SDL_Joystick* joystick, int8_t axis) noexcept
{
    if (!joystick || axis < 0) { return 0.0f; }
    return normalize_signed_axis(SDL_GetJoystickAxis(joystick, axis));
}

float normalized_joystick_trigger_axis(SDL_Joystick* joystick, int8_t axis) noexcept
{
    if (!joystick || axis < 0) { return 0.0f; }
    const float signed_val = normalize_signed_axis(SDL_GetJoystickAxis(joystick, axis));
    return std::clamp((signed_val + 1.0f) * 0.5f, 0.0f, 1.0f);
}

RuntimeControllerSlot* find_controller_slot(RuntimeInputState& input, uint32_t id) noexcept
{
    const size_t count = std::min<size_t>(input.controller_count, input.controllers.size());
    for (size_t i = 0; i < count; ++i) {
        if (input.controllers[i].instance_id == id) {
            return &input.controllers[i];
        }
    }
    return nullptr;
}

float vec2_len_sq(glm::vec2 v) noexcept
{
    return v.x * v.x + v.y * v.y;
}

} // namespace

RawJoystickAxisLayout classify_raw_joystick_axes(
    std::span<const int16_t> initial_axis_values) noexcept
{
    RawJoystickAxisLayout layout{};
    if (initial_axis_values.size() < 2) {
        return layout;
    }

    const size_t count = std::min<size_t>(initial_axis_values.size(), k_max_inspected_joystick_axes);
    std::array<int8_t, k_max_inspected_joystick_axes> centered{};
    size_t centered_count = 0;
    std::array<int8_t, k_max_inspected_joystick_axes> triggers{};
    size_t trigger_count = 0;

    for (size_t i = 0; i < count; ++i) {
        const int32_t initial = initial_axis_values[i];
        if (initial < -16384) {
            triggers[trigger_count++] = static_cast<int8_t>(i);
        } else if (std::abs(initial) < 8192) {
            centered[centered_count++] = static_cast<int8_t>(i);
        }
    }

    if (centered_count >= 2) {
        layout.left_x = centered[0];
        layout.left_y = centered[1];
        if (centered_count >= 4) {
            layout.right_x = centered[2];
            layout.right_y = centered[3];
        }
    } else {
        layout.left_x = 0;
        layout.left_y = 1;
        if (count >= 4) {
            layout.right_x = 2;
            layout.right_y = 3;
        }
    }

    if (trigger_count >= 1) {
        layout.left_trigger = triggers[0];
    }
    if (trigger_count >= 2) {
        layout.right_trigger = triggers[1];
    }

    return layout;
}

void RuntimeGamepadDeleter::operator()(SDL_Gamepad* gamepad) const noexcept
{
    SDL_CloseGamepad(gamepad);
}

void RuntimeJoystickDeleter::operator()(SDL_Joystick* joystick) const noexcept
{
    SDL_CloseJoystick(joystick);
}

bool has_runtime_controller(const RuntimeInputState& input) noexcept
{
    const size_t count = std::min<size_t>(input.controller_count, input.controllers.size());
    for (size_t i = 0; i < count; ++i) {
        if (input.controllers[i].active()) {
            return true;
        }
    }
    return false;
}

bool open_runtime_gamepad(RuntimeInputState& input, uint32_t id)
{
    if (id == 0) { return false; }
    if (auto* existing = find_controller_slot(input, id)) {
        if (existing->gamepad) { return false; }
        std::unique_ptr<SDL_Gamepad, RuntimeGamepadDeleter> gp{SDL_OpenGamepad(id)};
        if (!gp) {
            LOG_F(WARNING, "Gameplay input: failed to upgrade joystick {} to gamepad: {}", id, SDL_GetError());
            return false;
        }
        existing->joystick.reset();
        existing->joystick_axes = {};
        existing->gamepad = std::move(gp);
        const char* name = SDL_GetGamepadName(existing->gamepad.get());
        LOG_F(INFO, "Gameplay input: opened gamepad id={} '{}'", id, name ? name : "unknown");
        return true;
    }

    if (input.controller_count >= k_max_runtime_controllers) {
        LOG_F(WARNING, "Gameplay input: controller limit ({}) reached, ignoring gamepad id={}",
            k_max_runtime_controllers, id);
        return false;
    }

    std::unique_ptr<SDL_Gamepad, RuntimeGamepadDeleter> gp{SDL_OpenGamepad(id)};
    if (!gp) {
        LOG_F(WARNING, "Gameplay input: failed to open gamepad id={}: {}", id, SDL_GetError());
        return false;
    }

    const char* name = SDL_GetGamepadName(gp.get());
    auto& slot = input.controllers[input.controller_count++];
    slot = {};
    slot.instance_id = id;
    slot.gamepad = std::move(gp);
    LOG_F(INFO, "Gameplay input: opened gamepad id={} '{}'", id, name ? name : "unknown");
    return true;
}

bool open_runtime_joystick(RuntimeInputState& input, uint32_t id)
{
    if (id == 0) { return false; }
    if (SDL_IsGamepad(id)) {
        return open_runtime_gamepad(input, id);
    }
    if (find_controller_slot(input, id)) {
        return false;
    }
    if (input.controller_count >= k_max_runtime_controllers) {
        LOG_F(WARNING, "Gameplay input: controller limit ({}) reached, ignoring joystick id={}",
            k_max_runtime_controllers, id);
        return false;
    }

    std::unique_ptr<SDL_Joystick, RuntimeJoystickDeleter> joy{SDL_OpenJoystick(id)};
    if (!joy) {
        LOG_F(WARNING, "Gameplay input: failed to open joystick id={}: {}", id, SDL_GetError());
        return false;
    }

    const int num_axes = SDL_GetNumJoystickAxes(joy.get());
    const int num_buttons = SDL_GetNumJoystickButtons(joy.get());
    const char* name = SDL_GetJoystickName(joy.get());
    if (num_axes < 2) {
        LOG_F(INFO, "Gameplay input: skipping non-stick joystick id={} '{}' (axes={})",
            id, name ? name : "unknown", num_axes);
        return false;
    }

    const size_t inspect_count = static_cast<size_t>(std::min(num_axes, k_max_inspected_joystick_axes));
    std::array<int16_t, k_max_inspected_joystick_axes> initial_axes{};
    for (size_t a = 0; a < inspect_count; ++a) {
        Sint16 state = 0;
        if (SDL_GetJoystickAxisInitialState(joy.get(), static_cast<int>(a), &state)) {
            initial_axes[a] = state;
        }
    }
    const RawJoystickAxisLayout layout = classify_raw_joystick_axes(
        std::span<const int16_t>{initial_axes.data(), inspect_count});

    auto& slot = input.controllers[input.controller_count++];
    slot = {};
    slot.instance_id = id;
    slot.joystick = std::move(joy);
    slot.joystick_axes = layout;
    LOG_F(INFO,
        "Gameplay input: opened raw joystick id={} '{}' (axes={}, buttons={}, LS={}/{}, RS={}/{}, T={}/{})",
        id, name ? name : "unknown", num_axes, num_buttons,
        layout.left_x, layout.left_y, layout.right_x, layout.right_y,
        layout.left_trigger, layout.right_trigger);
    return true;
}

void open_initial_runtime_controllers(RuntimeInputState& input)
{
    SDL_UpdateJoysticks();
    SDL_UpdateGamepads();

    int joystick_count = 0;
    if (SDL_JoystickID* joysticks = SDL_GetJoysticks(&joystick_count)) {
        for (int i = 0; i < joystick_count; ++i) {
            (void)open_runtime_joystick(input, joysticks[i]);
        }
        SDL_free(joysticks);
    }

    int gamepad_count = 0;
    if (SDL_JoystickID* gamepads = SDL_GetGamepads(&gamepad_count)) {
        for (int i = 0; i < gamepad_count; ++i) {
            (void)open_runtime_gamepad(input, gamepads[i]);
        }
        SDL_free(gamepads);
    }
}

bool close_runtime_controller(RuntimeInputState& input, uint32_t id) noexcept
{
    if (id == 0) { return false; }
    const size_t count = std::min<size_t>(input.controller_count, input.controllers.size());
    for (size_t i = 0; i < count; ++i) {
        if (input.controllers[i].instance_id == id) {
            input.controllers[i].gamepad.reset();
            input.controllers[i].joystick.reset();
            const size_t last = count - 1;
            if (i != last) {
                input.controllers[i] = std::move(input.controllers[last]);
            }
            input.controllers[last] = {};
            input.controller_count = static_cast<uint32_t>(last);
            return true;
        }
    }
    return false;
}

void close_runtime_gamepad(RuntimeInputState& input) noexcept
{
    for (auto& slot : input.controllers) {
        slot.gamepad.reset();
        slot.joystick.reset();
        slot.instance_id = 0;
        slot.joystick_axes = {};
    }
    input.controller_count = 0;
}

void reset_runtime_pending_input(RuntimeInputState& input) noexcept
{
    input.pending = {};
    input.mouse_look_pixels = {};
    input.mouse_sample_seconds = 0.0;
    input.wheel_zoom = 0.0f;
    input.touch_move_axis = {};
    input.touch_look_pixels = {};
    input.touch_pinch_zoom = 0.0f;
    input.touch_active = false;
}

void discard_runtime_pointer_input(RuntimeInputState& input) noexcept
{
    clear_preview_pointer_action(input.pending);
    input.mouse_look_pixels = {};
    input.mouse_sample_seconds = 0.0;
    input.wheel_zoom = 0.0f;
}

void discard_runtime_touch_input(RuntimeInputState& input) noexcept
{
    input.touch_move_axis = {};
    input.touch_look_pixels = {};
    input.touch_pinch_zoom = 0.0f;
    input.touch_active = false;
}

void consume_runtime_input_edges(RuntimeInputState& input) noexcept
{
    clear_preview_pointer_action(input.pending);
    input.pending.flags &= ~preview_input_cancel;
    input.mouse_look_pixels = {};
    input.mouse_sample_seconds = 0.0;
    input.wheel_zoom = 0.0f;
    input.touch_look_pixels = {};
    input.touch_pinch_zoom = 0.0f;
}

PreviewStatus apply_runtime_pc_controller_button(RuntimeInputState& input,
    const SDL_Event& event, const ClientInputRoute& route) noexcept
{
    PcControllerButton button = PcControllerButton::other;
    bool down = false;
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        down = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) {
            button = PcControllerButton::east;
        } else if (event.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
            button = PcControllerButton::back;
        }
    } else if (event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN || event.type == SDL_EVENT_JOYSTICK_BUTTON_UP) {
        // Avoid duplicating button presses for devices already owned as SDL_Gamepad.
        if (const auto* slot = find_controller_slot(input, event.jbutton.which);
            slot && slot->is_gamepad()) {
            return PreviewStatus::ok;
        }
        down = event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN;
        if (event.jbutton.button == 1) {
            button = PcControllerButton::east;
        } else if (event.jbutton.button == 6 || event.jbutton.button == 8) {
            button = PcControllerButton::back;
        }
    } else {
        return PreviewStatus::invalid_input;
    }

    const std::array edges{PcControllerButtonEdge{
        .button = button,
        .down = down,
        .enabled = route.native == ClientNativeRecipient::pc && route.sources.controller}};
    return apply_pc_controller_button_edges(edges, {&input.pending, 1});
}

PreviewStatus acquire_pc_device_sample(RuntimeInputState& input, double frame_seconds,
    PcSourceEligibility eligibility, PcDeviceSample& sample) noexcept
{
    sample = {};
    if (!std::isfinite(frame_seconds)) { return PreviewStatus::invalid_input; }
    if (!eligibility.pointer) {
        discard_runtime_pointer_input(input);
    }
    if (!eligibility.touch) {
        discard_runtime_touch_input(input);
    }
    if (eligibility.pointer || (input.touch_active && eligibility.touch)) {
        input.mouse_sample_seconds += std::max(0.0, frame_seconds);
    }
    if (!eligibility.controller) { input.pending.flags &= ~preview_input_cancel; }
    sample.pending = input.pending;
    sample.mouse_look_pixels = input.mouse_look_pixels;
    sample.mouse_sample_seconds = input.mouse_sample_seconds;
    sample.wheel_zoom = input.wheel_zoom;
    sample.touch_move_axis = input.touch_move_axis;
    sample.touch_look_pixels = input.touch_look_pixels;
    sample.touch_pinch_zoom = input.touch_pinch_zoom;
    sample.touch_active = input.touch_active;
    sample.camera_controls = input.camera_controls;
    sample.eligibility = eligibility;
    // This list describes physical acquisition only; bindings live in pc_input.
    constexpr std::array scancodes{SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_Q,
        SDL_SCANCODE_E, SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_LEFT,
        SDL_SCANCODE_RIGHT, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN,
        SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_HOME, SDL_SCANCODE_TAB};
    static_assert(scancodes.size() == static_cast<size_t>(PcKey::count));
    int key_count = 0;
    const bool* keys = SDL_GetKeyboardState(&key_count);
    if (keys) {
        for (size_t index = 0; index < scancodes.size(); ++index) {
            if (scancodes[index] < key_count) { sample.keys[index] = keys[scancodes[index]]; }
        }
    }

    const size_t count = std::min<size_t>(input.controller_count, input.controllers.size());
    float best_left_sq = 0.0f;
    float best_right_sq = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        const auto& slot = input.controllers[i];
        glm::vec2 ls{0.0f};
        glm::vec2 rs{0.0f};
        float lt = 0.0f;
        float rt = 0.0f;
        bool lb = false;
        bool rb = false;
        bool l3 = false;

        if (auto* gamepad = slot.gamepad.get()) {
            if (!SDL_GamepadConnected(gamepad)) { continue; }
            sample.controller_connected = true;
            ls = {normalized_gamepad_axis(gamepad, SDL_GAMEPAD_AXIS_LEFTX),
                normalized_gamepad_axis(gamepad, SDL_GAMEPAD_AXIS_LEFTY)};
            rs = {normalized_gamepad_axis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX),
                normalized_gamepad_axis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY)};
            lt = std::clamp(normalized_gamepad_axis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), 0.0f, 1.0f);
            rt = std::clamp(normalized_gamepad_axis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), 0.0f, 1.0f);
            lb = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
            rb = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
            l3 = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_LEFT_STICK);
        } else if (auto* joystick = slot.joystick.get()) {
            if (!SDL_JoystickConnected(joystick)) { continue; }
            sample.controller_connected = true;
            ls = {normalized_joystick_stick_axis(joystick, slot.joystick_axes.left_x),
                normalized_joystick_stick_axis(joystick, slot.joystick_axes.left_y)};
            rs = {normalized_joystick_stick_axis(joystick, slot.joystick_axes.right_x),
                normalized_joystick_stick_axis(joystick, slot.joystick_axes.right_y)};
            lt = normalized_joystick_trigger_axis(joystick, slot.joystick_axes.left_trigger);
            rt = normalized_joystick_trigger_axis(joystick, slot.joystick_axes.right_trigger);
            const int num_buttons = SDL_GetNumJoystickButtons(joystick);
            if (num_buttons > 5) {
                lb = SDL_GetJoystickButton(joystick, 4);
                rb = SDL_GetJoystickButton(joystick, 5);
            }
            if (num_buttons > 9) {
                l3 = SDL_GetJoystickButton(joystick, 9);
            }
        } else {
            continue;
        }

        const float ls_sq = vec2_len_sq(ls);
        if (ls_sq > best_left_sq) {
            best_left_sq = ls_sq;
            sample.left_stick = ls;
        }
        const float rs_sq = vec2_len_sq(rs);
        if (rs_sq > best_right_sq) {
            best_right_sq = rs_sq;
            sample.right_stick = rs;
        }
        sample.left_trigger = std::max(sample.left_trigger, lt);
        sample.right_trigger = std::max(sample.right_trigger, rt);
        sample.left_shoulder = sample.left_shoulder || lb;
        sample.right_shoulder = sample.right_shoulder || rb;
        sample.left_stick_click = sample.left_stick_click || l3;
    }

    return PreviewStatus::ok;
}

} // namespace nw::toolset
