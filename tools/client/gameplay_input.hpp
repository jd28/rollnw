#pragma once

#include "client_input_routes.hpp"
#include "runtime_input.hpp"

#include <glm/vec2.hpp>

#include <cstdint>
#include <span>

union SDL_Event;

namespace nw::toolset {

// Explicit, isolated gameplay/preview input path shared identically across
// toolset Play Preview, Live Gameplay, and Live DM modes.
//
// Invariant: Zero editor/toolset input state enters this module, and no mode
// flag differentiates preview, player, or DM movement/look/zoom/controller/touch
// handling. All three modes execute this exact same pipeline whenever
// ClientInputMap::pc is active.

enum class GameplayPointerActionKind : uint8_t {
    none = 0,
    world_click,      // Eligible LMB click on the gameplay viewport.
    look_drag_begin,  // Eligible RMB/MMB press began a PC camera look drag.
    look_drag_update, // Active PC look drag accumulated mouse_look_pixels.
    look_drag_end,    // Active PC look drag released cleanly.
    drag_cancelled,   // Active PC look drag lost route eligibility and was discarded.
    wheel_zoom,       // Eligible wheel delta accumulated into wheel_zoom.
    hover_viewport,   // Uncaptured motion over the gameplay viewport (reset cursor to arrow).
};

struct GameplayPointerAction {
    GameplayPointerActionKind kind = GameplayPointerActionKind::none;
    const char* cursor = nullptr; // Non-null when caller should update cursor.
};

enum class GameplayGamepadAction : uint8_t {
    none = 0,
    opened,
    disconnected,
    button_applied,
};

// Samples held keyboard (WASD/QE/Arrows), gamepad (sticks/triggers/shoulders),
// mouse (accumulated look pixels & wheel zoom), and touch (accumulated move/look/pinch)
// into a single PreviewInputSample without consuming per-frame edge accumulators.
// Callers pass the translated sample into build_gameplay_tick_samples and consume
// edges only when at least one fixed tick is emitted.
[[nodiscard]] PreviewStatus acquire_gameplay_frame_sample(
    RuntimeInputState& input,
    double frame_seconds,
    PcSourceEligibility eligibility,
    PreviewInputSample& out_sample) noexcept;

// Builds fixed 60 Hz gameplay ticks from a translated frame sample and consumes
// per-frame edge/delta accumulators when at least one tick is produced.
[[nodiscard]] PreviewFixedStepStats build_gameplay_tick_batch(
    RuntimeInputState& input,
    PreviewFixedStepState& fixed_step,
    double frame_seconds,
    const PreviewInputSample& frame_sample,
    std::span<PreviewInputSample> out_ticks) noexcept;

// Explicit gameplay pointer down handler (LMB world click, RMB/MMB look drag).
[[nodiscard]] GameplayPointerAction handle_gameplay_pointer_down(
    RuntimeInputState& input,
    ClientPointerOwner& pointer_owner,
    const ClientInputRoute& route,
    uint8_t sdl_button,
    glm::vec2 point,
    glm::vec2& last_point) noexcept;

// Explicit gameplay pointer motion handler (active PC look drag or uncaptured hover).
[[nodiscard]] GameplayPointerAction handle_gameplay_pointer_motion(
    RuntimeInputState& input,
    ClientPointerOwner& pointer_owner,
    const ClientInputRoute& route,
    glm::vec2 point,
    glm::vec2& last_point) noexcept;

// Explicit gameplay pointer up handler (ends active PC look drag cleanly).
[[nodiscard]] GameplayPointerAction handle_gameplay_pointer_up(
    RuntimeInputState& input,
    ClientPointerOwner& pointer_owner,
    uint8_t sdl_button) noexcept;

// Explicit gameplay wheel handler (accumulates zoom delta on eligible PC route).
[[nodiscard]] GameplayPointerAction handle_gameplay_pointer_wheel(
    RuntimeInputState& input,
    const ClientInputRoute& route,
    float wheel_y) noexcept;

// Explicit gameplay gamepad event handler (hotplug + button edges).
[[nodiscard]] GameplayGamepadAction handle_gameplay_gamepad_event(
    RuntimeInputState& input,
    const SDL_Event& event,
    const ClientInputRoute& route);

// Explicit gameplay touch event boundary (validates normalized [0,1] coords and
// gates strictly on route.sources.touch so future touch controls plug directly
// into RuntimeInputState without touching editor/application dispatch).
[[nodiscard]] bool handle_gameplay_touch_event(
    RuntimeInputState& input,
    const SDL_Event& event,
    const ClientInputRoute& route) noexcept;

} // namespace nw::toolset
