#include "renderer.hpp"
#include "client_edit_trace.hpp"

#include <nw/physics/PhysicsWorld.hpp>

bool ClientRenderer::initialize(SDL_Window* window)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (!nwgfx_.initialize(window)) {
        return false;
    }
    if (!nwgfx_.supports_rml_render_interface()) {
        nwgfx_.shutdown();
        return false;
    }
    backend_ = Backend::nwgfx;
    const auto phys_backend = nw::physics::physics_backend_name();
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "rollnw client renderer backend: nw::gfx");
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "rollnw client physics backend: %.*s",
        static_cast<int>(phys_backend.size()), phys_backend.data());
    return true;
#endif

    (void)window;
    return false;
}

void ClientRenderer::bootstrap_swapchain(uint32_t& width, uint32_t& height)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.bootstrap_swapchain(width, height);
    }
#else
    (void)width;
    (void)height;
#endif
}

void ClientRenderer::on_resize(uint32_t width, uint32_t height, Rml::Context* context)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.on_resize(width, height, context);
    }
#else
    (void)width;
    (void)height;
    (void)context;
#endif
}

bool ClientRenderer::ensure_swapchain(SDL_Window* window, uint32_t& width, uint32_t& height, Rml::Context* context)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.ensure_swapchain(window, width, height, context);
    }
#endif

    (void)window;
    (void)width;
    (void)height;
    (void)context;
    return true;
}

bool ClientRenderer::is_swapchain_valid() const
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.is_swapchain_valid();
    }
#endif

    return false;
}

Rml::RenderInterface* ClientRenderer::render_interface()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.render_interface();
    }
#endif

    return nullptr;
}

void ClientRenderer::set_rml_generated_textures(
    const std::vector<nw::toolset::RmlGeneratedTexture>* item_icons,
    const std::vector<nw::toolset::RmlGeneratedTexture>* area_tiles,
    const std::vector<nw::toolset::RmlGeneratedTexture>* item_preview) noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.set_rml_generated_textures(item_icons, area_tiles, item_preview);
    }
#else
    (void)item_icons;
    (void)area_tiles;
    (void)item_preview;
#endif
}

void ClientRenderer::begin_frame()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.begin_frame();
    }
#endif
}

void ClientRenderer::ensure_frame_color_initialized()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.ensure_frame_color_initialized();
    }
#endif
}

bool ClientRenderer::render_area_viewport(const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view area_resource,
    nw::toolset::ObjectDocument& document,
    ClientViewportRect viewport,
    int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.render_area_viewport(
            project_dir, module_generation, area_resource, document, viewport, dt_ms);
    }
#endif

    (void)project_dir;
    (void)module_generation;
    (void)area_resource;
    (void)document;
    (void)viewport;
    (void)dt_ms;
    return false;
}

bool ClientRenderer::render_browser_area_viewport(nw::toolset::BrowserSession& session,
    nw::toolset::BrowserViews& views, nw::toolset::BrowserAreaLoading& loading,
    nw::toolset::BrowserAreaPresentation& presentation, uint64_t now,
    ClientViewportRect viewport, int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.render_browser_area_viewport(session, views, loading, presentation, now, viewport, dt_ms);
    }
#endif
    (void)session;
    (void)views;
    (void)loading;
    (void)presentation;
    (void)now;
    (void)viewport;
    (void)dt_ms;
    return false;
}

nw::render::viewer::ViewerSession* ClientRenderer::prepare_browser_object_viewport(nw::toolset::BrowserSession& session,
    nw::toolset::BrowserViews& views, nw::toolset::BrowserObjectLoading& loading,
    nw::toolset::BrowserAreaPresentation& presentation, uint64_t now, ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.prepare_browser_object_viewport(session, views, loading, presentation, now, viewport);
    }
#endif
    (void)session;
    (void)views;
    (void)loading;
    (void)presentation;
    (void)now;
    (void)viewport;
    return nullptr;
}

bool ClientRenderer::draw_browser_object_viewport(const nw::toolset::BrowserSession& session,
    const nw::toolset::BrowserViews& views, const nw::toolset::BrowserObjectLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    ClientViewportRect viewport, int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.draw_browser_object_viewport(session, views, loading, presentation, viewport, dt_ms);
    }
#endif
    (void)loading;
    (void)session;
    (void)views;
    (void)presentation;
    (void)viewport;
    (void)dt_ms;
    return false;
}

