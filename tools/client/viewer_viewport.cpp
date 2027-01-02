#include "viewer_viewport.hpp"
#include "area_tile_brush.hpp"

#include "area_tile_interaction.hpp"
#include "browser_area_loading.hpp"
#include "browser_object_loading.hpp"
#include "client_edit_trace.hpp"

#include "live_play_runtime.hpp"
#include "object_document.hpp"

#include "preview_session.hpp"
#include "viewer_camera_state.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/gfx/gfx.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/nav/NavGeometry.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/ObjectAreaModuleEdits.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/physics/PhysicsCamera.hpp>
#include <nw/physics/PhysicsNwnGeometry.hpp>
#include <nw/physics/PhysicsWorld.hpp>
#include <nw/render/area_tile_grid.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/render/viewer/device.hpp>
#include <nw/resources/assets.hpp>
#include <nw/util/scope_exit.hpp>

#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace viewer = nw::render::viewer;

constexpr float kAreaCameraMinPitchDegrees = 5.0f;
constexpr float kAreaCameraMaxPitchDegrees = 90.0f;

std::optional<std::filesystem::path> canonical_project_path(const std::filesystem::path& project_dir)
{
    std::error_code ec;
    auto result = std::filesystem::weakly_canonical(project_dir, ec);
    if (ec || result.empty()) {
        return std::nullopt;
    }
    return result;
}

std::string area_resref_from_resource(std::string_view area_resource)
{
    const auto resource = nw::Resource::from_path(std::filesystem::path{std::string{area_resource}});
    if (!resource.valid()
        || (resource.type != nw::ResourceType::caf
            && resource.type != nw::ResourceType::are)) {
        return {};
    }
    return std::string{resource.resref.view()};
}

std::vector<std::filesystem::path> viewer_shader_roots()
{
    std::vector<std::filesystem::path> result;
    const auto source_shader_root = std::filesystem::path{"lib/nw/render"} / "shaders";
    if (std::filesystem::is_directory(source_shader_root)) {
        result.push_back(source_shader_root);
    }
    if (const char* base_path = SDL_GetBasePath()) {
        const auto shader_root = std::filesystem::path{base_path} / "shaders";
        if (std::filesystem::is_directory(shader_root)) {
            result.push_back(shader_root);
        }
    }
    return result;
}

viewer::ViewerViewport to_viewer_viewport(ClientViewportRect viewport)
{
    return viewer::ViewerViewport{
        viewport.x,
        viewport.y,
        viewport.width,
        viewport.height,
    };
}

void fit_item_preview_camera(viewer::ViewerSession& session, ClientViewportRect viewport, bool mannequin)
{
    session.fit_to_scene(to_viewer_viewport(viewport));
    if (mannequin) { return; }
    const auto bounds = session.scene()->current_bounds();
    auto& camera = session.camera();
    const float aspect = float(viewport.width) / float(viewport.height);
    const float half_angle = std::atan(std::tan(glm::radians(camera.fov_degrees()) * 0.5f) * std::min(aspect, 1.0f));
    // Fit the sphere against the narrower frustum dimension. A fixed multiple
    // of radius clips horizontal weapons in the portrait Item pane.
    const float distance = std::max(bounds.radius() * 2.5f, bounds.radius() * 1.05f / std::sin(half_angle));
    camera.set_orbit_view(bounds.center(), distance, 135.0f, 20.0f);
}

void apply_preview_camera_with_occlusion(
    viewer::ViewerSession& session,
    const nw::toolset::PreviewCameraState& source,
    nw::ObjectHandle actor,
    float dt_seconds,
    const nw::physics::PhysicsWorldState* physics_world = nullptr,
    nw::physics::PhysicsCameraState* camera_physics_state = nullptr,
    bool reset_smoothing = false)
{
    auto camera = source;
    camera.focus.z += nw::toolset::k_live_camera_focus_height_offset;
    nw::toolset::apply_live_preview_camera_with_occlusion(session, camera, actor, dt_seconds,
        physics_world, camera_physics_state, reset_smoothing);
}

void append_transient_debug_triangle(
    std::vector<viewer::DebugShapeVertex>& vertices,
    std::vector<uint32_t>& indices,
    const glm::vec3& a,
    const glm::vec3& b,
    const glm::vec3& c,
    const glm::vec4& color)
{
    const auto base = static_cast<uint32_t>(vertices.size());
    vertices.push_back({a, color});
    vertices.push_back({b, color});
    vertices.push_back({c, color});
    indices.insert(indices.end(), {base, base + 1, base + 2});
}

void append_transient_debug_segment(
    std::vector<viewer::DebugShapeVertex>& vertices,
    std::vector<uint32_t>& indices,
    const glm::vec3& a,
    const glm::vec3& b,
    const glm::vec4& color,
    float width)
{
    const glm::vec2 delta{b.x - a.x, b.y - a.y};
    const float length = glm::length(delta);
    if (length <= 1.0e-5f) return;

    const glm::vec2 side = glm::vec2{-delta.y, delta.x}
        * (0.5f * width / length);
    const auto base = static_cast<uint32_t>(vertices.size());
    vertices.push_back({{a.x + side.x, a.y + side.y, a.z}, color});
    vertices.push_back({{b.x + side.x, b.y + side.y, b.z}, color});
    vertices.push_back({{b.x - side.x, b.y - side.y, b.z}, color});
    vertices.push_back({{a.x - side.x, a.y - side.y, a.z}, color});
    indices.insert(indices.end(), {
                                      base,
                                      base + 1,
                                      base + 2,
                                      base,
                                      base + 2,
                                      base + 3,
                                  });
}

void append_transient_debug_box(
    std::vector<viewer::DebugShapeVertex>& vertices,
    std::vector<uint32_t>& indices,
    const glm::vec3& minimum,
    const glm::vec3& maximum,
    const glm::vec4& color)
{
    const auto base = static_cast<uint32_t>(vertices.size());
    vertices.insert(vertices.end(), {
                                        {{minimum.x, minimum.y, minimum.z}, color},
                                        {{maximum.x, minimum.y, minimum.z}, color},
                                        {{maximum.x, maximum.y, minimum.z}, color},
                                        {{minimum.x, maximum.y, minimum.z}, color},
                                        {{minimum.x, minimum.y, maximum.z}, color},
                                        {{maximum.x, minimum.y, maximum.z}, color},
                                        {{maximum.x, maximum.y, maximum.z}, color},
                                        {{minimum.x, maximum.y, maximum.z}, color},
                                    });
    constexpr std::array<uint32_t, 36> box_indices{
        4,
        5,
        6,
        4,
        6,
        7,
        0,
        2,
        1,
        0,
        3,
        2,
        0,
        1,
        5,
        0,
        5,
        4,
        1,
        2,
        6,
        1,
        6,
        5,
        2,
        3,
        7,
        2,
        7,
        6,
        3,
        0,
        4,
        3,
        4,
        7,
    };
    for (const uint32_t index : box_indices) {
        indices.push_back(base + index);
    }
}

} // namespace

struct ClientViewerViewport::Impl {
    struct PreviewLoadFailure {
        std::string resource;
        std::filesystem::path path;
        std::filesystem::file_time_type modified{};
        bool exists = false;
        bool has_modified = false;
    };

    explicit Impl(nw::gfx::Context* context_)
        : context(context_)
    {
    }

    ~Impl()
    {
        shutdown();
    }

