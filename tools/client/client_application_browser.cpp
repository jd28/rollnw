#include "client_application_browser.hpp"
#include "client_application_editor.hpp"
#include "client_application_shell.hpp"
#include "client_application_workbench.hpp"
#include "client_application_workspace.hpp"
#include "smalls_rmlui.hpp"

#include <RmlUi/Core.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/assets.hpp>
#include <nw/server/protocol_json.hpp>

#include <algorithm>

namespace nw::toolset::client_application_detail {

void release_client_browser_area(ClientRenderer& renderer, ClientApplicationState& state, bool retain_scene)
{
    if (state.area_object_placement.active()) { cancel_area_object_placement(renderer, state); }
    if (state.browser_drag_selection) { cancel_area_object_drag(renderer, state); }
    if (state.area_tile_editor.stroke.active || (!retain_scene && state.browser_tile_preview)) { cancel_area_tile_stroke(renderer, state); }
    if (auto* authoring = state.backend.server_authoring()) {
        authoring->spatial_edit.reset();
        authoring->tile_edit.reset();
        authoring->member_edit.reset();
    }
    state.browser_member_selection.reset();
    state.browser_creation_selection.reset();
    state.browser_tile_assets.reset();
    state.browser_membership_assets = {};
    state.browser_tile_assets_key = {};
    state.browser_tile_selection.reset();
    state.area_tile_editor = {};
    auto* views = state.backend.server_views();
    auto& session = state.backend.server_session();
    const auto now = server::detail::network_time_ms();
    std::string error;
    std::string failure;
    bool ok = true;
    if (views) {
        ok = cancel_browser_home(session, *views, state.workbench, state.workspace, now, state.browser_home, error);
        if (!ok) { failure = error; }
        if (!cancel_browser_area_objects(session, *views, state.workbench, now, state.browser_area_objects, error)) {
            if (failure.empty()) { failure = error; }
            ok = false;
        }
        if (auto* viewer = renderer.browser_viewer_session()) {
            if (!cancel_browser_workbench(session, *views, *viewer, state.browser_area,
                    state.workbench, state.workspace, state.smalls, ui_v1_host(), now, state.browser_workbench, error, renderer.item_viewer_session(), retain_scene)) {
                if (failure.empty()) { failure = error; }
                ok = false;
            }
            if (!cancel_browser_object_loading(session, *views, *viewer, state.browser_area,
                    now, state.browser_object_loading, error,
                    retain_scene && (state.browser_object_loading.phase == BrowserObjectLoadingPhase::installed || retained_browser_object_scene_current(session, *views, *viewer, state.browser_object_loading)))) {
                if (failure.empty()) { failure = error; }
                ok = false;
            }
            // The refresh loader holds the render description; all old
            // subscriptions and UI consumers still close below.
            if (retain_scene && state.browser_area.area.type == ObjectType::area) { state.browser_area.area = ObjectHandle{}; }
            if (!close_browser_area_presentation(*views, *viewer, state.browser_area, now, error)) {
                if (failure.empty()) { failure = error; }
                ok = false;
            }
        }
        if (!cancel_browser_area_loading(session, *views, state.browser_area_loading, now, error)) {
            if (failure.empty()) { failure = error; }
            ok = false;
        }
        if (!ok) {
            if (failure.empty()) { failure = "Failed to release the server Area consumer"; }
            append_output(state, "error", failure);
            fail_browser_session(session, failure);
        }
    }
    if (!retain_scene || !ok) {
        if (auto* viewer = renderer.browser_viewer_session(); viewer && viewer->scene() && viewer->scene()->external_object_identities) { viewer->clear(); }
    }
    if (!ok) { clear_active_object_details(state); }
    // A resource release may follow an already-reset connection/renderer.
    const bool retain_item = retain_scene && ok
        && state.browser_workbench.details.phase == BrowserDetailsPhase::suspended
        && state.browser_workbench.items.phase == BrowserItemPreviewsPhase::suspended;
    if (auto* item_viewer = renderer.item_viewer_session();
        !retain_item && item_viewer && item_viewer->scene() && item_viewer->scene()->external_object_identities) {
        item_viewer->clear();
    }
    state.browser_area_objects = {};
    state.workbench.placed_objects.clear();
    state.workbench.placed_objects_resource.clear();
    auto retained_details = std::move(state.browser_workbench.details);
    auto retained_items = std::move(state.browser_workbench.items);
    state.browser_workbench = {};
    if (retain_scene && ok && retained_details.phase == BrowserDetailsPhase::suspended) {
        state.browser_workbench.details = std::move(retained_details);
        if (retain_item) { state.browser_workbench.items = std::move(retained_items); }
    }
    state.browser_home = {};
    state.browser_area = {};
    state.browser_area_refresh_selection.reset();
    state.browser_area_refresh_text.reset();
    state.browser_workbench_restore.reset();
    state.browser_area_loading = {};
    state.browser_object_loading = {};
    state.browser_area_path.clear();
    state.browser_area_open = 0;
    state.browser_diagnostic.clear();
}

bool render_client_browser_area(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const std::optional<WorkspaceViewerViewportRequest>& viewport, int32_t dt_ms)
{
    const auto* tab = state.workspace.active_tab();
    const bool home = state.backend.server_workspace() && state.backend.read_only()
        && tab && tab->kind == WorkspaceTabKind::home;
    if (home) {
        if (!state.browser_area_path.empty()) { release_client_browser_area(renderer, state); }
        renderer.clear_viewer_viewport();
        state.smalls.clear_active_object();
        state.smalls.clear_active_area();
        auto& session = state.backend.server_session();
        auto* views = state.backend.server_views();
        if (!views) { return true; }
        const auto now = server::detail::network_time_ms();
        const auto generation = kernel::services().generation();
        std::string error;
        if (state.browser_bindings_generation != generation) {
            if (!cancel_browser_home(session, *views, state.workbench, state.workspace, now, state.browser_home, error)) {
                fail_browser_session(session, error);
                return true;
            }
            state.browser_bindings = {};
            state.browser_bindings_generation = generation;
            if (!load_browser_workbench_bindings(kernel::runtime(), "toolset.ui", state.browser_bindings, error)) {
                fail_browser_session(session, error);
                return true;
            }
        }
        if (advance_browser_home(session, *views, state.backend.server_metadata(), state.workbench, state.workspace,
                state.browser_bindings.titles, state.browser_bindings.text, now, state.browser_home)) {
            refresh_workspace_content(surfaces.doc, state);
        }
        if (state.browser_home.phase == BrowserHomePhase::reset_required) {
            fail_browser_session(session, state.browser_home.diagnostic);
        }
        return true;
    }
    if (state.browser_home.phase != BrowserHomePhase::idle) {
        if (auto* views = state.backend.server_views()) {
            std::string error;
            if (!cancel_browser_home(state.backend.server_session(), *views, state.workbench, state.workspace,
                    server::detail::network_time_ms(), state.browser_home, error)) {
                fail_browser_session(state.backend.server_session(), error);
                return true;
            }
        } else {
            clear_active_object_details(state);
            state.browser_home = {};
        }
    }
    if (!state.backend.read_only() || !tab
        || (tab->kind != WorkspaceTabKind::area && tab->kind != WorkspaceTabKind::preview) || tab->detail.empty()) {
        if (!state.browser_area_path.empty()) { release_client_browser_area(renderer, state); }
        return false;
    }
    const bool standalone = tab->kind == WorkspaceTabKind::preview;
    auto& session = state.backend.server_session();
    auto* views = state.backend.server_views();
    if (!views) { return true; }
    const auto now = server::detail::network_time_ms();
    std::string error;
    const auto generation = kernel::services().generation();
    bool refresh = false;
    bool sync_names = false;
    const auto first_name = state.browser_area_objects.completed;
    const auto root_view = std::ranges::find(views->rows, state.browser_area.area_request, &BrowserView::request);
    const bool changed_on_server = state.browser_area.area_request
        && root_view != views->rows.end() && root_view->phase == BrowserViewPhase::invalid && root_view->resync_requested
        && (standalone ? state.browser_object_loading.phase != BrowserObjectLoadingPhase::loading
                       : state.browser_area_loading.phase != BrowserAreaLoadingPhase::loading);
    if (state.browser_area_path != tab->detail || state.browser_bindings_generation != generation
        || state.browser_area_open != state.backend.server_area_open() || changed_on_server) {
        const auto path = tab->detail;
        std::optional<BrowserAreaSelection> retained;
        std::optional<BrowserTextSelection> retained_text;
        std::optional<BrowserWorkbenchRestore> retained_workbench;
        std::optional<BrowserAreaSceneReuse> retained_scene;
        std::optional<BrowserObjectSceneReuse> retained_object;
        if (changed_on_server && state.browser_area_path == path
            && state.browser_bindings_generation == generation
            && state.browser_area_open == state.backend.server_area_open()) {
            retained_text = selected_object_workbench_assignment(state.workbench);
            retained_workbench = capture_browser_workbench_restore(state.browser_workbench, state.workbench, state.workspace,
                state.browser_workbench_restore ? &*state.browser_workbench_restore : nullptr);
            if (!standalone && state.browser_area.scene_source) {
                const auto& source = *state.browser_area.scene_source;
                if (source.world == session.dependencies.world && source.catalog_generation == session.generation
                    && source.service_generation == generation && source.session_directory == session.directory) {
                    retained_scene = std::move(state.browser_area.scene_source);
                }
            }
            if (auto* previous = renderer.browser_viewer_session()) {
                if (standalone) { retained_object = capture_browser_object_scene(session, *views, *previous, state.browser_object_loading); }
                const auto& area = state.browser_area;
                retained = BrowserAreaSelection{area.context, area.area_request, area.catalog_generation,
                    area.service_generation, area.scene_generation, root_view->resource,
                    browser_selected_object(*previous, area), area.session_directory};
            }
        }
        const bool retain_viewport = retained_scene.has_value() || retained_object.has_value();
        release_client_browser_area(renderer, state, retain_viewport);
        state.browser_area_refresh_selection = std::move(retained);
        if (state.browser_area_refresh_selection) { state.browser_workbench_restore = std::move(retained_workbench); }
        if (state.browser_area_refresh_selection) { state.browser_area_refresh_text = std::move(retained_text); }
        if (!retain_viewport) { renderer.clear_viewer_viewport(); }
        state.smalls.clear_active_object();
        state.smalls.clear_active_area();
        if (state.browser_workbench.details.phase != BrowserDetailsPhase::suspended) { clear_active_object_details(state); }
        state.browser_area_path = path;
        state.browser_area_open = state.backend.server_area_open();
        if (state.browser_bindings_generation != generation) {
            state.browser_bindings = {};
            state.browser_bindings_generation = generation;
            (void)load_browser_workbench_bindings(kernel::runtime(), "toolset.ui", state.browser_bindings, error);
        }
        if (error.empty()) {
            const auto row = std::ranges::find(session.catalog, path, &server::CatalogResource::path);
            if (row == session.catalog.end()) {
                error = "The selected resource is no longer in the server catalog";
            } else {
                if (standalone) {
                    const auto type = serial_id_to_obj_type(ResourceType::to_string(static_cast<ResourceType::type>(row->type)));
                    std::vector<PreviewRecordBinding> bindings;
                    if (load_browser_object_preview_bindings(kernel::runtime(), "toolset.ui", type, bindings, error)) {
                        (void)begin_browser_object_loading(session, *views, state.backend.server_metadata(), row->id,
                            bindings, now, state.browser_object_loading, error);
                        if (error.empty()) { state.browser_object_loading.retained_scene = std::move(retained_object); }
                    }
                } else {
                    (void)begin_browser_area_loading(session, *views, row->id, true, now, state.browser_area_loading, error);
                    if (error.empty()) { state.browser_area_loading.retained_scene = std::move(retained_scene); }
                }
            }
        }
        if (!error.empty()) {
            if (standalone) {
                state.browser_object_loading.phase = BrowserObjectLoadingPhase::failed;
                state.browser_object_loading.diagnostic = error;
            } else {
                state.browser_area_loading.phase = BrowserAreaLoadingPhase::failed;
                state.browser_area_loading.diagnostic = error;
            }
        }
        if (!error.empty() && retain_viewport) { renderer.clear_viewer_viewport(); }
        refresh = true;
    }
    // A data-only section may hide the viewport. Keep its existing camera size
    // while advancing selected information; draw only into an actual UI rect.
    if (viewport) { state.browser_viewport_rect = viewport->rect; }
    const auto rect = state.browser_viewport_rect;
    const auto prior_phase = state.browser_area_loading.phase;
    const auto prior_object_phase = state.browser_object_loading.phase;
    auto* viewer = standalone
        ? renderer.prepare_browser_object_viewport(session, *views, state.browser_object_loading, state.browser_area, now, rect)
        : renderer.prepare_browser_area_viewport(session, *views, state.browser_area_loading, state.browser_area, now, rect);
    refresh |= prior_phase != state.browser_area_loading.phase || prior_object_phase != state.browser_object_loading.phase;
    if (state.browser_workbench.details.phase == BrowserDetailsPhase::suspended
        && (session.phase != BrowserPhase::ready || state.browser_area_loading.phase == BrowserAreaLoadingPhase::failed
            || state.browser_area_loading.phase == BrowserAreaLoadingPhase::reset_required
            || state.browser_object_loading.phase == BrowserObjectLoadingPhase::failed
            || state.browser_object_loading.phase == BrowserObjectLoadingPhase::reset_required)) {
        if (auto* item_viewer = renderer.item_viewer_session()) {
            if (!cancel_browser_item_previews(session, *views, *item_viewer, now, state.browser_workbench.items, error)) {
                fail_browser_session(session, error);
            }
        }
        if (!cancel_browser_details(session, *views, state.workbench, state.workspace, now, state.browser_workbench.details, error)) {
            fail_browser_session(session, error);
        }
        refresh = true;
    }
    const auto before_object = state.workbench.object_details.object;
    const bool before_ready = state.workbench.object_details.external
        && state.workbench.object_details.status == ObjectDetailsStatus::ready;
    const auto before_surface = state.workbench.object_workbench_surface;
    const std::string before_title = state.workbench.object_title;
    bool workbench_refresh = false;
    bool tile_palette_dirty = false;
    if (viewer && !standalone && views->outgoing.empty()) {
        const auto root = std::ranges::find(views->rows, state.browser_area.area_request, &BrowserView::request);
        const auto index = static_cast<size_t>(root - views->rows.begin());
        if (index < views->area_updates.size() && views->area_updates[index].phase == BrowserViewPhase::ready) {
            if (state.area_object_placement.active()) { cancel_area_object_placement(renderer, state); }
            const auto* tile_delta = std::get_if<server::AreaTileDelta>(&views->area_updates[index].snapshot);
            const auto* membership_delta = std::get_if<server::AreaMembershipDelta>(&views->area_updates[index].snapshot);
            bool update_ready = true;
            if (membership_delta) {
                if (!advance_browser_membership_assets(session, *views, *viewer, state.browser_area, now,
                        state.browser_membership_assets, error)) {
                    if (!error.empty()) {
                        state.browser_membership_assets = {};
                        fail_browser_session(session, error);
                        return true;
                    }
                    update_ready = false;
                }
            } else {
                state.browser_membership_assets = {};
            }
            if (tile_delta) {
                if (!state.browser_tile_assets || state.browser_tile_assets_key != views->area_updates[index].key) {
                    NwnTileAssets assets;
                    const auto* installed = std::get_if<server::AreaViewSnapshot>(&root->snapshot);
                    if (!installed || !begin_nwn_area_tile_assets(session, kernel::resman(), *installed, *tile_delta, assets, error)) {
                        fail_browser_session(session, error.empty() ? "Tile update has no installed Area" : error);
                        return true;
                    }
                    state.browser_tile_assets = std::move(assets);
                    state.browser_tile_assets_key = views->area_updates[index].key;
                }
                const auto phase = advance_nwn_tile_assets(session, kernel::resman(), *state.browser_tile_assets);
                if (phase == NwnTileAssetPhase::failed) {
                    fail_browser_session(session, state.browser_tile_assets->diagnostic);
                    return true;
                }
                if (phase != NwnTileAssetPhase::ready) { update_ready = false; }
            } else {
                state.browser_tile_assets.reset();
            }
            if (update_ready) {
                auto retained = capture_browser_area_selection(session, *views, *viewer, state.browser_area,
                    state.browser_area_path, browser_selected_object(*viewer, state.browser_area));
                auto retained_text = selected_object_workbench_assignment(state.workbench);
                auto retained_workbench = capture_browser_workbench_restore(state.browser_workbench, state.workbench, state.workspace,
                    state.browser_workbench_restore ? &*state.browser_workbench_restore : nullptr);
                // Roll back the preview before the authoritative transform; doing
                // this after installation would restore the obsolete local pose.
                if (state.browser_drag_selection) { cancel_area_object_drag(renderer, state); }
                if (auto* authoring = state.backend.server_authoring()) { authoring->spatial_edit.reset(); }
                bool installed_update = false;
                if (membership_delta) {
                    auto& prepared = state.browser_membership_assets;
                    std::optional<BrowserMembershipTilePreparation> tiles;
                    if (!membership_delta->tiles.empty()) {
                        const auto grid = received_area_tile_grid(state);
                        if (!grid || !grid->tileset || !prepared.tiles) {
                            fail_browser_session(session, "Combined update tile preparation is unavailable");
                            return true;
                        }
                        if (state.area_tile_editor.stroke.active || state.browser_tile_preview || !state.area_tile_editor.preview_rows.empty()) {
                            cancel_area_tile_stroke(renderer, state);
                        }
                        tiles.emplace(*prepared.tiles, *grid->tileset);
                    }
                    installed_update = install_browser_area_membership_presentation(session, *views, prepared.key,
                        prepared.resource_generation, prepared.publication, prepared.scenes, *viewer, state.browser_area, now, error, tiles);
                    if (installed_update) { prepared = {}; }
                } else if (tile_delta) {
                    const auto grid = received_area_tile_grid(state);
                    if (!grid || !grid->tileset) {
                        fail_browser_session(session, "Tile update tileset is unavailable");
                        return true;
                    }
                    if (state.area_tile_editor.stroke.active || state.browser_tile_preview || !state.area_tile_editor.preview_rows.empty()) {
                        cancel_area_tile_stroke(renderer, state);
                    }
                    installed_update = install_browser_area_tile_presentation(session, *views, *state.browser_tile_assets,
                        *grid->tileset, *viewer, state.browser_area, now, error);
                    if (installed_update) { state.browser_tile_assets.reset(); }
                } else {
                    installed_update = install_browser_area_spatial_presentation(session, *views, *viewer, state.browser_area, now, error);
                }
                if (!installed_update) {
                    if (!error.empty()) {
                        fail_browser_session(session, error);
                        return true;
                    }
                } else {
                    // The new root context invalidates the old workbench. Release it
                    // before restoration advances so old rows cannot consume intent.
                    if (!cancel_browser_workbench(session, *views, *viewer, state.browser_area,
                            state.workbench, state.workspace, state.smalls, ui_v1_host(), now,
                            state.browser_workbench, error, renderer.item_viewer_session(), true)) {
                        fail_browser_session(session, error);
                        return true;
                    }
                    state.browser_area_refresh_selection = std::move(retained);
                    state.browser_area_refresh_text = state.browser_area_refresh_selection ? std::move(retained_text) : std::nullopt;
                    state.browser_workbench_restore = state.browser_area_refresh_selection ? std::move(retained_workbench) : std::nullopt;
                    if (state.area_workspace_surface == AreaWorkspaceSurface::tiles) {
                        tile_palette_dirty = true;
                    } else if (state.browser_workbench.details.phase != BrowserDetailsPhase::suspended) {
                        workbench_refresh = true;
                    }
                }
            }
        }
    }
    if (auto* authoring = state.backend.server_authoring(); authoring && !state.area_tile_editor.stroke.active && (authoring->tile_edit || state.browser_tile_selection)) {
        std::string edit_error;
        if (viewer) {
            if (!advance_browser_area_tile_edits(session, *views, *viewer, state.browser_area,
                    state.browser_area_path, state.browser_tile_selection, *authoring, now, edit_error)) {
                append_output(state, "error", edit_error);
            }
        } else {
            authoring->tile_edit.reset();
            state.browser_tile_selection.reset();
        }
    }
    if (auto* authoring = state.backend.server_authoring(); authoring && authoring->member_edit) {
        if (state.area_object_placement.active()) { cancel_area_object_placement(renderer, state); }
        const auto& selection = state.browser_member_selection;
        const bool current = viewer && selection && viewer->active_object() == selection->object
            && authoring->member_edit->publication == selection->scene_generation
            && browser_area_selection_current(session, *views, *viewer, state.browser_area,
                state.browser_area_path, *selection);
        std::string edit_error;
        const bool duplicate = authoring->member_edit->duplicate;
        if (!advance_browser_member_edits(*authoring, current, now, edit_error)) { append_output(state, "error", edit_error); }
        if (duplicate && current && selection && !authoring->member_edit && authoring->pending
            && authoring->pending->kind == server::WorkspaceIntentKind::duplicate_members) {
            state.browser_creation_selection = BrowserCreationSelection{*selection, authoring->pending_key};
        }
        if (!authoring->member_edit) { state.browser_member_selection.reset(); }
    }
    if (state.browser_tile_preview) {
        if (state.area_object_placement.active()) { cancel_area_object_placement(renderer, state); }
        auto* authoring = state.backend.server_authoring();
        auto& preview = *state.browser_tile_preview;
        const bool same_scene = viewer && session.phase == BrowserPhase::ready
            && viewer->scene_generation() == preview.publication
            && state.browser_area_loading.phase != BrowserAreaLoadingPhase::failed
            && state.browser_area_loading.phase != BrowserAreaLoadingPhase::reset_required
            && kernel::resman().generation() == preview.resource_generation;
        if (!same_scene || !authoring || !retain_browser_tile_preview(*authoring, preview)) {
            cancel_area_tile_stroke(renderer, state);
        }
    }
    if (auto* authoring = state.backend.server_authoring(); authoring && authoring->spatial_edit) {
        const bool current = viewer && state.browser_drag_selection
            && browser_area_selection_current(session, *views, *viewer, state.browser_area,
                state.browser_area_path, *state.browser_drag_selection);
        std::string edit_error;
        if (!advance_browser_spatial_edit(*authoring, current, now, edit_error)) {
            append_output(state, "error", edit_error);
            cancel_area_object_drag(renderer, state);
        }
        if (!current) { cancel_area_object_drag(renderer, state); }
        if (!authoring->spatial_edit && !state.area_object_drag.awaiting_authority) { state.browser_drag_selection.reset(); }
    }
    if (state.area_object_drag.awaiting_authority) {
        const auto* authoring = state.backend.server_authoring();
        const bool current = viewer && state.browser_drag_selection
            && browser_area_selection_current(session, *views, *viewer, state.browser_area,
                state.browser_area_path, *state.browser_drag_selection);
        // A committed outcome can precede its area update. Keep the released
        // preview until that update is installed; failed captures/submissions
        // and rejected outcomes restore the authoritative starting pose.
        const bool pending = authoring && authoring->phase != BrowserAuthoringPhase::disconnected
            && authoring->phase != BrowserAuthoringPhase::failed
            && (authoring->spatial_edit || authoring->pending
                || (authoring->outcome && authoring->outcome->outcome.status == server::WorkspaceOutcomeStatus::committed));
        if (!current || !pending) { cancel_area_object_drag(renderer, state); }
    }

    if (viewer) {
        (void)reconcile_browser_area_presentation(session, *views, *viewer, state.browser_area);
        const auto installed = std::ranges::find(views->rows, state.browser_area.area_request, &BrowserView::request);
        if (state.browser_area_refresh_selection && installed != views->rows.end()
            && installed->phase == BrowserViewPhase::live) {
            auto selected = rebind_browser_area_selection(session, *views, *viewer, state.browser_area,
                state.browser_area_path, *state.browser_area_refresh_selection);
            state.browser_area_refresh_selection.reset();
            if (!selected) {
                state.browser_area_refresh_text.reset();
                state.browser_workbench_restore.reset();
            }
            if (selected && !apply_browser_area_selection(*selected, session, *views, *viewer, state.browser_area, state.browser_area_path, now, error)) {
                fail_browser_session(session, error);
                return true;
            }
        }
        if (const auto* authoring = state.backend.server_authoring()) {
            auto created = take_browser_creation_selection(session, *views, *viewer, state.browser_area,
                state.browser_area_path, *authoring, state.browser_creation_selection);
            if (created) {
                state.browser_area_refresh_text.reset();
                state.browser_workbench_restore.reset();
                if (!apply_browser_area_selection(*created, session, *views, *viewer, state.browser_area,
                        state.browser_area_path, now, error)) {
                    append_output(state, "error", error);
                }
                refresh = true;
            }
        }
        const bool list_visible = !standalone && state.area_workspace_surface == AreaWorkspaceSurface::objects
            && viewer->active_object().type == ObjectType::invalid;
        const bool workbench_hidden = list_visible
            || (!standalone && state.area_workspace_surface == AreaWorkspaceSurface::tiles);
        if (workbench_hidden && state.browser_workbench.target.area_request) {
            (void)cancel_browser_workbench(session, *views, *viewer, state.browser_area,
                state.workbench, state.workspace, state.smalls, ui_v1_host(), now, state.browser_workbench, error, renderer.item_viewer_session());
            if (state.area_workspace_surface != AreaWorkspaceSurface::tiles) { refresh = true; }
        }
        const auto publication = state.browser_area_objects.publication;
        const bool titles_pending = state.workbench.placed_objects_titles_pending;
        if (!standalone) {
            sync_names = advance_browser_area_objects(session, *views, state.backend.server_metadata(), *viewer,
                state.browser_area, state.workbench, state.workspace, state.browser_bindings.titles,
                list_visible, now, state.browser_area_objects);
        }
        refresh |= publication != state.browser_area_objects.publication
            || titles_pending != state.workbench.placed_objects_titles_pending;
        const auto selected = standalone || state.area_workspace_surface == AreaWorkspaceSurface::properties
            ? state.browser_area.area
            : viewer->active_object();
        if (!workbench_hidden) {
            auto* item_viewer = renderer.item_viewer_session();
            if (!item_viewer && state.workbench.object_details.external
                && state.workbench.object_details.object.type == ObjectType::item) {
                item_viewer = renderer.prepare_item_viewport();
            }
            workbench_refresh |= advance_browser_workbench_restore(state.browser_workbench_restore, state.browser_workbench, state.workbench, state.workspace);
            workbench_refresh |= advance_browser_workbench(session, *views, state.backend.server_metadata(), *viewer,
                state.browser_area, state.workbench, state.workspace, state.smalls, ui_v1_host(),
                state.browser_bindings, selected, now, state.browser_workbench, item_viewer,
                state.browser_workbench_restore ? &*state.browser_workbench_restore : nullptr);
            if (state.browser_area_refresh_text && !state.browser_area_refresh_selection
                && state.browser_workbench.details.phase == BrowserDetailsPhase::installed
                && state.workbench.object_details.external
                && state.workbench.object_details.status == ObjectDetailsStatus::ready) {
                workbench_refresh |= restore_object_workbench_assignment(state.workbench, *state.browser_area_refresh_text);
                state.browser_area_refresh_text.reset();
            }
        }
    } else if (state.browser_workbench.target.area_request) {
        // Preparation can invalidate and clear a scene before it returns. Its
        // dependent rows must disappear in the same frame, including disconnect.
        if (auto* previous = renderer.browser_viewer_session()) {
            if (!cancel_browser_workbench(session, *views, *previous, state.browser_area,
                    state.workbench, state.workspace, state.smalls, ui_v1_host(), now, state.browser_workbench, error, renderer.item_viewer_session())) {
                state.browser_workbench.diagnostic = error;
            }
        } else {
            clear_active_object_details(state);
            state.browser_workbench.reset_required = true;
            state.browser_workbench.diagnostic = "The server Area renderer was released before its consumers";
        }
        refresh = true;
    }
    if (!viewer && state.browser_area_objects.phase != BrowserAreaObjectsPhase::idle) {
        (void)cancel_browser_area_objects(session, *views, state.workbench, now, state.browser_area_objects, error);
        refresh = true;
    }
    const auto& diagnostic = !state.browser_object_loading.diagnostic.empty()
        ? state.browser_object_loading.diagnostic
        : !state.browser_area_loading.diagnostic.empty()
        ? state.browser_area_loading.diagnostic
        : !state.browser_workbench.diagnostic.empty() ? state.browser_workbench.diagnostic
                                                      : state.browser_area_objects.diagnostic;
    if (diagnostic != state.browser_diagnostic) {
        state.browser_diagnostic = diagnostic;
        if (!diagnostic.empty()) { append_output(state, "error", diagnostic); }
        refresh = true;
    }
    if (state.browser_object_loading.phase == BrowserObjectLoadingPhase::reset_required
        || state.browser_area_loading.phase == BrowserAreaLoadingPhase::reset_required
        || state.browser_workbench.reset_required || state.browser_area_objects.phase == BrowserAreaObjectsPhase::reset_required) {
        fail_browser_session(session, diagnostic.empty() ? "Server Area consumer requires reconnection" : diagnostic);
    }
    if (refresh) {
        refresh_workspace_content(surfaces.doc, state);
    } else if (workbench_refresh) {
        const bool same_object_details = before_ready
            && state.workbench.object_details.external
            && state.workbench.object_details.status == ObjectDetailsStatus::ready
            && state.workbench.object_details.object == before_object
            && state.workbench.object_workbench_surface == before_surface
            && state.workbench.object_title == before_title;
        const bool details_variables_or_comments = state.workbench.object_workbench_surface == ObjectWorkbenchSurface::details
            || state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
            || state.workbench.object_workbench_surface == ObjectWorkbenchSurface::comments;
        const bool details_reacquiring = same_object_details
            && (state.browser_workbench.details.phase == BrowserDetailsPhase::suspended
                || state.browser_workbench.details.phase == BrowserDetailsPhase::loading);
        const bool variables_reacquiring = same_object_details
            && state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
            && state.browser_workbench.details.phase == BrowserDetailsPhase::installed
            && state.browser_workbench.variables.phase == BrowserVariablesPhase::loading
            && state.workbench.object_variables.object == before_object
            && state.workbench.object_variables.status == ObjectVariableSnapshotStatus::ready;
        const char* surface_el_id = state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
            ? "object_variable_rows"
            : state.workbench.object_workbench_surface == ObjectWorkbenchSurface::comments
            ? "object_comments_input"
            : "property_tree_rows";
        if (details_reacquiring || variables_reacquiring) {
            // Keep existing DOM intact during short in-place re-acquisition;
            // retired publication counters already reject stale control input.
        } else if (same_object_details && details_variables_or_comments
            && state.browser_workbench.details.phase == BrowserDetailsPhase::installed
            && surfaces.doc && surfaces.doc->GetElementById(surface_el_id)) {
            sync_object_details_window(surfaces.doc, state, true);
        } else {
            refresh_workspace_content(surfaces.doc, state);
        }
    } else if (sync_names && first_name < state.browser_area_objects.completed) {
        sync_placed_area_object_names(surfaces.doc,
            std::span{state.workbench.placed_objects}.subspan(first_name, state.browser_area_objects.completed - first_name), first_name);
    } else if (tile_palette_dirty) {
        sync_area_tile_palette_window(surfaces.doc, state, false);
    }
    if (auto* element = surfaces.doc->GetElementById("workspace_viewer_viewport")) {
        if (state.browser_area_loading.phase == BrowserAreaLoadingPhase::loading || state.browser_object_loading.phase == BrowserObjectLoadingPhase::loading) {
            if (!element->GetNumChildren()) { element->SetInnerRML(standalone
                    ? "<div class=\"workspace_area_placeholder\">Loading preview...</div>"
                    : "<div class=\"workspace_area_placeholder\">Loading Area...</div>"); }
        } else if (element->GetNumChildren()) {
            element->SetInnerRML("");
        }
    }
    if (!standalone) { advance_browser_placement(renderer, state, viewport); }
    if (viewport && viewer) {
        if (standalone) {
            (void)renderer.draw_browser_object_viewport(session, *views, state.browser_object_loading, state.browser_area, viewport->rect, dt_ms);
        } else {
            (void)renderer.draw_browser_area_viewport(session, *views, state.browser_area, viewport->rect, dt_ms);
        }
    }
    return true;
}
} // namespace nw::toolset::client_application_detail
