#include "renderer_nwgfx.hpp"

#include <nw/gfx/gfx.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {

bool environment_flag_enabled(const char* name)
{
    const char* value = std::getenv(name);
    return value
        && (std::strcmp(value, "1") == 0
            || std::strcmp(value, "true") == 0
            || std::strcmp(value, "TRUE") == 0
            || std::strcmp(value, "yes") == 0
            || std::strcmp(value, "YES") == 0
            || std::strcmp(value, "on") == 0
            || std::strcmp(value, "ON") == 0);
}

void apply_gpu_timer_result(ClientGpuFrameStats& stats, const nw::gfx::GpuTimerResult& result)
{
    if (!result.available || !result.label) {
        return;
    }

    float* target = nullptr;
    if (std::strcmp(result.label, kClientGpuTimerUi) == 0) {
        target = &stats.ui_seconds;
    } else if (std::strcmp(result.label, kClientGpuTimerViewport) == 0) {
        target = &stats.viewport_seconds;
    } else if (std::strcmp(result.label, kClientGpuTimerOverlay) == 0) {
        target = &stats.overlay_seconds;
    } else if (std::strcmp(result.label, kClientGpuTimerPalette) == 0) {
        target = &stats.palette_seconds;
    }

    if (!target) {
        return;
    }

    *target += result.seconds;
    stats.total_seconds += result.seconds;
    ++stats.timer_count;
}

} // namespace

ClientRendererNwgfx::~ClientRendererNwgfx() = default;

bool ClientRendererNwgfx::initialize(SDL_Window* window)
{
    window_ = window;

    nw::gfx::CoreConfig core_cfg{};
    core_cfg.app_name = "rollnw-client";
    core_cfg.enable_validation = environment_flag_enabled("ROLLNW_CLIENT_VALIDATE")
        || environment_flag_enabled("ROLLNW_GFX_VALIDATE");
    core_ = nw::gfx::create_core(core_cfg);
    if (!core_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "nw::gfx create_core failed");
        return false;
    }

    int w = 0;
    int h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);

    nw::gfx::ContextDesc ctx_desc{};
    ctx_desc.window = window_;
    ctx_desc.width = static_cast<uint32_t>(w > 0 ? w : 1280);
    ctx_desc.height = static_cast<uint32_t>(h > 0 ? h : 720);
    context_ = nw::gfx::create_context(core_, ctx_desc);
    if (!context_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "nw::gfx create_context failed");
        nw::gfx::destroy_core(core_);
        core_ = nullptr;
        return false;
    }

    if (!renderer_.initialize(core_, context_)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "RmlNwgfxRenderer init failed");
        shutdown();
        return false;
    }

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
        "nw::gfx context initialized with Client Rml renderer scaffold");
    rml_ready_ = true;
    completed_gpu_timer_results_.reserve(16);

    return true;
}

void ClientRendererNwgfx::bootstrap_swapchain(uint32_t& width, uint32_t& height)
{
    (void)width;
    (void)height;
}

void ClientRendererNwgfx::on_resize(uint32_t width, uint32_t height, Rml::Context* context)
{
    if (rml_ready_) {
        renderer_.on_resize(width, height, context);
    }
}

bool ClientRendererNwgfx::ensure_swapchain(
    SDL_Window* window, uint32_t& width, uint32_t& height, Rml::Context* context)
{
    (void)window;
    if (!rml_ready_) {
        return false;
    }

    width = std::max(1u, width);
    height = std::max(1u, height);
    if (!nw::gfx::resize_context(context_, width, height)) {
        return false;
    }

    if (context) {
        renderer_.on_resize(width, height, context);
    }
    return true;
}

bool ClientRendererNwgfx::is_swapchain_valid() const
{
    return rml_ready_;
}

Rml::RenderInterface* ClientRendererNwgfx::render_interface()
{
    if (!rml_ready_) {
        return nullptr;
    }
    return &renderer_;
}

void ClientRendererNwgfx::set_rml_generated_textures(
    const std::vector<nw::toolset::RmlGeneratedTexture>* item_icons,
    const std::vector<nw::toolset::RmlGeneratedTexture>* area_tiles,
    const std::vector<nw::toolset::RmlGeneratedTexture>* item_preview) noexcept
{
    renderer_.set_generated_textures(item_icons, area_tiles, item_preview);
}

