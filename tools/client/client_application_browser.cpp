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
namespace {

bool has_active_or_suspended_workbench(const BrowserWorkbench& wb) noexcept
{
    return wb.target.area_request != 0 || wb.details.phase != BrowserDetailsPhase::idle;
}

bool browser_surface_reacquiring(const BrowserWorkbench& wb, ObjectWorkbenchSurface surface) noexcept
{
    if (wb.details.phase == BrowserDetailsPhase::suspended
        || wb.details.phase == BrowserDetailsPhase::loading) {
        return true;
    }
    if (wb.details.phase != BrowserDetailsPhase::installed) {
        return false;
    }
    switch (surface) {
    case ObjectWorkbenchSurface::variables:
        return wb.variables.phase == BrowserVariablesPhase::loading;
    case ObjectWorkbenchSurface::sheet:
        return wb.sheet.phase == BrowserSheetPhase::loading;
    case ObjectWorkbenchSurface::classes:
        return wb.classes.phase == BrowserClassesPhase::loading;
    case ObjectWorkbenchSurface::feats:
        return wb.feats.phase == BrowserFeatsPhase::loading;
    case ObjectWorkbenchSurface::spells:
        return wb.spells.phase == BrowserSpellsPhase::loading;
    case ObjectWorkbenchSurface::inventory:
        return wb.inventory.phase == BrowserInventoryPhase::loading;
    case ObjectWorkbenchSurface::appearance:
        return wb.appearances.phase == BrowserAppearancesPhase::loading;
    case ObjectWorkbenchSurface::item_properties:
    case ObjectWorkbenchSurface::spawns:
    case ObjectWorkbenchSurface::sounds:
    case ObjectWorkbenchSurface::store_inventory:
        return wb.lists.phase == BrowserListsPhase::loading;
    default:
        return false;
    }
}

bool sync_browser_workbench_in_place(Rml::ElementDocument* doc, ClientApplicationState& state)
{
    if (!doc) { return false; }
    const auto surface = state.workbench.object_workbench_surface;
    if (auto* loc = doc->GetElementById("object_surface_locstring");
        loc && loc->IsClassSet("active") && surface != ObjectWorkbenchSurface::locstring) {
        return false;
    }
    switch (surface) {
    case ObjectWorkbenchSurface::weather:
    case ObjectWorkbenchSurface::details:
        if (!doc->GetElementById("property_tree_rows")) { return false; }
        sync_object_details_window(doc, state, true);
        return true;
    case ObjectWorkbenchSurface::variables:
        if (!doc->GetElementById("object_variable_rows")) { return false; }
        sync_object_details_window(doc, state, true);
        return true;
    case ObjectWorkbenchSurface::comments:
        if (!doc->GetElementById("object_comments_input")) { return false; }
        sync_object_details_window(doc, state, true);
        return true;
    case ObjectWorkbenchSurface::locstring:
        if (!doc->GetElementById("object_surface_locstring")) { return false; }
        sync_object_details_window(doc, state, true);
        return true;
    case ObjectWorkbenchSurface::sheet:
    case ObjectWorkbenchSurface::classes:
    case ObjectWorkbenchSurface::appearance:
    case ObjectWorkbenchSurface::feats:
    case ObjectWorkbenchSurface::spells:
    case ObjectWorkbenchSurface::inventory:
    case ObjectWorkbenchSurface::item_properties: {
        const auto type = state.workbench.object_details.object.type;
        const bool templated = type == ObjectType::creature || type == ObjectType::door
            || type == ObjectType::placeable || type == ObjectType::item;
        if (!templated || !doc->GetElementById("object_workbench")) { return false; }
        // The generated class and spell panels replace their scroll elements
        // on each publication. Only this same-owner path can reuse the offset.
        const auto stepper_list = [&]() -> Rml::Element* {
            if (surface == ObjectWorkbenchSurface::spells) { return doc->GetElementById("creature_spell_rows"); }
            if (surface == ObjectWorkbenchSurface::classes) {
                auto* panel = doc->GetElementById("creature_classes_dynamic");
                return panel ? panel->GetFirstChild() : nullptr;
            }
            return nullptr;
        };
        auto* list = stepper_list();
        const auto scroll = list ? list->GetScrollTop() : 0.0f;
        nw::toolset::hydrate_object_workbench(doc, state.workbench, state.workspace);
        refresh_smalls_elements(doc, state);
        sync_object_details_window(doc, state, true);
        sync_creature_feat_window(doc, state, true);
        sync_creature_spell_window(doc, state, true);
        if (scroll > 0) {
            doc->UpdateDocument();
            if (auto* updated = stepper_list()) { updated->SetScrollTop(scroll); }
            if (surface == ObjectWorkbenchSurface::spells) { sync_creature_spell_window(doc, state, false); }
        }
        sync_creature_inventory_window(doc, state, true);
        sync_appearance_window(doc, state, true);
        nw::toolset::sync_managed_lists(doc, nw::toolset::ui_v1_host(), state.workbench.managed_lists, true);
        return true;
    }
    case ObjectWorkbenchSurface::spawns:
        if (!doc->GetElementById("encounter_spawn_collection")) { return false; }
        nw::toolset::sync_managed_lists(doc, nw::toolset::ui_v1_host(), state.workbench.managed_lists, true);
        return true;
    case ObjectWorkbenchSurface::store_inventory:
        if (!doc->GetElementById("store_inventory_collection")) { return false; }
        nw::toolset::sync_managed_lists(doc, nw::toolset::ui_v1_host(), state.workbench.managed_lists, true);
        return true;
    case ObjectWorkbenchSurface::sounds:
        if (state.workbench.appearance_view.sound_resource_selector_open
            || !doc->GetElementById("sound_resource_collection")) { return false; }
        nw::toolset::sync_managed_lists(doc, nw::toolset::ui_v1_host(), state.workbench.managed_lists, true);
        return true;
    default:
        return false;
    }
}

} // namespace