    bool warm_runtime(const std::filesystem::path& project_dir, uint64_t module_generation)
    {
        if (!context) { return false; }
        const bool had_device = device != nullptr && session != nullptr;
        const auto start = std::chrono::steady_clock::now();
        if (!mount_project(project_dir, module_generation) || !ensure_runtime()) {
            return false;
        }
        if (!had_device && device && session) {
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start)
                                        .count();
            LOG_F(INFO, "Client viewer viewport: warmed 3D runtime in {}ms", elapsed_ms);
        }
        return true;
    }

    bool render(nw::gfx::CommandList* command_list,
        const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view area_resource,
        nw::toolset::ObjectDocument& document,
        ClientViewportRect viewport,
        int32_t dt_ms)
    {
        if (!context || !command_list || !viewport.valid()) {
            return false;
        }

        const std::string area_resref = area_resref_from_resource(area_resource);
        if (area_resref.empty()) {
            discard_scene();
            if (failed_area_resource != area_resource) {
                LOG_F(WARNING, "Client area render: not an area resource: {}", area_resource);
                failed_area_resource = std::string{area_resource};
            }
            return false;
        }
        failed_area_resource.clear();

        if (!mount_project(project_dir, module_generation)) {
            return false;
        }
        if (!ensure_runtime()) {
            return false;
        }
        apply_area_reload_request();
        if (!load_area(area_resref, document, viewport)) {
            return false;
        }
        apply_area_options_to_session();
        if (!synchronize_area_tile_grid()) {
            if (!tile_grid_failure_reported) {
                LOG_F(ERROR,
                    "Client area render: failed to synchronize the tile editing grid");
                tile_grid_failure_reported = true;
            }
        } else {
            tile_grid_failure_reported = false;
        }

        draw(command_list, viewport, dt_ms);
        return true;
    }

    bool render_browser_area(nw::gfx::CommandList* command_list,
        nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
        nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        uint64_t now, ClientViewportRect viewport, int32_t dt_ms)
    {
        if (!command_list || !viewport.valid()) { return false; }
        (void)prepare_browser_area(browser, views, loading, presentation, now, viewport);
        return draw_browser_area(command_list, browser, views, loading, presentation, viewport, dt_ms);
    }

    viewer::ViewerSession* prepare_browser_area(
        nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
        nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        uint64_t now, ClientViewportRect viewport)
    {
        using Phase = nw::toolset::BrowserAreaLoadingPhase;
        if (!context || !viewport.valid()
            || (loading.phase != Phase::loading && !presentation.area_request)) { return nullptr; }
        if (!mount_project(browser.resources_path, browser.generation) || !ensure_runtime()) {
            std::string error;
            (void)nw::toolset::cancel_browser_area_loading(browser, views, loading, now, error);
            // Mount/device failure can invalidate an installed consumer. Its
            // connection must reset even if the pending request cancelled.
            loading.phase = Phase::reset_required;
            loading.diagnostic = error.empty() ? "Cannot initialize the server area viewport" : std::move(error);
            if (session) { session->clear(); }
            presentation = {};
            return nullptr;
        }
        const auto generation = session->scene_generation();
        if (loading.phase == Phase::loading && loading.assets.tiles.phase == nw::toolset::NwnTileAssetPhase::ready
            && views.outgoing.empty()) { store_loaded_camera(); }
        (void)nw::toolset::advance_browser_area_loading(browser, views, loading, *session, presentation, now);
        if (!presentation.area_request || !session->scene() || !session->scene()->external_object_identities) { return nullptr; }
        if (generation != session->scene_generation()) {
            forget_area_tile_grid();
            loaded_area_resref = area_resref_from_resource(session->loaded_source());
            loaded_preview_resource.clear();
            clear_load_failures();
            if (!restore_camera(ClientViewerSceneKind::area, loaded_area_resref, viewport)) { fit_camera_to_scene(viewport); }
        }
        update_camera_viewport(viewport);
        apply_area_options_to_session();
        return session.get();
    }

    bool draw_browser_area(nw::gfx::CommandList* command_list,
        const nw::toolset::BrowserSession& browser, const nw::toolset::BrowserViews& views,
        const nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation, ClientViewportRect viewport, int32_t dt_ms)
    {
        if (!context || !command_list || !viewport.valid() || !session) { return false; }
        if (editor_session) {
            update_camera_viewport(viewport);
            draw(command_list, viewport, dt_ms);
            return true;
        }
        // Retained geometry is display-only while a replacement is in flight.
        // No old selection or authoring authority is republished.
        if (!presentation.area_request && nw::toolset::retained_browser_area_scene_current(browser, views, *session, loading)) {
            update_camera_viewport(viewport);
            draw(command_list, viewport, dt_ms, loading.retained_scene->source.area);
            return true;
        }
        if (!presentation.area_request || !session->scene() || !session->scene()->external_object_identities
            || session->scene_generation() != presentation.scene_generation) { return false; }
        (void)nw::toolset::reconcile_browser_area_presentation(browser, views, *session, presentation);
        if (!presentation.area_request || !session->scene()) { return false; }
        update_camera_viewport(viewport);
        draw(command_list, viewport, dt_ms, presentation.area);
        return true;
    }

    viewer::ViewerSession* prepare_live_area(ClientViewportRect viewport)
    {
        if (!context || !viewport.valid() || !ensure_runtime()) {
            return nullptr;
        }
        auto preview_options = session->preview_scene_load_options();
        preview_options.visual_render_mode = nw::ObjectVisualRenderMode::game;
        preview_options.area_object_editing = false;
        session->set_preview_scene_load_options(preview_options);
        session->set_area_lights_enabled(area_options.lights_enabled);
        session->set_area_debug_enabled(false);
        session->set_area_triggers_enabled(false);
        session->set_area_encounters_enabled(false);
        session->set_area_object_selection_enabled(false);
        session->clear_tile_grid_debug_geometry();
        update_camera_viewport(viewport);
        return session.get();
    }

    bool draw_live_area(nw::gfx::CommandList* command_list,
        uint64_t expected_scene_generation, ClientViewportRect viewport, int32_t dt_ms)
    {
        if (!context || !command_list || !viewport.valid() || !session
            || !session->scene() || !session->scene()->external_object_identities
            || expected_scene_generation == 0
            || session->scene_generation() != expected_scene_generation) {
            return false;
        }
        update_camera_viewport(viewport);
        draw(command_list, viewport, dt_ms);
        return true;
    }

    nw::ObjectHandle pick_live_area_object(
        float pixel_x, float pixel_y, ClientViewportRect viewport,
        std::span<const nw::ObjectHandle> candidates = {})
    {
        if (!session || !viewport.valid() || !session->scene()
            || session->scene_kind() != viewer::ViewerSceneKind::area
            || !session->scene()->area_render_scene) {
            return nw::ObjectHandle{};
        }
        const auto vv = to_viewer_viewport(viewport);
        if (!candidates.empty()) {
            const auto& scene = *session->scene();
            std::vector<nw::ObjectHandle> valid_candidates;
            valid_candidates.reserve(candidates.size());
            bool has_items = false;
            for (const auto h : candidates) {
                if (h.type == nw::ObjectType::invalid
                    || !scene.valid_object_identity(h)) {
                    continue;
                }
                // Items always go through the same occlusion and edge tolerance
                // as F9. Only other objects use the exact candidate ray below.
                if (h.type == nw::ObjectType::item) {
                    has_items = true;
                    continue;
                }
                if (std::ranges::find(valid_candidates, h) == valid_candidates.end()) {
                    valid_candidates.push_back(h);
                }
            }
            if (has_items) {
                const auto item = session->update_area_hover(glm::vec2{pixel_x, pixel_y}, vv);
                if (item.type == nw::ObjectType::item && std::ranges::find(candidates, item) != candidates.end()) {
                    return item;
                }
            }
            if (valid_candidates.empty()) {
                return nw::ObjectHandle{};
            }
            const auto hit = session->select_area_object_candidate(
                pixel_x, pixel_y, vv, valid_candidates);
            return hit.status == viewer::AreaObjectSelectionStatus::hit
                ? hit.object
                : nw::ObjectHandle{};
        }
        session->update_viewport(vv);
        const std::array pixels{glm::vec2{pixel_x, pixel_y}};
        std::array<viewer::AreaObjectSelection, 1> selections{};
        viewer::select_area_pointer_objects(
            pixels,
            session->camera(),
            vv,
            *session->scene()->area_render_scene,
            *session->scene(),
            selections,
            {
                .target = viewer::AreaObjectSelectionTarget::object,
                .triggers_enabled = false,
                .encounters_enabled = false,
                .model_fade_amounts = session->area_camera_occlusion_frame().active_model_fade_amounts(),
            });
        return selections[0].status == viewer::AreaObjectSelectionStatus::hit
            ? selections[0].object
            : nw::ObjectHandle{};
    }

    viewer::ViewerSession* prepare_browser_object(nw::toolset::BrowserSession& browser,
        nw::toolset::BrowserViews& views, nw::toolset::BrowserObjectLoading& loading,
        nw::toolset::BrowserAreaPresentation& presentation, uint64_t now, ClientViewportRect viewport)
    {
        using Phase = nw::toolset::BrowserObjectLoadingPhase;
        if (!context || !viewport.valid() || (loading.phase != Phase::loading && loading.phase != Phase::installed)) { return nullptr; }
        if (!mount_project(browser.resources_path, browser.generation) || !ensure_runtime()) {
            loading.phase = Phase::reset_required;
            loading.diagnostic = "Cannot initialize the server object viewport";
            return nullptr;
        }
        const auto generation = session->scene_generation();
        const auto retained_object = loading.retained_scene ? loading.retained_scene->owner : nw::ObjectHandle{};
        (void)nw::toolset::advance_browser_object_loading(browser, views, loading, *session, presentation, now);
        if (!presentation.area_request && !nw::toolset::retained_browser_object_scene_current(browser, views, *session, loading)) { return nullptr; }
        if (generation != session->scene_generation() && loading.phase == Phase::installed) {
            forget_area_tile_grid();
            loaded_area_resref.clear();
            loaded_preview_resource = session->loaded_source();
            clear_load_failures();
            if (retained_object != loading.owner
                && !restore_camera(ClientViewerSceneKind::preview, loaded_preview_resource, viewport)) { fit_camera_to_scene(viewport); }
        }
        update_camera_viewport(viewport);
        return session.get();
    }

    bool draw_browser_object(nw::gfx::CommandList* command_list,
        const nw::toolset::BrowserSession& browser, const nw::toolset::BrowserViews& views,
        const nw::toolset::BrowserObjectLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
        ClientViewportRect viewport, int32_t dt_ms)
    {
        if (context && command_list && viewport.valid() && session
            && nw::toolset::retained_browser_object_scene_current(browser, views, *session, loading)) {
            update_camera_viewport(viewport);
            draw(command_list, viewport, dt_ms);
            return true;
        }
        if (!context || !command_list || !viewport.valid() || !session
            || loading.phase != nw::toolset::BrowserObjectLoadingPhase::installed
            || !session->scene() || !session->scene()->external_object_identities
            || session->scene_generation() != loading.installed_scene || session->active_object() != loading.owner) { return false; }
        (void)nw::toolset::reconcile_browser_area_presentation(browser, views, *session, presentation);
        if (!presentation.area_request) { return false; }
        update_camera_viewport(viewport);
        draw(command_list, viewport, dt_ms);
        return true;
    }

    bool render_preview(nw::gfx::CommandList* command_list,
        const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view resource_path,
        nw::toolset::ObjectDocument& document,
        ClientViewportRect viewport,
        int32_t dt_ms)
    {
        if (!context || !command_list || !viewport.valid() || resource_path.empty()) {
            return false;
        }

        if (!mount_project(project_dir, module_generation)) {
            return false;
        }
        if (!ensure_runtime()) {
            return false;
        }
        if (!load_preview(resource_path, document, viewport)) {
            return false;
        }

        draw(command_list, viewport, dt_ms);
        return true;
    }

    bool prepare_preview(const std::filesystem::path& project_dir,
        uint64_t module_generation,
        std::string_view resource_path,
        nw::toolset::ObjectDocument& document)
    {
        if (!context || resource_path.empty()) {
            return false;
        }
        if (!mount_project(project_dir, module_generation)) {
            return false;
        }
        if (!ensure_runtime()) {
            return false;
        }

        constexpr ClientViewportRect load_viewport{0, 0, 8, 8};
        return load_preview(resource_path, document, load_viewport);
    }

    bool render_item_preview(nw::gfx::CommandList* command_list,
        nw::ObjectHandle object, nw::ObjectHandle item, uint64_t revision,
        ClientViewportRect viewport, int32_t dt_ms)
    {
        if (object.type == nw::ObjectType::invalid) {
            item_session.reset();
            preview_item = nw::ObjectHandle{};
            preview_object = nw::ObjectHandle{};
            item_preview_ready = false;
            return true;
        }
        if (!command_list || !viewport.valid() || !ensure_runtime()) { return false; }
        if (!item_session) { item_session = device->make_session(); }
        if (!item_session) { return false; }
        if (preview_object != object || preview_revision != revision || preview_item != item) {
            const bool retain_camera = preview_item == item && item_preview_ready;
            const bool retained_palettes = retain_camera && preview_object == object
                && item_session->refresh_live_object_palettes();
            const auto camera = item_session->camera();
            preview_object = object;
            preview_item = item;
            preview_revision = revision;
            if (!retained_palettes) {
                const nw::toolset::ScopedClientEditPhase trace{nw::toolset::ClientEditPhase::item_models};
                item_preview_ready = item_session->load_live_object(object, "Item preview");
            }
            item_preview_ready = item_preview_ready && !item_session->scene()->static_models.empty();
            if (item_preview_ready) {
                if (retain_camera) {
                    item_session->camera() = camera;
                } else {
                    fit_item_preview_camera(*item_session, viewport, object.type != nw::ObjectType::item);
                }
            }
        }
        if (!item_preview_ready) { return false; }
        item_session->tick(dt_ms);
        item_session->render(command_list, to_viewer_viewport(viewport));
        return true;
    }

    nw::render::viewer::ViewerSession* prepare_item_viewport()
    {
        if (!ensure_runtime()) { return nullptr; }
        if (!item_session) { item_session = device->make_session(); }
        return item_session.get();
    }

    bool render_prepared_item(nw::gfx::CommandList* command_list, nw::ObjectHandle item,
        uint64_t scene_generation, bool mannequin, ClientViewportRect viewport, int32_t dt_ms)
    {
        if (!item_session || !item_session->scene() || !item_session->scene()->external_object_identities
            || !scene_generation || item_session->scene_generation() != scene_generation
            || item_session->active_object() != item) {
            item_preview_ready = false;
            return false;
        }
        if (!command_list || !viewport.valid()) { return false; }
        if (preview_item != item || preview_revision != scene_generation || !item_preview_ready) {
            const bool retain_camera = preview_item == item && item_preview_ready;
            preview_item = item;
            preview_object = nw::ObjectHandle{};
            preview_revision = scene_generation;
            item_preview_ready = !item_session->scene()->static_models.empty();
            if (item_preview_ready && !retain_camera) {
                fit_item_preview_camera(*item_session, viewport, mannequin);
            }
        }
        if (!item_preview_ready) { return false; }
        item_session->tick(dt_ms);
        item_session->render(command_list, to_viewer_viewport(viewport));
        return true;
    }

    bool drag_item_preview(float dx, float dy)
    {
        if (!item_session || !item_session->scene() || !item_preview_ready) { return false; }
        item_session->camera().yaw(-dx * 0.35f);
        item_session->camera().pitch(-dy * 0.25f);
        return true;
    }

    bool zoom_item_preview(float delta)
    {
        if (!item_session || !item_session->scene() || !item_preview_ready || delta == 0.0f) { return false; }
        item_session->camera().move_forward(delta > 0 ? 4.0f : -4.0f, true);
        return true;
    }

    void discard_scene()
    {
        end_toolset_preview_visuals();
        store_loaded_camera();
        if (session) {
            session->clear();
        }
        forget_area_tile_grid();
        loaded_area_resref.clear();
        loaded_preview_resource.clear();
    }

    void clear()
    {
        item_session.reset();
        preview_object = nw::ObjectHandle{};
        preview_item = nw::ObjectHandle{};
        item_preview_ready = false;
        discard_scene();
        clear_load_failures();
    }

    void shutdown()
    {
        if (context) {
            nw::gfx::wait_idle(context);
        }
        clear();
        camera_states.clear();
        session.reset();
        device.reset();
        mounted_project.clear();
        mounted_module_generation = 0;
    }

    bool mount_project(const std::filesystem::path& project_dir, uint64_t module_generation)
    {
        auto& resources = nw::kernel::resman();
        if (project_dir.empty() || module_generation == 0) {
            LOG_F(ERROR, "Client viewer viewport: no project module is mounted");
            clear();
            return false;
        }

        const auto canonical = canonical_project_path(project_dir);
        if (!canonical) {
            LOG_F(ERROR, "Client viewer viewport: failed to resolve project path '{}'", project_dir.string());
            clear();
            return false;
        }

        if (!resources.module_container()) {
            LOG_F(ERROR, "Client viewer viewport: project module is unavailable");
            clear();
            return false;
        }

        if (mounted_project == *canonical && mounted_module_generation == module_generation) {
            return true;
        }

        if (context) {
            nw::gfx::wait_idle(context);
        }
        clear();
        camera_states.clear();
        session.reset();
        device.reset();

        mounted_project = *canonical;
        mounted_module_generation = module_generation;
        LOG_F(INFO, "Client viewer viewport: observing project '{}'", mounted_project.string());
        return true;
    }

    bool ensure_runtime()
    {
        if (!device) {
            device = std::make_unique<viewer::ViewerDevice>(context, nw::kernel::resman());
            viewer::ViewerDeviceOptions options{};
            options.shader_roots = viewer_shader_roots();
            if (!device->initialize(options)) {
                device.reset();
                LOG_F(ERROR, "Client viewer viewport: failed to initialize viewer device");
                return false;
            }
        }

        if (!session) {
            session = device->make_session();
            if (!session) {
                LOG_F(ERROR, "Client viewer viewport: failed to create viewer session");
                return false;
            }
            auto preview_options = session->preview_scene_load_options();
            preview_options.area_object_editing = true;
            session->set_preview_scene_load_options(preview_options);
            apply_area_options_to_session();
        }
        return true;
    }

    bool load_area(const std::string& area_resref, nw::toolset::ObjectDocument& document, ClientViewportRect viewport)
    {
        if (loaded_area_resref == area_resref && session && session->scene()
            && session->scene()->root_object == document.object()
            && nw::kernel::objects().valid(document.object())) {
            update_camera_viewport(viewport);
            return true;
        }

        if (!session) {
            return false;
        }
        if (failed_area_resref == area_resref) {
            return false;
        }

        if (!end_toolset_preview_visuals()) {
            LOG_F(WARNING,
                "Client area render: preview visuals could not be fully restored before loading '{}'",
                area_resref);
        }
        store_loaded_camera();
        const bool retained = document.object().type != nw::ObjectType::invalid;
        const bool loaded = retained
            ? session->load_live_object(document.object(), area_resref)
            : session->load_area(area_resref);
        if (!loaded || (!retained && !adopt_loaded_document(document))) {
            failed_area_resref = area_resref;
            discard_scene();
            LOG_F(ERROR, "Client area render: failed to load area '{}'", area_resref);
            return false;
        }
        forget_area_tile_grid();

        loaded_area_resref = area_resref;
        loaded_preview_resource.clear();
        failed_area_resref.clear();
        failed_preview.reset();
        if (!restore_camera(ClientViewerSceneKind::area, area_resref, viewport)) {
            fit_camera_to_scene(viewport);
        }
        return true;
    }

    bool adopt_loaded_document(nw::toolset::ObjectDocument& document)
    {
        auto* scene = session->scene();
        if (!scene || !scene->owns_root_object || !document.adopt(scene->root_object)) {
            return false;
        }
        scene->owns_root_object = false;
        return true;
    }

    bool load_preview(std::string_view resource_path, nw::toolset::ObjectDocument& document, ClientViewportRect viewport)
    {
        if (loaded_preview_resource == resource_path && session && session->scene()
            && session->scene()->root_object == document.object()
            && nw::kernel::objects().valid(document.object())) {
            update_camera_viewport(viewport);
            return true;
        }

        if (!session) {
            return false;
        }

        const auto relative_path = std::filesystem::path{std::string{resource_path}};
        const auto preview_path = relative_path.is_absolute() ? relative_path : mounted_project / relative_path;
        const bool retained = document.object().type != nw::ObjectType::invalid;
        if (!retained && preview_load_failure_is_current(resource_path, preview_path)) {
            return false;
        }
        if (!retained && !std::filesystem::exists(preview_path)) {
            LOG_F(ERROR, "Client preview viewport: resource file does not exist '{}'", preview_path.string());
            record_preview_load_failure(resource_path, preview_path);
            discard_scene();
            return false;
        }

        store_loaded_camera();
        const bool loaded = retained
            ? session->load_live_object(document.object(), preview_path.string())
            : session->load_object_file(preview_path);
        if (!loaded || (!retained && !adopt_loaded_document(document))) {
            record_preview_load_failure(resource_path, preview_path);
            discard_scene();
            LOG_F(ERROR, "Client preview viewport: failed to load '{}'", preview_path.string());
            return false;
        }
        forget_area_tile_grid();

        loaded_area_resref.clear();
        loaded_preview_resource = std::string{resource_path};
        failed_area_resref.clear();
        failed_preview.reset();
        if (!restore_camera(ClientViewerSceneKind::preview, resource_path, viewport)) {
            fit_camera_to_scene(viewport);
        }
        return true;
    }

    void clear_load_failures()
    {
        failed_area_resource.clear();
        failed_area_resref.clear();
        failed_preview.reset();
    }

    bool preview_load_failure_is_current(std::string_view resource_path, const std::filesystem::path& preview_path) const
    {
        if (!failed_preview || failed_preview->resource != resource_path || failed_preview->path != preview_path) {
            return false;
        }

        std::error_code ec;
        const bool exists = std::filesystem::exists(preview_path, ec);
        if (ec) {
            return true;
        }
        if (exists != failed_preview->exists) {
            return false;
        }
        if (!exists) {
            return true;
        }

        const auto modified = std::filesystem::last_write_time(preview_path, ec);
        if (ec || !failed_preview->has_modified) {
            return true;
        }
        return modified == failed_preview->modified;
    }

    void record_preview_load_failure(std::string_view resource_path, const std::filesystem::path& preview_path)
    {
        PreviewLoadFailure failure;
        failure.resource = std::string{resource_path};
        failure.path = preview_path;

        std::error_code ec;
        failure.exists = std::filesystem::exists(preview_path, ec);
        if (!ec && failure.exists) {
            failure.modified = std::filesystem::last_write_time(preview_path, ec);
            failure.has_modified = !ec;
        }
        failed_preview = std::move(failure);
    }

    void update_camera_viewport(ClientViewportRect viewport)
    {
        if (!session) {
            return;
        }
        session->update_viewport(to_viewer_viewport(viewport));
    }

    void store_loaded_camera()
    {
        // A server consumer may release its scene before the viewport changes
        // tabs. ViewerSession::clear retains the camera until that handoff.
        if (!session) {
            return;
        }
        if (!loaded_area_resref.empty()) {
            (void)camera_states.store(
                ClientViewerSceneKind::area, loaded_area_resref, session->camera());
        } else if (!loaded_preview_resource.empty()) {
            (void)camera_states.store(
                ClientViewerSceneKind::preview, loaded_preview_resource, session->camera());
        }
    }

    bool restore_camera(ClientViewerSceneKind kind,
        std::string_view resource,
        ClientViewportRect viewport)
    {
        if (!session || !camera_states.restore(kind, resource, session->camera())) {
            return false;
        }
        update_camera_viewport(viewport);
        return true;
    }

    void fit_camera_to_scene(ClientViewportRect viewport)
    {
        if (!session) {
            return;
        }
        session->fit_to_scene(to_viewer_viewport(viewport));
    }

    bool set_area_gameplay_view(ClientViewportRect viewport)
    {
        return session && session->set_area_gameplay_view(to_viewer_viewport(viewport));
    }

    bool drag(ClientViewportDragMode mode, float delta_x, float delta_y, ClientViewportRect viewport)
    {
        if (!session || !viewport.valid()) {
            return false;
        }

        update_camera_viewport(viewport);
        auto& camera = session->camera();
        if (mode == ClientViewportDragMode::look) {
            if (!loaded_area_resref.empty()) {
                return camera.orbit_around_target(
                    -delta_x * 0.35f,
                    delta_y * 0.25f,
                    kAreaCameraMinPitchDegrees,
                    kAreaCameraMaxPitchDegrees);
            }
            camera.yaw(-delta_x * 0.35f);
            camera.pitch(-delta_y * 0.25f);
        } else {
            const float pan_scale = camera.pan_units_per_pixel(static_cast<float>(viewport.height));
            camera.pan(-delta_x * pan_scale, delta_y * pan_scale);
        }
        return true;
    }

    bool select_area_object(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport,
        ClientAreaSelectionTarget target)
    {
        if (!session || !viewport.valid()) {
            return false;
        }

        const auto result = session->select_area_object(
            pixel_x,
            pixel_y,
            to_viewer_viewport(viewport),
            target == ClientAreaSelectionTarget::tile
                ? viewer::AreaObjectSelectionTarget::tile
                : viewer::AreaObjectSelectionTarget::object);
        return result.status != viewer::AreaObjectSelectionStatus::invalid_input;
    }

    std::optional<ClientAreaTileHit> area_tile_hit(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport)
    {
        if (!session || !viewport.valid()) {
            return std::nullopt;
        }

        const auto result = session->area_tile_hit(
            pixel_x, pixel_y, to_viewer_viewport(viewport));
        if (result.status != viewer::AreaObjectSelectionStatus::hit
            || result.source != viewer::AreaObjectSelectionSource::area_record
            || result.kind != nw::ObjectType::tile
            || result.tile_x < 0
            || result.tile_y < 0) {
            return std::nullopt;
        }
        return ClientAreaTileHit{
            .position = result.position,
            .distance = result.distance,
            .tile_x = result.tile_x,
            .tile_y = result.tile_y,
        };
    }

    bool set_area_object_selection(nw::ObjectHandle object) noexcept
    {
        return session && session->set_area_object_selection(object);
    }

    uint32_t active_area_debug_subindex(
        nw::ObjectHandle object) const noexcept
    {
        return session
            ? session->active_area_debug_subindex(object)
            : UINT32_MAX;
    }

    bool focus_area_object_selection() noexcept
    {
        return session && session->focus_area_object_selection();
    }

    std::optional<ClientViewportRay> viewport_ray(
        float pixel_x, float pixel_y, ClientViewportRect viewport)
    {
        if (!session || !viewport.valid()) return std::nullopt;
        const auto ray = session->viewport_ray(
            pixel_x, pixel_y, to_viewer_viewport(viewport));
        return ray
            ? std::optional<ClientViewportRay>{ClientViewportRay{
                  .origin = ray->origin,
                  .displacement = ray->direction,
              }}
            : std::nullopt;
    }

    std::optional<glm::vec3> area_surface_point(
        float pixel_x, float pixel_y, ClientViewportRect viewport)
    {
        if (!session || !viewport.valid()) {
            return std::nullopt;
        }
        return session->area_surface_point(
            pixel_x, pixel_y, to_viewer_viewport(viewport));
    }

    std::optional<ClientAreaDoorHit> area_door_hit(
        float pixel_x,
        float pixel_y,
        ClientViewportRect viewport,
        std::span<const nw::ObjectHandle> doors)
    {
        if (!session || !viewport.valid() || doors.empty()) {
            return std::nullopt;
        }
        const auto hit = session->select_area_object_candidate(
            pixel_x, pixel_y, to_viewer_viewport(viewport), doors);
        if (hit.status != viewer::AreaObjectSelectionStatus::hit) {
            return std::nullopt;
        }
        return ClientAreaDoorHit{
            .door = hit.object,
            .bounds_min = hit.bounds.min,
            .bounds_max = hit.bounds.max,
            .door_index = hit.candidate_index,
        };
    }

    bool preview_area_object_spatial(const nw::ObjectSpatialState& spatial)
    {
        if (!session) {
            return false;
        }
        const std::array rows{spatial};
        const auto stats = session->update_area_object_spatial_states(rows);
        return stats.render_model_root_count != 0
            || stats.debug_shape_vertex_count != 0;
    }

    bool append_area_object_previews(
        std::span<const nw::ObjectHandle> objects, float opacity)
    {
        return session && session->append_area_object_previews(objects, opacity).ok();
    }

    bool begin_browser_play_preview(std::string_view area_resource)
    {
        if (!device || editor_session || !matches_area_resource(area_resource)
            || !session->scene()->external_object_identities || session->loaded_source() != area_resource
            || area_tile_preview_lease.active) { return false; }

        // The retained viewer owns the editor camera and remote selection.
        // Only the private viewer owns native objects for navigation and play.
        auto play = device->make_session();
        if (!play) { return false; }
        play->set_preview_scene_load_options(session->preview_scene_load_options());
        if (!play->load_area(loaded_area_resref) || play->local_area_object().type != nw::ObjectType::area) { return false; }
        play->camera() = session->camera();
        editor_session = std::move(session);
        session = std::move(play);
        apply_area_options_to_session();
        session->set_area_object_selection_enabled(false);
        return true;
    }

    bool begin_toolset_preview_visuals(
        std::span<const nw::ObjectHandle> objects,
        std::span<const nw::toolset::PreviewDoorVisualState> doors,
        const nw::toolset::PreviewCameraState& camera,
        const nw::toolset::PreviewItemWorldView& items)
    {
        if (!session || objects.empty() || !transient_preview_objects.empty()
            || loaded_area_resref.empty()) {
            return false;
        }

        transient_door_animation_inputs.clear();
        transient_door_animation_inputs.reserve(doors.size());
        for (const auto& door : doors) {
            transient_door_animation_inputs.push_back({
                .owner = door.door,
                .state = door.state == nw::toolset::PreviewDoorState::open1
                    ? viewer::AreaDoorAnimationState::open1
                    : door.state == nw::toolset::PreviewDoorState::open2
                    ? viewer::AreaDoorAnimationState::open2
                    : viewer::AreaDoorAnimationState::closed,
                .phase = viewer::AreaDoorAnimationPhase::hold,
                .side = door.side,
            });
        }
        auto door_stats = session->begin_area_door_animation_lease(
            transient_door_animation_inputs, transient_door_animation_lease);
        const auto door_models_match = [&]() {
            return std::ranges::all_of(
                transient_door_animation_inputs,
                [&](const auto& input) {
                    return std::ranges::any_of(
                        transient_door_animation_lease.rows,
                        [owner = input.owner](const auto& row) {
                            return row.owner == owner;
                        });
                });
        };
        if (door_stats.rejected_input_count == 0 && !door_models_match()) {
            std::vector<nw::ObjectHandle> missing_doors;
            for (const auto& input : transient_door_animation_inputs) {
                if (std::ranges::none_of(transient_door_animation_lease.rows,
                        [&](const auto& row) { return row.owner == input.owner; })) {
                    missing_doors.push_back(input.owner);
                }
            }
            (void)session->restore_area_door_animation_lease(transient_door_animation_lease);
            if (!session->refresh_live_object_visuals(missing_doors).ok()) {
                transient_door_animation_inputs.clear();
                return false;
            }
            door_stats = session->begin_area_door_animation_lease(
                transient_door_animation_inputs,
                transient_door_animation_lease);
        }
        if (door_stats.rejected_input_count != 0 || !door_models_match()) {
            (void)session->restore_area_door_animation_lease(
                transient_door_animation_lease);
            transient_door_animation_inputs.clear();
            return false;
        }

        transient_saved_camera = session->camera();
        transient_preview_objects.assign(objects.begin(), objects.end());
        transient_authored_items.assign(items.authored.begin(), items.authored.end());
        transient_ground_items.assign(items.ground.begin(), items.ground.end());
        std::vector<nw::ObjectHandle> additions{objects.begin(), objects.end()};
        additions.insert(additions.end(), items.ground.begin(), items.ground.end());
        const auto append = session->replace_area_transient_visuals(items.authored, additions, items.area);
        if (!append.ok()) {
            (void)session->restore_area_door_animation_lease(
                transient_door_animation_lease);
            transient_door_animation_inputs.clear();
            LOG_F(ERROR, "Client preview visuals: {}", append.diagnostic);
            return false;
        }

        session->set_area_containers(items.containers, {}, &transient_container_lease);
        transient_animation_inputs.clear();
        transient_animation_inputs.reserve(objects.size());
        for (const auto object : objects) {
            if (object.type == nw::ObjectType::creature) {
                transient_animation_inputs.push_back({
                    .owner = object,
                    .locomotion = viewer::AreaCreatureLocomotion::idle,
                });
            }
        }
        (void)session->update_area_creature_animations(
            transient_animation_inputs);
        session->set_area_object_selection_enabled(false);
        preview_physics_world = {};
        preview_physics_handles.clear();
        preview_camera_physics_state = {};
        preview_physics_ready = false;
        if (const auto* area = nw::kernel::objects().get<nw::Area>(items.area)) {
            nw::nav::NavGeometry tile_geom;
            (void)nw::nav::build_area_tile_nav_geometry(
                *area, nw::kernel::resman(), tile_geom, /*build_adjacency=*/false);
            nw::physics::NwnPhysicsHullStats stats{};
            preview_physics_ready = nw::toolset::build_gameplay_camera_world(
                tile_geom, preview_physics_world, preview_physics_handles, stats);
        }
        apply_preview_camera_with_occlusion(
            *session,
            camera,
            objects.front(),
            0.0f,
            preview_physics_ready ? &preview_physics_world : nullptr,
            &preview_camera_physics_state,
            true);
        return true;
    }

    bool update_toolset_preview_items(const nw::toolset::PreviewItemWorldView& items,
        const nw::gameplay::ActorActionResult& result)
    {
        if (!session || transient_preview_objects.empty()) { return false; }
        session->set_open_area_containers({&items.open_container, items.open_container == nw::ObjectHandle{} ? 0u : 1u});
        if (!result.changed) { return true; }
        if (result.healed > 0 && result.item.type == nw::ObjectType::item && session->scene()) {
            const auto* actor = nw::kernel::objects().components().find_spatial(transient_preview_objects.front());
            if (actor) { nw::toolset::emit_potion_healing(*session->scene(), actor->position); }
        }
        std::vector<nw::ObjectHandle> removed;
        std::vector<nw::ObjectHandle> added;
        if (result.equipment_changed) {
            removed = transient_preview_objects;
            added = transient_preview_objects;
        }
        // Dropping equipped gear changes the actor and the ground in one tick.
        if (std::ranges::find(transient_ground_items, result.item) != transient_ground_items.end()) {
            removed.push_back(result.item);
        }
        if (std::ranges::find(items.ground, result.item) != items.ground.end()) {
            added.push_back(result.item);
        }
        // Moving an item between pack cells changes no scene visuals.
        if (removed.empty() && added.empty()) { return true; }
        const auto replaced = session->replace_area_transient_visuals(removed, added, items.area);
        if (!replaced.ok()) {
            LOG_F(ERROR, "Client preview item visuals: {}", replaced.diagnostic);
            return false;
        }
        transient_ground_items.assign(items.ground.begin(), items.ground.end());
        return true;
    }

    bool update_toolset_preview_visuals(
        std::span<const nw::ObjectSpatialState> spatial_rows,
        std::span<const nw::toolset::PreviewActorLocomotion> locomotion_rows,
        std::span<const nw::gameplay::ActorActionState> actions,
        std::span<const nw::VisualCue> visuals, std::span<const nw::EffectVisual> effects,
        nw::toolset::PlaySounds& sounds,
        std::span<const nw::toolset::PreviewDoorVisualState> doors,
        const nw::toolset::PreviewCameraState& camera)
    {
        if (!session || transient_preview_objects.empty()
            || spatial_rows.size() != transient_preview_objects.size()
            || locomotion_rows.size() != transient_preview_objects.size()
            || actions.size() != transient_preview_objects.size()) {
            return false;
        }

        const auto stats = session->update_area_object_spatial_states(spatial_rows);
        if (stats.render_model_root_count == 0) {
            return false;
        }
        for (size_t index = 0; index < transient_animation_inputs.size(); ++index) {
            auto& input = transient_animation_inputs[index];
            if (spatial_rows[index].owner != input.owner || actions[index].actor != input.owner) {
                return false;
            }
            const auto& action = actions[index];
            input.cast_applied = action.kind == nw::gameplay::ActionKind::use_ability && action.status == nw::gameplay::ActionStatus::applied;
            if (action.phase == nw::gameplay::ActionPhase::casting) {
                nw::toolset::apply_cast_animation(input, float(action.elapsed_ticks) / nw::gameplay::action_ticks_per_second,
                    action.ability_domain, action.ability_id, action.cast_ticks, session->scene());
            } else {
                input.cast_key = UINT64_MAX;
                nw::toolset::apply_item_animation(input, nw::gameplay::item_action_pose(action));
            }
            switch (locomotion_rows[index]) {
            case nw::toolset::PreviewActorLocomotion::walking_forward:
                input.locomotion = viewer::AreaCreatureLocomotion::walking_forward;
                break;
            case nw::toolset::PreviewActorLocomotion::walking_backward:
                input.locomotion = viewer::AreaCreatureLocomotion::walking_backward;
                break;
            case nw::toolset::PreviewActorLocomotion::strafing_left:
                input.locomotion = viewer::AreaCreatureLocomotion::strafing_left;
                break;
            case nw::toolset::PreviewActorLocomotion::strafing_right:
                input.locomotion = viewer::AreaCreatureLocomotion::strafing_right;
                break;
            case nw::toolset::PreviewActorLocomotion::turning_left:
                input.locomotion = viewer::AreaCreatureLocomotion::turning_left;
                break;
            case nw::toolset::PreviewActorLocomotion::turning_right:
                input.locomotion = viewer::AreaCreatureLocomotion::turning_right;
                break;
            case nw::toolset::PreviewActorLocomotion::idle:
                input.locomotion = viewer::AreaCreatureLocomotion::idle;
                break;
            }
        }
        if (session->scene()) { nw::toolset::sync_cast_visuals(*session->scene(), transient_animation_inputs, sounds); }
        const auto animation_stats = session->update_area_creature_animations(
            transient_animation_inputs);
        if (animation_stats.rejected_input_count != 0) {
            return false;
        }
        if (doors.size() != transient_door_animation_inputs.size()) {
            return false;
        }
        for (size_t index = 0; index < doors.size(); ++index) {
            const auto& door = doors[index];
            auto& input = transient_door_animation_inputs[index];
            if (door.door != input.owner) return false;
            input.state = door.state == nw::toolset::PreviewDoorState::open1
                ? viewer::AreaDoorAnimationState::open1
                : door.state == nw::toolset::PreviewDoorState::open2
                ? viewer::AreaDoorAnimationState::open2
                : viewer::AreaDoorAnimationState::closed;
            input.phase = door.transition
                ? viewer::AreaDoorAnimationPhase::transition
                : viewer::AreaDoorAnimationPhase::hold;
            input.side = door.side;
        }
        const auto door_stats = session->update_area_door_animations(
            transient_door_animation_inputs);
        if (door_stats.rejected_input_count != 0) return false;
        if (session->scene()) { nw::toolset::sync_effect_visuals(*session->scene(), effects); }
        if (!visuals.empty() && session->scene()) { nw::toolset::play_visuals(*session->scene(), visuals, sounds); }
        apply_preview_camera_with_occlusion(
            *session,
            camera,
            transient_preview_objects.front(),
            1.0f / 60.0f,
            preview_physics_ready ? &preview_physics_world : nullptr,
            &preview_camera_physics_state,
            false);
        return true;
    }

    bool update_toolset_preview_navigation_debug(
        const nw::toolset::PreviewNavigationDebugView& view)
    {
        // Placement previews use the same area overlay without starting F9 or
        // creating a transient simulation actor.
        if (!session || loaded_area_resref.empty()) return false;
        if (!view.enabled) {
            session->clear_transient_debug_geometry();
            transient_debug_vertices.clear();
            transient_debug_indices.clear();
            applied_navigation_debug_revision = std::numeric_limits<uint64_t>::max();
            return true;
        }
        if (applied_navigation_debug_revision == view.revision) return true;

        constexpr size_t kMaximumDebugVertices
            = static_cast<size_t>(std::numeric_limits<uint32_t>::max());
        const size_t route_segment_count = view.route_corners.empty()
            ? 0
            : view.route_corners.size() - 1;
        const size_t marker_segment_count = view.has_requested_target ? 2 : 0;
        if (view.triangles.size() > kMaximumDebugVertices / 3
            || route_segment_count > kMaximumDebugVertices / 4) {
            return false;
        }
        const size_t triangle_vertex_count = view.triangles.size() * 3;
        const size_t segment_count = route_segment_count + marker_segment_count;
        if (segment_count > (kMaximumDebugVertices - triangle_vertex_count) / 4
            || segment_count > (kMaximumDebugVertices - triangle_vertex_count) / 6) {
            return false;
        }
        const size_t vertex_count = triangle_vertex_count + segment_count * 4;
        const size_t index_count = triangle_vertex_count + segment_count * 6;

        transient_debug_vertices.clear();
        transient_debug_indices.clear();
        transient_debug_vertices.reserve(vertex_count);
        transient_debug_indices.reserve(index_count);

        constexpr glm::vec3 kSurfaceOffset{0.0f, 0.0f, 0.035f};
        constexpr glm::vec4 kWalkable{0.02f, 0.48f, 0.24f, 0.18f};
        constexpr glm::vec4 kBlocked{0.68f, 0.04f, 0.03f, 0.32f};
        for (size_t index = 0; index < view.triangles.size(); ++index) {
            const auto& triangle = view.triangles[index];
            const glm::vec4 color = triangle.state == nw::nav::NavDebugPolygonState::blocked
                ? kBlocked
                : kWalkable;
            append_transient_debug_triangle(
                transient_debug_vertices,
                transient_debug_indices,
                triangle.a + kSurfaceOffset,
                triangle.b + kSurfaceOffset,
                triangle.c + kSurfaceOffset,
                color);
        }

        constexpr glm::vec3 kRouteOffset{0.0f, 0.0f, 0.10f};
        constexpr glm::vec4 kTraversedRoute{0.28f, 0.30f, 0.32f, 0.85f};
        constexpr glm::vec4 kActiveRoute{0.02f, 0.88f, 1.0f, 0.95f};
        for (size_t index = 0; index < route_segment_count; ++index) {
            const glm::vec4 color = index + 1 < view.active_route_corner
                ? kTraversedRoute
                : kActiveRoute;
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                view.route_corners[index] + kRouteOffset,
                view.route_corners[index + 1] + kRouteOffset,
                color,
                0.09f);
        }

        if (view.has_requested_target) {
            constexpr float kTargetRadius = 0.28f;
            const glm::vec4 color = view.path_status == nw::nav::NavStatus::ok
                ? glm::vec4{0.08f, 0.95f, 0.20f, 0.95f}
                : view.path_status == nw::nav::NavStatus::clamped
                ? glm::vec4{1.0f, 0.58f, 0.02f, 0.95f}
                : glm::vec4{1.0f, 0.08f, 0.05f, 0.95f};
            const glm::vec3 target = view.requested_target
                + glm::vec3{0.0f, 0.0f, 0.14f};
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                target - glm::vec3{kTargetRadius, 0.0f, 0.0f},
                target + glm::vec3{kTargetRadius, 0.0f, 0.0f},
                color,
                0.08f);
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                target - glm::vec3{0.0f, kTargetRadius, 0.0f},
                target + glm::vec3{0.0f, kTargetRadius, 0.0f},
                color,
                0.08f);
        }

        if (!session->set_transient_debug_geometry(
                transient_debug_vertices, transient_debug_indices)) {
            return false;
        }
        applied_navigation_debug_revision = view.revision;
        return true;
    }

    bool update_area_region_preview(
        std::span<const glm::vec3> points,
        std::optional<glm::vec3> hover,
        bool closing_valid)
    {
        if (!session || loaded_area_resref.empty()) {
            return false;
        }
        if (points.empty() && !hover) {
            session->clear_transient_debug_geometry();
            transient_debug_vertices.clear();
            transient_debug_indices.clear();
            area_tile_overlay_joined_edges.clear();
            return true;
        }
        const auto finite = [](glm::vec3 point) {
            return std::isfinite(point.x)
                && std::isfinite(point.y)
                && std::isfinite(point.z);
        };
        if (std::ranges::any_of(points,
                [&finite](glm::vec3 point) { return !finite(point); })
            || (hover && !finite(*hover))) {
            return false;
        }

        if (points.size() > std::numeric_limits<uint32_t>::max() / 8u) {
            return false;
        }
        const size_t accepted_segments = points.empty()
            ? 0u
            : points.size() - 1;
        const size_t hover_segments = hover && !points.empty()
            ? (points.size() >= 2 ? 2u : 1u)
            : 0u;
        const size_t marker_count = points.size() + (hover ? 1u : 0u);
        const size_t segment_count = accepted_segments + hover_segments
            + marker_count * 2u;
        if (segment_count > std::numeric_limits<uint32_t>::max() / 6u) {
            return false;
        }
        transient_debug_vertices.clear();
        transient_debug_indices.clear();
        transient_debug_vertices.reserve(segment_count * 4u);
        transient_debug_indices.reserve(segment_count * 6u);

        constexpr glm::vec3 k_offset{0.0f, 0.0f, 0.10f};
        constexpr glm::vec4 k_outline{0.12f, 0.92f, 1.0f, 0.92f};
        constexpr glm::vec4 k_valid{0.18f, 1.0f, 0.34f, 0.92f};
        constexpr glm::vec4 k_invalid{1.0f, 0.16f, 0.12f, 0.92f};
        for (size_t index = 1; index < points.size(); ++index) {
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                points[index - 1] + k_offset,
                points[index] + k_offset,
                k_outline,
                0.08f);
        }
        if (hover && !points.empty()) {
            const glm::vec4 guide = closing_valid ? k_valid : k_invalid;
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                points.back() + k_offset,
                *hover + k_offset,
                guide,
                0.07f);
            if (points.size() >= 2) {
                append_transient_debug_segment(
                    transient_debug_vertices,
                    transient_debug_indices,
                    *hover + k_offset,
                    points.front() + k_offset,
                    guide,
                    0.05f);
            }
        }
        for (const glm::vec3 point : points) {
            constexpr float k_radius = 0.16f;
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                point + k_offset - glm::vec3{k_radius, 0.0f, 0.0f},
                point + k_offset + glm::vec3{k_radius, 0.0f, 0.0f},
                k_outline,
                0.06f);
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                point + k_offset - glm::vec3{0.0f, k_radius, 0.0f},
                point + k_offset + glm::vec3{0.0f, k_radius, 0.0f},
                k_outline,
                0.06f);
        }
        if (hover) {
            constexpr float k_radius = 0.16f;
            const glm::vec4 color = closing_valid ? k_valid : k_invalid;
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                *hover + k_offset - glm::vec3{k_radius, 0.0f, 0.0f},
                *hover + k_offset + glm::vec3{k_radius, 0.0f, 0.0f},
                color,
                0.06f);
            append_transient_debug_segment(
                transient_debug_vertices,
                transient_debug_indices,
                *hover + k_offset - glm::vec3{0.0f, k_radius, 0.0f},
                *hover + k_offset + glm::vec3{0.0f, k_radius, 0.0f},
                color,
                0.06f);
        }
        return session->set_transient_debug_geometry(
            transient_debug_vertices, transient_debug_indices);
    }

    bool update_area_tile_preview(
        nw::ObjectHandle area_handle,
        std::span<const viewer::AreaTilePreviewRow> rows,
        bool paintable,
        bool replace_tiles,
        std::optional<uint32_t> anchor_tile_index,
        std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
    {
        const auto* native = nw::kernel::objects().get<nw::Area>(area_handle);
        const auto grid = native
            ? nw::toolset::AreaTileGridSource{native->handle(), native->width, native->height, native->tiles, native->tileset}
            : nw::toolset::AreaTileGridSource{};
        return update_area_tile_preview(grid, rows, paintable, replace_tiles, anchor_tile_index, crosser_edges);
    }

    bool update_area_tile_preview(
        const nw::toolset::AreaTileGridSource& grid,
        std::span<const viewer::AreaTilePreviewRow> rows,
        bool paintable,
        bool replace_tiles,
        std::optional<uint32_t> anchor_tile_index,
        std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
    {
        if (!session || loaded_area_resref.empty()) {
            return false;
        }
        if (area_tile_preview_generation != session->scene_generation()) {
            area_tile_preview_lease = {};
            area_tile_preview_generation = session->scene_generation();
        }
        if (rows.empty() && crosser_edges.empty()) {
            if (area_tile_preview_lease.active) {
                const auto restored = session->restore_area_tile_previews(
                    area_tile_preview_lease);
                if (!restored.ok()) {
                    LOG_F(ERROR, "Client tile preview restore: {}",
                        restored.diagnostic);
                    return false;
                }
            }
            session->clear_transient_debug_geometry();
            transient_debug_vertices.clear();
            transient_debug_indices.clear();
            return true;
        }

        const auto* area = &grid;
        const uint64_t tile_count = area && area->width > 0 && area->height > 0
            ? static_cast<uint64_t>(area->width)
                * static_cast<uint64_t>(area->height)
            : 0;
        if (!area || !area->tileset || tile_count == 0
            || tile_count != area->tiles.size()
            || !std::isfinite(area->tileset->tile_height)
            || area->tileset->tile_height <= 0.0f
            || rows.size() > std::numeric_limits<uint32_t>::max() / 22u
            || crosser_edges.size()
                > std::numeric_limits<uint32_t>::max() / 24u
            || (anchor_tile_index && *anchor_tile_index >= tile_count)
            || std::ranges::any_of(rows,
                [area](const auto& row) {
                    return row.tile_index >= area->tiles.size();
                })
            || std::ranges::any_of(crosser_edges,
                [area](const auto& edge) {
                    return edge.axis
                            == nw::toolset::AreaTileEdgeAxis::horizontal
                        ? edge.x >= static_cast<uint32_t>(area->width)
                            || edge.y > static_cast<uint32_t>(area->height)
                        : edge.axis
                            == nw::toolset::AreaTileEdgeAxis::vertical
                        ? edge.x > static_cast<uint32_t>(area->width)
                            || edge.y
                                >= static_cast<uint32_t>(area->height)
                        : true;
                })) {
            return false;
        }

        bool preview_visible = paintable && !replace_tiles;
        if (paintable && replace_tiles && !rows.empty()) {
            const auto updated = session->update_area_tile_previews(
                viewer::AreaTilePreviewSource{grid.area, grid.width, grid.height, grid.tileset}, rows, area_tile_preview_lease);
            preview_visible = updated.ok();
            if (!preview_visible) {
                LOG_F(WARNING, "Client tile preview update: {}",
                    updated.diagnostic);
            }
        } else if (area_tile_preview_lease.active) {
            const auto restored = session->restore_area_tile_previews(
                area_tile_preview_lease);
            if (!restored.ok()) {
                LOG_F(ERROR, "Client tile preview restore: {}",
                    restored.diagnostic);
                return false;
            }
        }

        transient_debug_vertices.clear();
        transient_debug_indices.clear();
        transient_debug_vertices.reserve(
            rows.size() * 22u + crosser_edges.size() * 24u);
        transient_debug_indices.reserve(
            rows.size() * 30u + crosser_edges.size() * 60u);
        constexpr float k_tile_size = 10.0f;
        constexpr float k_offset = 0.08f;
        constexpr glm::vec4 k_valid_fill{0.18f, 0.92f, 0.42f, 0.14f};
        constexpr glm::vec4 k_valid_border{0.18f, 0.92f, 0.42f, 0.90f};
        constexpr glm::vec4 k_valid_anchor_fill{0.36f, 1.0f, 0.58f, 0.22f};
        constexpr glm::vec4 k_valid_anchor_border{0.58f, 1.0f, 0.70f, 1.0f};
        constexpr glm::vec4 k_blocked_fill{0.96f, 0.22f, 0.18f, 0.16f};
        constexpr glm::vec4 k_blocked_border{0.96f, 0.22f, 0.18f, 0.95f};
        const bool valid = paintable && preview_visible;
        const auto logical_height = [&](const viewer::AreaTilePreviewRow& row) {
            return paintable && replace_tiles
                ? row.height
                : area->tiles[row.tile_index].height;
        };
        bool rows_strictly_sorted = true;
        for (size_t index = 1; index < rows.size(); ++index) {
            if (rows[index - 1].tile_index >= rows[index].tile_index) {
                rows_strictly_sorted = false;
                break;
            }
        }
        const uint32_t area_width = static_cast<uint32_t>(area->width);
        const uint32_t area_height = static_cast<uint32_t>(area->height);
        if (!crosser_edges.empty()) {
            constexpr float k_slab_half_width = 0.72f;
            constexpr float k_slab_bottom_offset = 0.10f;
            constexpr float k_slab_height = 0.62f;
            const glm::vec4 fill = valid
                ? glm::vec4{0.30f, 0.94f, 0.58f, 0.34f}
                : k_blocked_fill;
            const glm::vec4 border
                = valid ? k_valid_anchor_border : k_blocked_border;
            const auto edge_height = [&](const auto& edge) {
                const uint32_t tile_x
                    = edge.axis == nw::toolset::AreaTileEdgeAxis::horizontal
                    ? edge.x
                    : std::min(edge.x, area_width - 1u);
                const uint32_t tile_y
                    = edge.axis == nw::toolset::AreaTileEdgeAxis::vertical
                    ? edge.y
                    : std::min(edge.y, area_height - 1u);
                const uint32_t tile_index = tile_y * area_width + tile_x;
                if (paintable && rows_strictly_sorted) {
                    const auto row = std::lower_bound(rows.begin(), rows.end(),
                        tile_index, [](const auto& candidate, uint32_t value) {
                            return candidate.tile_index < value;
                        });
                    if (row != rows.end() && row->tile_index == tile_index) {
                        return row->height;
                    }
                }
                return area->tiles[tile_index].height;
            };
            for (const auto edge : crosser_edges) {
                const auto span
                    = nw::toolset::resolve_area_tile_crosser_span(
                        area->width, area->height, edge);
                const float base_z = static_cast<float>(edge_height(edge))
                        * area->tileset->tile_height
                    + k_slab_bottom_offset;
                glm::vec3 minimum;
                glm::vec3 maximum;
                if (edge.axis
                    == nw::toolset::AreaTileEdgeAxis::horizontal) {
                    minimum = {
                        span.start.x - k_slab_half_width,
                        span.start.y,
                        base_z,
                    };
                    maximum = {
                        span.end.x + k_slab_half_width,
                        span.end.y,
                        base_z + k_slab_height,
                    };
                } else {
                    minimum = {
                        span.start.x,
                        span.start.y - k_slab_half_width,
                        base_z,
                    };
                    maximum = {
                        span.end.x,
                        span.end.y + k_slab_half_width,
                        base_z + k_slab_height,
                    };
                }
                if (!span.valid || !std::isfinite(base_z)) {
                    transient_debug_vertices.clear();
                    transient_debug_indices.clear();
                    return false;
                }
                append_transient_debug_box(transient_debug_vertices,
                    transient_debug_indices, minimum, maximum, fill);
                const glm::vec3 p0{minimum.x, minimum.y, maximum.z};
                const glm::vec3 p1{maximum.x, minimum.y, maximum.z};
                const glm::vec3 p2{maximum.x, maximum.y, maximum.z};
                const glm::vec3 p3{minimum.x, maximum.y, maximum.z};
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p0, p1, border, 0.12f);
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p1, p2, border, 0.12f);
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p2, p3, border, 0.12f);
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p3, p0, border, 0.12f);
            }
            return session->set_transient_debug_geometry(
                       transient_debug_vertices, transient_debug_indices,
                       false)
                && (!paintable || !replace_tiles || preview_visible);
        }
        constexpr uint8_t k_joined_bottom = 1u << 0u;
        constexpr uint8_t k_joined_right = 1u << 1u;
        constexpr uint8_t k_joined_top = 1u << 2u;
        constexpr uint8_t k_joined_left = 1u << 3u;
        area_tile_overlay_joined_edges.assign(rows.size(), 0u);
        if (rows_strictly_sorted) {
            for (size_t index = 1; index < rows.size(); ++index) {
                const auto& left = rows[index - 1];
                const auto& right = rows[index];
                if (right.tile_index == left.tile_index + 1u
                    && right.tile_index / area_width
                        == left.tile_index / area_width
                    && logical_height(left) == logical_height(right)) {
                    area_tile_overlay_joined_edges[index - 1]
                        |= k_joined_right;
                    area_tile_overlay_joined_edges[index] |= k_joined_left;
                }
            }

            size_t upper_index = 0;
            for (size_t index = 0; index < rows.size(); ++index) {
                const auto& lower = rows[index];
                if (lower.tile_index / area_width + 1u == area_height) {
                    continue;
                }
                const uint32_t upper_tile_index
                    = lower.tile_index + area_width;
                while (upper_index < rows.size()
                    && rows[upper_index].tile_index < upper_tile_index) {
                    ++upper_index;
                }
                if (upper_index < rows.size()
                    && rows[upper_index].tile_index == upper_tile_index
                    && logical_height(lower)
                        == logical_height(rows[upper_index])) {
                    area_tile_overlay_joined_edges[index] |= k_joined_top;
                    area_tile_overlay_joined_edges[upper_index]
                        |= k_joined_bottom;
                }
            }
        }

        for (size_t row_index = 0; row_index < rows.size(); ++row_index) {
            const auto& row = rows[row_index];
            const uint32_t tile_index = row.tile_index;
            const uint32_t x = tile_index % area_width;
            const uint32_t y = tile_index / area_width;
            const int32_t height = logical_height(row);
            const float overlay_z
                = static_cast<float>(height) * area->tileset->tile_height
                + k_offset;
            if (!std::isfinite(overlay_z)) {
                transient_debug_vertices.clear();
                transient_debug_indices.clear();
                return false;
            }
            const glm::vec3 p0{static_cast<float>(x) * k_tile_size,
                static_cast<float>(y) * k_tile_size, overlay_z};
            const glm::vec3 p1 = p0 + glm::vec3{k_tile_size, 0.0f, 0.0f};
            const glm::vec3 p2 = p0 + glm::vec3{k_tile_size, k_tile_size, 0.0f};
            const glm::vec3 p3 = p0 + glm::vec3{0.0f, k_tile_size, 0.0f};
            const bool anchor
                = anchor_tile_index && *anchor_tile_index == tile_index;
            const glm::vec4 fill = valid
                ? (anchor ? k_valid_anchor_fill : k_valid_fill)
                : k_blocked_fill;
            const glm::vec4 border = valid
                ? (anchor ? k_valid_anchor_border : k_valid_border)
                : k_blocked_border;
            const float border_width = anchor ? 0.15f : 0.09f;
            append_transient_debug_triangle(transient_debug_vertices,
                transient_debug_indices, p0, p1, p2, fill);
            append_transient_debug_triangle(transient_debug_vertices,
                transient_debug_indices, p0, p2, p3, fill);
            const uint8_t joined_edges
                = area_tile_overlay_joined_edges[row_index];
            if (anchor || !(joined_edges & k_joined_bottom)) {
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p0, p1, border, border_width);
            }
            if (anchor || !(joined_edges & k_joined_right)) {
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p1, p2, border, border_width);
            }
            if (anchor || !(joined_edges & k_joined_top)) {
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p2, p3, border, border_width);
            }
            if (anchor || !(joined_edges & k_joined_left)) {
                append_transient_debug_segment(transient_debug_vertices,
                    transient_debug_indices, p3, p0, border, border_width);
            }
        }
        return session->set_transient_debug_geometry(
                   transient_debug_vertices, transient_debug_indices, false)
            && (!paintable || !replace_tiles || preview_visible);
    }

    bool set_area_tile_grid(
        nw::ObjectHandle area_handle, bool enabled)
    {
        if (!session) {
            return false;
        }
        if (!enabled) {
            session->clear_tile_grid_debug_geometry();
            tile_grid_debug_geometry.vertices.clear();
            tile_grid_debug_geometry.indices.clear();
            tile_grid_area = nw::ObjectHandle{};
            tile_grid_enabled = false;
            return true;
        }

        const auto* area
            = nw::kernel::objects().get<nw::Area>(area_handle);
        if (!area
            || !nw::render::build_area_tile_grid_debug_geometry(
                *area, tile_grid_debug_geometry)) {
            session->clear_tile_grid_debug_geometry();
            forget_area_tile_grid();
            return false;
        }
        const bool applied = session->set_tile_grid_debug_geometry(
            tile_grid_debug_geometry.vertices,
            tile_grid_debug_geometry.indices);
        tile_grid_area = applied ? area_handle : nw::ObjectHandle{};
        tile_grid_enabled = applied;
        return applied;
    }

    void forget_area_tile_grid() noexcept
    {
        tile_grid_debug_geometry.vertices.clear();
        tile_grid_debug_geometry.indices.clear();
        tile_grid_area = nw::ObjectHandle{};
        tile_grid_enabled = false;
    }

    bool synchronize_area_tile_grid()
    {
        const auto* scene = session ? session->scene() : nullptr;
        const bool should_enable = area_options.tile_grid_enabled
            && scene && scene->is_area;
        if (!should_enable) {
            return !tile_grid_enabled
                || set_area_tile_grid(nw::ObjectHandle{}, false);
        }
        if (tile_grid_enabled && tile_grid_area == scene->root_object) {
            return true;
        }
        return set_area_tile_grid(scene->root_object, true);
    }

    bool end_toolset_preview_visuals() noexcept
    {
        const auto restore_editor = create_scope_exit([&] {
            if (editor_session) { session = std::move(editor_session); }
        });
        if (session) {
            session->clear_area_item_hover();
            session->set_area_containers({});
            session->set_area_hover_outline(nw::ObjectHandle{});
        }
        if (session) session->clear_transient_debug_geometry();
        if (session) session->clear_camera_occlusion();
        if (session) session->set_area_object_selection_enabled(true);
        preview_physics_world = {};
        preview_physics_handles.clear();
        preview_camera_physics_state = {};
        preview_physics_ready = false;
        transient_debug_vertices.clear();
        transient_debug_indices.clear();
        applied_navigation_debug_revision = std::numeric_limits<uint64_t>::max();
        bool doors_restored = true;
        bool tiles_restored = true;
        if (session && area_tile_preview_generation != session->scene_generation()) { area_tile_preview_lease = {}; }
        if (session && area_tile_preview_lease.active) {
            tiles_restored = session
                                 ->restore_area_tile_previews(
                                     area_tile_preview_lease)
                                 .ok();
        }
        if (session && transient_container_lease.active) {
            doors_restored = session->restore_area_door_animation_lease(transient_container_lease);
        }
        if (session && transient_door_animation_lease.active) {
            doors_restored = session->restore_area_door_animation_lease(
                                 transient_door_animation_lease)
                && doors_restored;
        }
        transient_door_animation_inputs.clear();
        if (transient_preview_objects.empty()) {
            transient_saved_camera.reset();
            return doors_restored && tiles_restored;
        }

        bool removed = false;
        if (session && session->scene()) {
            std::erase_if(session->scene()->particles, [](const auto& row) { return row.playback.has_value(); });
            std::vector<nw::ObjectHandle> removed_objects = transient_preview_objects;
            removed_objects.insert(removed_objects.end(), transient_ground_items.begin(), transient_ground_items.end());
            // Include originals so teardown also repairs a partially failed start.
            removed_objects.insert(removed_objects.end(), transient_authored_items.begin(), transient_authored_items.end());
            const auto result = session->replace_area_transient_visuals(
                removed_objects, transient_authored_items, session->scene()->root_object);
            removed = result.ok();
            if (!removed) {
                LOG_F(ERROR, "Client preview visual teardown: {}", result.diagnostic);
            }
            if (transient_saved_camera) {
                session->camera() = *transient_saved_camera;
            }
        }
        transient_preview_objects.clear();
        transient_ground_items.clear();
        transient_authored_items.clear();
        transient_animation_inputs.clear();
        transient_saved_camera.reset();
        return removed && doors_restored && tiles_restored;
    }

    std::optional<glm::vec3> area_camera_focus() const noexcept
    {
        if (!session || loaded_area_resref.empty()) {
            return std::nullopt;
        }
        return session->camera().get_target();
    }

    bool sync_area_object_spatial(nw::ObjectHandle object)
    {
        const auto* spatial = nw::kernel::objects().components().find_spatial(object);
        return spatial && preview_area_object_spatial(*spatial);
    }

    bool synchronize_live_area(nw::ObjectHandle area, nw::ObjectHandle selected_object)
    {
        if (!session || !session->synchronize_live_area(area, selected_object)) {
            return false;
        }
        forget_area_tile_grid();
        return synchronize_area_tile_grid();
    }

    bool rebuild_live_object(nw::ObjectHandle object)
    {
        return session && session->rebuild_live_object(object);
    }

    bool refresh_live_debug_geometry(nw::ObjectHandle object)
    {
        const std::array objects{object};
        return session && session->refresh_live_area_debug_geometry(objects).ok();
    }

    bool refresh_live_object_visual(nw::ObjectHandle object)
    {
        return session && session->refresh_live_object_visual(object);
    }

    bool refresh_live_area_tiles(
        nw::ObjectHandle area,
        std::span<const uint32_t> tile_indices)
    {
        if (!session || area_tile_preview_lease.active) {
            return false;
        }
        const auto refreshed
            = session->refresh_live_area_tiles(area, tile_indices);
        if (!refreshed.ok()) {
            LOG_F(ERROR, "Client live tile refresh: {}",
                refreshed.diagnostic);
        }
        return refreshed.ok();
    }

    bool refresh_live_area_weather(nw::ObjectHandle area)
    {
        return session && session->refresh_live_area_weather(area);
    }

    bool clear_area_object_selection() noexcept
    {
        return session && session->clear_area_object_selection();
    }

    bool zoom(float wheel_delta, ClientViewportRect viewport)
    {
        if (!session || wheel_delta == 0.0f || !viewport.valid()) {
            return false;
        }

        update_camera_viewport(viewport);
        session->camera().move_forward(wheel_delta > 0.0f ? 4.0f : -4.0f, true);
        return true;
    }

    bool camera_command(ClientViewportCameraCommand command, float scale, ClientViewportRect viewport)
    {
        if (!session || !viewport.valid()) {
            return false;
        }

        update_camera_viewport(viewport);
        auto& camera = session->camera();
        const float move_speed = 4.0f * scale;
        const float rotate_speed = 5.0f * scale;
        switch (command) {
        case ClientViewportCameraCommand::move_forward:
            if (!loaded_area_resref.empty()) {
                return camera.translate_planar(move_speed, 0.0f);
            }
            camera.move_forward(move_speed, true);
            break;
        case ClientViewportCameraCommand::move_backward:
            if (!loaded_area_resref.empty()) {
                return camera.translate_planar(-move_speed, 0.0f);
            }
            camera.move_forward(-move_speed, true);
            break;
        case ClientViewportCameraCommand::move_left:
            if (!loaded_area_resref.empty()) {
                return camera.translate_planar(0.0f, -move_speed);
            }
            camera.move_right(-move_speed);
            break;
        case ClientViewportCameraCommand::move_right:
            if (!loaded_area_resref.empty()) {
                return camera.translate_planar(0.0f, move_speed);
            }
            camera.move_right(move_speed);
            break;
        case ClientViewportCameraCommand::move_up:
            camera.move_up(move_speed);
            break;
        case ClientViewportCameraCommand::move_down:
            camera.move_up(-move_speed);
            break;
        case ClientViewportCameraCommand::yaw_left:
            if (!loaded_area_resref.empty()) {
                return camera.orbit_around_target(-rotate_speed, 0.0f,
                    kAreaCameraMinPitchDegrees,
                    kAreaCameraMaxPitchDegrees);
            }
            camera.yaw(-rotate_speed);
            break;
        case ClientViewportCameraCommand::yaw_right:
            if (!loaded_area_resref.empty()) {
                return camera.orbit_around_target(rotate_speed, 0.0f,
                    kAreaCameraMinPitchDegrees,
                    kAreaCameraMaxPitchDegrees);
            }
            camera.yaw(rotate_speed);
            break;
        case ClientViewportCameraCommand::pitch_up:
            if (!loaded_area_resref.empty()) {
                return camera.orbit_around_target(0.0f, -rotate_speed,
                    kAreaCameraMinPitchDegrees,
                    kAreaCameraMaxPitchDegrees);
            }
            camera.pitch(rotate_speed);
            break;
        case ClientViewportCameraCommand::pitch_down:
            if (!loaded_area_resref.empty()) {
                return camera.orbit_around_target(0.0f, rotate_speed,
                    kAreaCameraMinPitchDegrees,
                    kAreaCameraMaxPitchDegrees);
            }
            camera.pitch(-rotate_speed);
            break;
        case ClientViewportCameraCommand::zoom_in:
            camera.zoom(1.0f / (1.0f + 0.12f * scale));
            break;
        case ClientViewportCameraCommand::zoom_out:
            camera.zoom(1.0f + 0.12f * scale);
            break;
        case ClientViewportCameraCommand::fit:
            fit_camera_to_scene(viewport);
            break;
        case ClientViewportCameraCommand::gameplay:
            return set_area_gameplay_view(viewport);
        }
        return true;
    }

    const viewer::ViewerFrameStats* last_frame_stats() const noexcept
    {
        return session ? &session->last_frame_stats() : nullptr;
    }

    nw::ObjectHandle active_object() const noexcept
    {
        return session ? session->local_active_object() : nw::ObjectHandle{};
    }

    nw::ObjectHandle area_object() const noexcept
    {
        return session ? session->local_area_object() : nw::ObjectHandle{};
    }

    bool matches_area_resource(std::string_view area_resource) const
    {
        const auto* scene = session ? session->scene() : nullptr;
        return scene && scene->is_area
            && loaded_area_resref == area_resref_from_resource(area_resource);
    }

    void set_area_lights_enabled(bool enabled) noexcept
    {
        area_options.lights_enabled = enabled;
        apply_area_options_to_session();
    }

    bool area_lights_enabled_state() const noexcept
    {
        return area_options.lights_enabled;
    }

    void set_area_options(const ClientAreaViewerOptions& options) noexcept
    {
        area_options = options;
        apply_area_options_to_session();
    }

    ClientAreaViewerOptions area_options_state() const noexcept
    {
        return area_options;
    }

    void apply_area_options_to_session() noexcept
    {
        if (!session) {
            return;
        }

        session->set_area_lights_enabled(area_options.lights_enabled);
        session->set_area_debug_enabled(area_options.debug_enabled);
        session->set_area_triggers_enabled(area_options.triggers_enabled);
        session->set_area_encounters_enabled(area_options.encounters_enabled);
        nw::render::viewer::ForwardPlusRenderPolicy forward_plus_policy = session->forward_plus_policy();
        forward_plus_policy.enabled = area_options.forward_plus_enabled;
        forward_plus_policy.auto_configure_area = area_options.forward_plus_auto_configure_area;
        forward_plus_policy.config = nw::render::viewer::ForwardPlusConfig{
            .tile_size = area_options.forward_plus_tile_size,
            .depth_slices = area_options.forward_plus_depth_slices,
            .max_lights_per_cluster = area_options.forward_plus_max_lights_per_cluster,
        };
        forward_plus_policy.debug_mode = area_options.forward_plus_debug_mode;
        session->set_forward_plus_policy(forward_plus_policy);
        session->set_weather_override(area_options.weather_override, area_options.wind_override);
        session->set_authored_area_fog_enabled(area_options.fog_enabled);
        session->set_area_shadows_enabled(area_options.shadows_enabled);
        session->set_area_day_night_autoplay(false);
        const float elapsed = area_options.day_night_phase * viewer::kAreaDayNightCycleSeconds;
        if (session->area_day_night_elapsed_seconds() != elapsed) {
            session->set_area_day_night_elapsed_seconds(elapsed, true);
        }
    }

    void apply_area_reload_request()
    {
        if (applied_area_reload_generation == area_options.reload_generation) {
            return;
        }

        applied_area_reload_generation = area_options.reload_generation;
        if (!session) {
            return;
        }

        discard_scene();
        clear_load_failures();
    }

    void draw(nw::gfx::CommandList* command_list, ClientViewportRect viewport, int32_t dt_ms,
        nw::ObjectHandle external_area = nw::ObjectHandle{})
    {
        if (!session) {
            return;
        }

        session->tick(dt_ms);
        const auto& preview = area_options.color_preview;
        auto* scene = session->scene();
        if (preview.area.type == nw::ObjectType::area && scene && scene->is_area
            && preview.area == (scene->external_object_identities ? external_area : scene->root_object)) {
            if (const auto member = nw::object_area_color_member(preview.field)) {
                // Only the frame sees the draft. Keep the scene's clock and authored weather intact.
                auto& color = scene->area_weather.*member;
                const auto original = color;
                const auto restore = create_scope_exit([&] { color = original; });
                color = preview.color;
                session->render(command_list, to_viewer_viewport(viewport));
                return;
            }
        }
        session->render(command_list, to_viewer_viewport(viewport));
    }

    nw::gfx::Context* context = nullptr;
    std::filesystem::path mounted_project;
    uint64_t mounted_module_generation = 0;
    std::unique_ptr<viewer::ViewerDevice> device;
    std::unique_ptr<viewer::ViewerSession> session;
    std::unique_ptr<viewer::ViewerSession> editor_session;
    std::unique_ptr<viewer::ViewerSession> item_session;
    nw::ObjectHandle preview_object{};
    nw::ObjectHandle preview_item{};
    uint64_t preview_revision = 0;
    bool item_preview_ready = false;
    std::string loaded_area_resref;
    std::string loaded_preview_resource;
    std::string failed_area_resource;
    std::string failed_area_resref;
    std::optional<PreviewLoadFailure> failed_preview;
    ClientViewerCameraStates camera_states;
    std::optional<viewer::Camera> transient_saved_camera;
    std::vector<nw::ObjectHandle> transient_preview_objects;
    std::vector<nw::ObjectHandle> transient_authored_items;
    std::vector<nw::ObjectHandle> transient_ground_items;
    std::vector<viewer::AreaCreatureAnimationInput> transient_animation_inputs;
    std::vector<viewer::AreaDoorAnimationInput> transient_door_animation_inputs;
    viewer::AreaDoorAnimationLease transient_door_animation_lease;
    viewer::AreaDoorAnimationLease transient_container_lease;
    viewer::AreaTilePreviewLease area_tile_preview_lease;
    uint64_t area_tile_preview_generation = 0;
    std::vector<viewer::DebugShapeVertex> transient_debug_vertices;
    std::vector<uint32_t> transient_debug_indices;
    std::vector<uint8_t> area_tile_overlay_joined_edges;
    nw::render::AreaTileGridDebugGeometry tile_grid_debug_geometry;
    nw::ObjectHandle tile_grid_area{};
    ClientAreaViewerOptions area_options;
    uint64_t applied_area_reload_generation = 0;
    uint64_t applied_navigation_debug_revision = std::numeric_limits<uint64_t>::max();
    nw::physics::PhysicsWorldState preview_physics_world;
    nw::physics::NwnAreaPhysicsHandles preview_physics_handles;
    nw::physics::PhysicsCameraState preview_camera_physics_state;
    bool preview_physics_ready = false;
    bool tile_grid_enabled = false;
    bool tile_grid_failure_reported = false;
};