void ClientRendererNwgfx::begin_frame()
{
    if (!rml_ready_) {
        return;
    }

    if (!renderer_.begin_frame()) {
        last_gpu_frame_stats_ = {};
        return;
    }

    last_gpu_frame_stats_ = {};
    if (nw::gfx::get_completed_gpu_timer_results(context_, completed_gpu_timer_results_)) {
        for (const auto& result : completed_gpu_timer_results_) {
            apply_gpu_timer_result(last_gpu_frame_stats_, result);
        }
    }
}

void ClientRendererNwgfx::ensure_frame_color_initialized()
{
    if (rml_ready_) {
        renderer_.ensure_frame_color_initialized();
    }
}

bool ClientRendererNwgfx::render_area_viewport(const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view area_resource,
    nw::toolset::ObjectDocument& document,
    ClientViewportRect viewport,
    int32_t dt_ms)
{
    if (!rml_ready_ || !context_ || !viewport.valid()) {
        return false;
    }

    renderer_.finish_render_pass();
    auto* command_list = renderer_.command_list();
    if (!command_list) {
        return false;
    }

    if (!viewer_viewport_) {
        viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_);
    }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->render(
        command_list, project_dir, module_generation, area_resource, document, viewport, dt_ms);
}

bool ClientRendererNwgfx::render_browser_area_viewport(nw::toolset::BrowserSession& session,
    nw::toolset::BrowserViews& views, nw::toolset::BrowserAreaLoading& loading,
    nw::toolset::BrowserAreaPresentation& presentation, uint64_t now,
    ClientViewportRect viewport, int32_t dt_ms)
{
    if (!rml_ready_ || !context_ || !viewport.valid()) { return false; }
    renderer_.finish_render_pass();
    auto* command_list = renderer_.command_list();
    if (!command_list) { return false; }
    if (!viewer_viewport_) { viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_); }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->render_browser_area(command_list, session, views, loading, presentation, now, viewport, dt_ms);
}

bool ClientRendererNwgfx::warm_viewer_runtime(
    const std::filesystem::path& project_dir, uint64_t module_generation)
{
    if (!rml_ready_ || !context_) { return false; }
    if (!viewer_viewport_) { viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_); }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->warm_runtime(project_dir, module_generation);
}

nw::render::viewer::ViewerSession* ClientRendererNwgfx::prepare_browser_area_viewport(nw::toolset::BrowserSession& session,
    nw::toolset::BrowserViews& views, nw::toolset::BrowserAreaLoading& loading,
    nw::toolset::BrowserAreaPresentation& presentation, uint64_t now, ClientViewportRect viewport)
{
    if (!rml_ready_ || !context_ || !viewport.valid()) { return nullptr; }
    renderer_.finish_render_pass();
    if (!viewer_viewport_) { viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_); }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->prepare_browser_area(session, views, loading, presentation, now, viewport);
}

bool ClientRendererNwgfx::draw_browser_area_viewport(const nw::toolset::BrowserSession& session,
    const nw::toolset::BrowserViews& views, const nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    ClientViewportRect viewport, int32_t dt_ms)
{
    if (!rml_ready_ || !context_ || !viewport.valid() || !viewer_viewport_) { return false; }
    renderer_.finish_render_pass();
    auto* command_list = renderer_.command_list();
    return command_list && viewer_viewport_->draw_browser_area(command_list, session, views, loading, presentation, viewport, dt_ms);
}

nw::render::viewer::ViewerSession* ClientRendererNwgfx::prepare_live_area_viewport(ClientViewportRect viewport)
{
    if (!rml_ready_ || !context_ || !viewport.valid()) { return nullptr; }
    renderer_.finish_render_pass();
    if (!viewer_viewport_) { viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_); }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->prepare_live_area(viewport);
}

bool ClientRendererNwgfx::draw_live_area_viewport(uint64_t expected_scene_generation,
    ClientViewportRect viewport, int32_t dt_ms)
{
    if (!rml_ready_ || !context_ || !viewport.valid() || !viewer_viewport_) { return false; }
    renderer_.finish_render_pass();
    renderer_.ensure_frame_color_initialized();
    auto* command_list = renderer_.command_list();
    return command_list
        && viewer_viewport_->draw_live_area(command_list, expected_scene_generation, viewport, dt_ms);
}

