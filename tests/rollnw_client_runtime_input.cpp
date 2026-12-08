#include "gameplay_input.hpp"
#include "runtime_input.hpp"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#include <array>
#include <limits>

using namespace nw::toolset;

TEST(ClientRuntimeInput, AcquisitionRetainsPendingEdgesUntilTheConsumerEmitsTicks)
{
    RuntimeInputState input;
    input.mouse_look_pixels = {10, -20};
    input.wheel_zoom = 2;
    ASSERT_TRUE(set_preview_click_target(input.pending, {3, 4, 5}));
    input.pending.flags |= preview_input_cancel;
    PcDeviceSample physical;
    ASSERT_EQ(acquire_pc_device_sample(input, 0.001, {}, physical), PreviewStatus::ok);
    EXPECT_FALSE(physical.controller_connected);
    PreviewInputSample sample;
    ASSERT_EQ(translate_pc_input_samples({&physical, 1}, {&sample, 1}), PreviewStatus::ok);
    PreviewFixedStepState fixed;
    std::array<PreviewInputSample, 6> ticks{};
    EXPECT_EQ(build_preview_tick_samples(fixed, 0.001, sample, ticks).tick_count, 0u);
    EXPECT_EQ(input.pending.flags, preview_input_click_target | preview_input_cancel);
    EXPECT_EQ(input.mouse_look_pixels, (glm::vec2{10, -20}));
    EXPECT_EQ(input.wheel_zoom, 2);
    ASSERT_EQ(acquire_pc_device_sample(input, 0.05, {}, physical), PreviewStatus::ok);
    EXPECT_DOUBLE_EQ(physical.mouse_sample_seconds, 0.051);
    ASSERT_EQ(translate_pc_input_samples({&physical, 1}, {&sample, 1}), PreviewStatus::ok);
    ASSERT_EQ(build_preview_tick_samples(fixed, 0.05, sample, ticks).tick_count, 3u);
    consume_runtime_input_edges(input);
    EXPECT_EQ(input.pending.flags, preview_input_none);
    EXPECT_EQ(input.mouse_look_pixels, glm::vec2{});
    EXPECT_DOUBLE_EQ(input.mouse_sample_seconds, 0);
    EXPECT_EQ(input.wheel_zoom, 0);
}

TEST(ClientRuntimeInput, ClaimedPointerAndControllerEdgesAreDiscardedWithoutReplay)
{
    RuntimeInputState input;
    ASSERT_TRUE(set_preview_click_door(input.pending, 2, {0, 0, 0}, {1, 1, 1}));
    input.pending.flags |= preview_input_cancel;
    input.mouse_look_pixels = {10, 20};
    input.mouse_sample_seconds = 0.02;
    input.wheel_zoom = 3;
    PcDeviceSample physical;
    ASSERT_EQ(acquire_pc_device_sample(input, 0.01,
                  {.keyboard = true, .controller = false, .pointer = false}, physical),
        PreviewStatus::ok);
    EXPECT_EQ(input.pending.flags, preview_input_none);
    EXPECT_EQ(input.mouse_look_pixels, glm::vec2{});
    EXPECT_DOUBLE_EQ(input.mouse_sample_seconds, 0);
    EXPECT_EQ(input.wheel_zoom, 0);
    ASSERT_EQ(acquire_pc_device_sample(input, 0.01, {}, physical), PreviewStatus::ok);
    EXPECT_EQ(physical.pending.flags, preview_input_none);
    EXPECT_EQ(physical.mouse_look_pixels, glm::vec2{});
    EXPECT_EQ(physical.wheel_zoom, 0);
}

TEST(ClientRuntimeInput, PickupClickSurvivesZeroTicksAndIsConsumedBeforeTheNextFrame)
{
    RuntimeInputState input;
    const nw::ObjectHandle item{.id = nw::ObjectID{17}, .type = nw::ObjectType::item, .version = 1};
    ASSERT_TRUE(set_preview_item_action(input.pending, {item}));
    PreviewFixedStepState fixed;
    std::array<PreviewInputSample, 6> ticks;
    size_t commands = 0;
    for (const double frame_seconds : {0.001, 0.05, 0.05, 0.001, 0.02}) {
        PcDeviceSample physical;
        ASSERT_EQ(acquire_pc_device_sample(input, frame_seconds,
                      {.keyboard = false, .controller = false, .pointer = true}, physical),
            PreviewStatus::ok);
        PreviewInputSample sample;
        ASSERT_EQ(translate_pc_input_samples({&physical, 1}, {&sample, 1}), PreviewStatus::ok);
        const auto result = build_preview_tick_samples(fixed, frame_seconds, sample, ticks);
        ASSERT_EQ(result.status, PreviewStatus::ok);
        for (size_t i = 0; i < result.tick_count; ++i) {
            commands += (ticks[i].flags & preview_input_item_action) != 0;
        }
        if (result.tick_count != 0) { consume_runtime_input_edges(input); }
    }
    EXPECT_EQ(commands, 1u);
    EXPECT_EQ(input.pending.flags, preview_input_none);
}

