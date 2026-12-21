#include "client_input_routes.hpp"
#include "pc_input.hpp"

#include <gtest/gtest.h>

#include <array>
#include <limits>

using namespace nw::toolset;

TEST(ClientPcInput, PhysicalKeysUseOneMovementTurnAndLookMap)
{
    std::array<PcDeviceSample, static_cast<size_t>(PcKey::count)> inputs{};
    std::array<PreviewInputSample, inputs.size()> outputs{};
    for (size_t index = 0; index < inputs.size(); ++index) {
        inputs[index].keys[index] = true;
    }
    ASSERT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::ok);
    const std::array<glm::vec2, inputs.size()> expected_move{glm::vec2{0, 1}, glm::vec2{0, -1}, glm::vec2{-1, 0}, glm::vec2{1, 0},
        glm::vec2{}, glm::vec2{}, glm::vec2{}, glm::vec2{}, glm::vec2{}, glm::vec2{}};
    const std::array<float, inputs.size()> expected_turn{0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    const std::array<glm::vec2, inputs.size()> expected_look{glm::vec2{}, glm::vec2{}, glm::vec2{}, glm::vec2{}, glm::vec2{}, glm::vec2{},
        glm::vec2{-1, 0}, glm::vec2{1, 0}, glm::vec2{0, -1}, glm::vec2{0, 1}};
    for (size_t index = 0; index < inputs.size(); ++index) {
        EXPECT_EQ(outputs[index].move_axis, expected_move[index]);
        EXPECT_EQ(outputs[index].turn_axis, expected_turn[index]);
        EXPECT_EQ(outputs[index].look_axis, expected_look[index]);
        EXPECT_EQ(outputs[index].zoom_axis, 0.0f);
        EXPECT_EQ(outputs[index].zoom_delta, 0.0f);
        EXPECT_EQ(outputs[index].flags, preview_input_none);
    }
}

TEST(ClientPcInput, CombinedInputsRetainBaselineClampsSignsAndMouseScaling)
{
    PcDeviceSample input;
    for (const auto key : {PcKey::e, PcKey::w, PcKey::d, PcKey::right, PcKey::down}) {
        input.keys[static_cast<size_t>(key)] = true;
    }
    input.controller_connected = true;
    input.left_stick = {0.6f, 0};
    input.right_stick = {1, 0};
    input.left_trigger = 0.25f;
    input.right_trigger = 1.0f;
    input.right_shoulder = true;
    input.mouse_look_pixels = {10, -20};
    input.mouse_sample_seconds = 0.02;
    input.wheel_zoom = 2.5f;
    ASSERT_TRUE(set_preview_click_target(input.pending, {3, 4, 5}));
    input.pending.flags |= preview_input_cancel;
    PreviewInputSample output;
    ASSERT_EQ(translate_pc_input_samples({&input, 1}, {&output, 1}), PreviewStatus::ok);
    EXPECT_EQ(output.move_axis, (glm::vec2{1, 1}));
    EXPECT_EQ(output.turn_axis, 1.0f);
    // keyboard right (+1.0) + non-inverted RS right (-0.85) + mouse (+0.7) = +0.85
    EXPECT_NEAR(output.look_axis.x, 0.85f, 1e-6f);
    EXPECT_NEAR(output.look_axis.y, -0.4f, 1e-6f);
    EXPECT_EQ(output.zoom_axis, 1.75f);
    EXPECT_EQ(output.zoom_delta, 2.5f);
    EXPECT_EQ(output.click_target, (glm::vec3{3, 4, 5}));
    EXPECT_EQ(output.flags, preview_input_click_target | preview_input_cancel);
    input.left_shoulder = true;
    input.right_shoulder = true;
    input.left_trigger = 0;
    input.right_trigger = 0.3f;
    ASSERT_EQ(translate_pc_input_samples({&input, 1}, {&output, 1}), PreviewStatus::ok);
    EXPECT_EQ(output.zoom_axis, 0.3f);
}

TEST(ClientPcInput, DeviceAbsenceDeadzoneAndNegativeStickYHaveExplicitResults)
{
    std::array<PcDeviceSample, 4> inputs{};
    inputs[0].left_stick = {1, -1}; // An absent device contributes nothing.
    inputs[1].controller_connected = true;
    inputs[1].left_stick = {0.2f, 0};
    inputs[1].right_stick = {0.1f, 0.1f};
    inputs[2].controller_connected = true;
    inputs[2].left_stick = {-1, -1};
    inputs[2].left_shoulder = true;
    inputs[3].controller_connected = true;
    inputs[3].left_stick = {0, 1};
    std::array<PreviewInputSample, inputs.size()> outputs{};
    ASSERT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::ok);
    EXPECT_EQ(outputs[0].move_axis, glm::vec2{});
    EXPECT_EQ(outputs[1].move_axis, glm::vec2{});
    EXPECT_EQ(outputs[1].look_axis, glm::vec2{});
    EXPECT_NEAR(outputs[2].move_axis.x, -0.70710678f, 1e-6f);
    EXPECT_NEAR(outputs[2].move_axis.y, 0.70710678f, 1e-6f);
    EXPECT_EQ(outputs[2].zoom_axis, -1.0f);
    EXPECT_EQ(outputs[3].move_axis, (glm::vec2{0, -1}));
}