ClientViewerViewport::ClientViewerViewport(nw::gfx::Context* context)
    : impl_(std::make_unique<Impl>(context))
{
}

ClientViewerViewport::~ClientViewerViewport() = default;

bool ClientViewerViewport::warm_runtime(
    const std::filesystem::path& project_dir, uint64_t module_generation)
{
    return impl_ && impl_->warm_runtime(project_dir, module_generation);
}

bool ClientViewerViewport::render(nw::gfx::CommandList* command_list,
    const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view area_resource,
    nw::toolset::ObjectDocument& document,
    ClientViewportRect viewport,
    int32_t dt_ms)
{
    return impl_
        && impl_->render(
            command_list, project_dir, module_generation, area_resource, document, viewport, dt_ms);
}

bool ClientViewerViewport::render_browser_area(nw::gfx::CommandList* command_list,
    nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
    nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    uint64_t now, ClientViewportRect viewport, int32_t dt_ms)
{
    return impl_ && impl_->render_browser_area(command_list, browser, views, loading, presentation, now, viewport, dt_ms);
}

nw::render::viewer::ViewerSession* ClientViewerViewport::prepare_browser_area(
    nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
    nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    uint64_t now, ClientViewportRect viewport)
{
    return impl_ ? impl_->prepare_browser_area(browser, views, loading, presentation, now, viewport) : nullptr;
}