TEST(ClientRuntimeInput, NegativeElapsedContributesZeroAndInvalidElapsedRejects)
{
    RuntimeInputState input;
    input.mouse_sample_seconds = 0.02;
    input.wheel_zoom = 2;
    PcDeviceSample physical;
    ASSERT_EQ(acquire_pc_device_sample(input, -0.01, {}, physical), PreviewStatus::ok);
    EXPECT_DOUBLE_EQ(input.mouse_sample_seconds, 0.02);
    EXPECT_DOUBLE_EQ(physical.mouse_sample_seconds, 0.02);
    physical.pending.flags = preview_input_cancel;
    EXPECT_EQ(acquire_pc_device_sample(input, std::numeric_limits<double>::quiet_NaN(), {}, physical), PreviewStatus::invalid_input);
    EXPECT_DOUBLE_EQ(input.mouse_sample_seconds, 0.02);
    EXPECT_EQ(input.wheel_zoom, 2);
    EXPECT_EQ(physical.pending.flags, preview_input_none);
    close_runtime_gamepad(input);
    close_runtime_gamepad(input);
    EXPECT_FALSE(has_runtime_controller(input));
    reset_runtime_pending_input(input);
    EXPECT_DOUBLE_EQ(input.mouse_sample_seconds, 0);
    EXPECT_EQ(input.wheel_zoom, 0);
}

