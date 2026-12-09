#pragma once

#include "project.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::toolset {

inline constexpr size_t kMaxLauncherInstalledModules = 256;

enum class LauncherPane : uint8_t {
    play = 0,
    build = 1,
    direct = 2,
};

enum class LauncherSessionSource : uint8_t {
    local = 0,
    server = 1,
};

enum class LauncherTargetKind : uint8_t {
    invalid = 0,
    endpoint = 1,
    module_file = 2,
    project_dir = 3,
};

struct LauncherTargetResolution {
    LauncherTargetKind kind = LauncherTargetKind::invalid;
    std::string normalized_target;
    std::string display_name;
    std::string error;

    [[nodiscard]] bool valid() const noexcept { return kind != LauncherTargetKind::invalid; }
};

struct LauncherModuleEntry {
    std::string name;
    std::string path;

    bool operator==(const LauncherModuleEntry&) const = default;
};

struct LauncherImportModalState {
    bool open = false;
    std::string source_path;
    std::string destination_parent;
    std::string status_message;
    bool status_is_error = false;
    bool importing = false;
};

// Pure headless state for the Play / Build / Direct landing screen.
// Zero SDL, RmlUi, or renderer dependencies.
struct LauncherState {
    LauncherPane active_pane = LauncherPane::play;
    LauncherSessionSource session_source = LauncherSessionSource::local;
    std::vector<LauncherModuleEntry> installed_modules;
    std::string play_target;
    std::string build_target;
    std::string direct_target;
    std::string server_target;
    std::string status_message;
    bool status_is_error = false;
    bool module_dropdown_open = false;
    LauncherImportModalState import_modal;
    uint64_t revision = 1;
};

// Discovers .mod files inside the given modules directory (non-recursive,
// sorted case-insensitively by module stem, bounded to kMaxLauncherInstalledModules).
// Missing or unreadable directories return an empty vector cleanly.
[[nodiscard]] std::vector<LauncherModuleEntry> discover_installed_modules(
    const std::filesystem::path& modules_dir);

// Batch transform: validates and classifies raw launcher target strings into
// host:port endpoints, existing .mod files, or valid rollnw project folders.
// Mismatched span sizes clear outputs and return false. Invalid, empty, or
// missing paths populate explicit error diagnostics without throwing.
bool resolve_launcher_targets(std::span<const std::string_view> raw_targets,
    std::span<LauncherTargetResolution> out_results);

// Singular wrapper (count = 1) over resolve_launcher_targets.
[[nodiscard]] LauncherTargetResolution resolve_launcher_target(std::string_view raw_target);

void select_launcher_pane(LauncherState& state, LauncherPane pane) noexcept;
void select_launcher_source(LauncherState& state, LauncherSessionSource source) noexcept;
void set_launcher_installed_modules(LauncherState& state, std::vector<LauncherModuleEntry> modules);
void set_launcher_target(LauncherState& state, std::string target);
void set_launcher_server_target(LauncherState& state, std::string target);
void set_launcher_module_dropdown_open(LauncherState& state, bool open) noexcept;
void set_launcher_status(LauncherState& state, std::string message, bool is_error);
void clear_launcher_status(LauncherState& state) noexcept;
void open_launcher_import_modal(LauncherState& state);
void close_launcher_import_modal(LauncherState& state) noexcept;
void set_launcher_import_source(LauncherState& state, std::string path);
void set_launcher_import_destination(LauncherState& state, std::string parent_dir);
void set_launcher_import_status(LauncherState& state, std::string message, bool is_error, bool importing);

[[nodiscard]] std::string launcher_import_destination_preview(const LauncherImportModalState& modal);
[[nodiscard]] std::string_view active_launcher_target(const LauncherState& state) noexcept;
[[nodiscard]] std::string launcher_selected_module_label(const LauncherState& state);
[[nodiscard]] std::string_view launcher_pane_title(LauncherPane pane, LauncherSessionSource source) noexcept;
[[nodiscard]] std::string_view launcher_pane_cta(LauncherPane pane, LauncherSessionSource source) noexcept;
[[nodiscard]] std::string_view launcher_recent_heading(LauncherPane pane, LauncherSessionSource source) noexcept;

// Prefills empty Play/Direct module targets from installed modules (or recent
// local modules/projects) and server_target from recent server entries.
void seed_launcher_default_targets(LauncherState& state, std::span<const RecentProjectEntry> recents);

// Renders RML markup for the installed-module dropdown popup.
[[nodiscard]] std::string build_launcher_module_menu_markup(const LauncherState& state);

// Renders RML markup for the launcher's Recent list filtered to the active pane/source.
[[nodiscard]] std::string build_launcher_recent_markup(
    std::span<const RecentProjectEntry> recents, LauncherPane pane, LauncherSessionSource source);

} // namespace nw::toolset