nw::ObjectHandle ClientRendererNwgfx::pick_live_area_object(
    float pixel_x, float pixel_y, ClientViewportRect viewport,
    std::span<const nw::ObjectHandle> candidates)
{
    return viewer_viewport_
        ? viewer_viewport_->pick_live_area_object(pixel_x, pixel_y, viewport, candidates)
        : nw::ObjectHandle{};
}

nw::render::viewer::ViewerSession* ClientRendererNwgfx::prepare_browser_object_viewport(nw::toolset::BrowserSession& session,
    nw::toolset::BrowserViews& views, nw::toolset::BrowserObjectLoading& loading,
    nw::toolset::BrowserAreaPresentation& presentation, uint64_t now, ClientViewportRect viewport)
{
    if (!rml_ready_ || !context_ || !viewport.valid()) { return nullptr; }
    renderer_.finish_render_pass();
    if (!viewer_viewport_) { viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_); }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->prepare_browser_object(session, views, loading, presentation, now, viewport);
}

bool ClientRendererNwgfx::draw_browser_object_viewport(const nw::toolset::BrowserSession& session,
    const nw::toolset::BrowserViews& views, const nw::toolset::BrowserObjectLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    ClientViewportRect viewport, int32_t dt_ms)
{
    if (!rml_ready_ || !context_ || !viewport.valid() || !viewer_viewport_) { return false; }
    renderer_.finish_render_pass();
    auto* command_list = renderer_.command_list();
    return command_list && viewer_viewport_->draw_browser_object(command_list, session, views, loading, presentation, viewport, dt_ms);
}

bool ClientRendererNwgfx::begin_browser_play_preview(std::string_view area_resource)
{
    return viewer_viewport_ && viewer_viewport_->begin_browser_play_preview(area_resource);
}

nw::render::viewer::ViewerSession* ClientRendererNwgfx::browser_viewer_session() noexcept
{
    return viewer_viewport_ ? viewer_viewport_->browser_viewer_session() : nullptr;
}

nw::render::viewer::ViewerSession* ClientRendererNwgfx::play_preview_session() noexcept
{
    return viewer_viewport_ ? viewer_viewport_->play_preview_session() : nullptr;
}

bool ClientRendererNwgfx::render_preview_viewport(const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view resource_path,
    nw::toolset::ObjectDocument& document,
    ClientViewportRect viewport,
    int32_t dt_ms)
{
    if (!rml_ready_ || !context_ || !viewport.valid()) {
        return false;
    }

    renderer_.finish_render_pass();
    auto* command_list = renderer_.command_list();
    if (!command_list) {
        return false;
    }

    if (!viewer_viewport_) {
        viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_);
    }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->render_preview(
        command_list, project_dir, module_generation, resource_path, document, viewport, dt_ms);
}

bool ClientRendererNwgfx::prepare_preview_object(const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view resource_path,
    nw::toolset::ObjectDocument& document)
{
    if (!rml_ready_ || !context_ || resource_path.empty()) {
        return false;
    }

    renderer_.finish_render_pass();
    if (!renderer_.command_list()) {
        return false;
    }

    if (!viewer_viewport_) {
        viewer_viewport_ = std::make_unique<ClientViewerViewport>(context_);
    }
    viewer_viewport_->set_area_options(area_viewer_options_);
    return viewer_viewport_->prepare_preview(
        project_dir, module_generation, resource_path, document);
}

void ClientRendererNwgfx::release_viewer_resources()
{
    if (viewer_viewport_) { viewer_viewport_->shutdown(); }
}

void ClientRendererNwgfx::clear_viewer_viewport()
{
    if (viewer_viewport_) {
        viewer_viewport_->clear();
    }
}

bool ClientRendererNwgfx::drag_viewer_viewport(ClientViewportDragMode mode,
    float delta_x,
    float delta_y,
    ClientViewportRect viewport)
{
    return viewer_viewport_ && viewer_viewport_->drag(mode, delta_x, delta_y, viewport);
}

bool ClientRendererNwgfx::select_viewer_area_object(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport,
    ClientAreaSelectionTarget target)
{
    return viewer_viewport_
        && viewer_viewport_->select_area_object(pixel_x, pixel_y, viewport, target);
}