TEST(ClientPcInput, ClaimedSourcesSuppressOnlyTheirOwnHeldAxesAndEdges)
{
    PcDeviceSample base;
    base.keys[static_cast<size_t>(PcKey::w)] = true;
    base.keys[static_cast<size_t>(PcKey::d)] = true;
    base.controller_connected = true;
    base.left_stick = {1, 0};
    base.right_trigger = 1;
    base.mouse_look_pixels = {10, 0};
    base.mouse_sample_seconds = 0.02;
    base.wheel_zoom = 2;
    ASSERT_TRUE(set_preview_click_door(base.pending, 4, {0, 0, 0}, {1, 1, 1}));
    base.pending.flags |= preview_input_cancel;
    std::array inputs{base, base, base};
    inputs[0].eligibility.keyboard = false;
    inputs[1].eligibility.controller = false;
    inputs[2].eligibility.pointer = false;
    std::array<PreviewInputSample, inputs.size()> outputs{};
    ASSERT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::ok);
    EXPECT_EQ(outputs[0].move_axis, (glm::vec2{1, 0}));
    EXPECT_EQ(outputs[0].turn_axis, 0.0f);
    EXPECT_EQ(outputs[1].move_axis, (glm::vec2{0, 1}));
    EXPECT_EQ(outputs[1].zoom_axis, 0.0f);
    EXPECT_EQ(outputs[1].flags, preview_input_click_door);
    EXPECT_EQ(outputs[2].move_axis, (glm::vec2{1, 1}));
    EXPECT_EQ(outputs[2].look_axis, glm::vec2{});
    EXPECT_EQ(outputs[2].zoom_delta, 0.0f);
    EXPECT_EQ(outputs[2].flags, preview_input_cancel);
}

TEST(ClientPcInput, InvalidRowsAndMismatchedSpansClearTheWholeOutputBatch)
{
    PcDeviceSample valid;
    valid.keys[static_cast<size_t>(PcKey::w)] = true;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::array<PcDeviceSample, 6> invalid{};
    invalid[0].mouse_look_pixels.x = nan;
    invalid[1].mouse_sample_seconds = -1;
    invalid[2].controller_connected = true;
    invalid[2].left_stick.x = 1.01f;
    invalid[3].pending.flags = preview_input_click_door;
    invalid[4].pending.flags = preview_input_click_target;
    invalid[4].pending.click_target.z = nan;
    invalid[5].mouse_sample_seconds = std::numeric_limits<double>::min();
    for (const auto& bad : invalid) {
        std::array inputs{valid, bad};
        std::array<PreviewInputSample, 2> outputs{};
        outputs[1].flags = preview_input_cancel;
        EXPECT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::invalid_input);
        for (const auto& output : outputs) {
            EXPECT_EQ(output.move_axis, glm::vec2{});
            EXPECT_EQ(output.flags, preview_input_none);
        }
    }
    std::array<PreviewInputSample, 2> outputs{};
    outputs[0].flags = preview_input_cancel;
    EXPECT_EQ(translate_pc_input_samples({&valid, 1}, outputs), PreviewStatus::invalid_input);
    EXPECT_EQ(outputs[0].flags, preview_input_none);
    EXPECT_EQ(translate_pc_input_samples({}, {}), PreviewStatus::ok);
}

TEST(ClientPcInput, LatestPointerAndWheelEdgesSurviveZeroTicksAndEmitOnce)
{
    PcDeviceSample input;
    input.keys[static_cast<size_t>(PcKey::w)] = true;
    ASSERT_TRUE(set_preview_click_door(input.pending, 2, {0, 0, 0}, {1, 1, 1}));
    ASSERT_TRUE(set_preview_click_target(input.pending, {3, 4, 5}));
    input.pending.flags |= preview_input_cancel;
    input.wheel_zoom = 2;
    PreviewInputSample sample;
    ASSERT_EQ(translate_pc_input_samples({&input, 1}, {&sample, 1}), PreviewStatus::ok);
    PreviewFixedStepState fixed;
    std::array<PreviewInputSample, 6> ticks{};
    EXPECT_EQ(build_preview_tick_samples(fixed, 0.001, sample, ticks).tick_count, 0u);
    ASSERT_EQ(translate_pc_input_samples({&input, 1}, {&sample, 1}), PreviewStatus::ok);
    ASSERT_EQ(build_preview_tick_samples(fixed, 0.05, sample, ticks).tick_count, 3u);
    EXPECT_EQ(ticks[0].flags, preview_input_click_target | preview_input_cancel);
    EXPECT_EQ(ticks[0].click_target, (glm::vec3{3, 4, 5}));
    EXPECT_EQ(ticks[0].zoom_delta, 2);
    for (size_t index = 1; index < 3; ++index) {
        EXPECT_EQ(ticks[index].flags, preview_input_none);
        EXPECT_EQ(ticks[index].zoom_delta, 0);
        EXPECT_EQ(ticks[index].move_axis, (glm::vec2{0, 1}));
    }
}

