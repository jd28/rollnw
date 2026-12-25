#pragma once

#include <RmlUi_Platform_SDL.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace nw::toolset {

// SDL RmlUi SystemInterface extended with lazy semantic game-cursor loading.
// Resolution order for semantic `game_*` cursor roles:
//   1. Active profile override via `Runtime::profile_cursor_resources` + resman
//   2. Built-in rollnw icon under `<ui_dir>/cursors/<role>.png`
//   3. Standard OS cursor fallback
class ClientSystemInterface final : public SystemInterface_SDL {
public:
    ClientSystemInterface() = default;
    ~ClientSystemInterface() override;

    void set_ui_dir(std::filesystem::path ui_dir);
    void clear_custom_cursors() noexcept;

    // RmlUi and SDL events may request several cursors before the frame's
    // world hit is known. Apply just the final choice to the single window.
    void SetMouseCursor(const Rml::String& cursor_name) override;
    void apply_mouse_cursor(const char* play_cursor = nullptr);

private:
    static constexpr size_t kGameCursorCount = 27;

    struct CachedCursor {
        SDL_Cursor* cursor = nullptr;
        bool attempted = false;
    };

    void ensure_profile_bindings();
    SDL_Cursor* resolve_game_cursor(size_t slot);

    std::filesystem::path ui_dir_;
    bool profile_bindings_loaded_ = false;
    std::array<std::string, kGameCursorCount> profile_overrides_{};
    std::array<CachedCursor, kGameCursorCount> game_cursors_{};
    Rml::String requested_cursor_name_;
    Rml::String active_cursor_name_;
};

} // namespace nw::toolset