TEST(ClientGameplayInput, IdenticalPipelineAcrossPreviewPlayerAndDmAndIsolatedFromEditor)
{
    const std::array<std::pair<ClientControlRole, bool>, 3> pc_modes{{
        {ClientControlRole::editor, true},  // Toolset Play Preview
        {ClientControlRole::player, false}, // Live Gameplay
        {ClientControlRole::dm, false},     // Live DM
    }};

    std::array<PreviewCameraState, 3> final_cameras{};
    std::array<PreviewInputSample, 3> final_ticks{};

    for (size_t mode_idx = 0; mode_idx < pc_modes.size(); ++mode_idx) {
        const auto [role, editor_preview] = pc_modes[mode_idx];
        const ClientInputMap map = client_input_map(role, editor_preview);
        ASSERT_EQ(map, ClientInputMap::pc);

        RuntimeInputState input;
        ClientPointerOwner pointer_owner = ClientPointerOwner::none;
        glm::vec2 last_point{0.0f, 0.0f};

        const auto resolve_route = [&](ClientInputCategory category, ClientInputEdge edge) {
            ClientInputFacts facts{
                .category = category,
                .edge = edge,
                .map = map,
                .target = ClientInputTarget::world,
                .focus = ClientInputFocus::none,
                .pointer_owner = pointer_owner,
                .world_available = true,
            };
            std::array<ClientInputRoute, 1> routes{};
            EXPECT_TRUE(resolve_client_input_routes({&facts, 1}, routes));
            return routes[0];
        };

        // 1. LMB world click
        const auto lmb = handle_gameplay_pointer_down(input, pointer_owner,
            resolve_route(ClientInputCategory::pointer, ClientInputEdge::down),
            SDL_BUTTON_LEFT, {200.0f, 150.0f}, last_point);
        EXPECT_EQ(lmb.kind, GameplayPointerActionKind::world_click);
        EXPECT_EQ(pointer_owner, ClientPointerOwner::none);

        // 2. RMB look drag -> motion -> release
        const auto rmb_down = handle_gameplay_pointer_down(input, pointer_owner,
            resolve_route(ClientInputCategory::pointer, ClientInputEdge::down),
            SDL_BUTTON_RIGHT, {200.0f, 150.0f}, last_point);
        EXPECT_EQ(rmb_down.kind, GameplayPointerActionKind::look_drag_begin);
        EXPECT_EQ(pointer_owner, ClientPointerOwner::pc);
        EXPECT_STREQ(rmb_down.cursor, "grabbing");

        const auto rmb_move = handle_gameplay_pointer_motion(input, pointer_owner,
            resolve_route(ClientInputCategory::pointer, ClientInputEdge::motion),
            {240.0f, 130.0f}, last_point);
        EXPECT_EQ(rmb_move.kind, GameplayPointerActionKind::look_drag_update);
        EXPECT_FLOAT_EQ(input.mouse_look_pixels.x, 40.0f);
        EXPECT_FLOAT_EQ(input.mouse_look_pixels.y, -20.0f);

        const auto rmb_up = handle_gameplay_pointer_up(input, pointer_owner, SDL_BUTTON_RIGHT);
        EXPECT_EQ(rmb_up.kind, GameplayPointerActionKind::look_drag_end);
        EXPECT_EQ(pointer_owner, ClientPointerOwner::none);
        EXPECT_STREQ(rmb_up.cursor, "arrow");

        // 3. Uncaptured viewport hover resets cursor to arrow
        const auto hover = handle_gameplay_pointer_motion(input, pointer_owner,
            resolve_route(ClientInputCategory::pointer, ClientInputEdge::motion),
            {260.0f, 140.0f}, last_point);
        EXPECT_EQ(hover.kind, GameplayPointerActionKind::hover_viewport);
        EXPECT_STREQ(hover.cursor, "arrow");

        // 4. Wheel zoom
        const auto wheel = handle_gameplay_pointer_wheel(input,
            resolve_route(ClientInputCategory::pointer, ClientInputEdge::wheel), 2.0f);
        EXPECT_EQ(wheel.kind, GameplayPointerActionKind::wheel_zoom);

        // 5. Frame sample -> fixed 60 Hz tick batch -> follow camera step
        const auto held_route = resolve_route(ClientInputCategory::held, ClientInputEdge::none);
        PreviewInputSample frame_sample{};
        ASSERT_EQ(acquire_gameplay_frame_sample(input, 0.05, held_route.sources, frame_sample), PreviewStatus::ok);
        PreviewFixedStepState fixed_step{};
        std::array<PreviewInputSample, pc_max_ticks_per_frame> ticks{};
        const auto batch = build_gameplay_tick_batch(input, fixed_step, 0.05, frame_sample, ticks);
        ASSERT_EQ(batch.status, PreviewStatus::ok);
        ASSERT_EQ(batch.tick_count, 3u);

        PreviewCameraState camera{.focus = {5.0f, 6.0f, 0.0f}, .yaw = 0.25f, .pitch = -0.65f, .distance = 8.0f};
        for (size_t t = 0; t < batch.tick_count; ++t) {
            ASSERT_EQ(step_pc_follow_camera(camera, ticks[t], pc_fixed_step_seconds), PreviewStatus::ok);
        }
        final_cameras[mode_idx] = camera;
        final_ticks[mode_idx] = ticks[0];
    }

    // Preview, Live Player, and Live DM must be bit-for-bit identical.
    for (size_t i = 1; i < pc_modes.size(); ++i) {
        EXPECT_EQ(final_cameras[i].yaw, final_cameras[0].yaw);
        EXPECT_EQ(final_cameras[i].pitch, final_cameras[0].pitch);
        EXPECT_EQ(final_cameras[i].distance, final_cameras[0].distance);
        EXPECT_EQ(final_ticks[i].look_axis, final_ticks[0].look_axis);
        EXPECT_EQ(final_ticks[i].zoom_delta, final_ticks[0].zoom_delta);
    }

    // Editor map route must NEVER be accepted by the gameplay input handlers.
    RuntimeInputState editor_input;
    ClientPointerOwner editor_owner = ClientPointerOwner::none;
    glm::vec2 editor_last{0.0f, 0.0f};
    ClientInputFacts editor_facts{
        .category = ClientInputCategory::pointer,
        .edge = ClientInputEdge::down,
        .map = client_input_map(ClientControlRole::editor, false),
        .target = ClientInputTarget::world,
        .world_available = true,
    };
    std::array<ClientInputRoute, 1> editor_routes{};
    ASSERT_TRUE(resolve_client_input_routes({&editor_facts, 1}, editor_routes));
    ASSERT_EQ(editor_routes[0].native, ClientNativeRecipient::editor);
    EXPECT_EQ(handle_gameplay_pointer_down(editor_input, editor_owner, editor_routes[0],
                  SDL_BUTTON_RIGHT, {10.0f, 20.0f}, editor_last)
                  .kind,
        GameplayPointerActionKind::none);
    EXPECT_EQ(editor_owner, ClientPointerOwner::none);
    EXPECT_EQ(handle_gameplay_pointer_wheel(editor_input, editor_routes[0], 3.0f).kind,
        GameplayPointerActionKind::none);
    EXPECT_FLOAT_EQ(editor_input.wheel_zoom, 0.0f);
}