TEST(ClientPcInput, PointerActionsUseDoorIntentOrNavigationAndReplaceTheLastClick)
{
    const std::array inputs{
        PcPointerAction{.door_bounds_min = {0, 0, 0}, .door_bounds_max = {1, 1, 1}, .navigation_position = {3, 4, 5}, .door_index = 2, .door_interactable = true, .navigation_projected = true},
        PcPointerAction{.navigation_position = {3, 4, 5}, .door_index = 2, .navigation_projected = true},
        PcPointerAction{},
    };
    std::array<PreviewInputSample, inputs.size()> pending{};
    for (auto& sample : pending) {
        ASSERT_TRUE(set_preview_click_target(sample, {9, 9, 9}));
        sample.flags |= preview_input_cancel;
    }
    ASSERT_EQ(apply_pc_pointer_actions(inputs, pending), PreviewStatus::ok);
    EXPECT_EQ(pending[0].flags, preview_input_click_door | preview_input_cancel);
    EXPECT_EQ(pending[0].door_index, 2u);
    EXPECT_EQ(pending[1].flags, preview_input_click_target | preview_input_cancel);
    EXPECT_EQ(pending[1].click_target, (glm::vec3{3, 4, 5}));
    EXPECT_EQ(pending[1].door_index, UINT32_MAX);
    EXPECT_EQ(pending[2].flags, preview_input_cancel);
    auto invalid = inputs;
    invalid[0].door_bounds_min.x = 2;
    EXPECT_EQ(apply_pc_pointer_actions(invalid, pending), PreviewStatus::invalid_input);
    for (const auto& sample : pending) {
        EXPECT_EQ(sample.flags, preview_input_cancel);
    }
    EXPECT_EQ(apply_pc_pointer_actions(inputs, {}), PreviewStatus::invalid_input);
}

TEST(ClientPcInput, ControllerButtonBatchesRetainPendingFieldsAndRejectMalformedEdges)
{
    const std::array edges{
        PcControllerButtonEdge{PcControllerButton::east, true, true},
        PcControllerButtonEdge{PcControllerButton::back, true, true},
        PcControllerButtonEdge{PcControllerButton::east, false, true},
        PcControllerButtonEdge{PcControllerButton::east, true, false},
        PcControllerButtonEdge{PcControllerButton::other, true, true}};
    std::array<PreviewInputSample, edges.size()> pending{};
    for (auto& sample : pending) {
        sample.move_axis = {0.5f, -0.5f};
        ASSERT_TRUE(set_preview_click_target(sample, {3, 4, 5}));
    }
    ASSERT_EQ(apply_pc_controller_button_edges(edges, pending), PreviewStatus::ok);
    for (size_t i = 0; i < pending.size(); ++i) {
        EXPECT_EQ(pending[i].flags, preview_input_click_target | (i < 2 ? static_cast<uint32_t>(preview_input_cancel) : 0u));
        EXPECT_EQ(pending[i].move_axis, (glm::vec2{0.5f, -0.5f}));
        EXPECT_EQ(pending[i].click_target, (glm::vec3{3, 4, 5}));
    }
    auto invalid = edges;
    invalid[2].button = static_cast<PcControllerButton>(255);
    EXPECT_EQ(apply_pc_controller_button_edges(invalid, pending), PreviewStatus::invalid_input);
    for (const auto& sample : pending) {
        EXPECT_EQ(sample.flags, preview_input_click_target);
    }
    ASSERT_EQ(apply_pc_controller_button_edges(edges, pending), PreviewStatus::ok);
    EXPECT_EQ(apply_pc_controller_button_edges(std::span{edges}.first(1), pending), PreviewStatus::invalid_input);
    for (const auto& sample : pending) {
        EXPECT_EQ(sample.flags, preview_input_click_target);
    }
    EXPECT_EQ(apply_pc_controller_button_edges({}, {}), PreviewStatus::ok);
    RecordProperty("controller_edge_bytes", sizeof(PcControllerButtonEdge));
}

TEST(ClientInputRoutes, EqualBatchesResolveEachOwnerAndRejectStaleWorldWithoutEditorFallback)
{
    ClientInputFacts base{.category = ClientInputCategory::pointer, .edge = ClientInputEdge::down, .map = ClientInputMap::editor, .target = ClientInputTarget::world, .world_available = true};
    std::array<ClientInputFacts, 8> inputs;
    inputs.fill(base);
    inputs[1].map = ClientInputMap::pc;
    inputs[2].map = ClientInputMap::pc;
    inputs[2].world_available = false;
    inputs[3].target = ClientInputTarget::command;
    inputs[4].pointer_owner = ClientPointerOwner::toolset;
    inputs[5].category = ClientInputCategory::key;
    inputs[5].lifecycle_key = true;
    inputs[6].command_modal = true;
    inputs[7].target = ClientInputTarget::toolset;
    inputs[7].edge = ClientInputEdge::up;
    inputs[7].release_before_native = true;
    std::array<ClientInputRoute, inputs.size()> outputs{};
    ASSERT_TRUE(resolve_client_input_routes(inputs, outputs));
    EXPECT_EQ(outputs[0].native, ClientNativeRecipient::editor);
    EXPECT_EQ(outputs[1].native, ClientNativeRecipient::pc);
    EXPECT_EQ(outputs[2].native, ClientNativeRecipient::none);
    EXPECT_EQ(outputs[2].disposition, ClientInputDisposition::unavailable_world);
    EXPECT_EQ(outputs[3].native, ClientNativeRecipient::ui);
    EXPECT_EQ(outputs[3].rml, ClientRmlRecipient::command);
    EXPECT_EQ(outputs[4].native, ClientNativeRecipient::ui);
    EXPECT_EQ(outputs[5].native, ClientNativeRecipient::lifecycle);
    EXPECT_EQ(outputs[6].native, ClientNativeRecipient::ui);
    EXPECT_EQ(outputs[6].rml, ClientRmlRecipient::command);
    EXPECT_EQ(outputs[7].phase, ClientRmlForwardPhase::before_native);
    for (size_t i = 0; i < outputs.size() - 1; ++i) {
        EXPECT_EQ(outputs[i].phase, ClientRmlForwardPhase::after_native);
    }
    RecordProperty("input_row_bytes", sizeof(ClientInputFacts));
    RecordProperty("route_row_bytes", sizeof(ClientInputRoute));
}