bool ClientRenderer::warm_viewer_runtime(
    const std::filesystem::path& project_dir, uint64_t module_generation)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.warm_viewer_runtime(project_dir, module_generation);
    }
#endif
    (void)project_dir;
    (void)module_generation;
    return false;
}

bool ClientRenderer::begin_browser_play_preview(std::string_view area_resource)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.begin_browser_play_preview(area_resource); }
#endif
    (void)area_resource;
    return false;
}

nw::render::viewer::ViewerSession* ClientRenderer::browser_viewer_session() noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.browser_viewer_session(); }
#endif
    return nullptr;
}

nw::render::viewer::ViewerSession* ClientRenderer::play_preview_session() noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.play_preview_session(); }
#endif
    return nullptr;
}

nw::render::viewer::ViewerSession* ClientRenderer::prepare_browser_area_viewport(nw::toolset::BrowserSession& session,
    nw::toolset::BrowserViews& views, nw::toolset::BrowserAreaLoading& loading,
    nw::toolset::BrowserAreaPresentation& presentation, uint64_t now, ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.prepare_browser_area_viewport(session, views, loading, presentation, now, viewport);
    }
#endif
    (void)session;
    (void)views;
    (void)loading;
    (void)presentation;
    (void)now;
    (void)viewport;
    return nullptr;
}

bool ClientRenderer::draw_browser_area_viewport(const nw::toolset::BrowserSession& session,
    const nw::toolset::BrowserViews& views, const nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    ClientViewportRect viewport, int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.draw_browser_area_viewport(session, views, loading, presentation, viewport, dt_ms);
    }
#endif
    (void)session;
    (void)views;
    (void)loading;
    (void)presentation;
    (void)viewport;
    (void)dt_ms;
    return false;
}

nw::render::viewer::ViewerSession* ClientRenderer::prepare_live_area_viewport(ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.prepare_live_area_viewport(viewport);
    }
#endif
    (void)viewport;
    return nullptr;
}

bool ClientRenderer::draw_live_area_viewport(uint64_t expected_scene_generation,
    ClientViewportRect viewport, int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.draw_live_area_viewport(expected_scene_generation, viewport, dt_ms);
    }
#endif
    (void)expected_scene_generation;
    (void)viewport;
    (void)dt_ms;
    return false;
}

nw::ObjectHandle ClientRenderer::pick_live_area_object(
    float pixel_x, float pixel_y, ClientViewportRect viewport,
    std::span<const nw::ObjectHandle> candidates)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.pick_live_area_object(pixel_x, pixel_y, viewport, candidates);
    }
#endif
    (void)pixel_x;
    (void)pixel_y;
    (void)viewport;
    (void)candidates;
    return nw::ObjectHandle{};
}

bool ClientRenderer::render_preview_viewport(const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view resource_path,
    nw::toolset::ObjectDocument& document,
    ClientViewportRect viewport,
    int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.render_preview_viewport(
            project_dir, module_generation, resource_path, document, viewport, dt_ms);
    }
#endif

    (void)project_dir;
    (void)module_generation;
    (void)resource_path;
    (void)document;
    (void)viewport;
    (void)dt_ms;
    return false;
}

bool ClientRenderer::prepare_preview_object(const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view resource_path,
    nw::toolset::ObjectDocument& document)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.prepare_preview_object(
            project_dir, module_generation, resource_path, document);
    }
#endif

    (void)project_dir;
    (void)module_generation;
    (void)resource_path;
    (void)document;
    return false;
}

void ClientRenderer::release_viewer_resources()
{
#ifdef ROLLNW_CLIENT_USE_NWGFX_BACKEND
    nwgfx_.release_viewer_resources();
#endif
}

void ClientRenderer::clear_viewer_viewport()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.clear_viewer_viewport();
    }
#endif
}

bool ClientRenderer::drag_viewer_viewport(ClientViewportDragMode mode,
    float delta_x,
    float delta_y,
    ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.drag_viewer_viewport(mode, delta_x, delta_y, viewport);
    }
#endif

    (void)mode;
    (void)delta_x;
    (void)delta_y;
    (void)viewport;
    return false;
}

bool ClientRenderer::select_viewer_area_object(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport,
    ClientAreaSelectionTarget target)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.select_viewer_area_object(pixel_x, pixel_y, viewport, target);
    }
#endif

    (void)pixel_x;
    (void)pixel_y;
    (void)viewport;
    (void)target;
    return false;
}