bool ClientViewerViewport::draw_browser_area(nw::gfx::CommandList* command_list,
    const nw::toolset::BrowserSession& browser, const nw::toolset::BrowserViews& views,
    const nw::toolset::BrowserAreaLoading& loading, nw::toolset::BrowserAreaPresentation& presentation, ClientViewportRect viewport, int32_t dt_ms)
{
    return impl_ && impl_->draw_browser_area(command_list, browser, views, loading, presentation, viewport, dt_ms);
}

nw::render::viewer::ViewerSession* ClientViewerViewport::prepare_live_area(ClientViewportRect viewport)
{
    return impl_ ? impl_->prepare_live_area(viewport) : nullptr;
}

bool ClientViewerViewport::draw_live_area(nw::gfx::CommandList* command_list,
    uint64_t expected_scene_generation, ClientViewportRect viewport, int32_t dt_ms)
{
    return impl_ && impl_->draw_live_area(command_list, expected_scene_generation, viewport, dt_ms);
}

nw::ObjectHandle ClientViewerViewport::pick_live_area_object(
    float pixel_x, float pixel_y, ClientViewportRect viewport,
    std::span<const nw::ObjectHandle> candidates)
{
    return impl_ ? impl_->pick_live_area_object(pixel_x, pixel_y, viewport, candidates) : nw::ObjectHandle{};
}

