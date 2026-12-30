#include "client_runtime.hpp"
#include "client_system_interface.hpp"
#include "loading_view.hpp"
#include "play_audio.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <nw/util/scope_exit.hpp>

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <optional>
#include <string>

TEST(ClientSdlCursor, FrameChoosesOneCursorAcrossInventoryAndWorld)
{
    if (SDL_WasInit(0)) { GTEST_SKIP() << "The process already owns SDL subsystems"; }
    const auto quit = create_scope_exit([] { SDL_Quit(); });
    if (!SDL_Init(SDL_INIT_VIDEO) || !SDL_GetDefaultCursor()) { GTEST_SKIP() << "Requires a video driver with cursors"; }
    nw::toolset::ClientSystemInterface system;
    system.set_ui_dir(nw::toolset::resolve_client_ui_dir());
    system.SetMouseCursor("arrow");
    system.apply_mouse_cursor();
    auto* arrow = SDL_GetCursor();
    ASSERT_NE(arrow, nullptr);
    EXPECT_EQ(arrow, SDL_GetDefaultCursor());
    system.apply_mouse_cursor("game_walk");
    auto* walk = SDL_GetCursor();
    ASSERT_NE(walk, arrow);

    // Enter the panel, hover a button, move the panel, then leave it.
    system.SetMouseCursor("pointer");
    EXPECT_EQ(SDL_GetCursor(), walk);
    system.apply_mouse_cursor("game_default");
    auto* inventory = SDL_GetCursor();
    EXPECT_NE(inventory, arrow);
    EXPECT_NE(inventory, walk);
    for (const auto* request : {"pointer", "move", "", "arrow"}) {
        system.SetMouseCursor(request);
        EXPECT_EQ(SDL_GetCursor(), inventory);
        system.apply_mouse_cursor("game_default");
        EXPECT_EQ(SDL_GetCursor(), inventory);
    }
    system.apply_mouse_cursor("game_walk");
    EXPECT_EQ(SDL_GetCursor(), walk);
    system.apply_mouse_cursor("game_hold_15");
    EXPECT_NE(SDL_GetCursor(), arrow);
    system.apply_mouse_cursor();
    EXPECT_EQ(SDL_GetCursor(), arrow);
    system.apply_mouse_cursor("game_walk");
    system.SetMouseCursor("");
    system.apply_mouse_cursor();
    EXPECT_EQ(SDL_GetCursor(), arrow);
}

class ClientSdlRuntime : public ::testing::Test {
protected:
    void SetUp() override
    {
        if (SDL_WasInit(0)) { GTEST_SKIP() << "The process already owns SDL subsystems"; }
        isolated = true;
        if (const auto* hint = SDL_GetHint(SDL_HINT_VIDEO_DRIVER)) { previous_driver = hint; }
        if (const auto* hint = SDL_GetHint(SDL_HINT_AUDIO_DRIVER)) { previous_audio_driver = hint; }
        ASSERT_TRUE(SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy"));
    }

    void TearDown() override
    {
        if (!isolated) { return; }
        SDL_Quit();
        SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
        if (previous_audio_driver) { SDL_SetHint(SDL_HINT_AUDIO_DRIVER, previous_audio_driver->c_str()); }
        if (previous_driver) {
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, previous_driver->c_str());
        } else {
            SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        }
    }

    std::optional<std::string> previous_driver;
    std::optional<std::string> previous_audio_driver;
    bool isolated = false;
};

