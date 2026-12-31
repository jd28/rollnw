#include "client_system_interface.hpp"

#include "../ui/rml_generated_texture.hpp"

#include <nw/formats/Image.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <array>
#include <string_view>

namespace nw::toolset {
namespace {

struct GameCursorSpec {
    std::string_view role;
    const char* fallback;
    bool centered_hotspot;
};

constexpr std::array<GameCursorSpec, 28> kGameCursorSpecs{{
    {"game_default", "arrow", false},
    {"game_walk", "arrow", true},
    {"game_nowalk", "unavailable", true},
    {"game_door", "pointer", true},
    {"game_lock", "pointer", true},
    {"game_trap", "pointer", true},
    {"game_transition", "pointer", true},
    {"game_use", "pointer", true},
    {"game_pickup", "pointer", true},
    {"game_talk", "pointer", true},
    {"game_attack", "cross", true},
    {"game_magic", "game_use", true},
    {"game_hold_00", "move", true},
    {"game_hold_01", "move", true},
    {"game_hold_02", "move", true},
    {"game_hold_03", "move", true},
    {"game_hold_04", "move", true},
    {"game_hold_05", "move", true},
    {"game_hold_06", "move", true},
    {"game_hold_07", "move", true},
    {"game_hold_08", "move", true},
    {"game_hold_09", "move", true},
    {"game_hold_10", "move", true},
    {"game_hold_11", "move", true},
    {"game_hold_12", "move", true},
    {"game_hold_13", "move", true},
    {"game_hold_14", "move", true},
    {"game_hold_15", "move", true},
}};

size_t find_game_cursor_slot(std::string_view cursor_name) noexcept
{
    if (!cursor_name.starts_with("game_")) {
        return kGameCursorSpecs.size();
    }
    for (size_t i = 0; i < kGameCursorSpecs.size(); ++i) {
        if (kGameCursorSpecs[i].role == cursor_name) {
            return i;
        }
    }
    return kGameCursorSpecs.size();
}

SDL_Cursor* build_sdl_cursor_from_image(const nw::Image& image, bool centered_hotspot)
{
    RmlGeneratedTexture rgba;
    if (!copy_image_rgba(image, image.is_bio_dds(), rgba)
        || rgba.width == 0 || rgba.height == 0
        || rgba.width > 128 || rgba.height > 128) {
        return nullptr;
    }

    SDL_Surface* surface = SDL_CreateSurfaceFrom(
        static_cast<int>(rgba.width),
        static_cast<int>(rgba.height),
        SDL_PIXELFORMAT_RGBA32,
        rgba.rgba.data(),
        static_cast<int>(rgba.width * 4u));
    if (!surface) {
        return nullptr;
    }

    // A pointing tip can occupy the very first pixel of the profile art.
    // Keep that pixel under the mouse when switching between arrow and hand.
    // Padded symbols keep their centered hotspot, including the built-in walk icon.
    const bool corner_tip = rgba.rgba[3] == 255 && rgba.rgba[rgba.width * 4u - 1] == 0;
    const int hot_x = centered_hotspot && !corner_tip ? static_cast<int>(rgba.width / 2u) : 0;
    const int hot_y = centered_hotspot && !corner_tip ? static_cast<int>(rgba.height / 2u) : 0;
    SDL_Cursor* cursor = SDL_CreateColorCursor(surface, hot_x, hot_y);
    SDL_DestroySurface(surface);
    return cursor;
}

} // namespace

ClientSystemInterface::~ClientSystemInterface()
{
    clear_custom_cursors();
}

void ClientSystemInterface::set_ui_dir(std::filesystem::path ui_dir)
{
    ui_dir_ = std::move(ui_dir);
    clear_custom_cursors();
}

void ClientSystemInterface::clear_custom_cursors() noexcept
{
    for (auto& entry : game_cursors_) {
        if (entry.cursor) {
            SDL_DestroyCursor(entry.cursor);
            entry.cursor = nullptr;
        }
        entry.attempted = false;
    }
    profile_bindings_loaded_ = false;
    for (auto& name : profile_overrides_) {
        name.clear();
    }
    active_cursor_name_.clear();
}

void ClientSystemInterface::ensure_profile_bindings()
{
    if (profile_bindings_loaded_) {
        return;
    }
    profile_bindings_loaded_ = true;
    static_assert(kGameCursorCount == kGameCursorSpecs.size());
    std::array<std::string_view, kGameCursorCount> roles{};
    for (size_t i = 0; i < kGameCursorCount; ++i) {
        roles[i] = kGameCursorSpecs[i].role;
    }
    (void)kernel::runtime().profile_cursor_resources(roles, profile_overrides_);
}

SDL_Cursor* ClientSystemInterface::resolve_game_cursor(size_t slot)
{
    if (slot >= game_cursors_.size()) {
        return nullptr;
    }
    auto& entry = game_cursors_[slot];
    if (entry.attempted) {
        return entry.cursor;
    }
    entry.attempted = true;

    const auto& spec = kGameCursorSpecs[slot];
    ensure_profile_bindings();

    // 1. Optional profile-provided cursor asset (resolved through active resman).
    if (!profile_overrides_[slot].empty()) {
        if (auto image = kernel::resman().texture(Resref{profile_overrides_[slot]})) {
            entry.cursor = build_sdl_cursor_from_image(*image, spec.centered_hotspot);
            if (entry.cursor) {
                return entry.cursor;
            }
        }
    }

    // 2. Built-in rollnw generic cursor asset under <ui_dir>/cursors/<role>.png.
    if (!ui_dir_.empty()) {
        std::filesystem::path icon_path = ui_dir_ / "cursors" / (std::string{spec.role} + ".png");
        std::error_code ec;
        if (std::filesystem::is_regular_file(icon_path, ec)) {
            nw::Image image{icon_path, false};
            if (image.valid()) {
                entry.cursor = build_sdl_cursor_from_image(image, spec.centered_hotspot);
            }
        }
    }

    return entry.cursor;
}

void ClientSystemInterface::SetMouseCursor(const Rml::String& cursor_name)
{
    requested_cursor_name_ = cursor_name;
}

void ClientSystemInterface::apply_mouse_cursor(const char* play_cursor)
{
    auto key = play_cursor ? std::string_view{play_cursor} : std::string_view{requested_cursor_name_};
    if (key == active_cursor_name_) {
        return;
    }

    active_cursor_name_.assign(key);
    const size_t slot = find_game_cursor_slot(key);
    if (slot < kGameCursorSpecs.size()) {
        if (SDL_Cursor* cursor = resolve_game_cursor(slot)) {
            SDL_SetCursor(cursor);
            return;
        }
        key = kGameCursorSpecs[slot].fallback;
        if (key.starts_with("game_")) {
            if (auto* cursor = resolve_game_cursor(find_game_cursor_slot(key))) {
                SDL_SetCursor(cursor);
                return;
            }
            key = "arrow";
        }
    }

    // SDL can provide a default cursor even when its video driver cannot
    // create the system arrow requested by the RmlUi backend.
    if (key.empty() || key == "arrow") {
        if (auto* cursor = SDL_GetDefaultCursor()) {
            SDL_SetCursor(cursor);
            return;
        }
    }
    SystemInterface_SDL::SetMouseCursor(Rml::String{key});
}

} // namespace nw::toolset