void release_client_browser_area(ClientRenderer& renderer, ClientApplicationState& state, bool retain_scene)
{
    if (state.area_object_placement.active()) { cancel_area_object_placement(renderer, state); }
    if (state.browser_drag_selection) { cancel_area_object_drag(renderer, state); }
    if (!retain_scene) { state.browser_color_preview = {}; }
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
    if (retain_scene && state.area_tile_editor.liquid_mode) {
        // Same area and resource generation. Restore the outline only after
        // checking the new geometry against the original hit and cell batch.
        state.area_tile_editor.preview_rows.clear();
    } else {
        state.area_tile_editor = {};
    }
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
    state.backend.server_session().defer_tiles = false;
    state.browser_area_path.clear();
    state.browser_area_open = 0;
    state.browser_diagnostic.clear();
}

bool browser_server_outgoing_pending(ClientApplicationState& state) noexcept
{
    if (!state.backend.server_workspace()) { return false; }
    if (const auto* authoring = state.backend.server_authoring(); authoring && !authoring->outgoing.empty()) {
        return true;
    }
    if (const auto* views = state.backend.server_views(); views && !views->outgoing.empty()) {
        return true;
    }
    return false;
}

bool browser_server_roundtrip_active(ClientApplicationState& state) noexcept
{
    if (!state.backend.server_workspace()) { return false; }
    if (browser_server_outgoing_pending(state)) { return true; }
    if (const auto* authoring = state.backend.server_authoring()) {
        if (authoring->integer_edit || authoring->string_edit || authoring->variable_edit
            || authoring->member_edit || authoring->tile_edit || authoring->placement_edit
            || authoring->spatial_edit || authoring->pending || browser_authoring_waiting(*authoring)) {
            return true;
        }
    }
    if (const auto* tab = state.workspace.active_tab()) {
        if ((tab->kind == WorkspaceTabKind::area || tab->kind == WorkspaceTabKind::preview)
            && !tab->detail.empty() && state.browser_area_path != tab->detail) {
            return true;
        }
    }
    if (state.workbench.inventory_navigation.has_value()) {
        return true;
    }
    if (state.workbench.object_details_combobox_row.has_value()
        && state.workbench.object_details_choices_publication != state.workbench.object_details_publication) {
        return true;
    }
    if (state.browser_workbench.details.phase == BrowserDetailsPhase::installed
        && state.browser_workbench.surface != state.workbench.object_workbench_surface) {
        return true;
    }
    if (const auto* views = state.backend.server_views()) {
        for (const auto& row : views->rows) {
            if (row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving
                || row.phase == BrowserViewPhase::ready || row.phase == BrowserViewPhase::applying
                || row.phase == BrowserViewPhase::closing) {
                return true;
            }
            if (row.phase == BrowserViewPhase::invalid && row.resync_requested) {
                return true;
            }
        }
        for (const auto& update : views->area_updates) {
            if (update.phase == BrowserViewPhase::opening || update.phase == BrowserViewPhase::receiving
                || update.phase == BrowserViewPhase::ready) {
                return true;
            }
        }
    }
    if (state.browser_object_loading.phase == BrowserObjectLoadingPhase::loading
        || state.browser_area_loading.phase == BrowserAreaLoadingPhase::loading
        || state.browser_area_objects.phase == BrowserAreaObjectsPhase::loading) {
        return true;
    }
    if (browser_surface_reacquiring(state.browser_workbench, state.workbench.object_workbench_surface)) {
        return true;
    }
    if (state.browser_home.phase == BrowserHomePhase::loading
        || state.browser_home.details.phase == BrowserDetailsPhase::suspended
        || state.browser_home.details.phase == BrowserDetailsPhase::loading
        || (state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
            && state.browser_home.details.phase == BrowserDetailsPhase::installed
            && state.browser_home.variables.phase == BrowserVariablesPhase::loading)) {
        return true;
    }
    return false;
}