TEST(ClientInputRoutes, CapturedWorldPointersKeepTheirOwnerAndBlockedWorldCannotAct)
{
    for (const auto map : {ClientInputMap::editor, ClientInputMap::pc}) {
        const auto native = map == ClientInputMap::editor ? ClientNativeRecipient::editor : ClientNativeRecipient::pc;
        const auto owner = map == ClientInputMap::editor ? ClientPointerOwner::editor : ClientPointerOwner::pc;
        for (const auto target : {ClientInputTarget::toolset, ClientInputTarget::command}) {
            std::array<ClientInputFacts, 4> inputs;
            inputs.fill({.category = ClientInputCategory::pointer, .edge = ClientInputEdge::motion, .map = map, .target = target, .pointer_owner = owner, .world_available = true});
            inputs[1].edge = ClientInputEdge::up;
            inputs[2].command_modal = true;
            inputs[3].category = ClientInputCategory::key;
            inputs[3].edge = ClientInputEdge::down;
            std::array<ClientInputRoute, inputs.size()> outputs{};
            ASSERT_TRUE(resolve_client_input_routes(inputs, outputs));
            EXPECT_EQ(outputs[0].native, native);
            EXPECT_EQ(outputs[1].native, native);
            EXPECT_EQ(outputs[2].native, ClientNativeRecipient::ui);
            EXPECT_EQ(outputs[2].rml, ClientRmlRecipient::command);
            EXPECT_EQ(outputs[3].native, ClientNativeRecipient::ui);
            if (map == ClientInputMap::pc) {
                EXPECT_TRUE(outputs[0].sources.pointer);
                EXPECT_FALSE(outputs[2].sources.pointer);
                inputs[0].world_available = false;
                ASSERT_TRUE(resolve_client_input_routes(inputs, outputs));
                EXPECT_EQ(outputs[0].native, ClientNativeRecipient::none);
                EXPECT_EQ(outputs[0].disposition, ClientInputDisposition::unavailable_world);
            }
        }
        std::array<ClientInputFacts, 3> blocked;
        blocked.fill({.category = ClientInputCategory::pointer, .edge = ClientInputEdge::wheel, .map = map, .target = ClientInputTarget::world, .world_available = true, .world_input_blocked = true});
        blocked[1].category = ClientInputCategory::key;
        blocked[1].edge = ClientInputEdge::down;
        blocked[2].target = ClientInputTarget::toolset;
        std::array<ClientInputRoute, blocked.size()> outputs{};
        ASSERT_TRUE(resolve_client_input_routes(blocked, outputs));
        EXPECT_EQ(outputs[0].native, ClientNativeRecipient::none);
        EXPECT_EQ(outputs[1].native, ClientNativeRecipient::none);
        EXPECT_EQ(outputs[0].disposition, ClientInputDisposition::unavailable_world);
        EXPECT_EQ(outputs[1].disposition, ClientInputDisposition::unavailable_world);
        EXPECT_EQ(outputs[2].native, ClientNativeRecipient::ui);
        for (const auto& output : outputs) {
            EXPECT_FALSE(output.sources.pointer);
            EXPECT_FALSE(output.sources.keyboard);
            EXPECT_FALSE(output.sources.controller);
        }
    }
}

TEST(ClientInputRoutes, MapChangesRejectThePreviousWorldPointerOwner)
{
    const std::array inputs{
        ClientInputFacts{.category = ClientInputCategory::pointer, .edge = ClientInputEdge::motion, .map = ClientInputMap::editor, .pointer_owner = ClientPointerOwner::pc, .world_available = true},
        ClientInputFacts{.category = ClientInputCategory::pointer, .edge = ClientInputEdge::motion, .map = ClientInputMap::pc, .pointer_owner = ClientPointerOwner::editor, .world_available = true},
    };
    std::array<ClientInputRoute, inputs.size()> outputs{};
    ASSERT_TRUE(resolve_client_input_routes(inputs, outputs));
    for (const auto& output : outputs) {
        EXPECT_EQ(output.disposition, ClientInputDisposition::invalid_input);
        EXPECT_EQ(output.native, ClientNativeRecipient::none);
        EXPECT_EQ(output.rml, ClientRmlRecipient::none);
        EXPECT_FALSE(output.sources.pointer);
    }
}