nw::render::viewer::ViewerSession* ClientViewerViewport::prepare_browser_object(
    nw::toolset::BrowserSession& browser, nw::toolset::BrowserViews& views,
    nw::toolset::BrowserObjectLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    uint64_t now, ClientViewportRect viewport)
{
    return impl_ ? impl_->prepare_browser_object(browser, views, loading, presentation, now, viewport) : nullptr;
}

bool ClientViewerViewport::draw_browser_object(nw::gfx::CommandList* command_list,
    const nw::toolset::BrowserSession& browser, const nw::toolset::BrowserViews& views,
    const nw::toolset::BrowserObjectLoading& loading, nw::toolset::BrowserAreaPresentation& presentation,
    ClientViewportRect viewport, int32_t dt_ms)
{
    return impl_ && impl_->draw_browser_object(command_list, browser, views, loading, presentation, viewport, dt_ms);
}

bool ClientViewerViewport::render_preview(nw::gfx::CommandList* command_list,
    const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view resource_path,
    nw::toolset::ObjectDocument& document,
    ClientViewportRect viewport,
    int32_t dt_ms)
{
    return impl_
        && impl_->render_preview(
            command_list, project_dir, module_generation, resource_path, document, viewport, dt_ms);
}

bool ClientViewerViewport::prepare_preview(const std::filesystem::path& project_dir,
    uint64_t module_generation,
    std::string_view resource_path,
    nw::toolset::ObjectDocument& document)
{
    return impl_
        && impl_->prepare_preview(project_dir, module_generation, resource_path, document);
}