std::optional<ClientAreaTileHit> ClientRenderer::viewer_area_tile_hit(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.viewer_area_tile_hit(pixel_x, pixel_y, viewport);
    }
#endif

    (void)pixel_x;
    (void)pixel_y;
    (void)viewport;
    return std::nullopt;
}

bool ClientRenderer::set_viewer_area_object_selection(nw::ObjectHandle object) noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.set_viewer_area_object_selection(object);
    }
#endif

    (void)object;
    return false;
}

uint32_t ClientRenderer::active_viewer_area_debug_subindex(
    nw::ObjectHandle object) const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.active_viewer_area_debug_subindex(object);
    }
#endif
    (void)object;
    return UINT32_MAX;
}

bool ClientRenderer::focus_viewer_area_object_selection() noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.focus_viewer_area_object_selection();
    }
#endif

    return false;
}

std::optional<ClientViewportRay> ClientRenderer::viewer_viewport_ray(
    float pixel_x, float pixel_y, ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.viewer_viewport_ray(pixel_x, pixel_y, viewport);
    }
#endif

    (void)pixel_x;
    (void)pixel_y;
    (void)viewport;
    return std::nullopt;
}

std::optional<glm::vec3> ClientRenderer::viewer_area_surface_point(
    float pixel_x, float pixel_y, ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.viewer_area_surface_point(pixel_x, pixel_y, viewport);
    }
#endif

    (void)pixel_x;
    (void)pixel_y;
    (void)viewport;
    return std::nullopt;
}

nw::ObjectHandle ClientRenderer::update_viewer_area_hover(
    std::optional<glm::vec2> pixel, ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.update_viewer_area_hover(pixel, viewport);
    }
#endif
    (void)pixel;
    (void)viewport;
    return nw::ObjectHandle{};
}

std::optional<ClientAreaDoorHit> ClientRenderer::viewer_area_door_hit(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport,
    std::span<const nw::ObjectHandle> doors)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.viewer_area_door_hit(
            pixel_x, pixel_y, viewport, doors);
    }
#endif

    (void)pixel_x;
    (void)pixel_y;
    (void)viewport;
    (void)doors;
    return std::nullopt;
}

bool ClientRenderer::preview_viewer_area_object_spatial(const nw::ObjectSpatialState& spatial)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.preview_viewer_area_object_spatial(spatial);
    }
#endif

    (void)spatial;
    return false;
}

bool ClientRenderer::append_viewer_area_object_previews(
    std::span<const nw::ObjectHandle> objects, float opacity)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.append_viewer_area_object_previews(objects, opacity);
    }
#endif

    (void)objects;
    (void)opacity;
    return false;
}

bool ClientRenderer::begin_toolset_preview_visuals(
    std::span<const nw::ObjectHandle> objects,
    std::span<const nw::toolset::PreviewDoorVisualState> doors,
    const nw::toolset::PreviewCameraState& camera,
    const nw::toolset::PreviewItemWorldView& items)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.begin_toolset_preview_visuals(objects, doors, camera, items);
    }
#endif

    (void)objects;
    (void)doors;
    (void)camera;
    (void)items;
    return false;
}

bool ClientRenderer::update_toolset_preview_items(const nw::toolset::PreviewItemWorldView& items,
    const nw::gameplay::ActorActionResult& result)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.update_toolset_preview_items(items, result); }
#endif
    (void)items;
    (void)result;
    return false;
}

bool ClientRenderer::update_toolset_preview_visuals(
    std::span<const nw::ObjectSpatialState> spatial_rows,
    std::span<const nw::toolset::PreviewActorLocomotion> locomotion_rows,
    std::span<const nw::gameplay::ActorActionState> actions,
    std::span<const nw::VisualCue> visuals, std::span<const nw::EffectVisual> effects,
    nw::toolset::PlaySounds& sounds,
    std::span<const nw::toolset::PreviewDoorVisualState> doors,
    const nw::toolset::PreviewCameraState& camera)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.update_toolset_preview_visuals(
            spatial_rows, locomotion_rows, actions, visuals, effects, sounds, doors, camera);
    }
#endif

    (void)spatial_rows;
    (void)locomotion_rows;
    (void)actions;
    (void)visuals;
    (void)effects;
    (void)sounds;
    (void)doors;
    (void)camera;
    return false;
}

bool ClientRenderer::update_toolset_preview_navigation_debug(
    const nw::toolset::PreviewNavigationDebugView& view)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.update_toolset_preview_navigation_debug(view);
    }
