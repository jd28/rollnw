#pragma once

#include "play_sounds.hpp"

#include <nw/gameplay/actions.hpp>

#include "../ui/rml_generated_texture.hpp"
#include "viewport_rect.hpp"

#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
#include "renderer_nwgfx.hpp"
#endif

#include <SDL3/SDL.h>

#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectHandle.hpp>

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace Rml {
class Context;
class RenderInterface;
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

namespace nw::render::viewer {
struct AreaTilePreviewRow;
struct ViewerFrameStats;
class ViewerSession;
}

class ClientRenderer {
public:
    bool initialize(SDL_Window* window);
    void bootstrap_swapchain(uint32_t& width, uint32_t& height);
    void on_resize(uint32_t width, uint32_t height, Rml::Context* context);
    bool ensure_swapchain(SDL_Window* window, uint32_t& width, uint32_t& height, Rml::Context* context);

    bool is_swapchain_valid() const;
    Rml::RenderInterface* render_interface();
    void set_rml_generated_textures(
        const std::vector<nw::toolset::RmlGeneratedTexture>* item_icons,
        const std::vector<nw::toolset::RmlGeneratedTexture>* area_tiles,
        const std::vector<nw::toolset::RmlGeneratedTexture>* item_preview = nullptr) noexcept;
    void begin_frame();
    void ensure_frame_color_initialized();
    bool warm_viewer_runtime(const std::filesystem::path& project_dir, uint64_t module_generation);
    [[nodiscard]] bool render_area_viewport(const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view area_resource,
        nw::toolset::ObjectDocument& document,
        ClientViewportRect viewport,
        int32_t dt_ms);
    // Explicit server consumer; caller owns lifecycle/diagnostic records. The
    // native active-object accessors remain empty for this external scene.
    [[nodiscard]] bool render_browser_area_viewport(nw::toolset::BrowserSession& session,
        nw::toolset::BrowserViews& views, nw::toolset::BrowserAreaLoading& loading,
        nw::toolset::BrowserAreaPresentation& presentation, uint64_t now_ms,
        ClientViewportRect viewport, int32_t dt_ms);
    // Frame-scoped external-area borrow for consumer installation before draw.
    // Invalidated by viewport/resource replacement, clear/shutdown or next prepare.
    [[nodiscard]] nw::render::viewer::ViewerSession* prepare_browser_area_viewport(nw::toolset::BrowserSession& session,
        nw::toolset::BrowserViews& views, nw::toolset::BrowserAreaLoading& loading,
        nw::toolset::BrowserAreaPresentation& presentation, uint64_t now_ms, ClientViewportRect viewport);
    [[nodiscard]] bool draw_browser_area_viewport(const nw::toolset::BrowserSession& session,
        const nw::toolset::BrowserViews& views, const nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        ClientViewportRect viewport, int32_t dt_ms);
    [[nodiscard]] nw::render::viewer::ViewerSession* prepare_live_area_viewport(ClientViewportRect viewport);
    [[nodiscard]] bool draw_live_area_viewport(uint64_t expected_scene_generation,
        ClientViewportRect viewport, int32_t dt_ms);
    [[nodiscard]] nw::ObjectHandle pick_live_area_object(
        float pixel_x, float pixel_y, ClientViewportRect viewport,
        std::span<const nw::ObjectHandle> candidates = {});
    [[nodiscard]] nw::render::viewer::ViewerSession* prepare_browser_object_viewport(nw::toolset::BrowserSession& session,
        nw::toolset::BrowserViews& views, nw::toolset::BrowserObjectLoading& loading,
        nw::toolset::BrowserAreaPresentation& presentation, uint64_t now_ms, ClientViewportRect viewport);
    [[nodiscard]] bool draw_browser_object_viewport(const nw::toolset::BrowserSession& session,
        const nw::toolset::BrowserViews& views, const nw::toolset::BrowserObjectLoading& loading,
        nw::toolset::BrowserAreaPresentation& presentation, ClientViewportRect viewport, int32_t dt_ms);
    nw::render::viewer::ViewerSession* browser_viewer_session() noexcept;
    nw::render::viewer::ViewerSession* play_preview_session() noexcept;
    bool begin_browser_play_preview(std::string_view area_resource);
    [[nodiscard]] bool render_preview_viewport(const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view resource_path,
        nw::toolset::ObjectDocument& document,
        ClientViewportRect viewport,
        int32_t dt_ms);
    [[nodiscard]] bool prepare_preview_object(const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view resource_path,
        nw::toolset::ObjectDocument& document);
    bool render_item_preview(nw::ObjectHandle object, nw::ObjectHandle item,
        uint64_t revision, ClientViewportRect viewport, int32_t dt_ms);
    // Borrow ends before renderer/device teardown; prepare creates only the
    // separate Item session. Received scenes never enter native object loading.
    nw::render::viewer::ViewerSession* prepare_item_viewport();
    nw::render::viewer::ViewerSession* item_viewer_session() noexcept;
    bool render_prepared_item(nw::ObjectHandle item, uint64_t scene_generation, bool mannequin,
        ClientViewportRect viewport, int32_t dt_ms);
    bool drag_item_preview(float dx, float dy);
    bool zoom_item_preview(float delta);
    void clear_viewer_viewport();
    void release_viewer_resources();
    bool drag_viewer_viewport(ClientViewportDragMode mode,
        float delta_x,
        float delta_y,
        ClientViewportRect viewport);
    bool select_viewer_area_object(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport,
        ClientAreaSelectionTarget target);
    [[nodiscard]] std::optional<ClientAreaTileHit> viewer_area_tile_hit(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport);
    bool set_viewer_area_object_selection(nw::ObjectHandle object) noexcept;
    [[nodiscard]] uint32_t active_viewer_area_debug_subindex(
        nw::ObjectHandle object) const noexcept;
    bool focus_viewer_area_object_selection() noexcept;
    nw::ObjectHandle update_viewer_area_hover(
        std::optional<glm::vec2> pixel, ClientViewportRect viewport);
    [[nodiscard]] std::optional<ClientViewportRay> viewer_viewport_ray(
        float pixel_x, float pixel_y, ClientViewportRect viewport);
    [[nodiscard]] std::optional<glm::vec3> viewer_area_surface_point(
        float pixel_x, float pixel_y, ClientViewportRect viewport);
    [[nodiscard]] std::optional<ClientAreaDoorHit> viewer_area_door_hit(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport,
        std::span<const nw::ObjectHandle> doors);
    bool preview_viewer_area_object_spatial(const nw::ObjectSpatialState& spatial);
    bool append_viewer_area_object_previews(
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
    bool update_viewer_area_region_preview(
        std::span<const glm::vec3> points,
        std::optional<glm::vec3> hover,
        bool closing_valid);
    bool update_viewer_area_tile_preview(
        nw::ObjectHandle area,
        std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
        bool paintable = true,
        bool replace_tiles = true,
        std::optional<uint32_t> anchor_tile_index = std::nullopt,
        std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges = {});
    bool update_viewer_area_tile_preview(
        const nw::toolset::AreaTileGridSource& area,
        std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
        bool paintable = true,
        bool replace_tiles = true,
        std::optional<uint32_t> anchor_tile_index = std::nullopt,
        std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges = {});
    bool end_toolset_preview_visuals() noexcept;
    [[nodiscard]] std::optional<glm::vec3> viewer_area_camera_focus() const noexcept;
    bool sync_viewer_area_object_spatial(nw::ObjectHandle object);
    bool synchronize_live_viewer_area(nw::ObjectHandle area, nw::ObjectHandle selected_object);
    bool refresh_live_viewer_area_tiles(
        nw::ObjectHandle area, std::span<const uint32_t> tile_indices);
    bool refresh_live_viewer_area_weather(nw::ObjectHandle area);
    bool rebuild_live_viewer_object(nw::ObjectHandle object);
    bool refresh_live_viewer_object_visual(nw::ObjectHandle object);
    bool refresh_live_viewer_debug_geometry(nw::ObjectHandle object);
    bool clear_viewer_area_object_selection() noexcept;
    bool zoom_viewer_viewport(float wheel_delta, ClientViewportRect viewport);
    bool viewer_viewport_camera_command(ClientViewportCameraCommand command,
        float scale,
        ClientViewportRect viewport);
    void set_area_viewer_options(const ClientAreaViewerOptions& options);
    [[nodiscard]] ClientAreaViewerOptions area_viewer_options() const noexcept;
    void set_viewer_area_lights_enabled(bool enabled);
    [[nodiscard]] bool viewer_area_lights_enabled() const noexcept;
    [[nodiscard]] const nw::render::viewer::ViewerFrameStats* last_viewer_frame_stats() const noexcept;
    [[nodiscard]] nw::ObjectHandle active_viewer_object() const noexcept;
    [[nodiscard]] nw::ObjectHandle area_viewer_object() const noexcept;
    [[nodiscard]] bool area_viewer_matches_resource(std::string_view area_resource) const;
    [[nodiscard]] const ClientGpuFrameStats* last_gpu_frame_stats() const noexcept;
    ClientGpuTimerScope begin_gpu_timer(const char* label);
    void end_gpu_timer(ClientGpuTimerScope scope);
    void wait_idle();
    void end_frame();
    void shutdown();

private:
    enum class Backend {
        none,
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
        nwgfx,
#endif
    } backend_ = Backend::none;

#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    ClientRendererNwgfx nwgfx_;
#endif
};