TEST(ClientInputRoutes, TextFocusClaimsKeyboardAndKeepsEligibleControllerEdgesInThePcMap)
{
    for (const auto focus : {ClientInputFocus::toolset_text, ClientInputFocus::command_text}) {
        std::array<ClientInputFacts, 3> inputs;
        inputs.fill({.category = ClientInputCategory::gamepad, .edge = ClientInputEdge::down, .map = ClientInputMap::pc, .focus = focus, .world_available = true});
        inputs[1].category = ClientInputCategory::key;
        inputs[2].command_modal = true;
        std::array<ClientInputRoute, inputs.size()> outputs{};
        ASSERT_TRUE(resolve_client_input_routes(inputs, outputs));
        EXPECT_EQ(outputs[0].native, ClientNativeRecipient::pc);
        EXPECT_TRUE(outputs[0].sources.controller);
        EXPECT_FALSE(outputs[0].sources.keyboard);
        EXPECT_EQ(outputs[1].native, ClientNativeRecipient::ui);
        EXPECT_EQ(outputs[2].native, ClientNativeRecipient::ui);
        EXPECT_FALSE(outputs[2].sources.controller);
    }
}

TEST(ClientInputRoutes, InvalidTagsEdgesAndMismatchedSpansClearPreviousActions)
{
    ClientInputFacts base{.category = ClientInputCategory::key, .edge = ClientInputEdge::down, .map = ClientInputMap::pc, .world_available = true};
    std::array<ClientInputFacts, 9> inputs;
    inputs.fill(base);
    inputs[0].map = ClientInputMap::invalid;
    inputs[1].category = static_cast<ClientInputCategory>(255);
    inputs[2].target = static_cast<ClientInputTarget>(255);
    inputs[3].focus = static_cast<ClientInputFocus>(255);
    inputs[4].pointer_owner = static_cast<ClientPointerOwner>(255);
    inputs[5].edge = ClientInputEdge::wheel;
    inputs[6].release_before_native = true;
    inputs[7].pointer_valid = false;
    inputs[8].pointer_owner = ClientPointerOwner::editor;
    std::array<ClientInputRoute, inputs.size()> outputs;
    for (auto& output : outputs) {
        output.native = ClientNativeRecipient::editor;
        output.rml = ClientRmlRecipient::toolset;
        output.sources = {};
    }
    ASSERT_TRUE(resolve_client_input_routes(inputs, outputs));
    const auto rejected = [](const ClientInputRoute& output) {
        EXPECT_EQ(output.disposition, ClientInputDisposition::invalid_input);
        EXPECT_EQ(output.native, ClientNativeRecipient::none);
        EXPECT_EQ(output.rml, ClientRmlRecipient::none);
        EXPECT_EQ(output.phase, ClientRmlForwardPhase::none);
        EXPECT_FALSE(output.sources.keyboard);
        EXPECT_FALSE(output.sources.controller);
        EXPECT_FALSE(output.sources.pointer);
    };
    for (const auto& output : outputs) {
        rejected(output);
    }
    inputs.fill(base);
    ASSERT_TRUE(resolve_client_input_routes(inputs, outputs));
    ASSERT_EQ(outputs.front().native, ClientNativeRecipient::pc);
    EXPECT_FALSE(resolve_client_input_routes(std::span{inputs}.first(1), outputs));
    for (const auto& output : outputs) {
        rejected(output);
    }
    EXPECT_TRUE(resolve_client_input_routes({}, {}));
}

TEST(ClientInputRoutes, RolesUseOnePcMapAndUiClaimsOnlyItsSources)
{
    EXPECT_EQ(client_input_map(ClientControlRole::editor, false), ClientInputMap::editor);
    EXPECT_EQ(client_input_map(ClientControlRole::editor, true), ClientInputMap::pc);
    EXPECT_EQ(client_input_map(static_cast<ClientControlRole>(255), true), ClientInputMap::invalid);
    for (const auto role : {ClientControlRole::player, ClientControlRole::dm}) {
        ClientInputFacts input{.category = ClientInputCategory::held, .map = client_input_map(role, false), .target = ClientInputTarget::world, .world_available = true};
        std::array<ClientInputRoute, 1> output{};
        const auto resolve = [&] { EXPECT_TRUE(resolve_client_input_routes({&input, 1}, output)); };
        resolve();
        EXPECT_EQ(output[0].native, ClientNativeRecipient::pc);
        EXPECT_TRUE(output[0].sources.keyboard);
        EXPECT_TRUE(output[0].sources.controller);
        EXPECT_TRUE(output[0].sources.pointer);
        input.focus = ClientInputFocus::toolset_text;
        resolve();
        EXPECT_FALSE(output[0].sources.keyboard);
        EXPECT_TRUE(output[0].sources.controller);
        EXPECT_TRUE(output[0].sources.pointer);
        input.pointer_owner = ClientPointerOwner::toolset;
        resolve();
        EXPECT_FALSE(output[0].sources.pointer);
        EXPECT_TRUE(output[0].sources.controller);
        input.command_modal = true;
        resolve();
        EXPECT_FALSE(output[0].sources.keyboard);
        EXPECT_FALSE(output[0].sources.controller);
        EXPECT_FALSE(output[0].sources.pointer);
        EXPECT_FALSE(output[0].sources.touch);
    }
}