void ClientViewerViewport::clear()
{
    if (impl_) {
        impl_->clear();
    }
}

void ClientViewerViewport::shutdown()
{
    if (impl_) {
        impl_->shutdown();
    }
}

bool ClientViewerViewport::drag(ClientViewportDragMode mode, float delta_x, float delta_y, ClientViewportRect viewport)
{
    return impl_ && impl_->drag(mode, delta_x, delta_y, viewport);
}

bool ClientViewerViewport::select_area_object(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport,
    ClientAreaSelectionTarget target)
{
    return impl_ && impl_->select_area_object(pixel_x, pixel_y, viewport, target);
}

nw::render::viewer::ViewerSession* ClientViewerViewport::browser_viewer_session() noexcept
{
    if (impl_ && impl_->editor_session) { return impl_->editor_session.get(); }
    return impl_ ? impl_->session.get() : nullptr;
}

nw::render::viewer::ViewerSession* ClientViewerViewport::play_preview_session() noexcept
{
    return impl_ && !impl_->transient_preview_objects.empty() ? impl_->session.get() : nullptr;
}

bool ClientViewerViewport::begin_browser_play_preview(std::string_view area_resource)
{
    return impl_ && impl_->begin_browser_play_preview(area_resource);
}

std::optional<ClientAreaTileHit> ClientViewerViewport::area_tile_hit(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport)
{
    return impl_
        ? impl_->area_tile_hit(pixel_x, pixel_y, viewport)
        : std::nullopt;
}

