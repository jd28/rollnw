#pragma once

#include "play_sounds.hpp"

#include <nw/gameplay/actions.hpp>

#include "viewport_rect.hpp"

#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectHandle.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace nw::gfx {
struct CommandList;
struct Context;
}

namespace nw::render::viewer {
struct AreaTilePreviewRow;
struct ViewerFrameStats;
class ViewerSession;
}

namespace nw {
struct EffectVisual;
struct VisualCue;
}

namespace nw::toolset {
struct AreaTileGridSource;
class ObjectDocument;
enum class PreviewActorLocomotion : uint8_t;
struct PreviewItemWorldView;
struct PreviewCameraState;
struct PreviewDoorVisualState;
struct PreviewNavigationDebugView;
struct AreaTileCrosserEdge;
struct BrowserSession;
struct BrowserViews;
struct BrowserAreaLoading;
struct BrowserObjectLoading;
struct BrowserAreaPresentation;
}

class ClientViewerViewport {
public:
    explicit ClientViewerViewport(nw::gfx::Context* context);
    ~ClientViewerViewport();

    ClientViewerViewport(const ClientViewerViewport&) = delete;
    ClientViewerViewport& operator=(const ClientViewerViewport&) = delete;

    bool warm_runtime(const std::filesystem::path& project_dir, uint64_t module_generation);