#endif

    (void)view;
    return false;
}

bool ClientRenderer::update_viewer_area_region_preview(
    std::span<const glm::vec3> points,
    std::optional<glm::vec3> hover,
    bool closing_valid)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.update_viewer_area_region_preview(
            points, hover, closing_valid);
    }
#endif

    (void)points;
    (void)hover;
    (void)closing_valid;
    return false;
}

bool ClientRenderer::update_viewer_area_tile_preview(
    nw::ObjectHandle area,
    std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
    bool paintable,
    bool replace_tiles,
    std::optional<uint32_t> anchor_tile_index,
    std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.update_viewer_area_tile_preview(
            area, rows, paintable, replace_tiles, anchor_tile_index,
            crosser_edges);
    }
#endif

    (void)area;
    (void)rows;
    (void)paintable;
    (void)replace_tiles;
    (void)anchor_tile_index;
    (void)crosser_edges;
    return false;
}

bool ClientRenderer::update_viewer_area_tile_preview(
    const nw::toolset::AreaTileGridSource& area,
    std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
    bool paintable,
    bool replace_tiles,
    std::optional<uint32_t> anchor_tile_index,
    std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.update_viewer_area_tile_preview(
            area, rows, paintable, replace_tiles, anchor_tile_index,
            crosser_edges);
    }
#endif

    (void)area;
    (void)rows;
    (void)paintable;
    (void)replace_tiles;
    (void)anchor_tile_index;
    (void)crosser_edges;
    return false;
}

bool ClientRenderer::end_toolset_preview_visuals() noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.end_toolset_preview_visuals();
    }
#endif

    return false;
}

std::optional<glm::vec3> ClientRenderer::viewer_area_camera_focus() const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.viewer_area_camera_focus();
    }
#endif

    return std::nullopt;
}

bool ClientRenderer::sync_viewer_area_object_spatial(nw::ObjectHandle object)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.sync_viewer_area_object_spatial(object);
    }
#endif

    (void)object;
    return false;
}

bool ClientRenderer::synchronize_live_viewer_area(
    nw::ObjectHandle area, nw::ObjectHandle selected_object)
{
    const nw::toolset::ScopedClientEditPhase trace{nw::toolset::ClientEditPhase::scene};
    switch (backend_) {
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    case Backend::nwgfx:
        return nwgfx_.synchronize_live_viewer_area(area, selected_object);
#endif
    case Backend::none:
        break;
    }
    (void)area;
    (void)selected_object;
    return false;
}

bool ClientRenderer::refresh_live_viewer_area_tiles(
    nw::ObjectHandle area, std::span<const uint32_t> tile_indices)
{
    const nw::toolset::ScopedClientEditPhase trace{nw::toolset::ClientEditPhase::scene};
    switch (backend_) {
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    case Backend::nwgfx:
        return nwgfx_.refresh_live_viewer_area_tiles(
            area, tile_indices);
#endif
    case Backend::none:
        break;
    }
    (void)area;
    (void)tile_indices;
    return false;
}

bool ClientRenderer::refresh_live_viewer_area_weather(
    nw::ObjectHandle area)
{
    switch (backend_) {
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    case Backend::nwgfx:
        return nwgfx_.refresh_live_viewer_area_weather(area);
#endif
    case Backend::none:
        break;
    }
    (void)area;
    return false;
}

bool ClientRenderer::rebuild_live_viewer_object(nw::ObjectHandle object)
{
    switch (backend_) {
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    case Backend::nwgfx:
        return nwgfx_.rebuild_live_viewer_object(object);
#endif
    case Backend::none:
        break;
    }
    (void)object;
    return false;
}

bool ClientRenderer::refresh_live_viewer_debug_geometry(nw::ObjectHandle object)
{
    switch (backend_) {
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    case Backend::nwgfx:
        return nwgfx_.refresh_live_viewer_debug_geometry(object);
#endif
    case Backend::none:
        break;
    }
    (void)object;
    return false;
}

bool ClientRenderer::refresh_live_viewer_object_visual(nw::ObjectHandle object)
{
    const nw::toolset::ScopedClientEditPhase trace{nw::toolset::ClientEditPhase::scene};
    switch (backend_) {
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    case Backend::nwgfx:
        return nwgfx_.refresh_live_viewer_object_visual(object);
#endif
    case Backend::none:
        break;
    }
    (void)object;
    return false;
}

