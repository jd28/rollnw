#include "area_door_hooks.hpp"
#include "area_regions.hpp"
#include "client_application_commands.hpp"
#include "client_application_editor.hpp"
#include "client_application_input.hpp"
#include "client_application_shell.hpp"

#include <nw/server/protocol_json.hpp>

#include <cmath>
#include <glm/geometric.hpp>

namespace nw::toolset::client_application_detail {
void arm_area_object_placement(ClientRenderer& renderer, ClientApplicationState& state, nw::Resource resource, Rml::Vector2f point)
{
    if (state.area_object_placement.active()) { cancel_area_object_placement(renderer, state); }
    if (state.backend.server_workspace()) {
        if (!placement_blueprint_resource(resource)) { return; }
        state.area_object_placement.resource = std::move(resource);
        state.area_object_placement.drag_start = point;
        state.area_object_placement.tab_id = state.workspace.active_tab_id();
        state.area_object_placement.phase = AreaObjectPlacementPhase::armed;
        state.browser_placement_point = point;
        return;
    }
    nw::toolset::arm_area_object_placement(renderer, state.area_object_placement,
        std::move(resource), point, state.workspace.active_tab_id());
}

void cancel_area_object_placement(ClientRenderer& renderer, ClientApplicationState& state)
{
    if (state.backend.server_workspace() || state.browser_placement_request) {
        std::string error;
        if (region_blueprint_resource(state.area_object_placement.resource)) {
            renderer.update_viewer_area_region_preview({}, std::nullopt, false);
        }
        if (auto* viewer = renderer.browser_viewer_session()) {
            if (!remove_browser_preview_ghost(*viewer, state.browser_placement_assets, error)) {
                append_output(state, "error", error);
                fail_browser_session(state.backend.server_session(), error);
            }
        }
        if (state.browser_placement_request) {
            if (auto* preview = state.backend.server_preview()) {
                preview->cancelled_request = state.browser_placement_request;
                if (preview->key.context.subscription == state.browser_placement_request) { preview->cancelled = true; }
            }
        }
        state.browser_placement_request = 0;
        state.browser_placement_released = false;
        state.browser_placement_assets = {};
        state.area_object_placement = {};
        return;
    }
    nw::toolset::cancel_area_object_placement(renderer, state.area_object_placement, state.shell);
}

bool update_area_object_placement(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point, const std::optional<WorkspaceViewerViewportRequest>& viewport)
{
    if (state.backend.server_workspace()) {
        if (!state.area_object_placement.active()) { return false; }
        if (!state.browser_placement_released) { state.browser_placement_point = point; }
        auto& placement = state.area_object_placement;
        const auto delta = point - placement.drag_start;
        placement.threshold_crossed |= std::abs(delta.x) >= kWorkspaceTabDragThresholdPx
            || std::abs(delta.y) >= kWorkspaceTabDragThresholdPx;
        if (placement.threshold_crossed) {
            state.browser.pressed_recent_index = -1;
            advance_browser_placement(renderer, state, viewport);
        }
        return placement.threshold_crossed;
    }
    const std::optional<ClientViewportRect> area_viewport = viewport && viewport->kind == WorkspaceViewerViewportKind::area
        ? std::optional<ClientViewportRect>{viewport->rect}
        : std::nullopt;
    return nw::toolset::update_area_object_placement(renderer, state.area_object_placement,
        point, area_viewport, state.workspace.active_tab_id(), state.browser.pressed_recent_index, state.shell);
}

bool accept_area_region_point(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
    if (state.backend.server_workspace()) {
        auto& placement = state.area_object_placement;
        if (!placement.region_drawing || state.browser_placement_released) { return false; }
        update_area_object_placement(renderer, state, point, viewport);
        if (placement.phase != AreaObjectPlacementPhase::ghost_valid || !placement.region_hover) {
            if (!placement.diagnostic.empty()) { append_output(state, "warn", placement.diagnostic); }
            return false;
        }
        placement.region_points.push_back(*placement.region_hover);
        placement.region_hover.reset();
        placement.region_closing_valid = false;
        renderer.update_viewer_area_region_preview(placement.region_points, std::nullopt, false);
        return true;
    }
    return nw::toolset::accept_area_region_point(renderer, state.area_object_placement,
        point, viewport.rect, state.shell);
}

bool complete_area_region_placement(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
    if (state.backend.server_workspace()) {
        auto& placement = state.area_object_placement;
        if (!placement.region_drawing || state.browser_placement_released) { return false; }
        update_area_object_placement(renderer, state, point, viewport);
        if (!placement.region_hover || !state.browser_area.scene_source) { return false; }
        auto points = placement.region_points;
        const auto delta = points.empty() ? glm::vec3{1.0f} : points.back() - *placement.region_hover;
        if (points.empty() || glm::dot(delta, delta) > 1.0e-8f) { points.push_back(*placement.region_hover); }
        AreaRegionGeometry geometry;
        const auto& area = state.browser_area.scene_source->source;
        if (!build_area_region_geometry(area.width, area.height, points, geometry, placement.diagnostic)) {
            append_output(state, "warn", placement.diagnostic);
            return false;
        }
        placement.preview.position = geometry.root_position;
        placement.region_points = std::move(geometry.local_points);
        placement.region_hover.reset();
        placement.phase = AreaObjectPlacementPhase::ghost_valid;
        state.browser_placement_released = true;
        renderer.update_viewer_area_region_preview({}, std::nullopt, false);
        return true;
    }
    return nw::toolset::complete_area_region_placement(renderer, state.area_object_placement,
        point, viewport.rect, state.backend, command_context(state, nw::toolset::CommandSource::renderer), state.shell);
}

void commit_area_object_placement(ClientRenderer& renderer, ClientApplicationState& state)
{
    if (!state.area_object_placement.active()) { return; }
    if (state.backend.server_workspace()) {
        if (state.area_object_placement.phase == AreaObjectPlacementPhase::ghost_invalid) {
            append_output(state, "warn", state.area_object_placement.diagnostic.empty() ? "Placement ray did not hit the active Area" : state.area_object_placement.diagnostic);
            cancel_area_object_placement(renderer, state);
        } else {
            state.browser_placement_released = true;
        }
        return;
    }
    nw::toolset::commit_area_object_placement(renderer, state.area_object_placement,
        state.backend, command_context(state, nw::toolset::CommandSource::renderer), state.shell);
}

void advance_browser_placement(ClientRenderer& renderer, ClientApplicationState& state,
    const std::optional<WorkspaceViewerViewportRequest>& viewport)
{
    auto& placement = state.area_object_placement;
    if (!state.backend.server_workspace() || !placement.active() || !placement.threshold_crossed) { return; }
    auto& session = state.backend.server_session();
    auto* views = state.backend.server_views();
    auto* authoring = state.backend.server_authoring();
    auto* preview = state.backend.server_preview();
    auto* viewer = renderer.browser_viewer_session();
    const auto now = server::detail::network_time_ms();
    const auto reject = [&](std::string_view message) {
        append_output(state, "warn", message);
        cancel_area_object_placement(renderer, state);
    };
    if (!views || !authoring || !preview || !viewer || session.phase != BrowserPhase::ready
        || placement.tab_id != state.workspace.active_tab_id() || state.browser_area.area.type != ObjectType::area) {
        reject("Placement lost its active server Area");
        return;
    }
    const auto point = state.browser_placement_point;
    const auto surface = state.browser_placement_released ? std::optional<glm::vec3>{placement.preview.position}
        : viewport && viewport->kind == WorkspaceViewerViewportKind::area
            && viewport->rect.contains_point(point.x, point.y)
        ? renderer.viewer_area_surface_point(point.x, point.y, viewport->rect)
        : std::nullopt;
    if (!surface) {
        placement.phase = AreaObjectPlacementPhase::ghost_invalid;
        placement.region_hover.reset();
        placement.diagnostic = "Placement ray did not hit the active Area";
        if (region_blueprint_resource(placement.resource)) {
            renderer.update_viewer_area_region_preview(placement.region_points, std::nullopt, false);
        }
        return;
    }
    placement.preview.position = *surface;
    placement.phase = AreaObjectPlacementPhase::armed;
    const bool region = region_blueprint_resource(placement.resource);
    if (region && !state.browser_placement_released) {
        if (!state.browser_area.scene_source) {
            reject("Region placement lost its Area dimensions");
            return;
        }
        auto points = placement.region_points;
        points.push_back(*surface);
        const auto& area = state.browser_area.scene_source->source;
        const bool valid = validate_area_region_path(area.width, area.height, points, false, placement.diagnostic);
        std::string closing_error;
        placement.region_closing_valid = valid && points.size() >= 3
            && validate_area_region_path(area.width, area.height, points, true, closing_error);
        placement.region_hover = *surface;
        placement.phase = valid ? AreaObjectPlacementPhase::ghost_valid : AreaObjectPlacementPhase::ghost_invalid;
        if (!renderer.update_viewer_area_region_preview(placement.region_points, placement.region_hover, placement.region_closing_valid)) {
            reject("Region preview construction failed");
            return;
        }
    }
    std::string error;
    if (authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected) {
        const auto& metadata = state.backend.server_metadata();
        if (metadata.phase != BrowserMetadataPhase::ready) { return; }
        if (!begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now, error)) { reject(error); }
        return;
    }
    if (authoring->phase == BrowserAuthoringPhase::failed) {
        reject(authoring->diagnostic);
        return;
    }
    if (!state.browser_placement_request) {
        if (preview->active || authoring->phase != BrowserAuthoringPhase::ready || !authoring->outgoing.empty()) { return; }
        server::WorkspaceCaptureQuery query;
        query.preview_area = state.browser_area.area;
        query.preview_sources = {{std::string{placement.resource.resref.view()}, static_cast<uint32_t>(placement.resource.type)}};
        if (!request_browser_capture(*authoring, std::move(query), now, error)) {
            reject(error);
            return;
        }
        state.browser_placement_request = authoring->capture->request;
        placement.area = state.browser_area.area;
        return;
    }
    if (placement.area != state.browser_area.area) {
        reject("Placement Area changed");
        return;
    }
    if (!authoring->capture || authoring->capture->request != state.browser_placement_request) {
        reject("Placement capture was replaced by another edit");
        return;
    }
    if (!authoring->captured || authoring->captured->request != state.browser_placement_request) { return; }
    if (authoring->captured->status != server::WorkspaceCaptureStatus::ready) {
        reject("Server denied blueprint placement preview");
        return;
    }
    if (!preview->active || preview->cancelled || preview->key.context.subscription != state.browser_placement_request) {
        reject("Placement preview expired or was cancelled");
        return;
    }
    if (!preview->snapshot || preview->receiver.phase != server::ViewTransferPhase::complete || !preview->receiver.pending) { return; }
    if (region && !state.browser_placement_released) { return; }
    auto& assets = state.browser_placement_assets;
    const auto& source = preview->snapshot->view.objects.front();
    ObjectSpatialState pose{source.object, placement.area.id, *surface,
        region ? glm::vec3{1, 0, 0} : source.orientation, region ? glm::vec3{1} : source.scale};
    if (source.object.type == ObjectType::door) {
        if (!placement.door_hooks) {
            const auto grid = received_area_tile_grid(state);
            if (!grid || !grid->tileset || !state.browser_area.scene_source) {
                reject("Door preview lost its received tile grid");
                return;
            }
            if (!nwn1::resolve_area_door_hook_types({&source.appearance, 1}, {&placement.door_hook_type, 1}, error)) {
                reject(error);
                return;
            }
            std::vector<nwn1::AreaDoorPosition> doors;
            for (const auto& object : state.browser_area.scene_source->source.objects) {
                if (object.object.type == ObjectType::door) { doors.push_back({object.object, object.position}); }
            }
            auto hooks = std::make_unique<AreaDoorHookSnapshot>();
            if (!build_area_door_hooks({grid->area, grid->width, grid->height, grid->tiles, grid->tileset, doors}, *hooks, error)) {
                reject(error);
                return;
            }
            placement.door_hooks = std::move(hooks);
        }
        const auto hook = nearest_area_door_hook(*placement.door_hooks, *surface, placement.door_hook_type);
        if (!hook) {
            if (!remove_browser_preview_ghost(*viewer, assets, error)) {
                reject(error);
                return;
            }
            placement.phase = AreaObjectPlacementPhase::ghost_invalid;
            placement.diagnostic = "No compatible unoccupied door hook is available";
            if (state.browser_placement_released) { reject(placement.diagnostic); }
            return;
        }
        pose.position = hook->position;
        pose.orientation = hook->orientation;
        placement.diagnostic.clear();
    }
    if (!region && !assets.installed) {
        if (!advance_browser_preview_assets(session, *views, *preview, *viewer, state.browser_area, now, assets, error)) {
            if (!error.empty()) { reject(error); }
            return;
        }
        if (!install_browser_preview_ghost(session, *views, *preview, *viewer, state.browser_area, now, assets, error)) {
            reject(error);
            return;
        }
    }
    if (!region && !move_browser_preview_ghosts(session, *views, *preview, *viewer, state.browser_area, now, assets, {&pose, 1}, error)) {
        reject(error);
        return;
    }
    placement.phase = AreaObjectPlacementPhase::ghost_valid;
    if (!state.browser_placement_released) { return; }
    server::WorkspaceIntent intent;
    intent.kind = server::WorkspaceIntentKind::place_members;
    intent.assignments.propsets.world = authoring->world;
    intent.assignments.propsets.generation = authoring->generation;
    intent.drop = {state.browser_placement_request, placement.area, {{pose.position, pose.orientation, pose.scale}}};
    if (region) { intent.drop.poses.front().points = placement.region_points; }
    if (!remove_browser_preview_ghost(*viewer, assets, error)) {
        reject(error);
        return;
    }
    auto selected = capture_browser_area_selection(session, *views, *viewer, state.browser_area,
        state.browser_area_path, browser_selected_object(*viewer, state.browser_area));
    if (!submit_browser_intent(*authoring, std::move(intent), now, error)) {
        reject(error);
        return;
    }
    if (selected) { state.browser_creation_selection = BrowserCreationSelection{*selected, authoring->pending_key}; }
    // The host consumes this preview on admission. Sending cancel before the
    // queued intent would destroy the very roots being placed.
    preview->active = false;
    preview->snapshot.reset();
    state.browser_placement_request = 0;
    state.browser_placement_released = false;
    placement = {};
}

} // namespace nw::toolset::client_application_detail
