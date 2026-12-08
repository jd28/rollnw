#pragma once

#include "pc_input.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

struct SDL_Gamepad;
struct SDL_Joystick;
union SDL_Event;
class ClientRenderer;
struct ClientViewportRect;
struct ClientViewportRay;
struct ClientAreaDoorHit;

namespace nw::toolset {

struct ClientInputRoute;

inline constexpr size_t k_max_runtime_controllers = 8;

struct RawJoystickAxisLayout {
    int8_t left_x = -1;
    int8_t left_y = -1;
    int8_t right_x = -1;
    int8_t right_y = -1;
    int8_t left_trigger = -1;
    int8_t right_trigger = -1;
};

// Pure axis-layout classifier for unmapped SDL_Joystick devices.
// Axes resting near -32768 (< -16384) classify as triggers; centered axes
// (|initial| < 8192) map in pairs to left_stick and right_stick. Fewer than
// two axes returns all -1 (not a usable directional stick).
[[nodiscard]] RawJoystickAxisLayout classify_raw_joystick_axes(
    std::span<const int16_t> initial_axis_values) noexcept;

struct RuntimeGamepadDeleter {
    void operator()(SDL_Gamepad* gamepad) const noexcept;
};

struct RuntimeJoystickDeleter {
    void operator()(SDL_Joystick* joystick) const noexcept;
};

struct RuntimeControllerSlot {
    uint32_t instance_id = 0;
    std::unique_ptr<SDL_Gamepad, RuntimeGamepadDeleter> gamepad;
    std::unique_ptr<SDL_Joystick, RuntimeJoystickDeleter> joystick;
    RawJoystickAxisLayout joystick_axes{};

    [[nodiscard]] bool active() const noexcept { return gamepad != nullptr || joystick != nullptr; }
    [[nodiscard]] bool is_gamepad() const noexcept { return gamepad != nullptr; }
};

// Acquired gamepads/joysticks and pending input accumulators for the displayed
// PC. Stable until map/PC transition; all controllers must close before SDL_Quit.
struct RuntimeInputState {
    std::array<RuntimeControllerSlot, k_max_runtime_controllers> controllers{};
    uint32_t controller_count = 0;
    PreviewInputSample pending;
    glm::vec2 mouse_look_pixels{0.0f};
    double mouse_sample_seconds = 0.0;
    float wheel_zoom = 0.0f;
    glm::vec2 touch_move_axis{0.0f};
    glm::vec2 touch_look_pixels{0.0f};
    float touch_pinch_zoom = 0.0f;
    bool touch_active = false;
    PcCameraControlSettings camera_controls{};
};

[[nodiscard]] bool has_runtime_controller(const RuntimeInputState& input) noexcept;
bool open_runtime_gamepad(RuntimeInputState& input, uint32_t id);
bool open_runtime_joystick(RuntimeInputState& input, uint32_t id);
void open_initial_runtime_controllers(RuntimeInputState& input);
bool close_runtime_controller(RuntimeInputState& input, uint32_t id) noexcept;
void close_runtime_gamepad(RuntimeInputState& input) noexcept;
void reset_runtime_pending_input(RuntimeInputState& input) noexcept;
void discard_runtime_pointer_input(RuntimeInputState& input) noexcept;
void discard_runtime_touch_input(RuntimeInputState& input) noexcept;
void consume_runtime_input_edges(RuntimeInputState& input) noexcept;
// One current SDL edge/pending consumer is a singleton over the shared PC batch.
// Wrong event category rejects unchanged; unbound SDL button values normalize
// to other. No role/session teardown binding or retained event payload.
PreviewStatus apply_runtime_pc_controller_button(RuntimeInputState& input,
    const SDL_Event& event, const ClientInputRoute& route) noexcept;

// SDL acquisition is a true singleton. Negative elapsed contribution is zero;
// nonfinite time rejects. Claimed pending sources are discarded before capture.
// The result is borrowed only for the following pure count-one translation.
PreviewStatus acquire_pc_device_sample(RuntimeInputState& input, double frame_seconds,
    PcSourceEligibility eligibility, PcDeviceSample& sample) noexcept;

// Call-scoped renderer results, not actor/session authority. Missing/invalid
// rays and hits are unavailable. Dense door indices belong to the supplied
// current door span. Rml/SDL pointers never enter the pure translator.
std::optional<ClientViewportRay> acquire_runtime_viewport_ray(ClientRenderer& renderer,
    glm::vec2 point, ClientViewportRect viewport);
std::optional<ClientAreaDoorHit> acquire_runtime_door_hit(ClientRenderer& renderer,
    glm::vec2 point, ClientViewportRect viewport, std::span<const ObjectHandle> doors);

} // namespace nw::toolset