TEST(ClientPcInput, TranslatesTouchSourceWithEligibilityGatingAndRejectsInvalidTouch)
{
    PcDeviceSample active{};
    active.touch_active = true;
    active.touch_move_axis = {0.0f, 1.0f};
    active.touch_look_pixels = {100.0f, -50.0f};
    active.touch_pinch_zoom = 1.5f;
    active.mouse_sample_seconds = 0.05;
    active.eligibility = {.keyboard = false, .controller = false, .pointer = false, .touch = true};

    PcDeviceSample blocked = active;
    blocked.eligibility.touch = false;

    std::array<PcDeviceSample, 2> inputs{active, blocked};
    std::array<PreviewInputSample, 2> outputs{};
    ASSERT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::ok);
    EXPECT_FLOAT_EQ(outputs[0].move_axis.y, 1.0f);
    EXPECT_GT(outputs[0].look_axis.x, 0.0f);
    EXPECT_LT(outputs[0].look_axis.y, 0.0f);
    EXPECT_FLOAT_EQ(outputs[0].zoom_delta, 1.5f);
    EXPECT_EQ(outputs[1].move_axis, glm::vec2{});
    EXPECT_EQ(outputs[1].look_axis, glm::vec2{});
    EXPECT_FLOAT_EQ(outputs[1].zoom_delta, 0.0f);

    inputs[1] = active;
    inputs[1].touch_move_axis = {2.0f, 0.0f};
    EXPECT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::invalid_input);
    EXPECT_EQ(outputs[0].move_axis, glm::vec2{});
}

TEST(ClientPcInput, StepPcFollowCamerasBatchAndSingularMatchAndRejectInvalid)
{
    std::array<PreviewCameraState, 2> batch_cameras{
        PreviewCameraState{.focus = {1.0f, 2.0f, 0.0f}, .yaw = 0.5f, .pitch = -0.65f, .distance = 8.0f},
        PreviewCameraState{.focus = {3.0f, 4.0f, 0.0f}, .yaw = -0.2f, .pitch = -0.50f, .distance = 12.0f},
    };
    PreviewCameraState singular_camera = batch_cameras[0];

    std::array<PreviewInputSample, 2> samples{};
    samples[0].look_axis = {1.0f, -10.0f};
    samples[0].zoom_axis = 0.5f;
    samples[0].zoom_delta = 100.0f;
    samples[1].look_axis = {-0.5f, 0.25f};
    samples[1].zoom_delta = -2.0f;
    std::array<double, 2> dts{0.05, 0.05};

    ASSERT_EQ(step_pc_follow_cameras(batch_cameras, samples, dts), PreviewStatus::ok);
    ASSERT_EQ(step_pc_follow_camera(singular_camera, samples[0], dts[0]), PreviewStatus::ok);
    EXPECT_FLOAT_EQ(batch_cameras[0].yaw, singular_camera.yaw);
    EXPECT_FLOAT_EQ(batch_cameras[0].pitch, singular_camera.pitch);
    EXPECT_FLOAT_EQ(batch_cameras[0].distance, singular_camera.distance);
    EXPECT_NEAR(batch_cameras[0].view_pitch(), pc_camera_min_pitch, 0.00001f);
    EXPECT_FLOAT_EQ(batch_cameras[0].distance, pc_camera_min_distance);
    EXPECT_GT(batch_cameras[1].distance, 12.0f);

    const PreviewCameraState before = batch_cameras[0];
    dts[1] = -0.01;
    EXPECT_EQ(step_pc_follow_cameras(batch_cameras, samples, dts), PreviewStatus::invalid_input);
    EXPECT_FLOAT_EQ(batch_cameras[0].yaw, before.yaw);
    EXPECT_FLOAT_EQ(batch_cameras[0].pitch, before.pitch);
    EXPECT_FLOAT_EQ(batch_cameras[0].distance, before.distance);
}

TEST(ClientPcInput, TacticalPanIsRelativeToViewAndRecenterPreservesOrbit)
{
    PcDeviceSample keys;
    keys.keys[static_cast<size_t>(PcKey::left_shift)] = true;
    keys.keys[static_cast<size_t>(PcKey::up)] = true;
    PreviewInputSample input;
    ASSERT_EQ(translate_pc_input_samples(std::span{&keys, 1}, std::span{&input, 1}), PreviewStatus::ok);
    ASSERT_EQ(input.pan_axis, glm::vec2(0, 1));
    EXPECT_EQ(input.look_axis, glm::vec2(0));
    EXPECT_EQ(input.move_axis, glm::vec2(0));
    PreviewCameraState camera{.focus = {2, 3, 4}, .yaw = glm::radians(90.0f)};
    for (int tick = 0; tick < 300; ++tick) {
        ASSERT_EQ(step_pc_follow_camera(camera, input, pc_fixed_step_seconds), PreviewStatus::ok);
    }
    EXPECT_NEAR(camera.orbit_focus().x, 2.0f, 0.001f);
    EXPECT_NEAR(camera.orbit_focus().y, 18.0f, 0.001f);
    EXPECT_EQ(camera.focus, glm::vec3(2, 3, 4));
    keys.keys[static_cast<size_t>(PcKey::home)] = true;
    keys.keys[static_cast<size_t>(PcKey::tab)] = true;
    keys.eligibility.keyboard = false;
    ASSERT_EQ(translate_pc_input_samples(std::span{&keys, 1}, std::span{&input, 1}), PreviewStatus::ok);
    EXPECT_FALSE(input.recenter_camera);
    EXPECT_FALSE(input.locate_items);
    EXPECT_EQ(input.pan_axis, glm::vec2(0));
    keys.eligibility.keyboard = true;
    ASSERT_EQ(translate_pc_input_samples(std::span{&keys, 1}, std::span{&input, 1}), PreviewStatus::ok);
    EXPECT_TRUE(input.locate_items);
    keys.keys[static_cast<size_t>(PcKey::tab)] = false;
    ASSERT_EQ(translate_pc_input_samples(std::span{&keys, 1}, std::span{&input, 1}), PreviewStatus::ok);
    EXPECT_FALSE(input.locate_items);
    ASSERT_EQ(step_pc_follow_camera(camera, input, pc_fixed_step_seconds), PreviewStatus::ok);
    EXPECT_EQ(camera.focus, camera.orbit_focus());
    EXPECT_FLOAT_EQ(camera.yaw, glm::radians(90.0f));
}