bool ClientRenderer::clear_viewer_area_object_selection() noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.clear_viewer_area_object_selection();
    }
#endif

    return false;
}

bool ClientRenderer::zoom_viewer_viewport(float wheel_delta, ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.zoom_viewer_viewport(wheel_delta, viewport);
    }
#endif

    (void)wheel_delta;
    (void)viewport;
    return false;
}

bool ClientRenderer::viewer_viewport_camera_command(ClientViewportCameraCommand command,
    float scale,
    ClientViewportRect viewport)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.viewer_viewport_camera_command(command, scale, viewport);
    }
#endif

    (void)command;
    (void)scale;
    (void)viewport;
    return false;
}

void ClientRenderer::set_area_viewer_options(const ClientAreaViewerOptions& options)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.set_area_viewer_options(options);
    }
#else
    (void)options;
#endif
}

ClientAreaViewerOptions ClientRenderer::area_viewer_options() const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.area_viewer_options();
    }
#endif

    return {};
}

void ClientRenderer::set_viewer_area_lights_enabled(bool enabled)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.set_viewer_area_lights_enabled(enabled);
    }
#else
    (void)enabled;
#endif
}

bool ClientRenderer::viewer_area_lights_enabled() const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.viewer_area_lights_enabled();
    }
#endif

    return true;
}

const nw::render::viewer::ViewerFrameStats* ClientRenderer::last_viewer_frame_stats() const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.last_viewer_frame_stats();
    }
#endif

    return nullptr;
}

nw::ObjectHandle ClientRenderer::active_viewer_object() const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.active_viewer_object();
    }
#endif
    return nw::ObjectHandle{};
}

nw::ObjectHandle ClientRenderer::area_viewer_object() const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.area_viewer_object();
    }
#endif
    return nw::ObjectHandle{};
}

bool ClientRenderer::area_viewer_matches_resource(
    std::string_view area_resource) const
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.area_viewer_matches_resource(area_resource);
    }
#endif
    (void)area_resource;
    return false;
}

const ClientGpuFrameStats* ClientRenderer::last_gpu_frame_stats() const noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.last_gpu_frame_stats();
    }
#endif

    return nullptr;
}

ClientGpuTimerScope ClientRenderer::begin_gpu_timer(const char* label)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        return nwgfx_.begin_gpu_timer(label);
    }
#else
    (void)label;
#endif

    return {};
}

void ClientRenderer::end_gpu_timer(ClientGpuTimerScope scope)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.end_gpu_timer(scope);
    }
#else
    (void)scope;
#endif
}

void ClientRenderer::wait_idle()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.wait_idle();
    }
#endif
}

void ClientRenderer::end_frame()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.end_frame();
    }
#endif
}

void ClientRenderer::shutdown()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) {
        nwgfx_.shutdown();
    }
#endif

    backend_ = Backend::none;
}

bool ClientRenderer::render_item_preview(nw::ObjectHandle object, nw::ObjectHandle item,
    uint64_t revision, ClientViewportRect viewport, int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.render_item_preview(object, item, revision, viewport, dt_ms); }
#endif
    (void)object;
    (void)item;
    (void)revision;
    (void)viewport;
    (void)dt_ms;
    return false;
}

nw::render::viewer::ViewerSession* ClientRenderer::prepare_item_viewport()
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.prepare_item_viewport(); }
#endif
    return nullptr;
}

nw::render::viewer::ViewerSession* ClientRenderer::item_viewer_session() noexcept
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.item_viewer_session(); }
#endif
    return nullptr;
}

bool ClientRenderer::render_prepared_item(nw::ObjectHandle item, uint64_t scene_generation,
    bool mannequin, ClientViewportRect viewport, int32_t dt_ms)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.render_prepared_item(item, scene_generation, mannequin, viewport, dt_ms); }
#endif
    (void)item;
    (void)scene_generation;
    (void)mannequin;
    (void)viewport;
    (void)dt_ms;
    return false;
}

bool ClientRenderer::drag_item_preview(float dx, float dy)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.drag_item_preview(dx, dy); }
#endif
    (void)dx;
    (void)dy;
    return false;
}

bool ClientRenderer::zoom_item_preview(float delta)
{
#if defined(ROLLNW_CLIENT_USE_NWGFX_BACKEND)
    if (backend_ == Backend::nwgfx) { return nwgfx_.zoom_item_preview(delta); }
#endif
    (void)delta;
    return false;
}
