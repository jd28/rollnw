#pragma once

#include "launcher_state.hpp"

#include <RmlUi/Core/Types.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace Rml {
class Element;
class ElementDocument;
}

namespace nw::toolset {

enum class LauncherActionKind : uint8_t {
    none = 0,
    select_pane,
    select_source,
    toggle_module_dropdown,
    select_installed_module,
    close_module_dropdown,
    launch_play,
    launch_build,
    launch_direct,
    connect_server,
    open_build_project,
    open_build_import,
    import_browse_source,
    import_browse_destination,
    import_start,
    import_close,
    open_recent,
    remove_recent,
    browse_module,
    browse_project,
};

struct LauncherAction {
    LauncherActionKind kind = LauncherActionKind::none;
    LauncherPane pane = LauncherPane::play;
    LauncherSessionSource source = LauncherSessionSource::local;
    std::string target;
    size_t index = SIZE_MAX;
};

struct LauncherView {
    Rml::ElementDocument* document = nullptr;
    uint64_t synced_revision = 0;
    size_t synced_recent_hash = 0;
    bool visible = false;
};

// Synchronizes launcher.rml DOM elements from LauncherState and recent entries.
// Rewrites DOM content only when state/recents/visibility change.
void sync_launcher_document(LauncherView& view, const LauncherState& state,
    std::span<const RecentProjectEntry> recents, std::string_view version, bool active);

// Reads the current value of #launcher_server_input from launcher.rml if present.
[[nodiscard]] std::string read_launcher_server_input(const LauncherView& view);

// Pure RmlUi click classifier: maps a clicked element inside launcher.rml into
// a concrete LauncherAction without mutating application state.
[[nodiscard]] LauncherAction capture_launcher_click(Rml::Element* hit,
    const LauncherState& state, std::span<const RecentProjectEntry> recents);

} // namespace nw::toolset