bool browser_server_roundtrip_needed(ClientApplicationState& state, ClientRenderer& renderer) noexcept
{
    if (browser_server_roundtrip_active(state)) { return true; }
    if (!state.backend.server_workspace()) { return false; }
    const auto* tab = state.workspace.active_tab();
    if (!tab || tab->kind != WorkspaceTabKind::area || !state.browser_area.area_request) {
        return false;
    }
    auto* viewer = renderer.browser_viewer_session();
    if (!viewer || !viewer->scene()) { return false; }
    const bool list_visible = state.area_workspace_surface == AreaWorkspaceSurface::objects
        && viewer->active_object().type == ObjectType::invalid;
    if (list_visible) {
        return state.browser_workbench.target.area_request != 0
            || state.browser_area_objects.phase == BrowserAreaObjectsPhase::idle;
    }
    if (state.area_workspace_surface == AreaWorkspaceSurface::tiles) {
        return state.browser_workbench.target.area_request != 0;
    }
    const auto selected = state.area_workspace_surface == AreaWorkspaceSurface::properties
        ? state.browser_area.area
        : viewer->active_object();
    return selected.type != ObjectType::invalid && state.browser_workbench.target.object != selected;
}

bool advance_client_browser_area(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const std::optional<WorkspaceViewerViewportRequest>& viewport)
{
    if (state.play_preview.browser && (state.play_preview.placement_pending() || state.play_preview.session.active())) {
        return true;
    }
    const auto* tab = state.workspace.active_tab();
    const bool home = state.backend.server_workspace() && state.backend.read_only()
        && tab && tab->kind == WorkspaceTabKind::home;
    if (home) {
        if (!state.browser_area_path.empty()) { release_client_browser_area(renderer, state); }
        renderer.clear_viewer_viewport();
        state.smalls.clear_active_object();
        state.smalls.clear_active_area();
        auto& session = state.backend.server_session();
        session.defer_tiles = false;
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
        const bool had_home_details = surfaces.doc
            && (surfaces.doc->GetElementById("property_tree_rows")
                || surfaces.doc->GetElementById("object_variable_rows")
                || surfaces.doc->GetElementById("object_comments_input")
                || surfaces.doc->GetElementById("object_surface_locstring"));
        const auto home_before_surface = state.workbench.object_workbench_surface;
        const std::string home_before_title = state.workbench.object_title;
        if (advance_browser_home(session, *views, state.backend.server_metadata(), state.workbench, state.workspace,
                state.browser_bindings.titles, state.browser_bindings.text, now, state.browser_home)) {
            const bool home_reacquiring = had_home_details
                && (state.browser_home.phase == BrowserHomePhase::loading
                    || state.browser_home.details.phase == BrowserDetailsPhase::suspended
                    || state.browser_home.details.phase == BrowserDetailsPhase::loading
                    || (state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
                        && state.browser_home.details.phase == BrowserDetailsPhase::installed
                        && state.browser_home.variables.phase == BrowserVariablesPhase::loading));
            const bool home_ready = had_home_details
                && state.browser_home.phase == BrowserHomePhase::installed
                && state.browser_home.details.phase == BrowserDetailsPhase::installed
                && state.workbench.object_details.external
                && state.workbench.object_details.status == ObjectDetailsStatus::ready
                && state.workbench.object_workbench_surface == home_before_surface
                && state.workbench.object_title == home_before_title;
            if (home_reacquiring) {
                // Keep Home DOM intact while Module Details/Variables re-acquire.
            } else if (home_ready && sync_browser_workbench_in_place(surfaces.doc, state)) {
                // Updated Module workbench in place without rebuilding Home.
            } else {
                refresh_workspace_content(surfaces.doc, state);
            }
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
        const bool seamless_resync = changed_on_server && retain_viewport && error.empty()
            && state.browser_workbench.details.phase == BrowserDetailsPhase::suspended;
        if (!seamless_resync) { refresh = true; }
    }
    // A data-only section may hide the viewport. Keep its existing camera size
    // while advancing selected information; draw only into an actual UI rect.
    if (viewport) { state.browser_viewport_rect = viewport->rect; }
    const auto rect = state.browser_viewport_rect;
    const bool had_retained = standalone
        ? state.browser_object_loading.retained_scene.has_value()
        : state.browser_area_loading.retained_scene.has_value();
    const auto prior_phase = state.browser_area_loading.phase;
    const auto prior_object_phase = state.browser_object_loading.phase;
    auto* viewer = standalone
        ? renderer.prepare_browser_object_viewport(session, *views, state.browser_object_loading, state.browser_area, now, rect)
        : renderer.prepare_browser_area_viewport(session, *views, state.browser_area_loading, state.browser_area, now, rect);
    session.defer_tiles = state.browser_area_loading.phase == BrowserAreaLoadingPhase::loading
        || state.browser_object_loading.phase == BrowserObjectLoadingPhase::loading;
    const bool loading_changed = prior_phase != state.browser_area_loading.phase
        || prior_object_phase != state.browser_object_loading.phase;
    const bool seamless_install = had_retained
        && (standalone ? state.browser_object_loading.phase == BrowserObjectLoadingPhase::installed
                       : state.browser_area_loading.phase == BrowserAreaLoadingPhase::installed);
    if (loading_changed && !seamless_install) { refresh = true; }
    if (state.browser_color_preview.area.type == ObjectType::area) {
        const auto* authoring = state.backend.server_authoring();
        if (loading_changed || !authoring || authoring->phase == BrowserAuthoringPhase::failed
            || authoring->phase == BrowserAuthoringPhase::disconnected
            || (!authoring->integer_edit && !authoring->pending
                && (!authoring->outcome || authoring->outcome->outcome.status != server::WorkspaceOutcomeStatus::committed))) {
            state.browser_color_preview = {};
        }
    }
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
        if (workbench_hidden && has_active_or_suspended_workbench(state.browser_workbench)) {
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
    } else if (has_active_or_suspended_workbench(state.browser_workbench)) {
        // An area refresh leaves the viewport drawable while its replacement
        // request is pending. Retain only the suspended rows for that scene.
        auto* previous = renderer.browser_viewer_session();
        const auto& details = state.browser_workbench.details;
        const auto& loading = state.browser_area_loading;
        if (!standalone && previous && !state.browser_area.area_request
            && details.phase == BrowserDetailsPhase::suspended
            && details.selection.resource == loading.resource
            && details.selection.scene_generation == previous->scene_generation()
            && retained_browser_area_scene_current(session, *views, *previous, loading)) {
            return true;
        }
        // Preparation can invalidate and clear a scene before it returns. Its
        // dependent rows must disappear in the same frame, including disconnect.
        if (previous) {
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
        const bool reacquiring = same_object_details
            && browser_surface_reacquiring(state.browser_workbench, state.workbench.object_workbench_surface);
        if (reacquiring) {
            // Keep existing DOM intact during short in-place re-acquisition;
            // retired publication counters already reject stale control input.
        } else if (same_object_details
            && state.browser_workbench.details.phase == BrowserDetailsPhase::installed
            && sync_browser_workbench_in_place(surfaces.doc, state)) {
            // Updated workbench surface in place without full workspace rebuild.
        } else {
            refresh_workspace_content(surfaces.doc, state);
        }
    } else if (sync_names && first_name < state.browser_area_objects.completed) {
        sync_placed_area_object_names(surfaces.doc,
            std::span{state.workbench.placed_objects}.subspan(first_name, state.browser_area_objects.completed - first_name), first_name);
    } else if (tile_palette_dirty) {
        sync_area_tile_palette_window(surfaces.doc, state, false);
    }
    const bool show_loading_placeholder = (state.browser_area_loading.phase == BrowserAreaLoadingPhase::loading
                                              && !state.browser_area_loading.retained_scene.has_value())
        || (state.browser_object_loading.phase == BrowserObjectLoadingPhase::loading
            && !state.browser_object_loading.retained_scene.has_value());
    if (auto* element = surfaces.doc->GetElementById("workspace_viewer_viewport")) {
        if (show_loading_placeholder) {
            if (!element->GetNumChildren()) { element->SetInnerRML(standalone
                    ? "<div class=\"workspace_area_placeholder\">Loading preview...</div>"
                    : "<div class=\"workspace_area_placeholder\">Loading Area...</div>"); }
        } else if (element->GetNumChildren()) {
            element->SetInnerRML("");
        }
    }
    if (!standalone) { advance_browser_placement(renderer, state, viewport); }
    return true;
}

bool render_client_browser_area(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const std::optional<WorkspaceViewerViewportRequest>& viewport, int32_t dt_ms)
{
    if (!advance_client_browser_area(surfaces, renderer, state, viewport)) { return false; }
    const auto* tab = state.workspace.active_tab();
    if (!tab || tab->kind == WorkspaceTabKind::home) { return true; }
    const bool standalone = tab->kind == WorkspaceTabKind::preview;
    auto& session = state.backend.server_session();
    auto* views = state.backend.server_views();
    auto* viewer = renderer.browser_viewer_session();
    if (views && viewport && viewer) {
        if (standalone) {
            (void)renderer.draw_browser_object_viewport(session, *views, state.browser_object_loading, state.browser_area, viewport->rect, dt_ms);
        } else {
            const bool drawn = renderer.draw_browser_area_viewport(session, *views, state.browser_area_loading, state.browser_area, viewport->rect, dt_ms);
            if (state.workbench.object_workbench_surface == ObjectWorkbenchSurface::weather) {
                sync_area_weather_conditions(surfaces.doc, state.workspace_view.weather_readout,
                    drawn && state.browser_area.area_request ? &viewer->area_weather_frame() : nullptr,
                    state.workbench.precipitation_preview && !state.play_preview.session.active());
            }
        }
    }
    return true;
}
} // namespace nw::toolset::client_application_detail