    [[nodiscard]] bool render(nw::gfx::CommandList* command_list,
        const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view area_resource,
        nw::toolset::ObjectDocument& document,
        ClientViewportRect viewport,
        int32_t dt_ms);
    // Explicit prepared consumer entry point. Caller pumps transport, owns the
    // loading/presentation records and cancels/closes them before cache teardown.
    // Returns true when an installed scene was drawn (including one retained
    // during replacement). No ObjectDocument or local object publication.
    [[nodiscard]] bool render_browser_area(nw::gfx::CommandList* command_list,
        nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
        nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        uint64_t now_ms, ClientViewportRect viewport, int32_t dt_ms);
    // Once per frame, before consumer updates and draw recording. Advances area
    // loading without ticking/drawing. Borrow only for this frame, never across
    // another prepare, clear/shutdown or resource/project replacement.
    [[nodiscard]] nw::render::viewer::ViewerSession* prepare_browser_area(
        nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
        nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        uint64_t now_ms, ClientViewportRect viewport);
    // Draw the still-current external area after workbench updates. No loading
    // step or native fallback. Caller must finish visual changes before this call.
    [[nodiscard]] bool draw_browser_area(nw::gfx::CommandList* command_list,
        const nw::toolset::BrowserSession& browser, const nw::toolset::BrowserViews& views,
        const nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation, ClientViewportRect viewport, int32_t dt_ms);
    // Live-play external area entry points. Ensure ViewerDevice/ViewerSession exist
    // without requiring a local project mount; apply gameplay render policy (no editor
    // helpers/gizmos/tile grid). Borrow is frame-scoped and invalidated by clear/shutdown.
    [[nodiscard]] nw::render::viewer::ViewerSession* prepare_live_area(ClientViewportRect viewport);
    [[nodiscard]] bool draw_live_area(nw::gfx::CommandList* command_list,
        uint64_t expected_scene_generation, ClientViewportRect viewport, int32_t dt_ms);
    // Picks a visible area object at pixel coordinates without mutating editor selection.
    // When candidates is non-empty, restricts picking to valid installed candidate handles.
    [[nodiscard]] nw::ObjectHandle pick_live_area_object(
        float pixel_x, float pixel_y, ClientViewportRect viewport,
        std::span<const nw::ObjectHandle> candidates = {});
    [[nodiscard]] bool render_preview(nw::gfx::CommandList* command_list,
        const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view resource_path,
        nw::toolset::ObjectDocument& document,
        ClientViewportRect viewport,
        int32_t dt_ms);
    [[nodiscard]] bool prepare_preview(const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view resource_path,
        nw::toolset::ObjectDocument& document);
    bool render_item_preview(nw::gfx::CommandList* command_list,
        nw::ObjectHandle object, nw::ObjectHandle item, uint64_t revision,
        ClientViewportRect viewport, int32_t dt_ms);
    // Borrow ends before renderer/device teardown; prepare creates only the
    // separate Item session. Received scenes never enter native object loading.
    nw::render::viewer::ViewerSession* prepare_item_viewport();
    nw::render::viewer::ViewerSession* item_viewer_session() noexcept;
    bool render_prepared_item(nw::gfx::CommandList* command_list,
        nw::ObjectHandle item, uint64_t scene_generation, bool mannequin,
        ClientViewportRect viewport, int32_t dt_ms);
    bool drag_item_preview(float dx, float dy);
    bool zoom_item_preview(float delta);
    void clear();
    // Synchronous root-composition borrow for cancelling consumers before clear.
    // Never retain across prepare, clear, resource replacement or shutdown.
    [[nodiscard]] nw::render::viewer::ViewerSession* prepare_browser_object(
        nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
        nw::toolset::BrowserObjectLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        uint64_t now_ms, ClientViewportRect viewport);
    [[nodiscard]] bool draw_browser_object(nw::gfx::CommandList* command_list,
        const nw::toolset::BrowserSession& browser, const nw::toolset::BrowserViews& views,
        const nw::toolset::BrowserObjectLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        ClientViewportRect viewport, int32_t dt_ms);
    nw::render::viewer::ViewerSession* browser_viewer_session() noexcept;
    nw::render::viewer::ViewerSession* play_preview_session() noexcept;
    bool begin_browser_play_preview(std::string_view area_resource);
    void shutdown();
    bool drag(ClientViewportDragMode mode, float delta_x, float delta_y, ClientViewportRect viewport);
    bool select_area_object(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport,
        ClientAreaSelectionTarget target);
    [[nodiscard]] std::optional<ClientAreaTileHit> area_tile_hit(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport);
    bool set_area_object_selection(nw::ObjectHandle object) noexcept;
    [[nodiscard]] uint32_t active_area_debug_subindex(
        nw::ObjectHandle object) const noexcept;
    bool focus_area_object_selection() noexcept;
    nw::ObjectHandle update_area_hover(
        std::optional<glm::vec2> pixel, ClientViewportRect viewport);
    [[nodiscard]] std::optional<ClientViewportRay> viewport_ray(
        float pixel_x, float pixel_y, ClientViewportRect viewport);
    [[nodiscard]] std::optional<glm::vec3> area_surface_point(
        float pixel_x, float pixel_y, ClientViewportRect viewport);
    [[nodiscard]] std::optional<ClientAreaDoorHit> area_door_hit(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport,
        std::span<const nw::ObjectHandle> doors);
    bool preview_area_object_spatial(const nw::ObjectSpatialState& spatial);
    bool append_area_object_previews(
        std::span<const nw::ObjectHandle> objects, float opacity);
    bool begin_toolset_preview_visuals(
        std::span<const nw::ObjectHandle> objects,
        std::span<const nw::toolset::PreviewDoorVisualState> doors,
        const nw::toolset::PreviewCameraState& camera,
        const nw::toolset::PreviewItemWorldView& items);
    bool update_toolset_preview_items(const nw::toolset::PreviewItemWorldView& items,
        const nw::gameplay::ActorActionResult& result);
    bool update_toolset_preview_visuals(
        std::span<const nw::ObjectSpatialState> spatial_rows,
        std::span<const nw::toolset::PreviewActorLocomotion> locomotion_rows,
        std::span<const nw::gameplay::ActorActionState> actions,
        std::span<const nw::VisualCue> visuals, std::span<const nw::EffectVisual> effects,
        nw::toolset::PlaySounds& sounds,
        std::span<const nw::toolset::PreviewDoorVisualState> doors,
        const nw::toolset::PreviewCameraState& camera);
    bool update_toolset_preview_navigation_debug(
        const nw::toolset::PreviewNavigationDebugView& view);
    bool update_area_region_preview(
        std::span<const glm::vec3> points,
        std::optional<glm::vec3> hover,
        bool closing_valid);
    bool update_area_tile_preview(
        nw::ObjectHandle area,
        std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
        bool paintable = true,
        bool replace_tiles = true,
        std::optional<uint32_t> anchor_tile_index = std::nullopt,
        std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges = {});
    bool update_area_tile_preview(
        const nw::toolset::AreaTileGridSource& area,
        std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
        bool paintable = true,
        bool replace_tiles = true,
        std::optional<uint32_t> anchor_tile_index = std::nullopt,
        std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges = {});
    bool end_toolset_preview_visuals() noexcept;
    [[nodiscard]] std::optional<glm::vec3> area_camera_focus() const noexcept;
    bool sync_area_object_spatial(nw::ObjectHandle object);
    bool synchronize_live_area(nw::ObjectHandle area, nw::ObjectHandle selected_object);
    bool refresh_live_area_tiles(
        nw::ObjectHandle area, std::span<const uint32_t> tile_indices);
    bool refresh_live_area_weather(nw::ObjectHandle area);
    bool rebuild_live_object(nw::ObjectHandle object);
    bool refresh_live_object_visual(nw::ObjectHandle object);
    bool refresh_live_debug_geometry(nw::ObjectHandle object);
    bool clear_area_object_selection() noexcept;
    bool zoom(float wheel_delta, ClientViewportRect viewport);
    bool camera_command(ClientViewportCameraCommand command, float scale, ClientViewportRect viewport);
    void set_area_options(const ClientAreaViewerOptions& options) noexcept;
    [[nodiscard]] ClientAreaViewerOptions area_options() const noexcept;
    void set_area_lights_enabled(bool enabled) noexcept;
    [[nodiscard]] bool area_lights_enabled() const noexcept;
    [[nodiscard]] const nw::render::viewer::ViewerFrameStats* last_frame_stats() const noexcept;
    [[nodiscard]] nw::ObjectHandle active_object() const noexcept;
    [[nodiscard]] nw::ObjectHandle area_object() const noexcept;
    [[nodiscard]] bool matches_area_resource(std::string_view area_resource) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