std::optional<ClientAreaTileHit> ClientRendererNwgfx::viewer_area_tile_hit(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport)
{
    return viewer_viewport_
        ? viewer_viewport_->area_tile_hit(pixel_x, pixel_y, viewport)
        : std::nullopt;
}

bool ClientRendererNwgfx::set_viewer_area_object_selection(nw::ObjectHandle object) noexcept
{
    return viewer_viewport_ && viewer_viewport_->set_area_object_selection(object);
}

uint32_t ClientRendererNwgfx::active_viewer_area_debug_subindex(
    nw::ObjectHandle object) const noexcept
{
    return viewer_viewport_
        ? viewer_viewport_->active_area_debug_subindex(object)
        : UINT32_MAX;
}

bool ClientRendererNwgfx::focus_viewer_area_object_selection() noexcept
{
    return viewer_viewport_ && viewer_viewport_->focus_area_object_selection();
}

std::optional<ClientViewportRay> ClientRendererNwgfx::viewer_viewport_ray(
    float pixel_x, float pixel_y, ClientViewportRect viewport)
{
    return viewer_viewport_
        ? viewer_viewport_->viewport_ray(pixel_x, pixel_y, viewport)
        : std::nullopt;
}

std::optional<glm::vec3> ClientRendererNwgfx::viewer_area_surface_point(
    float pixel_x, float pixel_y, ClientViewportRect viewport)
{
    return viewer_viewport_
        ? viewer_viewport_->area_surface_point(pixel_x, pixel_y, viewport)
        : std::nullopt;
}

nw::ObjectHandle ClientRendererNwgfx::update_viewer_area_hover(
    std::optional<glm::vec2> pixel, ClientViewportRect viewport)
{
    return viewer_viewport_ ? viewer_viewport_->update_area_hover(pixel, viewport) : nw::ObjectHandle{};
}

std::optional<ClientAreaDoorHit> ClientRendererNwgfx::viewer_area_door_hit(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport,
    std::span<const nw::ObjectHandle> doors)
{
    return viewer_viewport_
        ? viewer_viewport_->area_door_hit(
              pixel_x, pixel_y, viewport, doors)
        : std::nullopt;
}

bool ClientRendererNwgfx::preview_viewer_area_object_spatial(const nw::ObjectSpatialState& spatial)
{
    return viewer_viewport_ && viewer_viewport_->preview_area_object_spatial(spatial);
}

bool ClientRendererNwgfx::append_viewer_area_object_previews(
    std::span<const nw::ObjectHandle> objects, float opacity)
{
    return viewer_viewport_ && viewer_viewport_->append_area_object_previews(objects, opacity);
}

bool ClientRendererNwgfx::begin_toolset_preview_visuals(
    std::span<const nw::ObjectHandle> objects,
    std::span<const nw::toolset::PreviewDoorVisualState> doors,
    const nw::toolset::PreviewCameraState& camera,
    const nw::toolset::PreviewItemWorldView& items)
{
    return viewer_viewport_
        && viewer_viewport_->begin_toolset_preview_visuals(
            objects, doors, camera, items);
}

bool ClientRendererNwgfx::update_toolset_preview_items(const nw::toolset::PreviewItemWorldView& items,
    const nw::gameplay::ActorActionResult& result)
{
    return viewer_viewport_ && viewer_viewport_->update_toolset_preview_items(items, result);
}

bool ClientRendererNwgfx::update_toolset_preview_visuals(
    std::span<const nw::ObjectSpatialState> spatial_rows,
    std::span<const nw::toolset::PreviewActorLocomotion> locomotion_rows,
    std::span<const nw::gameplay::ActorActionState> actions,
    std::span<const nw::VisualCue> visuals, std::span<const nw::EffectVisual> effects,
    nw::toolset::PlaySounds& sounds,
    std::span<const nw::toolset::PreviewDoorVisualState> doors,
    const nw::toolset::PreviewCameraState& camera)
{
    return viewer_viewport_
        && viewer_viewport_->update_toolset_preview_visuals(
            spatial_rows, locomotion_rows, actions, visuals, effects, sounds, doors, camera);
}

bool ClientRendererNwgfx::update_toolset_preview_navigation_debug(
    const nw::toolset::PreviewNavigationDebugView& view)
{
    return viewer_viewport_
        && viewer_viewport_->update_toolset_preview_navigation_debug(view);
}