TEST(ClientRuntimeInput, RawJoystickAxisClassifierHandlesStandardAndTriggerLayouts)
{
    // Fewer than 2 axes is rejected as non-directional.
    const auto empty = classify_raw_joystick_axes({});
    EXPECT_EQ(empty.left_x, -1);
    EXPECT_EQ(empty.left_y, -1);
    const std::array<int16_t, 1> single{0};
    EXPECT_EQ(classify_raw_joystick_axes(single).left_x, -1);

    // 2-axis stick.
    const std::array<int16_t, 2> two_axis{0, 0};
    const auto l2 = classify_raw_joystick_axes(two_axis);
    EXPECT_EQ(l2.left_x, 0);
    EXPECT_EQ(l2.left_y, 1);
    EXPECT_EQ(l2.right_x, -1);
    EXPECT_EQ(l2.right_y, -1);
    EXPECT_EQ(l2.left_trigger, -1);
    EXPECT_EQ(l2.right_trigger, -1);

    // 4-axis dual stick.
    const std::array<int16_t, 4> four_axis{0, 0, 0, 0};
    const auto l4 = classify_raw_joystick_axes(four_axis);
    EXPECT_EQ(l4.left_x, 0);
    EXPECT_EQ(l4.left_y, 1);
    EXPECT_EQ(l4.right_x, 2);
    EXPECT_EQ(l4.right_y, 3);
    EXPECT_EQ(l4.left_trigger, -1);
    EXPECT_EQ(l4.right_trigger, -1);

    // 6-axis Linux xpad/evdev layout (0=LX, 1=LY, 2=LT, 3=RX, 4=RY, 5=RT).
    const std::array<int16_t, 6> xpad_six{0, 0, -32768, 0, 0, -32768};
    const auto lx = classify_raw_joystick_axes(xpad_six);
    EXPECT_EQ(lx.left_x, 0);
    EXPECT_EQ(lx.left_y, 1);
    EXPECT_EQ(lx.right_x, 3);
    EXPECT_EQ(lx.right_y, 4);
    EXPECT_EQ(lx.left_trigger, 2);
    EXPECT_EQ(lx.right_trigger, 5);

    // 6-axis layout with trailing triggers (0/1=LS, 2/3=RS, 4/5=triggers).
    const std::array<int16_t, 6> trailing_six{0, 0, 0, 0, -32768, -32768};
    const auto lt = classify_raw_joystick_axes(trailing_six);
    EXPECT_EQ(lt.left_x, 0);
    EXPECT_EQ(lt.left_y, 1);
    EXPECT_EQ(lt.right_x, 2);
    EXPECT_EQ(lt.right_y, 3);
    EXPECT_EQ(lt.left_trigger, 4);
    EXPECT_EQ(lt.right_trigger, 5);
}

TEST(ClientGameplayInput, RawJoystickButtonRoutesThroughSharedCancelPathAndRejectsEditor)
{
    RuntimeInputState input;
    ClientInputRoute pc_route{
        .native = ClientNativeRecipient::pc,
        .sources = {.keyboard = true, .controller = true, .pointer = true, .touch = true},
    };
    SDL_Event jbtn{};
    jbtn.type = SDL_EVENT_JOYSTICK_BUTTON_DOWN;
    jbtn.jbutton.which = 99;
    jbtn.jbutton.button = 1; // east / cancel
    EXPECT_EQ(handle_gameplay_gamepad_event(input, jbtn, pc_route), GameplayGamepadAction::button_applied);
    EXPECT_NE(input.pending.flags & preview_input_cancel, 0u);

    reset_runtime_pending_input(input);
    ClientInputRoute editor_route{
        .native = ClientNativeRecipient::editor,
        .sources = {},
    };
    EXPECT_EQ(handle_gameplay_gamepad_event(input, jbtn, editor_route), GameplayGamepadAction::button_applied);
    EXPECT_EQ(input.pending.flags & preview_input_cancel, 0u);
}