bool ClientViewerViewport::set_area_object_selection(nw::ObjectHandle object) noexcept
{
    return impl_ && impl_->set_area_object_selection(object);
}

uint32_t ClientViewerViewport::active_area_debug_subindex(
    nw::ObjectHandle object) const noexcept
{
    return impl_
        ? impl_->active_area_debug_subindex(object)
        : UINT32_MAX;
}

bool ClientViewerViewport::focus_area_object_selection() noexcept
{
    return impl_ && impl_->focus_area_object_selection();
}

std::optional<ClientViewportRay> ClientViewerViewport::viewport_ray(
    float pixel_x, float pixel_y, ClientViewportRect viewport)
{
    return impl_ ? impl_->viewport_ray(pixel_x, pixel_y, viewport) : std::nullopt;
}

std::optional<glm::vec3> ClientViewerViewport::area_surface_point(
    float pixel_x, float pixel_y, ClientViewportRect viewport)
{
    return impl_ ? impl_->area_surface_point(pixel_x, pixel_y, viewport) : std::nullopt;
}

nw::ObjectHandle ClientViewerViewport::update_area_hover(
    std::optional<glm::vec2> pixel, ClientViewportRect viewport)
{
    if (!impl_ || !impl_->session) { return nw::ObjectHandle{}; }
    return impl_->session->update_area_hover(pixel, to_viewer_viewport(viewport));
}