TEST_F(ClientSdlRuntime, SpellSoundsOverlapAndInterruptOnlyTheCaster)
{
    using namespace nw;
    using namespace nw::toolset;
    if (kernel::resman().demand({Resref{"sco_mehancold03"}, ResourceType::wav}).bytes.size() == 0) {
        GTEST_SKIP() << "Requires installed spell sounds";
    }
    ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    PlayAudio audio;
    const ObjectHandle caster{.id = ObjectID{3}, .type = ObjectType::creature};
    PlaySounds sounds{
        {Resref{"sco_mehancold03"}, caster},
        {Resref{"vs_chant_evoc_lm"}, caster},
        {Resref{"sca_outsonic"}, caster},
        {Resref{"spr_magicmissile"}, ObjectHandle{}, 0.0f, 0.6f},
        {Resref{"spr_magicmissile"}, ObjectHandle{}, 0.0f, 0.6f},
        {Resref{"sim_magblue"}},
        {Resref{"missing_sound"}},
    };
    play_sounds(audio, sounds);
    EXPECT_TRUE(sounds.empty());
    ASSERT_TRUE(SDL_GetCurrentAudioDriver());
    EXPECT_STREQ(SDL_GetCurrentAudioDriver(), "dummy");
    for (size_t i = 0; i < 6; ++i) {
        ASSERT_TRUE(audio.voices[i].stream) << i;
        EXPECT_GT(SDL_GetAudioStreamQueued(audio.voices[i].stream.get()), 0) << i;
    }
    EXPECT_FALSE(audio.voices[6].stream);
    SDL_AudioSpec spec{};
    ASSERT_TRUE(SDL_GetAudioStreamFormat(audio.voices[3].stream.get(), &spec, nullptr));
    EXPECT_LE(SDL_GetAudioStreamQueued(audio.voices[3].stream.get()), int(0.601f * float(spec.freq) * float(SDL_AUDIO_FRAMESIZE(spec))));
    sounds.push_back({.resource = {}, .caster = caster});
    play_sounds(audio, sounds);
    for (size_t i = 0; i < 6; ++i) {
        EXPECT_EQ(SDL_GetAudioStreamQueued(audio.voices[i].stream.get()) > 0, i >= 3) << i;
    }
    int32_t healed = 5;
    play_potion_feedback(audio, healed);
    EXPECT_EQ(healed, 0);
    ASSERT_TRUE(audio.potion);
    EXPECT_GT(SDL_GetAudioStreamQueued(audio.potion.get()), 0);
}

TEST_F(ClientSdlRuntime, DummyVideoKeepsActualVulkanWindowFailureUntilExplicitShutdown)
{
    nw::toolset::ClientSdlRuntime runtime;
    ASSERT_TRUE(runtime.initialize_video("test-version", "org.rollnw.client.tests"));
    ASSERT_STREQ(SDL_GetCurrentVideoDriver(), "dummy");
    EXPECT_STREQ(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING), "test-version");
    EXPECT_STREQ(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING), "org.rollnw.client.tests");
    EXPECT_EQ(SDL_WasInit(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD),
        SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD);
    EXPECT_FALSE(runtime.create_window());
    EXPECT_EQ(runtime.window(), nullptr);
    EXPECT_NE(SDL_WasInit(SDL_INIT_VIDEO), 0);
    runtime.shutdown();
    EXPECT_EQ(SDL_WasInit(0), 0);
    runtime.shutdown();
}

TEST_F(ClientSdlRuntime, BootstrapHelpersBorrowActualWindowAndRetainPacingConfiguration)
{
    using namespace nw::toolset;
    nw::toolset::ClientSdlRuntime runtime;
    ASSERT_TRUE(runtime.initialize_video("test", "org.rollnw.client.tests"));
    auto* window = SDL_CreateWindow("metrics", 321, 123, 0);
    ASSERT_NE(window, nullptr);
    const auto destroy = create_scope_exit([&] { SDL_DestroyWindow(window); });
    EXPECT_EQ(query_window_size(window), (std::pair{321, 123}));
    EXPECT_EQ(query_window_pixels(window), (std::pair{321, 123}));
    EXPECT_EQ(query_window_size(nullptr), (std::pair{0, 0}));
    EXPECT_EQ(query_window_pixels(nullptr), (std::pair{0, 0}));
    log_window_metrics(window, "dummy");
    log_window_metrics(nullptr, "missing");
    const auto ui = resolve_client_ui_dir();
    ASSERT_FALSE(ui.empty());
    EXPECT_TRUE(std::filesystem::exists(ui / "package.json"));
    EXPECT_TRUE(std::filesystem::exists(ui / "panel.rml"));
    EXPECT_TRUE(std::filesystem::exists(ui / "panel.rcss"));
    std::optional<std::string> previous;
    if (const auto* value = std::getenv("ROLLNW_CLIENT_UNCAPPED")) { previous = value; }
    const auto restore = create_scope_exit([&] {
        if (previous) {
            SDL_setenv_unsafe("ROLLNW_CLIENT_UNCAPPED", previous->c_str(), 1);
        } else {
            SDL_unsetenv_unsafe("ROLLNW_CLIENT_UNCAPPED");
        }
    });
    ASSERT_EQ(SDL_unsetenv_unsafe("ROLLNW_CLIENT_UNCAPPED"), 0);
    EXPECT_TRUE(client_frame_pacing_enabled());
    for (const auto* value : {"", "0", "FALSE", "Off", "no"}) {
        ASSERT_EQ(SDL_setenv_unsafe("ROLLNW_CLIENT_UNCAPPED", value, 1), 0);
        EXPECT_TRUE(client_frame_pacing_enabled()) << value;
    }
    for (const auto* value : {"1", "yes", "unexpected"}) {
        ASSERT_EQ(SDL_setenv_unsafe("ROLLNW_CLIENT_UNCAPPED", value, 1), 0);
        EXPECT_FALSE(client_frame_pacing_enabled()) << value;
    }
}