TEST(ClientPcInput, TacticalZoomGlidesAndRestoresManualPitchOnRoundTrip)
{
    PreviewCameraState camera;
    camera.pitch = -0.51f;
    PreviewInputSample input;
    input.zoom_delta = -8.0f;
    ASSERT_EQ(step_pc_follow_camera(camera, input, pc_fixed_step_seconds), PreviewStatus::ok);
    EXPECT_GT(camera.view_distance(), 8.0f);
    EXPECT_LT(camera.view_distance(), camera.distance);
    EXPECT_LT(camera.view_pitch(), -0.51f);
    for (int i = 0; i < 90; ++i) {
        ASSERT_EQ(step_pc_follow_camera(camera, {}, pc_fixed_step_seconds), PreviewStatus::ok);
    }
    EXPECT_FLOAT_EQ(camera.view_distance(), 18.0f);
    EXPECT_LT(camera.view_pitch(), -1.0f);
    input.zoom_delta = 8.0f;
    ASSERT_EQ(step_pc_follow_camera(camera, input, pc_fixed_step_seconds), PreviewStatus::ok);
    for (int i = 0; i < 90; ++i) {
        ASSERT_EQ(step_pc_follow_camera(camera, {}, pc_fixed_step_seconds), PreviewStatus::ok);
    }
    EXPECT_FLOAT_EQ(camera.view_distance(), 8.0f);
    EXPECT_NEAR(camera.view_pitch(), -0.51f, 0.0001f);
}

TEST(ClientPcInput, CameraRelativeStickFlagAndWorldProjection)
{
    PcDeviceSample gamepad_only{};
    gamepad_only.controller_connected = true;
    gamepad_only.left_stick = {0.0f, -1.0f}; // stick up -> forward

    PcDeviceSample touch_only{};
    touch_only.touch_active = true;
    touch_only.touch_move_axis = {1.0f, 0.0f}; // touch right

    PcDeviceSample keyboard_only{};
    keyboard_only.keys[static_cast<size_t>(PcKey::w)] = true;

    PcDeviceSample combined = gamepad_only;
    combined.keys[static_cast<size_t>(PcKey::a)] = true;

    PcDeviceSample strafe_held = gamepad_only;
    strafe_held.left_stick = {1.0f, 0.0f};
    strafe_held.right_stick = {1.0f, 0.0f};
    strafe_held.left_stick_click = true;

    std::array<PcDeviceSample, 5> inputs{gamepad_only, touch_only, keyboard_only, combined, strafe_held};
    std::array<PreviewInputSample, 5> outputs{};
    ASSERT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::ok);
    EXPECT_NE(outputs[0].flags & preview_input_camera_relative_move, 0u);
    EXPECT_NE(outputs[1].flags & preview_input_camera_relative_move, 0u);
    EXPECT_EQ(outputs[2].flags & preview_input_camera_relative_move, 0u);
    EXPECT_EQ(outputs[3].flags & preview_input_camera_relative_move, 0u);
    EXPECT_EQ(outputs[4].flags & preview_input_camera_relative_move, 0u);
    EXPECT_FLOAT_EQ(outputs[4].move_axis.x, 1.0f);
    EXPECT_FLOAT_EQ(outputs[4].turn_axis, pc_camera_default_controller_look_speed);
    EXPECT_FLOAT_EQ(outputs[4].look_axis.x, -pc_camera_default_controller_look_speed);

    constexpr float half_pi = 1.5707963267948966f;
    // Camera yaw = 0 (looking +X, screen right = -Y) and yaw = +pi/2 (looking +Y, screen right = +X).
    const std::array<glm::vec2, 5> sticks{
        glm::vec2{0.0f, 1.0f},  // up at yaw=0 -> (+1, 0)
        glm::vec2{1.0f, 0.0f},  // right at yaw=0 -> (0, -1)
        glm::vec2{0.0f, 1.0f},  // up at yaw=+pi/2 -> (0, +1)
        glm::vec2{1.0f, 0.0f},  // right at yaw=+pi/2 -> (+1, 0)
        glm::vec2{0.0f, -1.0f}, // down at yaw=+pi/2 -> (0, -1)
    };
    const std::array<float, 5> yaws{0.0f, 0.0f, half_pi, half_pi, half_pi};
    std::array<glm::vec2, 5> world{};
    ASSERT_EQ(project_camera_relative_moves(sticks, yaws, world), PreviewStatus::ok);
    EXPECT_NEAR(world[0].x, 1.0f, 1e-5f);
    EXPECT_NEAR(world[0].y, 0.0f, 1e-5f);
    EXPECT_NEAR(world[1].x, 0.0f, 1e-5f);
    EXPECT_NEAR(world[1].y, -1.0f, 1e-5f);
    EXPECT_NEAR(world[2].x, 0.0f, 1e-5f);
    EXPECT_NEAR(world[2].y, 1.0f, 1e-5f);
    EXPECT_NEAR(world[3].x, 1.0f, 1e-5f);
    EXPECT_NEAR(world[3].y, 0.0f, 1e-5f);
    EXPECT_NEAR(world[4].x, 0.0f, 1e-5f);
    EXPECT_NEAR(world[4].y, -1.0f, 1e-5f);

    // Singular wrapper matches batch and clamps diagonal > 1 to unit length.
    const glm::vec2 diag = project_camera_relative_move({1.0f, 1.0f}, 0.0f);
    EXPECT_NEAR(diag.x, 0.70710678f, 1e-5f);
    EXPECT_NEAR(diag.y, -0.70710678f, 1e-5f);

    // Non-finite input produces zero; mismatched span rejects and clears outputs.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(project_camera_relative_move({nan, 1.0f}, 0.0f), glm::vec2{0.0f});
    EXPECT_EQ(project_camera_relative_moves(sticks, std::span{yaws}.first(2), world), PreviewStatus::invalid_input);
    EXPECT_EQ(world[0], glm::vec2{0.0f});
}

