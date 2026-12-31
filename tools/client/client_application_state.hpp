#pragma once

#include "area_object_editor.hpp"
#include "area_tile_editor.hpp"
#include "browser_area_loading.hpp"
#include "browser_area_objects.hpp"
#include "browser_home.hpp"
#include "browser_membership_assets.hpp"
#include "browser_object_loading.hpp"
#include "browser_preview_assets.hpp"
#include "browser_tile_edits.hpp"
#include "browser_view.hpp"
#include "browser_workbench.hpp"
#include "client_input.hpp"
#include "client_metrics.hpp"
#include "command_view.hpp"
#include "dialog_view.hpp"
#include "launcher_state.hpp"
#include "launcher_view.hpp"
#include "live_play_hud_view.hpp"
#include "live_play_runtime.hpp"
#include "loading_view.hpp"
#include "local_server.hpp"
#include "object_workbench_view.hpp"
#include "play_preview_view.hpp"
#include "project_resource_drag.hpp"
#include "rml_smalls_bridge.hpp"
#include "rml_smalls_data_model.hpp"
#include "rml_smalls_language_binding.hpp"
#include "runtime_input.hpp"
#include "shell_controller.hpp"
#include "shell_view.hpp"
#include "toolset_backend.hpp"
#include "viewport_pointer_drag.hpp"
#include "workspace_view.hpp"

#include <filesystem>
#include <memory>

// Root composition only. Feature sources must not include this private header.
// One application owns these exact existing feature states; stable addresses and
// field/destruction order are required by backend/SDK/texture bindings. This is
// one process coordinator, not a protocol passed into feature implementations.
namespace nw::toolset::client_application_detail {

enum class ClientMode : uint8_t {
    launcher = 0,
    editor_workspace = 1,
    live_play = 2,
};

struct ClientApplicationState {
    ClientMode mode = ClientMode::launcher;
    nw::toolset::LauncherState launcher;
    nw::toolset::LauncherView launcher_view;
    nw::toolset::LivePlayRuntime live_play;
    nw::toolset::LivePlayHudView live_play_hud;
    nw::toolset::LocalServer live_local_server;
    std::vector<uint32_t> live_dm_sidebar_area_slots;
    uint64_t live_dm_sidebar_revision = UINT64_MAX;
    std::string live_dm_sidebar_query;
    nw::toolset::RmlSmallsBridge smalls;
    nw::toolset::ToolsetBackend backend;
    nw::toolset::ShellController shell;
    nw::toolset::ShellViewState shell_view;
    nw::toolset::PlayPreviewState play_preview;
    nw::toolset::GroundAim ground_aim;
    nw::toolset::RuntimeInputState runtime_input;
    nw::toolset::WorkspaceState workspace;
    nw::toolset::WorkspaceViewState workspace_view;
    nw::toolset::BrowserViewState browser;
    nw::toolset::CommandViewState command_view;
    nw::toolset::LoadingViewState loading;
    nw::toolset::DialogViewState dialog_view;
    nw::toolset::AreaTileEditorState area_tile_editor;
    AreaWorkspaceSurface area_workspace_surface
        = AreaWorkspaceSurface::properties;
    std::unique_ptr<nw::toolset::RmlSmallsLanguageBinding> rml_smalls_binding;
    std::unique_ptr<nw::toolset::RmlSmallsDataModel> rml_smalls_data_model;
    uint64_t observed_object_mutation_epoch = 0;
    uint64_t observed_area_structure_epoch = 0;
    nw::ObjectHandle stale_area_viewport{};
    bool backend_ready = false;
    bool quit_requested = false;
    bool return_to_launcher_requested = false;
    std::filesystem::path client_executable;
    nw::toolset::ClientPointerOwner viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
    bool viewer_viewport_focused = false;
    nw::toolset::AreaObjectDragState area_object_drag;
    nw::toolset::AreaObjectPlacementState area_object_placement;
    nw::toolset::ProjectBlueprintDragState project_blueprint_drag;
    nw::toolset::ManagedListReorderState managed_list_reorder;
    ClientViewportDragMode viewer_viewport_drag_mode = ClientViewportDragMode::look;
    Rml::Vector2f viewer_viewport_last_point;
    nw::toolset::ClientMetricsState metrics;
    bool workspace_hover_refresh_pending = false;
    Rml::Vector2f workspace_hover_refresh_point;
    nw::toolset::ObjectWorkbenchViewState workbench;
    BrowserAreaLoading browser_area_loading;
    std::optional<NwnTileAssets> browser_tile_assets;
    BrowserMembershipAssets browser_membership_assets;
    BrowserPreviewAssets browser_placement_assets;
    uint64_t browser_placement_request = 0;
    Rml::Vector2f browser_placement_point;
    bool browser_placement_released = false;
    server::ViewTransferKey browser_tile_assets_key;
    BrowserObjectLoading browser_object_loading;
    BrowserAreaPresentation browser_area;
    std::optional<BrowserAreaSelection> browser_drag_selection;
    std::optional<BrowserAreaSelection> browser_member_selection;
    std::optional<BrowserCreationSelection> browser_creation_selection;
    std::optional<BrowserAreaSelection> browser_tile_selection;
    std::optional<BrowserTilePreview> browser_tile_preview;
    ClientAreaColorPreview browser_color_preview;
    std::optional<BrowserAreaSelection> browser_area_refresh_selection;
    std::optional<BrowserTextSelection> browser_area_refresh_text;
    std::optional<BrowserWorkbenchRestore> browser_workbench_restore;
    BrowserAreaObjects browser_area_objects;
    BrowserWorkbench browser_workbench;
    BrowserHome browser_home;
    BrowserWorkbenchBindings browser_bindings;
    uint64_t browser_bindings_generation = 0, browser_area_open = 0;
    std::filesystem::path warmed_viewer_project_dir;
    uint64_t warmed_viewer_generation = 0;
    ClientViewportRect browser_viewport_rect{0, 0, 1, 1};
    std::string browser_area_path, browser_diagnostic;
    std::string rendered_authoring_notice;
};

} // namespace nw::toolset::client_application_detail