TEST_F(ClientSdlRuntime, UiScaleDefaultsToDisplayAndRejectsMalformedOverrides)
{
    ASSERT_TRUE(SDL_Init(SDL_INIT_VIDEO));
    auto* window = SDL_CreateWindow("scale", 320, 200, SDL_WINDOW_HIGH_PIXEL_DENSITY);
    ASSERT_NE(window, nullptr);
    const auto destroy = create_scope_exit([&] { SDL_DestroyWindow(window); });
    std::optional<std::string> previous;
    if (const auto* value = std::getenv("ROLLNW_TOOLSET_UI_SCALE")) { previous = value; }
    const auto restore = create_scope_exit([&] {
        if (previous) {
            SDL_setenv_unsafe("ROLLNW_TOOLSET_UI_SCALE", previous->c_str(), 1);
        } else {
            SDL_unsetenv_unsafe("ROLLNW_TOOLSET_UI_SCALE");
        }
    });
    ASSERT_EQ(SDL_unsetenv_unsafe("ROLLNW_TOOLSET_UI_SCALE"), 0);
    const float display_scale = SDL_GetWindowDisplayScale(window);
    ASSERT_GT(display_scale, 0.0f);
    EXPECT_FLOAT_EQ(nw::toolset::client_ui_scale(window), display_scale);
    EXPECT_FLOAT_EQ(nw::toolset::client_ui_scale(nullptr), 1.0f);
    for (const auto* value : {"", "0", "-1", "nan", "inf", "1.5oops", "1e999", "1e30", "1e-30", "4.1"}) {
        ASSERT_EQ(SDL_setenv_unsafe("ROLLNW_TOOLSET_UI_SCALE", value, 1), 0);
        EXPECT_FLOAT_EQ(nw::toolset::client_ui_scale(window), display_scale) << value;
    }
    for (const auto* value : {"1", "1.5", "1.844", "2"}) {
        ASSERT_EQ(SDL_setenv_unsafe("ROLLNW_TOOLSET_UI_SCALE", value, 1), 0);
        EXPECT_FLOAT_EQ(nw::toolset::client_ui_scale(window), std::strtof(value, nullptr));
    }
}

TEST_F(ClientSdlRuntime, InvalidDriverReturnsFailureWithoutAWindow)
{
    ASSERT_TRUE(SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "client-sdl-no-such-driver"));
    nw::toolset::ClientSdlRuntime runtime;
    EXPECT_FALSE(runtime.initialize_video("test-version", "org.rollnw.client.tests"));
    EXPECT_EQ(runtime.window(), nullptr);
    runtime.shutdown();
    EXPECT_EQ(SDL_WasInit(SDL_INIT_VIDEO), 0);
}

TEST_F(ClientSdlRuntime, FailedWindowAcquisitionCannotLeaveOwnedVideoLiveAfterDestruction)
{
    {
        nw::toolset::ClientSdlRuntime runtime;
        ASSERT_TRUE(runtime.initialize_video("test-version", "org.rollnw.client.tests"));
        ASSERT_STREQ(SDL_GetCurrentVideoDriver(), "dummy");
        EXPECT_FALSE(runtime.create_window());
    }
    EXPECT_EQ(SDL_WasInit(0), 0);
}