bool ClientRendererNwgfx::update_viewer_area_region_preview(
    std::span<const glm::vec3> points,
    std::optional<glm::vec3> hover,
    bool closing_valid)
{
    return viewer_viewport_
        && viewer_viewport_->update_area_region_preview(
            points, hover, closing_valid);
}

bool ClientRendererNwgfx::update_viewer_area_tile_preview(
    nw::ObjectHandle area,
    std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
    bool paintable,
    bool replace_tiles,
    std::optional<uint32_t> anchor_tile_index,
    std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
{
    return viewer_viewport_
        && viewer_viewport_->update_area_tile_preview(
            area, rows, paintable, replace_tiles, anchor_tile_index,
            crosser_edges);
}

bool ClientRendererNwgfx::update_viewer_area_tile_preview(
    const nw::toolset::AreaTileGridSource& area,
    std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
    bool paintable,
    bool replace_tiles,
    std::optional<uint32_t> anchor_tile_index,
    std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
{
    return viewer_viewport_
        && viewer_viewport_->update_area_tile_preview(
            area, rows, paintable, replace_tiles, anchor_tile_index,
            crosser_edges);
}

bool ClientRendererNwgfx::end_toolset_preview_visuals() noexcept
{
    return viewer_viewport_ && viewer_viewport_->end_toolset_preview_visuals();
}

std::optional<glm::vec3> ClientRendererNwgfx::viewer_area_camera_focus() const noexcept
{
    return viewer_viewport_
        ? viewer_viewport_->area_camera_focus()
        : std::nullopt;
}

bool ClientRendererNwgfx::sync_viewer_area_object_spatial(nw::ObjectHandle object)
{
    return viewer_viewport_ && viewer_viewport_->sync_area_object_spatial(object);
}

bool ClientRendererNwgfx::synchronize_live_viewer_area(
    nw::ObjectHandle area, nw::ObjectHandle selected_object)
{
    return viewer_viewport_ && viewer_viewport_->synchronize_live_area(area, selected_object);
}

bool ClientRendererNwgfx::refresh_live_viewer_area_tiles(
    nw::ObjectHandle area, std::span<const uint32_t> tile_indices)
{
    return viewer_viewport_
        && viewer_viewport_->refresh_live_area_tiles(area, tile_indices);
}

bool ClientRendererNwgfx::refresh_live_viewer_area_weather(
    nw::ObjectHandle area)
{
    return viewer_viewport_
        && viewer_viewport_->refresh_live_area_weather(area);
}

bool ClientRendererNwgfx::rebuild_live_viewer_object(nw::ObjectHandle object)
{
    return viewer_viewport_ && viewer_viewport_->rebuild_live_object(object);
}

bool ClientRendererNwgfx::refresh_live_viewer_debug_geometry(nw::ObjectHandle object)
{
    return viewer_viewport_ && viewer_viewport_->refresh_live_debug_geometry(object);
}

bool ClientRendererNwgfx::refresh_live_viewer_object_visual(nw::ObjectHandle object)
{
    return viewer_viewport_ && viewer_viewport_->refresh_live_object_visual(object);
}

bool ClientRendererNwgfx::clear_viewer_area_object_selection() noexcept
{
    return viewer_viewport_ && viewer_viewport_->clear_area_object_selection();
}

bool ClientRendererNwgfx::zoom_viewer_viewport(float wheel_delta, ClientViewportRect viewport)
{
    return viewer_viewport_ && viewer_viewport_->zoom(wheel_delta, viewport);
}

bool ClientRendererNwgfx::viewer_viewport_camera_command(ClientViewportCameraCommand command,
    float scale,
    ClientViewportRect viewport)
{
    return viewer_viewport_ && viewer_viewport_->camera_command(command, scale, viewport);
}

void ClientRendererNwgfx::set_area_viewer_options(const ClientAreaViewerOptions& options)
{
    area_viewer_options_ = options;
    if (viewer_viewport_) {
        viewer_viewport_->set_area_options(options);
    }
}

ClientAreaViewerOptions ClientRendererNwgfx::area_viewer_options() const noexcept
{
    return area_viewer_options_;
}

void ClientRendererNwgfx::set_viewer_area_lights_enabled(bool enabled)
{
    area_viewer_options_.lights_enabled = enabled;
    if (viewer_viewport_) {
        viewer_viewport_->set_area_lights_enabled(enabled);
    }
}

bool ClientRendererNwgfx::viewer_area_lights_enabled() const noexcept
{
    return area_viewer_options_.lights_enabled;
}

const nw::render::viewer::ViewerFrameStats* ClientRendererNwgfx::last_viewer_frame_stats() const noexcept
{
    return viewer_viewport_ ? viewer_viewport_->last_frame_stats() : nullptr;
}

nw::ObjectHandle ClientRendererNwgfx::active_viewer_object() const noexcept
{
    return viewer_viewport_ ? viewer_viewport_->active_object() : nw::ObjectHandle{};
}

nw::ObjectHandle ClientRendererNwgfx::area_viewer_object() const noexcept
{
    return viewer_viewport_ ? viewer_viewport_->area_object() : nw::ObjectHandle{};
}

bool ClientRendererNwgfx::area_viewer_matches_resource(
    std::string_view area_resource) const
{
    return viewer_viewport_
        && viewer_viewport_->matches_area_resource(area_resource);
}

const ClientGpuFrameStats* ClientRendererNwgfx::last_gpu_frame_stats() const noexcept
{
    return &last_gpu_frame_stats_;
}

ClientGpuTimerScope ClientRendererNwgfx::begin_gpu_timer(const char* label)
{
    auto* command_list = renderer_.command_list();
    if (!rml_ready_ || !command_list) {
        return {};
    }

    const auto scope = nw::gfx::cmd_begin_gpu_timer(command_list, label);
    return ClientGpuTimerScope{scope.index};
}

void ClientRendererNwgfx::end_gpu_timer(ClientGpuTimerScope scope)
{
    auto* command_list = renderer_.command_list();
    if (!scope.valid() || !command_list) {
        return;
    }

    nw::gfx::cmd_end_gpu_timer(command_list, nw::gfx::GpuTimerScope{scope.index});
}

void ClientRendererNwgfx::wait_idle()
{
    if (context_) {
        nw::gfx::wait_idle(context_);
    }
}

void ClientRendererNwgfx::end_frame()
{
    if (rml_ready_) {
        if (auto* command_list = renderer_.command_list()) {
            nw::gfx::get_command_stats(command_list, last_gpu_frame_stats_.command_stats);
        }
        renderer_.end_frame();
    }
}

void ClientRendererNwgfx::shutdown()
{
    wait_idle();

    viewer_viewport_.reset();

    if (rml_ready_) {
        renderer_.shutdown();
        rml_ready_ = false;
    }

    if (context_) {
        nw::gfx::destroy_context(context_);
        context_ = nullptr;
    }
    if (core_) {
        nw::gfx::destroy_core(core_);
        core_ = nullptr;
    }
    window_ = nullptr;
}

bool ClientRendererNwgfx::render_item_preview(nw::ObjectHandle object, nw::ObjectHandle item,
    uint64_t revision, ClientViewportRect viewport, int32_t dt_ms)
{
    if (!viewer_viewport_) { return object.type == nw::ObjectType::invalid; }
    renderer_.finish_render_pass();
    return viewer_viewport_->render_item_preview(renderer_.command_list(), object, item, revision, viewport, dt_ms);
}

nw::render::viewer::ViewerSession* ClientRendererNwgfx::prepare_item_viewport()
{
    if (!viewer_viewport_) { return nullptr; }
    renderer_.finish_render_pass();
    return viewer_viewport_->prepare_item_viewport();
}

nw::render::viewer::ViewerSession* ClientRendererNwgfx::item_viewer_session() noexcept
{
    return viewer_viewport_ ? viewer_viewport_->item_viewer_session() : nullptr;
}

bool ClientRendererNwgfx::render_prepared_item(nw::ObjectHandle item, uint64_t scene_generation,
    bool mannequin, ClientViewportRect viewport, int32_t dt_ms)
{
    if (!viewer_viewport_) { return false; }
    renderer_.finish_render_pass();
    return viewer_viewport_->render_prepared_item(renderer_.command_list(), item, scene_generation, mannequin, viewport, dt_ms);
}

bool ClientRendererNwgfx::drag_item_preview(float dx, float dy)
{
    return viewer_viewport_ && viewer_viewport_->drag_item_preview(dx, dy);
}

bool ClientRendererNwgfx::zoom_item_preview(float delta)
{
    return viewer_viewport_ && viewer_viewport_->zoom_item_preview(delta);
}