std::optional<ClientAreaDoorHit> ClientViewerViewport::area_door_hit(
    float pixel_x,
    float pixel_y,
    ClientViewportRect viewport,
    std::span<const nw::ObjectHandle> doors)
{
    return impl_
        ? impl_->area_door_hit(pixel_x, pixel_y, viewport, doors)
        : std::nullopt;
}

bool ClientViewerViewport::preview_area_object_spatial(const nw::ObjectSpatialState& spatial)
{
    return impl_ && impl_->preview_area_object_spatial(spatial);
}

bool ClientViewerViewport::append_area_object_previews(
    std::span<const nw::ObjectHandle> objects, float opacity)
{
    return impl_ && impl_->append_area_object_previews(objects, opacity);
}

bool ClientViewerViewport::begin_toolset_preview_visuals(
    std::span<const nw::ObjectHandle> objects,
    std::span<const nw::toolset::PreviewDoorVisualState> doors,
    const nw::toolset::PreviewCameraState& camera,
    const nw::toolset::PreviewItemWorldView& items)
{
    return impl_ && impl_->begin_toolset_preview_visuals(objects, doors, camera, items);
}

bool ClientViewerViewport::update_toolset_preview_items(const nw::toolset::PreviewItemWorldView& items,
    const nw::gameplay::ActorActionResult& result)
{
    return impl_ && impl_->update_toolset_preview_items(items, result);
}

bool ClientViewerViewport::update_toolset_preview_visuals(
    std::span<const nw::ObjectSpatialState> spatial_rows,
    std::span<const nw::toolset::PreviewActorLocomotion> locomotion_rows,
    std::span<const nw::gameplay::ActorActionState> actions,
    std::span<const nw::VisualCue> visuals, std::span<const nw::EffectVisual> effects,
    nw::toolset::PlaySounds& sounds,
    std::span<const nw::toolset::PreviewDoorVisualState> doors,
    const nw::toolset::PreviewCameraState& camera)
{
    return impl_
        && impl_->update_toolset_preview_visuals(
            spatial_rows, locomotion_rows, actions, visuals, effects, sounds, doors, camera);
}

bool ClientViewerViewport::update_toolset_preview_navigation_debug(
    const nw::toolset::PreviewNavigationDebugView& view)
{
    return impl_ && impl_->update_toolset_preview_navigation_debug(view);
}

bool ClientViewerViewport::update_area_region_preview(
    std::span<const glm::vec3> points,
    std::optional<glm::vec3> hover,
    bool closing_valid)
{
    return impl_
        && impl_->update_area_region_preview(points, hover, closing_valid);
}

bool ClientViewerViewport::update_area_tile_preview(
    nw::ObjectHandle area,
    std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
    bool paintable,
    bool replace_tiles,
    std::optional<uint32_t> anchor_tile_index,
    std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
{
    return impl_
        && impl_->update_area_tile_preview(
            area, rows, paintable, replace_tiles, anchor_tile_index,
            crosser_edges);
}

bool ClientViewerViewport::update_area_tile_preview(
    const nw::toolset::AreaTileGridSource& area,
    std::span<const nw::render::viewer::AreaTilePreviewRow> rows,
    bool paintable,
    bool replace_tiles,
    std::optional<uint32_t> anchor_tile_index,
    std::span<const nw::toolset::AreaTileCrosserEdge> crosser_edges)
{
    return impl_
        && impl_->update_area_tile_preview(
            area, rows, paintable, replace_tiles, anchor_tile_index,
            crosser_edges);
}

bool ClientViewerViewport::end_toolset_preview_visuals() noexcept
{
    return impl_ && impl_->end_toolset_preview_visuals();
}

std::optional<glm::vec3> ClientViewerViewport::area_camera_focus() const noexcept
{
    return impl_ ? impl_->area_camera_focus() : std::nullopt;
}

bool ClientViewerViewport::sync_area_object_spatial(nw::ObjectHandle object)
{
    return impl_ && impl_->sync_area_object_spatial(object);
}

bool ClientViewerViewport::synchronize_live_area(
    nw::ObjectHandle area, nw::ObjectHandle selected_object)
{
    return impl_ && impl_->synchronize_live_area(area, selected_object);
}

bool ClientViewerViewport::refresh_live_area_tiles(
    nw::ObjectHandle area, std::span<const uint32_t> tile_indices)
{
    return impl_
        && impl_->refresh_live_area_tiles(area, tile_indices);
}

bool ClientViewerViewport::refresh_live_area_weather(nw::ObjectHandle area)
{
    return impl_ && impl_->refresh_live_area_weather(area);
}

bool ClientViewerViewport::rebuild_live_object(nw::ObjectHandle object)
{
    return impl_ && impl_->rebuild_live_object(object);
}

bool ClientViewerViewport::refresh_live_debug_geometry(nw::ObjectHandle object)
{
    return impl_ && impl_->refresh_live_debug_geometry(object);
}

bool ClientViewerViewport::refresh_live_object_visual(nw::ObjectHandle object)
{
    return impl_ && impl_->refresh_live_object_visual(object);
}

bool ClientViewerViewport::clear_area_object_selection() noexcept
{
    return impl_ && impl_->clear_area_object_selection();
}

bool ClientViewerViewport::zoom(float wheel_delta, ClientViewportRect viewport)
{
    return impl_ && impl_->zoom(wheel_delta, viewport);
}

bool ClientViewerViewport::camera_command(ClientViewportCameraCommand command, float scale, ClientViewportRect viewport)
{
    return impl_ && impl_->camera_command(command, scale, viewport);
}

void ClientViewerViewport::set_area_options(const ClientAreaViewerOptions& options) noexcept
{
    if (impl_) {
        impl_->set_area_options(options);
    }
}

ClientAreaViewerOptions ClientViewerViewport::area_options() const noexcept
{
    return impl_ ? impl_->area_options_state() : ClientAreaViewerOptions{};
}

void ClientViewerViewport::set_area_lights_enabled(bool enabled) noexcept
{
    if (impl_) {
        impl_->set_area_lights_enabled(enabled);
    }
}

bool ClientViewerViewport::area_lights_enabled() const noexcept
{
    return impl_ ? impl_->area_lights_enabled_state() : true;
}

const nw::render::viewer::ViewerFrameStats* ClientViewerViewport::last_frame_stats() const noexcept
{
    return impl_ ? impl_->last_frame_stats() : nullptr;
}

nw::ObjectHandle ClientViewerViewport::active_object() const noexcept
{
    return impl_->active_object();
}

nw::ObjectHandle ClientViewerViewport::area_object() const noexcept
{
    return impl_->area_object();
}

bool ClientViewerViewport::matches_area_resource(std::string_view area_resource) const
{
    return impl_ && impl_->matches_area_resource(area_resource);
}

bool ClientViewerViewport::render_item_preview(nw::gfx::CommandList* command_list,
    nw::ObjectHandle object, nw::ObjectHandle item, uint64_t revision,
    ClientViewportRect viewport, int32_t dt_ms)
{
    return impl_->render_item_preview(command_list, object, item, revision, viewport, dt_ms);
}

nw::render::viewer::ViewerSession* ClientViewerViewport::prepare_item_viewport()
{
    return impl_ ? impl_->prepare_item_viewport() : nullptr;
}

nw::render::viewer::ViewerSession* ClientViewerViewport::item_viewer_session() noexcept
{
    return impl_ ? impl_->item_session.get() : nullptr;
}

bool ClientViewerViewport::render_prepared_item(nw::gfx::CommandList* command_list,
    nw::ObjectHandle item, uint64_t scene_generation, bool mannequin, ClientViewportRect viewport, int32_t dt_ms)
{
    return impl_ && impl_->render_prepared_item(command_list, item, scene_generation, mannequin, viewport, dt_ms);
}

bool ClientViewerViewport::drag_item_preview(float dx, float dy)
{
    return impl_->drag_item_preview(dx, dy);
}

bool ClientViewerViewport::zoom_item_preview(float delta)
{
    return impl_->zoom_item_preview(delta);
}