TEST_F(ClientSdlRuntime, InvalidAndRepeatedAcquisitionRejectWithoutChangingLiveOwnership)
{
    nw::toolset::ClientSdlRuntime runtime;
    EXPECT_FALSE(runtime.create_window());
    EXPECT_EQ(SDL_WasInit(0), 0);
    ASSERT_TRUE(runtime.initialize_video("first-version", "org.rollnw.client.tests"));
    EXPECT_FALSE(runtime.initialize_video("other-version", "org.rollnw.client.other"));
    EXPECT_STREQ(SDL_GetAppMetadataProperty(SDL_PROP_APP_METADATA_VERSION_STRING), "first-version");
    EXPECT_NE(SDL_WasInit(SDL_INIT_VIDEO), 0);
    {
        nw::toolset::ClientSdlRuntime untouched;
        EXPECT_FALSE(untouched.create_window());
    }
    EXPECT_NE(SDL_WasInit(SDL_INIT_VIDEO), 0);
    runtime.shutdown();
    EXPECT_EQ(SDL_WasInit(0), 0);
    EXPECT_FALSE(runtime.create_window());
    // SDL_Quit resets hints; the restart must configure its dummy driver again.
    ASSERT_TRUE(SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy"));
    EXPECT_TRUE(runtime.initialize_video("fresh-version", "org.rollnw.client.tests"));
}

TEST_F(ClientSdlRuntime, FailedVideoAcquisitionUnwindsAndAFreshOwnerCanStart)
{
    ASSERT_TRUE(SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "client-sdl-no-such-driver"));
    {
        nw::toolset::ClientSdlRuntime runtime;
        EXPECT_FALSE(runtime.initialize_video("test-version", "org.rollnw.client.tests"));
        EXPECT_FALSE(runtime.create_window());
    }
    EXPECT_EQ(SDL_WasInit(0), 0);
    ASSERT_TRUE(SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy"));
    {
        nw::toolset::ClientSdlRuntime fresh;
        EXPECT_TRUE(fresh.initialize_video("test-version", "org.rollnw.client.tests"));
    }
    EXPECT_EQ(SDL_WasInit(0), 0);
}

TEST_F(ClientSdlRuntime, KernelAndNativePayloadsCloseBeforeProcessVideo)
{
    auto& config = nw::kernel::config();
    const auto install = config.install_path();
    const auto user = config.user_path();
    const auto options = config.options();
    const auto restore = create_scope_exit([&] {
        nw::kernel::services().shutdown();
        config.set_paths(install, user);
        config.initialize(options);
    });
    nw::kernel::services().shutdown();
    const auto generation = nw::kernel::services().generation();
    {
        nw::toolset::ClientSdlRuntime desktop;
        {
            nw::toolset::ClientKernelRuntime kernel{install, user};
            EXPECT_GT(nw::kernel::services().generation(), generation);
            EXPECT_NE(nw::kernel::services().get<nw::smalls::Runtime>(), nullptr);
            EXPECT_NE(nw::kernel::services().get<nw::ResourceManager>(), nullptr);
            ASSERT_TRUE(desktop.initialize_video("test-version", "org.rollnw.client.tests"));
            nw::toolset::LoadingViewState loading;
            loading.open_module_dialog_event = SDL_RegisterEvents(1);
            ASSERT_NE(loading.open_module_dialog_event, 0);
            const char* canceled_files[]{nullptr};
            auto* request = new nw::toolset::OpenModuleDialogRequest{
                loading.open_module_dialog_event, loading.native_dialog_delivery};
            nw::toolset::open_module_dialog_callback(request, canceled_files, 0);
            EXPECT_EQ(nw::toolset::close_loading_dialog_delivery(loading), 1);
        }
        EXPECT_EQ(nw::kernel::services().get<nw::smalls::Runtime>(), nullptr);
        EXPECT_EQ(nw::kernel::services().get<nw::ResourceManager>(), nullptr);
        EXPECT_NE(SDL_WasInit(SDL_INIT_VIDEO), 0);
    }
    EXPECT_EQ(SDL_WasInit(0), 0);
}