TEST(ClientPcInput, RightStickUsesNonInvertedAxesQuadraticCurveAndSpeedControls)
{
    PcDeviceSample full_right{};
    full_right.controller_connected = true;
    full_right.right_stick = {1.0f, 0.0f};

    PcDeviceSample full_up{};
    full_up.controller_connected = true;
    full_up.right_stick = {0.0f, -1.0f}; // SDL stick up is -1

    // Mid-deflection should be noticeably gentler than linear (quadratic ramp).
    PcDeviceSample mid_right{};
    mid_right.controller_connected = true;
    mid_right.right_stick = {0.6f, 0.0f}; // deadzone=0.2 -> normalized 0.5 -> curved 0.25

    // Custom speed, pitch ratio, inversion, and mouse/zoom multipliers.
    PcDeviceSample tuned{};
    tuned.controller_connected = true;
    tuned.right_stick = {1.0f, -1.0f};
    tuned.right_trigger = 0.5f;
    tuned.mouse_look_pixels = {10.0f, 0.0f};
    tuned.mouse_sample_seconds = 0.02;
    tuned.wheel_zoom = 2.0f;
    tuned.camera_controls = PcCameraControlSettings{
        .controller_look_speed = 2.0f,
        .controller_pitch_scale = 0.25f,
        .mouse_look_speed = 1.5f,
        .zoom_speed = 2.0f,
        .invert_controller_x = true,
        .invert_controller_y = true,
    };

    std::array<PcDeviceSample, 4> inputs{full_right, full_up, mid_right, tuned};
    std::array<PreviewInputSample, 4> outputs{};
    ASSERT_EQ(translate_pc_input_samples(inputs, outputs), PreviewStatus::ok);

    // Non-inverted defaults: RS Right -> negative look_axis.x (camera looks right);
    // RS Up -> positive look_axis.y (camera looks up) at 0.5x pitch ratio.
    EXPECT_NEAR(outputs[0].look_axis.x, -pc_camera_default_controller_look_speed, 1e-6f);
    EXPECT_NEAR(outputs[0].look_axis.y, 0.0f, 1e-6f);
    EXPECT_NEAR(outputs[1].look_axis.x, 0.0f, 1e-6f);
    EXPECT_NEAR(outputs[1].look_axis.y,
        pc_camera_default_controller_look_speed * pc_camera_default_controller_pitch_scale, 1e-6f);

    // Quadratic response: 0.5 post-deadzone deflection yields 0.25x full speed.
    EXPECT_NEAR(outputs[2].look_axis.x, -0.25f * pc_camera_default_controller_look_speed, 1e-5f);

    // Custom speed/inversion/mouse/zoom multipliers apply cleanly.
    // Diagonal {1, -1} normalizes to unit length {0.7071, -0.7071}, mag=1.
    const float diag = 0.70710678f;
    // mouse: 10 * (0.0035 * 1.5) / (2.5 * 0.02) = 1.05
    EXPECT_NEAR(outputs[3].look_axis.x, diag * 2.0f + 1.05f, 1e-5f);
    EXPECT_NEAR(outputs[3].look_axis.y, -diag * 2.0f * 0.25f, 1e-5f);
    EXPECT_NEAR(outputs[3].zoom_axis, 1.0f, 1e-6f);
    EXPECT_NEAR(outputs[3].zoom_delta, 4.0f, 1e-6f);

    // Out-of-range camera speed factors reject cleanly and clear outputs.
    PcDeviceSample bad = full_right;
    bad.camera_controls.controller_look_speed = 0.0f;
    PreviewInputSample bad_out{};
    bad_out.flags = preview_input_cancel;
    EXPECT_EQ(translate_pc_input_samples({&bad, 1}, {&bad_out, 1}), PreviewStatus::invalid_input);
    EXPECT_EQ(bad_out.flags, preview_input_none);
    EXPECT_EQ(bad_out.look_axis, glm::vec2{0.0f});
}
