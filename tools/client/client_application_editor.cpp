#include "client_application_editor.hpp"
#include "area_tile_interaction.hpp"
#include "browser_tile_edits.hpp"
#include "client_application_commands.hpp"
#include "client_application_input.hpp"
#include "client_application_shell.hpp"
#include "client_application_workbench.hpp"
#include "client_application_workspace.hpp"
#include "color_picker.hpp"
#include "editor_input.hpp"
#include "viewport_pointer_drag.hpp"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/scene_lights.hpp>
#include <nw/render/viewer/water_shore.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/smalls/runtime.hpp>
#include <utility>

namespace nw::toolset::client_application_detail {
namespace {
#ifdef ROLLNW_WITH_SERVER
std::span<const ObjectSpawnPoint> browser_spawn_points(const ClientApplicationState& state, ObjectHandle owner)
{
    if (!state.browser_area.scene_source) { return {}; }
    const auto& source = state.browser_area.scene_source->source;
    const auto object = std::ranges::find(source.objects, owner, &server::ViewObject::object);
    if (object == source.objects.end()) { return {}; }
    const auto row = std::ranges::find(source.toolset.objects, static_cast<uint32_t>(object - source.objects.begin()), &server::ViewToolsetObject::object);
    if (row == source.toolset.objects.end() || row->spawns.count > object_spawn_points_limit
        || row->spawns.first > source.toolset.spawns.size()
        || row->spawns.count > source.toolset.spawns.size() - row->spawns.first) { return {}; }
    return std::span{source.toolset.spawns}.subspan(row->spawns.first, row->spawns.count);
}
#endif
} // namespace

std::optional<AreaTileGridSource> received_area_tile_grid(ClientApplicationState& state)
{
    const auto* tab = state.workspace.active_tab();
    auto* views = state.backend.server_views();
    const auto& session = state.backend.server_session();
    const auto& displayed = state.browser_area;
    if (!state.backend.server_workspace() || !tab || tab->kind != WorkspaceTabKind::area
        || tab->detail != state.browser_area_path || !views || session.phase != BrowserPhase::ready
        || session.dependencies.world != displayed.context.world || views->world != displayed.context.world
        || session.generation != displayed.catalog_generation || views->generation != displayed.catalog_generation
        || session.directory != displayed.session_directory || displayed.service_generation != kernel::services().generation()
        || !displayed.scene_source || displayed.scene_source->context != displayed.context
        || displayed.scene_source->resource_generation != kernel::resman().generation()) { return std::nullopt; }
    const auto row = std::ranges::find(views->rows, displayed.area_request, &BrowserView::request);
    if (row == views->rows.end() || row->phase != BrowserViewPhase::live || row->kind != server::ViewKind::area
        || row->accepted.key.context != displayed.context) { return std::nullopt; }
    const auto* snapshot = std::get_if<server::AreaViewSnapshot>(&row->snapshot);
    if (!snapshot || snapshot->context != displayed.context || snapshot->view.area != displayed.area) { return std::nullopt; }
    const auto& grid = snapshot->view;
    auto& editor = state.area_tile_editor;
    const auto generation = kernel::resman().generation();
    if (editor.received_tileset_name != grid.tileset || editor.received_tileset_generation != generation) {
        editor.received_tileset.reset();
        editor.received_tileset_name = grid.tileset;
        editor.received_tileset_generation = generation;
        // Area asset installation already mounted this SET before synchronous use.
        auto bytes = kernel::resman().demand({Resref{grid.tileset}, ResourceType::set});
        auto tileset = std::make_unique<Tileset>();
        if (decode_tilesets(std::span{&bytes, 1}, std::span{tileset.get(), 1}, editor.feedback)) {
            editor.received_tileset = std::move(tileset);
        }
    }
    return AreaTileGridSource{grid.area, grid.width, grid.height, grid.tiles,
        editor.received_tileset.get(), grid.tileset};
}

namespace {
bool queue_received_tile_edits(ClientApplicationState& state, const AreaTileEditBatch& edits, BrowserAreaSelection lease,
    std::span<const uint32_t> removal_cells = {})
{
    auto& editor = state.area_tile_editor;
    auto* views = state.backend.server_views();
    auto* authoring = state.backend.server_authoring();
    auto reject = [&](std::string message) { editor.feedback = std::move(message); append_output(state, "warn", editor.feedback); return false; };
    if (!views || !authoring) { return reject("Server authoring is unavailable"); }
    if (authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
        || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit
        || authoring->variable_edit || authoring->spatial_edit) { return reject("Another edit started before the tile gesture was submitted"); }
    const auto row = std::ranges::find(views->rows, state.browser_area.area_request, &BrowserView::request);
    const auto* snapshot = row == views->rows.end() ? nullptr : std::get_if<server::AreaViewSnapshot>(&row->snapshot);
    if (!snapshot) { return reject("Current tile metadata is unavailable"); }
    std::vector<smalls::TileFieldDefinition> declarations;
    String diagnostic;
    if (!kernel::runtime().profile_tile_assignments(declarations, diagnostic)) { return reject(std::string(diagnostic)); }
    BrowserTileEdit queued;
    std::string error;
    if (!build_browser_tile_edits(*snapshot, declarations, edits, lease.scene_generation, queued, error)) { return reject(error); }
    if (queued.rows.empty()) { return reject("Tile gesture contains no changes"); }
    if (!removal_cells.empty()) {
        const auto grid = received_area_tile_grid(state);
        if (!grid || !grid->tileset || !row->accepted.membership_updates) {
            return reject("Destructive terrain requires a current combined-update Area");
        }
        std::vector<uint32_t> targets;
        const auto expanded = resolve_area_tile_erase_cells(*grid, removal_cells, targets);
        if (!expanded.ok()) { return reject(expanded.diagnostic); }
        if (!build_browser_tile_removals(*snapshot, *grid->tileset, targets, edits, queued.removals, error)) { return reject(error); }
    }
    authoring->tile_edit = std::move(queued);
    state.browser_tile_selection = std::move(lease);
    editor.feedback = "Tile gesture queued for the server";
    return true;
}
ObjectEditApplyResult fit_received_tile_stroke(const AreaTileGridSource& grid, const AreaTileEditorState& editor, AreaTileEditBatch& edits)
{
    const auto& stroke = editor.stroke;
    if (stroke.brush.kind == AreaTileBrushKind::void_tile) { return build_area_tile_void_edits(grid, stroke.tile_indices, edits); }
    if (stroke.brush.kind == AreaTileBrushKind::raise || stroke.brush.kind == AreaTileBrushKind::lower) {
        return build_area_tile_height_brush_edits(grid, stroke.corner_indices,
            stroke.brush.kind == AreaTileBrushKind::raise ? 1 : -1, editor.next_random_seed, edits);
    }
    return build_area_tile_brush_edits(grid, stroke.tile_indices, stroke.brush, editor.next_random_seed, edits, stroke.crosser_edges);
}
} // namespace

AreaTileLightClickEffect apply_received_tile_light_click(ClientRenderer& renderer,
    ClientApplicationState& state, AreaTileLightClick& click)
{
    auto& editor = state.area_tile_editor;
    auto reject = [&](std::string message) {
        click.kind = AreaTileLightClickKind::none;
        editor.feedback = std::move(message);
        append_output(state, "warn", editor.feedback);
        return AreaTileLightClickEffect::unavailable;
    };
    auto* views = state.backend.server_views();
    auto* viewer = renderer.browser_viewer_session();
    const auto grid = received_area_tile_grid(state);
    if (!views || !viewer || !grid) { return reject("Current server tile grid is unavailable"); }
    auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
        state.browser_area, state.browser_area_path, grid->area);
    if (!lease) { return reject("Displayed tile selection is stale"); }
    const bool allowed = state.area_workspace_surface == AreaWorkspaceSurface::tiles
        && !state.command_view.command_form && !state.loading.module_dialog_open
        && !state.shell.command_palette_visible && !state.play_preview.session.active()
        && !state.backend.blueprint_operation_active() && !state.backend.blueprint_publication_pending()
        && !state.area_object_drag.active && !state.area_object_drag.awaiting_authority
        && !editor.stroke.active && !state.browser_tile_preview;
    AreaTileEditBatch edits;
    const auto effect = prepare_area_tile_light_click(click, editor, *grid, allowed, edits);
    if (effect == AreaTileLightClickEffect::unavailable) { append_output(state, "warn", editor.feedback); }
    if (effect != AreaTileLightClickEffect::value_changed) { return effect; }
    return queue_received_tile_edits(state, edits, std::move(*lease))
        ? AreaTileLightClickEffect::value_changed
        : AreaTileLightClickEffect::unavailable;
}

bool sync_area_tile_palette_window(Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
    if (state.area_workspace_surface != AreaWorkspaceSurface::tiles) { return false; }
    if (state.backend.server_workspace()) {
        if (const auto source = received_area_tile_grid(state)) {
            return nw::toolset::sync_area_tile_palette_window(doc, state.area_tile_editor, *source,
                state.area_workspace_surface == AreaWorkspaceSurface::tiles, area_tile_pointer_modifier(SDL_GetModState()), force);
        }
        if (state.area_workspace_surface == AreaWorkspaceSurface::tiles && doc) {
            nw::toolset::sync_area_tile_selection_info(doc, state.area_tile_editor, AreaTileGridSource{});
            if (auto* rows = doc->GetElementById("area_tile_palette_rows")) {
                if (!rows->GetInnerRML().empty()) { rows->SetInnerRML(""); }
            }
            state.area_tile_editor.rendered = false;
        }
        return false;
    }
    const auto* tab = state.workspace.active_tab();
    const nw::ObjectHandle area = tab && tab->kind == nw::toolset::WorkspaceTabKind::area
        ? tab->document.object()
        : nw::ObjectHandle{};
    return nw::toolset::sync_area_tile_palette_window(doc, state.area_tile_editor, area,
        state.area_workspace_surface == AreaWorkspaceSurface::tiles,
        area_tile_pointer_modifier(SDL_GetModState()), force);
}

void refresh_area_tile_palette_query(Rml::ElementDocument* doc, ClientApplicationState& state)
{
    const bool visible = state.area_workspace_surface == AreaWorkspaceSurface::tiles;
    if (!visible) { return; }
    const auto modifier = area_tile_pointer_modifier(SDL_GetModState());
    if (state.backend.server_workspace()) {
        if (const auto source = received_area_tile_grid(state)) {
            nw::toolset::refresh_area_tile_palette_query(doc, state.area_tile_editor, *source, visible, modifier);
        } else {
            (void)sync_area_tile_palette_window(doc, state, false);
        }
    } else {
        nw::toolset::refresh_area_tile_palette_query(doc, state.area_tile_editor, active_workspace_area(state), visible, modifier);
    }
}

bool apply_browser_object_wheel_action(ClientRenderer& renderer, ClientApplicationState& state, const EditorWheelAction& action)
{
#ifdef ROLLNW_WITH_SERVER
    if (!state.backend.server_workspace()) { return false; }
    if (action.kind == EditorWheelActionKind::none) { return true; }
    if (action.kind != EditorWheelActionKind::object_rotate && action.kind != EditorWheelActionKind::object_scale) {
        append_output(state, "warn", "This server object gesture is not available yet");
        return true;
    }
    auto* viewer = renderer.browser_viewer_session();
    auto* views = state.backend.server_views();
    auto* authoring = state.backend.server_authoring();
    if (!viewer || !views || !authoring || !state.browser_area.scene_source
        || !std::isfinite(action.amount) || action.amount == 0) { return true; }
    if (state.area_object_drag.awaiting_authority || authoring->pending || (!authoring->outgoing.empty() && !authoring->spatial_edit)
        || authoring->integer_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit) {
        append_output(state, "warn", "Wait for the current edit before transforming this object");
        return true;
    }
    auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
        state.browser_area, state.browser_area_path, viewer->active_object());
    if (!lease) { return true; }
    const auto& objects = state.browser_area.scene_source->source.objects;
    const auto found = std::ranges::find(objects, lease->object, &server::ViewObject::object);
    if (found == objects.end()) { return true; }
    if (found->object.type == ObjectType::encounter) {
        const auto points = browser_spawn_points(state, found->object);
        const auto index = viewer->active_area_debug_subindex(found->object);
        if (action.kind != EditorWheelActionKind::object_rotate || index >= points.size()) {
            append_output(state, "warn", "Select a current encounter spawn point to rotate");
            return true;
        }
        auto start = points[index].orientation;
        if (authoring->spatial_edit) {
            const auto& edit = *authoring->spatial_edit;
            if (!edit.rows.empty() || edit.spawns.size() != 1 || edit.spawns[0].owner != found->object
                || edit.spawns[0].desired.size() != points.size() || edit.area != state.browser_area.area
                || edit.publication != lease->scene_generation || !state.browser_drag_selection
                || !browser_area_selection_current(state.backend.server_session(), *views, *viewer,
                    state.browser_area, state.browser_area_path, *state.browser_drag_selection)) {
                append_output(state, "warn", "Wait for the current edit before rotating this point");
                return true;
            }
            start = edit.spawns[0].desired[index].orientation;
        }
        const auto angle = start + action.amount * 15.0f * std::numbers::pi_v<float> / 180.0f;
        if (!std::isfinite(angle)) {
            append_output(state, "warn", "Spawn point rotation is nonfinite");
            return true;
        }
        const auto desired = std::remainder(angle, 2.0f * std::numbers::pi_v<float>);
        if (authoring->spatial_edit) {
            authoring->spatial_edit->spawns[0].desired[index].orientation = desired;
            return true;
        }
        const auto& metadata = state.backend.server_metadata();
        if (metadata.phase != BrowserMetadataPhase::ready) { return true; }
        std::string error;
        if ((authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
            && !begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], server::detail::network_time_ms(), error)) {
            append_output(state, "error", error);
            return true;
        }
        BrowserSpatialEdit edit;
        edit.area = state.browser_area.area;
        edit.publication = lease->scene_generation;
        edit.spawns.push_back({found->object, {points.begin(), points.end()}, {points.begin(), points.end()}});
        edit.spawns[0].desired[index].orientation = desired;
        authoring->spatial_edit = std::move(edit);
        state.browser_drag_selection = std::move(lease);
        return true;
    }
    const bool rotate = action.kind == EditorWheelActionKind::object_rotate;
    ObjectSpatialAssignment row;
    row.target = {found->object, rotate ? ObjectSpatialField::orientation : ObjectSpatialField::scale};
    row.expected = rotate ? found->orientation : found->scale;
    auto start = row.expected;
    if (authoring->spatial_edit) {
        const auto& edit = *authoring->spatial_edit;
        if (edit.rows.size() != 1 || edit.rows[0].target != row.target
            || edit.area != state.browser_area.area || edit.publication != lease->scene_generation
            || !state.browser_drag_selection
            || !browser_area_selection_current(state.backend.server_session(), *views, *viewer,
                state.browser_area, state.browser_area_path, *state.browser_drag_selection)) {
            append_output(state, "warn", "Wait for the current edit before transforming another field");
            return true;
        }
        row.expected = edit.rows[0].expected;
        start = edit.rows[0].desired;
    }
    if (rotate) {
        const float angle = (std::abs(start.x) > 1.0e-6f || std::abs(start.y) > 1.0e-6f
                                    ? std::atan2(start.y, start.x)
                                    : 0.0f)
            + action.amount * 15.0f * std::numbers::pi_v<float> / 180.0f;
        row.desired = {std::cos(angle), std::sin(angle), 0.0f};
    } else {
        row.desired = start * std::pow(1.1f, action.amount);
    }
    if (!std::isfinite(row.desired.x) || !std::isfinite(row.desired.y) || !std::isfinite(row.desired.z)
        || (!rotate && (row.desired.x <= 0 || row.desired.y <= 0 || row.desired.z <= 0))) {
        append_output(state, "warn", "Object transform is nonfinite or has nonpositive scale");
        return true;
    }
    if (authoring->spatial_edit) {
        authoring->spatial_edit->rows[0].desired = row.desired;
        return true;
    }
    const auto& metadata = state.backend.server_metadata();
    if (metadata.phase != BrowserMetadataPhase::ready) { return true; }
    std::string error;
    if ((authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
        && !begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], server::detail::network_time_ms(), error)) {
        append_output(state, "error", error);
        return true;
    }
    BrowserSpatialEdit edit;
    edit.area = state.browser_area.area;
    edit.publication = lease->scene_generation;
    edit.rows.push_back(row);
    authoring->spatial_edit = std::move(edit);
    state.browser_drag_selection = std::move(lease);
    return true;
#else
    return false;
#endif
}

bool apply_browser_object_key_action(ClientRenderer& renderer, ClientApplicationState& state, EditorKeyActionKind action)
{
#ifdef ROLLNW_WITH_SERVER
    if (!state.backend.server_workspace()) { return false; }
    auto* viewer = renderer.browser_viewer_session();
    auto* views = state.backend.server_views();
    auto* authoring = state.backend.server_authoring();
    if (!viewer || !views || !authoring || !state.browser_area.scene_source) { return true; }
    const auto type = viewer->active_object().type;
    if (action == EditorKeyActionKind::remove_object
        && (type != ObjectType::encounter
            || viewer->active_area_debug_subindex(viewer->active_object()) >= browser_spawn_points(state, viewer->active_object()).size())) {
        const auto result = state.backend.execute_command("area.object.delete", {},
            command_context(state, CommandSource::shortcut));
        append_command_results(state.shell, {&result, 1});
        return true;
    }
    const bool rotate = action == EditorKeyActionKind::randomize_object_orientation
        && (type == ObjectType::creature || type == ObjectType::placeable || type == ObjectType::item);
    if (!rotate && (action != EditorKeyActionKind::remove_object || type != ObjectType::encounter)) {
        append_output(state, "warn", "This server object action is not available yet");
        return true;
    }
    if (authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
        || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || state.area_object_drag.active || state.area_object_drag.awaiting_authority) {
        append_output(state, "warn", "Wait for the current edit before changing this object");
        return true;
    }
    auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
        state.browser_area, state.browser_area_path, viewer->active_object());
    if (!lease) { return true; }
    BrowserSpatialEdit edit;
    edit.area = state.browser_area.area;
    edit.publication = lease->scene_generation;
    if (rotate) {
        const auto& objects = state.browser_area.scene_source->source.objects;
        const auto found = std::ranges::find(objects, lease->object, &server::ViewObject::object);
        if (found == objects.end()) { return true; }
        ObjectSpatialAssignment row{{lease->object, ObjectSpatialField::orientation}, found->orientation, {}};
        randomize_object_orientations(std::span{&row.desired, 1});
        edit.rows.push_back(row);
    } else {
        const auto points = browser_spawn_points(state, lease->object);
        const auto index = viewer->active_area_debug_subindex(lease->object);
        if (index >= points.size()) {
            append_output(state, "warn", "Select a current encounter spawn point to remove");
            return true;
        }
        edit.spawns.push_back({lease->object, {points.begin(), points.end()}, {points.begin(), points.end()}});
        auto& desired = edit.spawns[0].desired;
        desired.erase(desired.begin() + index);
    }
    const auto& metadata = state.backend.server_metadata();
    if (metadata.phase != BrowserMetadataPhase::ready) { return true; }
    std::string error;
    if ((authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
        && !begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], server::detail::network_time_ms(), error)) {
        append_output(state, "error", error);
        return true;
    }
    authoring->spatial_edit = std::move(edit);
    state.browser_drag_selection = std::move(lease);
    return true;
#else
    return false;
#endif
}

CommandResult submit_browser_member_command(ClientRenderer& renderer, ClientApplicationState& state,
    const CommandContext& context, bool duplicate)
{
    const auto reject = [](std::string message) {
        return CommandResult{.status = CommandStatus::rejected, .message = std::move(message), .output_channel = CommandOutputChannel::warn};
    };
#ifdef ROLLNW_WITH_SERVER
    auto* viewer = renderer.browser_viewer_session();
    auto* views = state.backend.server_views();
    auto* authoring = state.backend.server_authoring();
    if (!state.backend.server_workspace() || !viewer || !views || !authoring
        || !state.browser_area.scene_source || context.play_preview_active
        || context.active_tab_id != state.workspace.active_tab_id()) { return reject("Current server area selection is unavailable"); }
    const auto& metadata = state.backend.server_metadata();
    if (metadata.phase != BrowserMetadataPhase::ready) { return reject("Server metadata is not ready"); }
    if (authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
        || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit
        || authoring->spatial_edit || state.area_object_drag.active
        || state.area_object_drag.awaiting_authority || state.area_tile_editor.stroke.active) {
        return reject("Wait for the current edit before editing area membership");
    }
    auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
        state.browser_area, state.browser_area_path, viewer->active_object());
    if (!lease || !editable_area_object(lease->object) || lease->object == state.browser_area.area) {
        return reject("Select a current placed area object to edit");
    }
    std::string error;
    if ((authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
        && !begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], server::detail::network_time_ms(), error)) { return reject(error); }
    authoring->member_edit = BrowserMemberEdit{lease->scene_generation, 0, {{state.browser_area.area, lease->object}}, duplicate};
    state.browser_member_selection = std::move(lease);
    return {.status = CommandStatus::pending, .message = duplicate ? "Server duplication queued" : "Server deletion queued", .output_channel = CommandOutputChannel::info};
#else
    return reject("Server authoring is unavailable");
#endif
}

CommandResult submit_browser_transform_command(ClientRenderer& renderer, ClientApplicationState& state,
    const CommandInvocation& invocation, const CommandContext& context)
{
    const auto reject = [](std::string message) {
        return CommandResult{.status = CommandStatus::rejected, .message = std::move(message), .output_channel = CommandOutputChannel::warn};
    };
#ifdef ROLLNW_WITH_SERVER
    auto* viewer = renderer.browser_viewer_session();
    auto* views = state.backend.server_views();
    auto* authoring = state.backend.server_authoring();
    if (!state.backend.server_workspace() || !viewer || !views || !authoring
        || !state.browser_area.scene_source || context.play_preview_active
        || context.active_tab_id != state.workspace.active_tab_id()) { return reject("Current server area selection is unavailable"); }
    const auto& metadata = state.backend.server_metadata();
    if (metadata.phase != BrowserMetadataPhase::ready) { return reject("Server metadata is not ready"); }
    if (authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
        || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || state.area_object_drag.active || state.area_object_drag.awaiting_authority) { return reject("Wait for the current edit before transforming this object"); }
    auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
        state.browser_area, state.browser_area_path, viewer->active_object());
    if (!lease) { return reject("Current server selection is stale"); }
    const auto type = lease->object.type;
    if (type != ObjectType::creature && type != ObjectType::placeable && type != ObjectType::item) {
        return reject("Select a Creature, Placeable, or Item to transform");
    }
    const auto& objects = state.browser_area.scene_source->source.objects;
    const auto found = std::ranges::find(objects, lease->object, &server::ViewObject::object);
    if (found == objects.end()) { return reject("Selected object is absent from the current area"); }
    const ObjectSpatialState source{.owner = lease->object, .position = found->position, .orientation = found->orientation, .scale = found->scale};
    ObjectSpatialAssignment row;
    auto prepared = prepare_object_transform_commands(invocation, std::span{&source, 1}, std::span{&row, 1});
    if (prepared.status != CommandStatus::success) { return prepared; }
    std::string error;
    if ((authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
        && !begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], server::detail::network_time_ms(), error)) { return reject(error); }
    BrowserSpatialEdit edit;
    edit.area = state.browser_area.area;
    edit.publication = lease->scene_generation;
    edit.rows.push_back(row);
    authoring->spatial_edit = std::move(edit);
    state.browser_drag_selection = std::move(lease);
    return {.status = CommandStatus::pending, .message = "Server transform queued", .output_channel = CommandOutputChannel::info};
#else
    return reject("Server authoring is unavailable");
#endif
}

bool begin_area_object_drag(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
#ifdef ROLLNW_WITH_SERVER
    if (state.backend.server_workspace()) {
        auto* viewer = renderer.browser_viewer_session();
        auto* views = state.backend.server_views();
        auto* authoring = state.backend.server_authoring();
        if (viewport.kind != WorkspaceViewerViewportKind::area || !viewer) { return false; }
        // Empty-space clicks are ordinary selection, not failed edit gestures.
        if (!editable_area_object(viewer->active_object())) { return false; }
        const auto reject = [&](const char* message) {
            append_output(state, "warn", message);
            return false;
        };
        if (!views || !authoring || !state.browser_area.scene_source) {
            return reject("Cannot drag: the server area editing context is unavailable");
        }
        if (state.area_object_drag.awaiting_authority || authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
            || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit) {
            return reject("Cannot drag: wait for the current server edit to finish");
        }
        auto selection = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
            state.browser_area, state.browser_area_path, viewer->active_object());
        if (!selection) { return reject("Cannot drag: the selected object no longer has a current area subscription"); }
        const auto& objects = state.browser_area.scene_source->source.objects;
        const auto found = std::ranges::find(objects, selection->object, &server::ViewObject::object);
        const auto hit = renderer.viewer_area_surface_point(point.x, point.y, viewport.rect);
        if (found == objects.end()) { return reject("Cannot drag: the selected object is absent from the displayed area snapshot"); }
        if (!hit) { return reject("Cannot drag: no area surface was found under the pointer"); }
        const auto spawn_index = found->object.type == ObjectType::encounter ? viewer->active_area_debug_subindex(found->object) : UINT32_MAX;
        const auto points = browser_spawn_points(state, found->object);
        if (spawn_index != UINT32_MAX && spawn_index >= points.size()) { return reject("Cannot drag: the selected encounter spawn point is stale"); }
        auto& drag = state.area_object_drag;
        drag = {};
        drag.area = state.browser_area.area;
        drag.before.owner = found->object;
        drag.before.area = drag.area.id;
        drag.before.position = found->position;
        drag.before.orientation = found->orientation;
        drag.before.scale = found->scale;
        drag.preview = drag.before;
        if (spawn_index != UINT32_MAX) {
            drag.encounter_spawn = true;
            drag.encounter_spawn_index = spawn_index;
            drag.spawn_before = drag.spawn_preview = points[spawn_index];
        }
        drag.grab_offset = found->position - *hit;
        drag.pointer = {viewport.rect, {point.x, point.y}};
        drag.active = drag.valid = true;
        state.browser_drag_selection = std::move(selection);
        return true;
    }
#endif
    if (state.backend.read_only() || viewport.kind != WorkspaceViewerViewportKind::area
        || !nw::toolset::begin_area_object_drag(renderer, state.area_object_drag, point, viewport.rect)) { return false; }
    state.smalls.publish_active_object(state.area_object_drag.before.owner);
    state.workbench.active_object_tab_id = state.workspace.active_tab_id();
    return true;
}

bool update_area_object_drag(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
#ifdef ROLLNW_WITH_SERVER
    if (state.browser_drag_selection) {
        auto* viewer = renderer.browser_viewer_session();
        auto* views = state.backend.server_views();
        auto& drag = state.area_object_drag;
        if (!drag.active || !viewer || !views || viewport.kind != WorkspaceViewerViewportKind::area
            || !browser_area_selection_current(state.backend.server_session(), *views, *viewer,
                state.browser_area, state.browser_area_path, *state.browser_drag_selection)) {
            cancel_area_object_drag(renderer, state);
            append_output(state, "warn", "Drag cancelled: the area subscription or selected scene changed");
            return false;
        }
        const auto phase = update_viewport_pointer_drag(drag.pointer, {point.x, point.y}, viewport.rect);
        if (phase == ClientViewportPointerDragStatus::cancelled) {
            cancel_area_object_drag(renderer, state);
            append_output(state, "warn", "Drag cancelled: the viewport changed size or the pointer left it");
            return false;
        }
        if (phase == ClientViewportPointerDragStatus::pending) { return true; }
        const auto hit = renderer.viewer_area_surface_point(point.x, point.y, viewport.rect);
        drag.valid = false;
        if (!hit) { return false; }
        if (drag.encounter_spawn) {
            drag.spawn_preview.position = *hit;
            drag.moved = drag.spawn_preview != drag.spawn_before;
            drag.valid = renderer.update_viewer_area_region_preview({}, drag.spawn_preview.position, true);
            return drag.valid;
        }
        auto preview = drag.before;
        preview.position = *hit + drag.grab_offset;
        const auto result = viewer->update_area_object_spatial_states(std::span{&preview, 1});
        if (result.input_count != 1 || result.rejected_input_count) { return false; }
        drag.preview = preview;
        drag.valid = drag.moved = true;
        return true;
    }
#endif
    if (viewport.kind != WorkspaceViewerViewportKind::area) {
        nw::toolset::cancel_area_object_drag(renderer, state.area_object_drag);
        return false;
    }
    return nw::toolset::update_area_object_drag(renderer, state.area_object_drag, point, viewport.rect);
}

void cancel_area_object_drag(ClientRenderer& renderer, ClientApplicationState& state)
{
#ifdef ROLLNW_WITH_SERVER
    if (state.browser_drag_selection) {
        auto* viewer = renderer.browser_viewer_session();
        if ((state.area_object_drag.active || state.area_object_drag.awaiting_authority) && viewer
            && viewer->scene_generation() == state.browser_drag_selection->scene_generation) {
            if (!state.area_object_drag.encounter_spawn) {
                (void)viewer->update_area_object_spatial_states(std::span{&state.area_object_drag.before, 1});
            }
        }
        if (state.area_object_drag.encounter_spawn) { renderer.update_viewer_area_region_preview({}, std::nullopt, false); }
        state.area_object_drag = {};
        state.browser_drag_selection.reset();
        return;
    }
#endif
    nw::toolset::cancel_area_object_drag(renderer, state.area_object_drag);
}

void commit_area_object_drag(ClientRenderer& renderer, ClientApplicationState& state)
{
    if (!state.area_object_drag.active) { return; }
#ifdef ROLLNW_WITH_SERVER
    if (state.browser_drag_selection) {
        auto lease = state.browser_drag_selection;
        const auto before = state.area_object_drag.before;
        const auto preview = state.area_object_drag.preview;
        const auto area = state.area_object_drag.area;
        const bool point_edit = state.area_object_drag.encounter_spawn;
        const auto point_index = state.area_object_drag.encounter_spawn_index;
        const auto point_preview = state.area_object_drag.spawn_preview;
        const auto points = browser_spawn_points(state, before.owner);
        const bool submit = state.area_object_drag.valid && state.area_object_drag.moved
            && (point_edit ? point_index < points.size() : before.position != preview.position);
        auto* authoring = state.backend.server_authoring();
        if (!submit || !authoring || authoring->pending || !authoring->outgoing.empty()
            || authoring->integer_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit) {
            cancel_area_object_drag(renderer, state);
            return;
        }
        const auto& metadata = state.backend.server_metadata();
        std::string error;
        if (metadata.phase != BrowserMetadataPhase::ready) {
            cancel_area_object_drag(renderer, state);
            return;
        }
        if ((authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
            && !begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], server::detail::network_time_ms(), error)) {
            append_output(state, "error", error);
            cancel_area_object_drag(renderer, state);
            return;
        }
        BrowserSpatialEdit edit;
        edit.area = area;
        edit.publication = lease->scene_generation;
        if (point_edit) {
            edit.spawns.push_back({before.owner, {points.begin(), points.end()}, {points.begin(), points.end()}});
            edit.spawns[0].desired[point_index] = point_preview;
        } else {
            edit.rows.push_back({{before.owner, ObjectSpatialField::position}, before.position, preview.position});
        }
        authoring->spatial_edit = std::move(edit);
        state.area_object_drag.active = false;
        state.area_object_drag.awaiting_authority = true;
        state.browser_drag_selection = std::move(lease);
        return;
    }
#endif
    nw::toolset::commit_area_object_drag(renderer, state.area_object_drag,
        state.smalls.active_object(), state.backend,
        command_context(state, nw::toolset::CommandSource::renderer), state.shell);
}

bool add_encounter_spawn_point(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
#ifdef ROLLNW_WITH_SERVER
    if (state.backend.server_workspace()) {
        auto* viewer = renderer.browser_viewer_session();
        auto* views = state.backend.server_views();
        auto* authoring = state.backend.server_authoring();
        if (viewport.kind != WorkspaceViewerViewportKind::area || !viewer
            || viewer->active_object().type != ObjectType::encounter) { return false; }
        if (!views || !authoring || !state.browser_area.scene_source) { return true; }
        if (authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
            || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || state.area_object_drag.active || state.area_object_drag.awaiting_authority) {
            append_output(state, "warn", "Wait for the current edit before adding a spawn point");
            return true;
        }
        auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
            state.browser_area, state.browser_area_path, viewer->active_object());
        if (!lease) { return true; }
        const auto points = browser_spawn_points(state, lease->object);
        if (points.size() >= object_spawn_points_limit) {
            append_output(state, "warn", "Encounter spawn points have reached the 1024-point limit");
            return true;
        }
        const auto hit = renderer.viewer_area_surface_point(point.x, point.y, viewport.rect);
        if (!hit || !std::isfinite(hit->x) || !std::isfinite(hit->y) || !std::isfinite(hit->z)) {
            append_output(state, "warn", "Select an area surface for the spawn point");
            return true;
        }
        const auto& metadata = state.backend.server_metadata();
        if (metadata.phase != BrowserMetadataPhase::ready) { return true; }
        std::string error;
        if ((authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
            && !begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], server::detail::network_time_ms(), error)) {
            append_output(state, "error", error);
            return true;
        }
        BrowserSpatialEdit edit;
        edit.area = state.browser_area.area;
        edit.publication = lease->scene_generation;
        edit.spawns.push_back({lease->object, {points.begin(), points.end()}, {points.begin(), points.end()}});
        edit.spawns[0].desired.push_back({*hit, 0.0f});
        authoring->spatial_edit = std::move(edit);
        state.browser_drag_selection = std::move(lease);
        return true;
    }
#endif
    return nw::toolset::add_encounter_spawn_point(renderer, point, viewport.rect,
        state.backend, command_context(state, nw::toolset::CommandSource::renderer), state.shell);
}

nw::ObjectHandle active_workspace_area(const ClientApplicationState& state) noexcept
{
    const auto* tab = state.workspace.active_tab();
    if (state.backend.server_workspace()) {
        return tab && tab->kind == WorkspaceTabKind::area && tab->detail == state.browser_area_path
            ? state.browser_area.area
            : ObjectHandle{};
    }
    return tab && tab->kind == nw::toolset::WorkspaceTabKind::area
        ? tab->document.object()
        : nw::ObjectHandle{};
}

bool area_tile_editor_action_allowed(const ClientApplicationState& state) noexcept
{
    return !state.backend.read_only() && state.area_workspace_surface == AreaWorkspaceSurface::tiles
        && active_workspace_area(state).type == nw::ObjectType::area
        && !state.command_view.command_form && !state.loading.module_dialog_open
        && !state.backend.blueprint_operation_active()
        && !state.backend.blueprint_publication_pending()
        && !state.shell.command_palette_visible
        && !state.play_preview.session.active();
}

std::optional<nw::toolset::AreaTileBrush> selected_area_tile_brush(
    const ClientApplicationState& state, uint8_t pointer_button) noexcept
{
    return nw::toolset::selected_area_tile_brush(state.area_tile_editor, area_tile_pointer_button(pointer_button));
}

bool area_tile_stroke_context_valid(const ClientApplicationState& state) noexcept
{
    if (state.backend.server_workspace()) {
        return state.area_workspace_surface == AreaWorkspaceSurface::tiles
            && state.area_tile_editor.stroke.active && state.browser_tile_selection
            && active_workspace_area(state) == state.area_tile_editor.stroke.area
            && state.browser_tile_selection->scene_generation == state.browser_area.scene_generation
            && state.area_tile_editor.stroke.resource_generation == kernel::resman().generation();
    }
    return area_tile_editor_action_allowed(state)
        && state.area_tile_editor.stroke.active
        && active_workspace_area(state) == state.area_tile_editor.stroke.area;
}

bool synchronize_area_viewport_structure(
    ClientRenderer& renderer, ClientApplicationState& state, bool report_failure)
{
    const nw::ObjectHandle area = active_workspace_area(state);
    if (area.type != nw::ObjectType::area
        || state.stale_area_viewport != area) {
        return true;
    }
    cancel_area_object_placement(renderer, state);
    cancel_area_object_drag(renderer, state);
    cancel_area_tile_stroke(renderer, state);
    if (!renderer.synchronize_live_viewer_area(
            area, renderer.active_viewer_object())) {
        if (report_failure) {
            append_output(state, "error",
                "The area viewport is stale because its structural synchronization failed");
        }
        return false;
    }
    state.observed_area_structure_epoch
        = nw::toolset::object_mutation_state().area_structure_epoch;
    state.stale_area_viewport = nw::ObjectHandle{};
    return true;
}

void clear_area_tile_selection(ClientRenderer& renderer, ClientApplicationState& state)
{
    state.area_tile_editor.liquid_tiles.clear();
    state.area_tile_editor.preview_rows.clear();
    if (state.backend.server_workspace()) {
        state.area_tile_editor.selection = {};
        state.area_tile_editor.light_editor_slot = AreaTileLightSlot::invalid;
        if (auto* viewer = renderer.browser_viewer_session()) { viewer->clear_transient_debug_geometry(); }
        return;
    }
    nw::toolset::clear_area_tile_selection(renderer, state.area_tile_editor, active_workspace_area(state));
}

bool select_area_tiles(ClientRenderer& renderer, ClientApplicationState& state,
    Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
    if (viewport.kind != WorkspaceViewerViewportKind::area) { return false; }
    if (state.backend.server_workspace()) {
        auto& editor = state.area_tile_editor;
        const auto grid = received_area_tile_grid(state);
        auto* viewer = renderer.browser_viewer_session();
        editor.selection = {};
        editor.light_editor_slot = AreaTileLightSlot::invalid;
        if (viewer) { viewer->clear_transient_debug_geometry(); }
        if (!grid || !viewer) {
            editor.feedback = "Wait for the displayed area tiles to finish loading";
            return true;
        }
        const auto& rect = viewport.rect;
        const auto ray = viewer->viewport_ray(point.x, point.y,
            {rect.x, rect.y, rect.width, rect.height});
        const auto pick = ray ? pick_area_tile_cell(*grid, {ray->origin, ray->direction}) : AreaTileCellPick{};
        if (pick.status != AreaTileCellPickStatus::hit) {
            editor.feedback = "Tile selection target is unavailable";
            return true;
        }
        const auto built = build_area_tile_selection(*grid, pick.tile_index, editor.selection);
        editor.feedback = built.diagnostic;
        if (built.ok()) {
            (void)viewer->clear_area_object_selection();
            editor.preview_rows.clear();
            editor.preview_rows.reserve(editor.selection.tile_indices.size());
            for (const auto index : editor.selection.tile_indices) {
                const auto& tile = grid->tiles[index];
                editor.preview_rows.push_back({index, tile.id, tile.height, tile.orientation});
            }
            if (!renderer.update_viewer_area_tile_preview(*grid, editor.preview_rows, true, false, editor.selection.source_tile_index)) {
                editor.feedback = "Tile selection highlight is unavailable";
            }
        }
        return true;
    }
    return nw::toolset::select_area_tiles(renderer, state.area_tile_editor,
        active_workspace_area(state), point, viewport.rect,
        area_tile_editor_action_allowed(state), state.shell);
}

bool cycle_area_tile_at_point(ClientRenderer& renderer, ClientApplicationState& state,
    Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
    if (viewport.kind != WorkspaceViewerViewportKind::area) { return false; }
    if (state.backend.server_workspace()) {
        auto& editor = state.area_tile_editor;
        auto reject = [&](std::string message) {
            editor.feedback = std::move(message);
            append_output(state, "warn", editor.feedback);
            return true;
        };
        auto* authoring = state.backend.server_authoring();
        auto* views = state.backend.server_views();
        auto* viewer = renderer.browser_viewer_session();
        const auto grid = received_area_tile_grid(state);
        if (!authoring || !views || !viewer || !grid) { return reject("Current server tile grid is unavailable"); }
        if (authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
            || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit
            || authoring->variable_edit || authoring->spatial_edit || state.area_object_drag.active
            || state.area_object_drag.awaiting_authority || editor.stroke.active || state.browser_tile_preview) {
            return reject("Wait for the current edit before changing this tile");
        }
        auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
            state.browser_area, state.browser_area_path, grid->area);
        if (!lease) { return reject("Displayed tile selection is stale"); }
        const auto& rect = viewport.rect;
        const auto ray = viewer->viewport_ray(point.x, point.y, {rect.x, rect.y, rect.width, rect.height});
        const auto pick = ray ? pick_area_tile_cell(*grid, {ray->origin, ray->direction}) : AreaTileCellPick{};
        if (pick.status != AreaTileCellPickStatus::hit) { return reject("Tile variation target is unavailable"); }
        const std::array cells{pick.tile_index};
        AreaTileEditBatch edits;
        const auto built = build_area_tile_variation_edits(*grid, cells, edits);
        if (!built.ok()) { return reject(built.diagnostic); }
        (void)queue_received_tile_edits(state, edits, std::move(*lease));
        return true;
    }
    return nw::toolset::cycle_area_tile_at_point(renderer, state.area_tile_editor,
        active_workspace_area(state), point, viewport.rect,
        area_tile_editor_action_allowed(state), state.backend,
        command_context(state, nw::toolset::CommandSource::renderer), state.shell);
}

namespace {
std::optional<AreaTileGridSource> liquid_grid(ClientApplicationState& state)
{
    if (state.backend.server_workspace()) { return received_area_tile_grid(state); }
    if (!area_tile_editor_action_allowed(state)) { return {}; }
    return native_tile_grid(active_workspace_area(state));
}

std::vector<uint32_t> pick_liquid_tiles(ClientRenderer& renderer, const AreaTileGridSource& grid, glm::vec3 hit)
{
    auto* viewer = renderer.browser_viewer_session();
    const auto* scene = viewer ? viewer->scene() : nullptr;
    if (!scene || !scene->area_render_scene || scene->area_width != grid.width || scene->area_height != grid.height
        || !std::ranges::equal(scene->area_tiles, grid.tiles)) { return {}; }
    const auto& geometry = *scene->area_render_scene;
    return render::viewer::connected_liquid_tiles(grid.width, grid.height, hit,
        geometry.surface_ranges(), geometry.surface_triangles(), geometry.surface_instances());
}

void highlight_liquid_tiles(ClientRenderer& renderer, AreaTileEditorState& editor, const AreaTileGridSource& grid)
{
    editor.feedback.clear();
    (void)renderer.browser_viewer_session()->clear_area_object_selection();
    editor.preview_rows.clear();
    for (const auto index : editor.liquid_tiles) {
        const auto& tile = grid.tiles[index];
        editor.preview_rows.push_back({index, tile.id, tile.height, tile.orientation});
    }
    if (!renderer.update_viewer_area_tile_preview(grid, editor.preview_rows, true, false, editor.liquid_tiles.front())) {
        editor.feedback = "Selection outline unavailable.";
    }
}

void select_liquid_tiles(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point,
    const WorkspaceViewerViewportRequest& viewport)
{
    auto& editor = state.area_tile_editor;
    clear_area_tile_selection(renderer, state);
    const auto grid = liquid_grid(state);
    const auto hit = renderer.viewer_area_surface_point(point.x, point.y, viewport.rect);
    if (!grid || grid->area != editor.palette.area || !hit) {
        editor.feedback = "No surface here.";
        return;
    }
    editor.liquid_hit = *hit;
    editor.liquid_tiles = pick_liquid_tiles(renderer, *grid, *hit);
    if (editor.liquid_tiles.empty()) {
        editor.feedback = "No liquid here.";
        return;
    }
    highlight_liquid_tiles(renderer, editor, *grid);
}

void commit_liquid(ClientRenderer& renderer, ClientApplicationState& state, const AreaTileGridSource& grid, uint32_t word)
{
    auto& editor = state.area_tile_editor;
    if (editor.liquid_tiles.empty() || editor.palette.area != grid.area
        || pick_liquid_tiles(renderer, grid, editor.liquid_hit) != editor.liquid_tiles) {
        clear_area_tile_selection(renderer, state);
        editor.feedback = "The surface changed. Select the lake again.";
        return;
    }
    AreaTileEditBatch edits;
    const auto result = build_area_liquid_edits(grid, editor.liquid_tiles, word, edits);
    editor.feedback = result.diagnostic;
    if (!result.ok()) { return; }
    if (state.backend.server_workspace()) {
        auto* views = state.backend.server_views();
        auto* viewer = renderer.browser_viewer_session();
        auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
            state.browser_area, state.browser_area_path, grid.area);
        if (!lease) {
            editor.feedback = "Displayed tiles are stale.";
            return;
        }
        if (queue_received_tile_edits(state, edits, std::move(*lease))) { editor.feedback.clear(); }
    } else {
        const auto applied = state.backend.edit_area_tiles(std::move(edits), "Set liquid material",
            command_context(state, CommandSource::widget));
        append_command_results(state.shell, {&applied, 1});
        if (!applied.ok()) { editor.feedback = "Material edit failed. See Output."; }
    }
}
} // namespace

void apply_area_liquid_action(ClientRenderer& renderer, Rml::ElementDocument* doc,
    ClientApplicationState& state, std::string_view action)
{
    auto& editor = state.area_tile_editor;
    if (state.area_workspace_surface != AreaWorkspaceSurface::tiles || editor.stroke.active || state.browser_tile_preview
        || state.area_object_drag.active || state.area_object_drag.awaiting_authority || state.workbench.color_picker) { return; }
    if (action == "mode") {
        clear_area_tile_selection(renderer, state);
        editor.feedback.clear();
        editor.liquid_mode = !editor.liquid_mode;
        return;
    }
    const auto grid = liquid_grid(state);
    if (!grid || !editor.liquid_mode || grid->area != editor.palette.area
        || editor.liquid_tiles.empty() || editor.liquid_tiles.back() >= grid->tiles.size()) { return; }
    if (action == "tint") {
        const auto word = grid->tiles[editor.liquid_tiles.front()].liquid;
        if (!word || !valid_liquid(word) || !std::ranges::all_of(editor.liquid_tiles, [&](uint32_t i) { return grid->tiles[i].liquid == word; })) { return; }
        open_liquid_color_picker(doc, state.workbench, grid->area, word, (word & 8u) ? word >> 4 : liquid_swatches[word & 7u]);
    } else if (action.size() == 1 && action.front() >= '0' && static_cast<size_t>(action.front() - '0') < liquid_swatches.size()) {
        commit_liquid(renderer, state, *grid, static_cast<uint32_t>(action.front() - '0'));
    }
}

void sync_liquid_picker(ClientRenderer& renderer, Rml::ElementDocument* doc, ClientApplicationState& state)
{
    auto& editor = state.area_tile_editor;
    auto& picker = state.workbench.color_picker;
    bool open = picker && picker->liquid;
    const bool restore = editor.liquid_mode && !editor.liquid_tiles.empty() && editor.preview_rows.empty();
    if (!open && !editor.liquid_preview && !restore) { return; }
    const auto grid = liquid_grid(state);
    if (restore && grid) {
        if (grid->area == editor.palette.area && pick_liquid_tiles(renderer, *grid, editor.liquid_hit) == editor.liquid_tiles) {
            highlight_liquid_tiles(renderer, editor, *grid);
        } else {
            editor.liquid_tiles.clear();
            editor.feedback = "The selected lake changed.";
        }
    }
    if (open && (!grid || grid->area != picker->area || !editor.liquid_mode || editor.liquid_tiles.empty() || editor.liquid_tiles.back() >= grid->tiles.size() || !std::ranges::all_of(editor.liquid_tiles, [&](uint32_t i) { return grid->tiles[i].liquid == picker->liquid; }))) {
        close_area_color_picker(doc, state.workbench);
        open = false;
    }
    const bool apply = open && picker->apply_liquid;
    const auto word = open ? liquid_picker_word(*picker) : 0u;
    const auto preview = apply ? 0u : word;
    if (editor.liquid_preview != preview) {
        // Keep surface and light colors in sync without rebuilding the tiles.
        auto* viewer = renderer.browser_viewer_session();
        auto* scene = viewer ? viewer->scene() : nullptr;
        if (scene && editor.palette.area == active_workspace_area(state)) {
            render::viewer::preview_lava_light_tints(*scene, editor.liquid_tiles, preview);
            for (const auto index : editor.liquid_tiles) {
                if (index >= scene->area_tile_model_indices.size() || index >= scene->area_tiles.size()) { continue; }
                const auto* instance = scene->static_model_instance(scene->area_tile_model_indices[index]);
                if (!instance) { continue; }
                for (const auto handle : instance->material_override_handles) {
                    auto* entry = scene->material_overrides.get(handle);
                    if (entry && entry->material.liquid) {
                        entry->material.liquid = preview ? preview : scene->area_tiles[index].liquid;
                    }
                }
            }
        }
        editor.liquid_preview = preview;
    }
    if (apply) {
        close_area_color_picker(doc, state.workbench);
        commit_liquid(renderer, state, *grid, word);
    }
}

bool handle_area_tile_pointer_down(
    ClientRenderer& renderer,
    SystemInterface_SDL& system_interface,
    Rml::ElementDocument* doc,
    ClientApplicationState& state,
    Rml::Vector2f point,
    const WorkspaceViewerViewportRequest& viewport,
    uint8_t pointer_button)
{
    if (state.area_workspace_surface != AreaWorkspaceSurface::tiles
        || viewport.kind != WorkspaceViewerViewportKind::area) {
        return false;
    }

    if (state.area_tile_editor.liquid_mode) {
        if (pointer_button == SDL_BUTTON_LEFT) {
            select_liquid_tiles(renderer, state, point, viewport);
            sync_area_tile_palette_window(doc, state, true);
        }
        return pointer_button == SDL_BUTTON_LEFT;
    }
    const auto input = nw::toolset::AreaTilePointerInput{
        .button = area_tile_pointer_button(pointer_button),
        .modifier = area_tile_pointer_modifier(SDL_GetModState()),
        .secondary_paint_available
        = selected_area_tile_brush(state, SDL_BUTTON_RIGHT).has_value(),
    };
    const auto result
        = nw::toolset::resolve_area_tile_pointer_input(input);
    switch (result.action) {
    case nw::toolset::AreaTilePointerAction::select:
        (void)select_area_tiles(renderer, state, point, viewport);
        sync_area_tile_palette_window(doc, state, true);
        system_interface.SetMouseCursor("arrow");
        break;
    case nw::toolset::AreaTilePointerAction::cycle_variation:
        (void)cycle_area_tile_at_point(renderer, state, point, viewport);
        sync_area_tile_palette_window(doc, state, true);
        system_interface.SetMouseCursor("arrow");
        break;
    case nw::toolset::AreaTilePointerAction::paint: {
        if (state.area_tile_editor.selection.active()) {
            clear_area_tile_selection(renderer, state);
        }
        const bool began = begin_area_tile_stroke(
            renderer, state, point, viewport, pointer_button);
        system_interface.SetMouseCursor(
            began ? "cross" : "unavailable");
        break;
    }
    case nw::toolset::AreaTilePointerAction::none:
        break;
    }
    return result.consumed;
}

void cancel_area_tile_stroke(ClientRenderer& renderer, ClientApplicationState& state)
{
    if (state.backend.server_workspace()) {
        state.browser_tile_preview.reset();
        if (state.area_tile_editor.stroke.active) {
            state.area_tile_editor.stroke = {};
            state.browser_tile_selection.reset();
            (void)SDL_CaptureMouse(false);
        }
        state.area_tile_editor.preview_rows.clear();
        state.area_tile_editor.cursor_target_index = UINT32_MAX;
        state.area_tile_editor.cursor_crosser_edge.reset();
        state.area_tile_editor.cursor_update_pending = false;
        (void)renderer.update_viewer_area_tile_preview(AreaTileGridSource{}, {}, false, false);
        if (auto* viewer = renderer.browser_viewer_session()) { viewer->clear_transient_debug_geometry(); }
        return;
    }
    nw::toolset::cancel_area_tile_stroke(renderer, state.area_tile_editor, active_workspace_area(state));
}

bool cancel_area_tile_action(ClientRenderer& renderer, ClientApplicationState& state)
{
    auto& editor = state.area_tile_editor;
    if (editor.liquid_mode) {
        if (editor.liquid_tiles.empty()) { editor.liquid_mode = false; }
        clear_area_tile_selection(renderer, state);
        editor.feedback.clear();
        return true;
    }
    if (state.backend.server_workspace() && (state.area_tile_editor.stroke.active || state.browser_tile_preview)) {
        cancel_area_tile_stroke(renderer, state);
        return true;
    }
    return nw::toolset::cancel_area_tile_action(renderer, state.area_tile_editor, active_workspace_area(state));
}

bool open_area_tile_editor(ClientRenderer& renderer, ClientApplicationState& state)
{
    if (state.backend.server_workspace()) {
        state.area_tile_editor = {};
        const auto source = received_area_tile_grid(state);
        if (!source || source->tiles.empty()) {
            append_output(state, "warn", "Wait for the displayed area tiles to finish loading");
            return false;
        }
        cancel_area_object_placement(renderer, state);
        cancel_area_object_drag(renderer, state);
        if (auto* viewer = renderer.browser_viewer_session()) { (void)viewer->clear_area_object_selection(); }
        if (!nw::toolset::rebuild_area_tile_palette(state.area_tile_editor, *source)) {
            append_output(state, "error", state.area_tile_editor.palette.diagnostic);
        }
        state.area_workspace_surface = AreaWorkspaceSurface::tiles;
        return true;
    }
    const nw::ObjectHandle area_handle = active_workspace_area(state);
    const auto* area = nw::kernel::objects().get<nw::Area>(area_handle);
    if (!area || area->tiles.empty()) {
        append_output(state, "warn", "The displayed area has no editable tiles");
        return false;
    }

    cancel_area_object_placement(renderer, state);
    cancel_area_object_drag(renderer, state);
    (void)renderer.clear_viewer_area_object_selection();
    auto& editor = state.area_tile_editor;
    if (!nw::toolset::reset_area_tile_editor(editor, area_handle)) {
        append_output(state, "error", editor.palette.diagnostic);
    }
    state.area_workspace_surface = AreaWorkspaceSurface::tiles;
    return true;
}

void close_area_tile_editor(ClientRenderer& renderer, ClientApplicationState& state)
{
    cancel_area_tile_stroke(renderer, state);
    state.area_tile_editor = {};
    (void)renderer.clear_viewer_area_object_selection();
}

bool set_area_workspace_surface(ClientRenderer& renderer,
    ClientApplicationState& state,
    AreaWorkspaceSurface surface)
{
    if (state.area_workspace_surface == surface) {
        return true;
    }
    if (surface == AreaWorkspaceSurface::tiles) {
        return open_area_tile_editor(renderer, state);
    }

    if (state.area_workspace_surface == AreaWorkspaceSurface::tiles) {
        close_area_tile_editor(renderer, state);
    } else {
        cancel_area_object_placement(renderer, state);
        cancel_area_object_drag(renderer, state);
        (void)renderer.clear_viewer_area_object_selection();
    }
    state.area_workspace_surface = surface;
    state.smalls.clear_active_object();
    state.workbench.active_object_tab_id.clear();
    clear_active_object_details(state);
    return true;
}

bool update_area_tile_cursor(ClientRenderer& renderer, ClientApplicationState& state,
    Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport)
{
    if (state.area_workspace_surface != AreaWorkspaceSurface::tiles
        || viewport.kind != WorkspaceViewerViewportKind::area) { return false; }
    if (state.area_tile_editor.liquid_mode) { return true; }
    if (state.backend.server_workspace()) {
        try {
            auto& editor = state.area_tile_editor;
            auto& stroke = editor.stroke;
            auto* viewer = renderer.browser_viewer_session();
            auto* views = state.backend.server_views();
            const auto grid = received_area_tile_grid(state);
            if (!stroke.active) {
                if (state.browser_tile_preview || editor.selection.active()) { return true; }
                if (!viewer || !grid || !grid->tileset) { return false; }
                const auto& rect = viewport.rect;
                const auto ray = viewer->viewport_ray(point.x, point.y, {rect.x, rect.y, rect.width, rect.height});
                const auto pick = ray ? pick_area_tile_cell(*grid, {ray->origin, ray->direction}) : AreaTileCellPick{};
                const auto clear_hover = [&]() {
                    editor.cursor_target_index = UINT32_MAX;
                    editor.cursor_crosser_edge.reset();
                    editor.preview_rows.clear();
                    (void)renderer.update_viewer_area_tile_preview(AreaTileGridSource{}, {}, false, false);
                };
                if (pick.status != AreaTileCellPickStatus::hit) {
                    clear_hover();
                    return true;
                }
                const auto modifier = area_tile_pointer_modifier(SDL_GetModState());
                if (modifier == AreaTilePointerModifier::select) {
                    if (editor.cursor_target_index == pick.tile_index && !editor.preview_rows.empty()) { return true; }
                    AreaTileSelection hovered;
                    const auto built = build_area_tile_selection(*grid, pick.tile_index, hovered);
                    if (!built.ok()) {
                        editor.feedback = built.diagnostic;
                        clear_hover();
                        return true;
                    }
                    editor.preview_rows.clear();
                    editor.preview_rows.reserve(hovered.tile_indices.size());
                    for (const auto index : hovered.tile_indices) {
                        const auto& tile = grid->tiles[index];
                        editor.preview_rows.push_back({index, tile.id, tile.height, tile.orientation});
                    }
                    (void)renderer.update_viewer_area_tile_preview(*grid, editor.preview_rows, true, false, hovered.source_tile_index);
                    editor.cursor_target_index = pick.tile_index;
                    editor.cursor_crosser_edge.reset();
                    return true;
                }
                const auto brush = selected_area_tile_brush(editor, AreaTilePointerButton::primary);
                if (!brush) {
                    clear_hover();
                    return true;
                }
                if (area_tile_height_brush(*brush)) {
                    const uint32_t corner = pick_area_tile_corner(*grid, pick);
                    if (corner == UINT32_MAX) {
                        editor.feedback = "Terrain height target is unavailable";
                        clear_hover();
                        return true;
                    }
                    if (editor.cursor_target_index == corner && !editor.preview_rows.empty()) { return true; }
                    editor.cursor_target_index = corner;
                    editor.cursor_crosser_edge.reset();
                    const auto cells = resolve_area_tile_corner_cell(grid->width, grid->height, corner);
                    const std::array corners{corner};
                    AreaTileEditBatch edits;
                    const auto built = build_area_tile_height_brush_edits(*grid, corners,
                        brush->kind == AreaTileBrushKind::raise ? 1 : -1, editor.next_random_seed, edits);
                    editor.feedback = built.ok() ? std::string{} : built.diagnostic;
                    editor.preview_rows.clear();
                    if (built.ok()) {
                        for (const auto& row : edits.rows) {
                            editor.preview_rows.push_back({row.tile_index, row.after.id, row.after.height, row.after.orientation});
                        }
                    } else {
                        for (uint8_t i = 0; i < cells.count; ++i) {
                            editor.preview_rows.push_back({.tile_index = cells.tile_indices[i]});
                        }
                    }
                    (void)renderer.update_viewer_area_tile_preview(*grid, editor.preview_rows, built.ok(), false);
                    return true;
                }
                const bool crosser = brush->kind == AreaTileBrushKind::crosser;
                const AreaTileCrosserTarget target = crosser
                    ? pick_area_tile_crosser_target(*grid, pick)
                    : AreaTileCrosserTarget{.tile_index = pick.tile_index};
                if (crosser && (target.tile_index == UINT32_MAX || target.edge.axis == AreaTileEdgeAxis::invalid)) {
                    editor.feedback = "Crosser edge target is unavailable";
                    clear_hover();
                    return true;
                }
                if (editor.cursor_target_index == target.tile_index
                    && (!crosser || editor.cursor_crosser_edge == target.edge)
                    && !editor.preview_rows.empty()) { return true; }
                editor.cursor_target_index = target.tile_index;
                editor.cursor_crosser_edge = crosser ? std::optional{target.edge} : std::nullopt;
                const std::array cells{target.tile_index};
                const std::span<const AreaTileCrosserEdge> edges = editor.cursor_crosser_edge
                    ? std::span<const AreaTileCrosserEdge>{&*editor.cursor_crosser_edge, 1}
                    : std::span<const AreaTileCrosserEdge>{};
                AreaTileEditBatch edits;
                const auto built = brush->kind == AreaTileBrushKind::void_tile
                    ? build_area_tile_void_edits(*grid, cells, edits)
                    : build_area_tile_brush_edits(*grid, cells, *brush, editor.next_random_seed, edits, edges);
                editor.feedback = built.ok() ? std::string{} : built.diagnostic;
                editor.preview_rows.clear();
                if (built.ok()) {
                    for (const auto& row : edits.rows) {
                        editor.preview_rows.push_back({row.tile_index, row.after.id, row.after.height, row.after.orientation});
                    }
                    if (editor.preview_rows.empty()) {
                        const auto& tile = grid->tiles[target.tile_index];
                        editor.preview_rows.push_back({target.tile_index, tile.id, tile.height, tile.orientation});
                    }
                } else {
                    editor.preview_rows.push_back({.tile_index = target.tile_index});
                }
                const bool replace_tiles = built.ok()
                    && (brush->kind == AreaTileBrushKind::group || brush->kind == AreaTileBrushKind::void_tile);
                (void)renderer.update_viewer_area_tile_preview(*grid, editor.preview_rows, built.ok(), replace_tiles,
                    target.tile_index, edges);
                return true;
            }
            if (!viewer || !views || !grid || !state.browser_tile_selection
                || !browser_area_selection_current(state.backend.server_session(), *views, *viewer,
                    state.browser_area, state.browser_area_path, *state.browser_tile_selection)
                || stroke.resource_generation != kernel::resman().generation()
                || update_viewport_pointer_drag(stroke.pointer, {point.x, point.y}, viewport.rect) == ClientViewportPointerDragStatus::cancelled) {
                editor.feedback = "Tile stroke cancelled because its displayed area or viewport changed";
                cancel_area_tile_stroke(renderer, state);
                return true;
            }
            const auto& rect = viewport.rect;
            const auto ray = viewer->viewport_ray(point.x, point.y, {rect.x, rect.y, rect.width, rect.height});
            const auto pick = ray ? pick_area_tile_cell(*grid, {ray->origin, ray->direction}) : AreaTileCellPick{};
            if (pick.status != AreaTileCellPickStatus::hit) {
                stroke.has_last_target = false;
                return true;
            }
            if (stroke.brush.kind == AreaTileBrushKind::group && !stroke.tile_indices.empty()) { return true; }
            const bool height = stroke.brush.kind == AreaTileBrushKind::raise || stroke.brush.kind == AreaTileBrushKind::lower;
            const bool crosser = stroke.brush.kind == AreaTileBrushKind::crosser;
            const auto edge = crosser ? pick_area_tile_crosser_target(*grid, pick) : AreaTileCrosserTarget{};
            const auto target_index = height ? pick_area_tile_corner(*grid, pick) : crosser ? edge.tile_index
                                                                                            : pick.tile_index;
            if (target_index == UINT32_MAX || (crosser && edge.edge.axis == AreaTileEdgeAxis::invalid)) {
                stroke.has_last_target = false;
                return true;
            }
            const int32_t width = stroke.width + (height ? 1 : 0), grid_height = stroke.height + (height ? 1 : 0);
            const AreaTileCellCoord target{static_cast<int32_t>(target_index % width), static_cast<int32_t>(target_index / width)};
            auto& indices = height ? stroke.corner_indices : stroke.tile_indices;
            const auto line = append_area_tile_grid_line(width, grid_height, stroke.has_last_target ? stroke.last_target : target, target, stroke.visited, indices);
            const auto edges = crosser ? append_area_tile_crosser_stroke_edges(stroke, target, edge.edge) : AreaTileLineResult{.status = AreaTileLineStatus::success};
            if (line.status != AreaTileLineStatus::success || edges.status != AreaTileLineStatus::success) {
                editor.feedback = "Tile stroke target collection failed";
                cancel_area_tile_stroke(renderer, state);
                return true;
            }
            if (!crosser) {
                stroke.last_target = target;
                stroke.has_last_target = true;
            }
            if (!line.appended_count && !edges.appended_count) { return true; }
            AreaTileEditBatch edits;
            const auto built = fit_received_tile_stroke(*grid, editor, edits);
            editor.feedback = built.diagnostic;
            editor.preview_rows.clear();
            if (built.ok()) {
                for (const auto& row : edits.rows) {
                    editor.preview_rows.push_back({row.tile_index, row.after.id, row.after.height, row.after.orientation});
                }
            } else {
                std::vector<uint32_t> blocked = stroke.tile_indices;
                std::ranges::sort(blocked);
                blocked.erase(std::unique(blocked.begin(), blocked.end()), blocked.end());
                for (const auto index : blocked) {
                    editor.preview_rows.push_back({.tile_index = index});
                }
            }
            const std::optional<uint32_t> anchor = !height && !stroke.tile_indices.empty()
                ? std::optional<uint32_t>{stroke.tile_indices.back()}
                : std::nullopt;
            if (!renderer.update_viewer_area_tile_preview(*grid, editor.preview_rows, built.ok(), built.ok(), anchor, stroke.crosser_edges) && built.ok()) {
                editor.feedback = "Tile model preview is unavailable";
            }
            return true;

        } catch (const std::exception& ex) {
            cancel_area_tile_stroke(renderer, state);
            state.area_tile_editor.feedback = std::string("Tile gesture failed: ") + ex.what();
            append_output(state, "error", state.area_tile_editor.feedback);
            return false;
        }
    }
    return nw::toolset::update_area_tile_cursor(renderer, state.area_tile_editor,
        active_workspace_area(state), point, viewport.rect,
        area_tile_pointer_modifier(SDL_GetModState()), state.shell);
}

void flush_area_tile_cursor_update(ClientRenderer& renderer,
    SDL_Window* window,
    Rml::Context* context,
    Rml::ElementDocument* doc,
    ClientApplicationState& state,
    int frame_width,
    int frame_height)
{
    auto& editor = state.area_tile_editor;
    const bool server_tiles = state.backend.server_workspace()
        && state.area_workspace_surface == AreaWorkspaceSurface::tiles
        && !state.browser_tile_preview;
    if (!area_tile_editor_action_allowed(state) && !server_tiles) {
        return;
    }
    if (state.backend.server_workspace() && !editor.cursor_update_pending) { return; }
    const auto modifier = area_tile_pointer_modifier(SDL_GetModState());
    if (!state.backend.server_workspace() && !nw::toolset::prepare_area_tile_cursor_update(renderer, editor, active_workspace_area(state), modifier)) { return; }
    const Rml::Vector2f point = editor.pending_cursor_point;
    editor.cursor_update_pending = false;
    const auto viewport = active_workspace_viewer_viewport_request(
        doc, state, frame_width, frame_height);
    auto* top_hit = context ? context->GetElementAtPoint(point) : nullptr;
    if (modifier != nw::toolset::AreaTilePointerModifier::blocked
        && SDL_GetMouseFocus() == window
        && viewport
        && viewport->kind == WorkspaceViewerViewportKind::area
        && point_within_viewport(viewport->rect, point)
        && !viewport_mouse_hit_blocked(doc, top_hit, point, state)) {
        (void)update_area_tile_cursor(renderer, state, point, *viewport);
        return;
    }
    if (state.backend.server_workspace()) {
        if (!editor.stroke.active && !state.browser_tile_preview && !editor.selection.active()) {
            editor.cursor_target_index = UINT32_MAX;
            editor.cursor_crosser_edge.reset();
            editor.preview_rows.clear();
            (void)renderer.update_viewer_area_tile_preview(AreaTileGridSource{}, {}, false, false);
        }
        return;
    }
    nw::toolset::clear_area_tile_cursor_target(renderer, editor, active_workspace_area(state), modifier);
}

bool begin_area_tile_stroke(ClientRenderer& renderer, ClientApplicationState& state,
    Rml::Vector2f point, const WorkspaceViewerViewportRequest& viewport, uint8_t pointer_button)
{
    auto& editor = state.area_tile_editor;
    editor.cursor_update_pending = false;
    const auto brush = nw::toolset::selected_area_tile_brush(editor, area_tile_pointer_button(pointer_button));
    if (!brush) {
        editor.feedback = "Choose a terrain action";
        append_output(state, "warn", editor.feedback);
        return false;
    }
    if (state.backend.server_workspace()) {
        try {
            auto* authoring = state.backend.server_authoring();
            auto* views = state.backend.server_views();
            auto* viewer = renderer.browser_viewer_session();
            const auto grid = received_area_tile_grid(state);
            if (!authoring || !views || !viewer || !grid || !grid->tileset || editor.stroke.active
                || authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit
                || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit
                || authoring->variable_edit || authoring->spatial_edit || state.area_object_drag.active
                || state.area_object_drag.awaiting_authority || state.browser_tile_preview) {
                editor.feedback = "Terrain gesture is unavailable or another edit is pending";
                append_output(state, "warn", editor.feedback);
                return false;
            }
            auto lease = capture_browser_area_selection(state.backend.server_session(), *views, *viewer,
                state.browser_area, state.browser_area_path, grid->area);
            if (!lease) {
                editor.feedback = "Displayed tile grid is stale";
                return false;
            }
            const bool height = brush->kind == AreaTileBrushKind::raise || brush->kind == AreaTileBrushKind::lower;
            const bool crosser = brush->kind == AreaTileBrushKind::crosser;
            editor.stroke = {.area = grid->area, .tileset = Resref{grid->tileset_name}, .brush = *brush, .resource_generation = kernel::resman().generation(), .width = grid->width, .height = grid->height, .visited = std::vector<uint8_t>(size_t(grid->width + (height ? 1 : 0)) * size_t(grid->height + (height ? 1 : 0))), .visited_crosser_edges = crosser ? std::vector<uint8_t>(size_t(grid->width) * size_t(grid->height + 1) + size_t(grid->width + 1) * size_t(grid->height)) : std::vector<uint8_t>{}, .pointer = {viewport.rect, {point.x, point.y}}, .pointer_button = pointer_button, .active = true};
            state.browser_tile_selection = std::move(lease);
            (void)SDL_CaptureMouse(true);
            (void)update_area_tile_cursor(renderer, state, point, viewport);
            if (editor.stroke.active && editor.stroke.tile_indices.empty() && editor.stroke.corner_indices.empty()) {
                cancel_area_tile_stroke(renderer, state);
            }
            return editor.stroke.active;

        } catch (const std::exception& ex) {
            cancel_area_tile_stroke(renderer, state);
            state.area_tile_editor.feedback = std::string("Tile gesture failed: ") + ex.what();
            append_output(state, "error", state.area_tile_editor.feedback);
            return false;
        }
    }
    if (area_tile_editor_action_allowed(state)
        && !synchronize_area_viewport_structure(renderer, state, true)) { return true; }
    return nw::toolset::begin_area_tile_stroke(renderer, editor,
        active_workspace_area(state), point, viewport.rect, pointer_button, *brush,
        area_tile_pointer_modifier(SDL_GetModState()), area_tile_editor_action_allowed(state), state.shell);
}

void commit_area_tile_stroke(ClientRenderer& renderer, ClientApplicationState& state)
{
    if (!state.area_tile_editor.stroke.active) { return; }
    if (state.backend.server_workspace()) {
        try {
            auto& editor = state.area_tile_editor;
            auto* viewer = renderer.browser_viewer_session();
            auto* views = state.backend.server_views();
            const auto grid = received_area_tile_grid(state);
            if (!viewer || !views || !grid || !state.browser_tile_selection
                || !browser_area_selection_current(state.backend.server_session(), *views, *viewer,
                    state.browser_area, state.browser_area_path, *state.browser_tile_selection)) {
                editor.feedback = "Tile stroke cancelled because its displayed area changed";
                cancel_area_tile_stroke(renderer, state);
                return;
            }
            AreaTileEditBatch edits;
            const auto built = fit_received_tile_stroke(*grid, editor, edits);
            auto lease = *state.browser_tile_selection;
            ++editor.next_random_seed;
            if (!built.ok()) {
                cancel_area_tile_stroke(renderer, state);
                editor.feedback = built.diagnostic;
                append_output(state, "warn", editor.feedback);
                return;
            }
            const auto publication = lease.scene_generation;
            const bool destructive = editor.stroke.brush.kind == AreaTileBrushKind::eraser
                || editor.stroke.brush.kind == AreaTileBrushKind::void_tile;
            if (!queue_received_tile_edits(state, edits, std::move(lease),
                    destructive ? std::span<const uint32_t>{editor.stroke.tile_indices} : std::span<const uint32_t>{})) {
                cancel_area_tile_stroke(renderer, state);
                return;
            }
            editor.stroke = {};
            editor.cursor_update_pending = false;
            (void)SDL_CaptureMouse(false);
            state.browser_tile_preview = BrowserTilePreview{publication, kernel::resman().generation()};
            return;

        } catch (const std::exception& ex) {
            cancel_area_tile_stroke(renderer, state);
            state.area_tile_editor.feedback = std::string("Tile gesture failed: ") + ex.what();
            append_output(state, "error", state.area_tile_editor.feedback);
            return;
        }
    }
    nw::toolset::commit_area_tile_stroke(renderer, state.area_tile_editor,
        active_workspace_area(state), area_tile_editor_action_allowed(state),
        state.stale_area_viewport == state.area_tile_editor.stroke.area, state.backend,
        command_context(state, nw::toolset::CommandSource::renderer), state.shell);
}

nw::toolset::ProjectResourceDragContext project_resource_drag_context(const ClientApplicationState& state)
{
    ProjectResourceDragContext result{
        .active_tab_id = state.workspace.active_tab_id(),
        .details_object = state.workbench.object_details.object,
        .inventory_object = state.workbench.inventory_view.creature_inventory.object,
        .surface = state.workbench.object_workbench_surface,
        .object_matches_tab = active_object_matches_tab(state),
        .inventory_matches_tab = active_creature_inventory_matches_tab(state),
    };
    if (const auto* views = state.backend.server_views()) {
        if (result.surface == ObjectWorkbenchSurface::inventory) {
            const auto& inv = state.workbench.inventory_view;
            result.publication = inv.presentation_generation;
            result.publication_generation = state.backend.server_session().generation;
            result.external_current = state.workspace.read_only && inv.creature_inventory.read_only
                && inv.creature_inventory.status == InventoryViewStatus::ready
                && inv.creature_inventory.selected_page == inv.creature_inventory_page
                && inv.presentation_generation != 0;
            result.inventory_pages = inv.creature_inventory.page_count;
            result.inventory_rows = inv.creature_inventory.row_count;
            result.inventory_columns = inv.creature_inventory.column_count;
        } else {
            const auto& lists = state.browser_workbench.lists;
            result.publication = lists.publication;
            result.publication_generation = lists.host_generation;
            result.external_current = current_browser_list_edits(state.backend.server_session(), *views,
                ui_v1_host(), state.workbench, state.workspace, lists, lists.publication);
        }
    }
    return result;
}

bool arm_project_blueprint_drag(ClientApplicationState& state, const nw::Resource& resource,
    const std::filesystem::path& source_path, Rml::Vector2f point)
{
    if (state.backend.read_only()) {
        const auto current = project_resource_drag_context(state);
        if (current.surface == ObjectWorkbenchSurface::sounds
            || current.surface == ObjectWorkbenchSurface::inventory
            || current.surface == ObjectWorkbenchSurface::store_inventory) {
            if (!current.external_current || !current.publication || !current.publication_generation) { return false; }
            return nw::toolset::arm_project_blueprint_drag(state.project_blueprint_drag, current, resource, {}, point);
        }

        BrowserRecordEdit edit;
        std::string error;
        if (!prepare_browser_list_resources(state.browser_workbench.lists, state.browser_bindings.lists,
                ui_v1_host(), state.workbench, state.workspace, state.backend, {&resource, 1}, edit, error)) { return false; }
        state.project_blueprint_drag = {
            .resource = resource,
            .owner = state.browser_workbench.lists.object,
            .drag_start = point,
            .tab_id = state.workspace.active_tab_id(),
            .kind = ProjectBlueprintDragKind::encounter_spawn,
            .phase = ProjectBlueprintDragPhase::armed,
            .remote_records = std::move(edit),
        };
        return true;
    }
    return nw::toolset::arm_project_blueprint_drag(state.project_blueprint_drag,
        project_resource_drag_context(state), resource, source_path, point);
}

bool project_blueprint_drag_context_matches(const ClientApplicationState& state)
{
    return nw::toolset::project_blueprint_drag_context_matches(state.project_blueprint_drag,
        project_resource_drag_context(state));
}

void cancel_project_blueprint_drag(Rml::ElementDocument* doc, ClientApplicationState& state)
{
    nw::toolset::cancel_project_blueprint_drag(doc, state.project_blueprint_drag);
}

bool update_project_blueprint_drag(Rml::Context* context, Rml::ElementDocument* doc,
    ClientApplicationState& state, Rml::Vector2f point)
{
    return nw::toolset::update_project_blueprint_drag(context, doc, state.project_blueprint_drag,
        project_resource_drag_context(state), point, state.workbench.inventory_view.creature_inventory_page,
        state.browser.pressed_recent_index, state.shell);
}

void commit_project_blueprint_drag(Rml::ElementDocument* doc, ClientApplicationState& state)
{
    if (!state.project_blueprint_drag.active()) { return; }
    if (state.project_blueprint_drag.resource_publication) {
        const auto& drag = state.project_blueprint_drag;
        if (drag.phase == ProjectBlueprintDragPhase::target_valid
            && project_blueprint_drag_context_matches(state)) {
            if (drag.target.kind == ProjectBlueprintDropTargetKind::sound_resources) {
                auto result = state.backend.execute_command("toolset.sound.resources.add", {drag.resource.resref.view()},
                    command_context(state, CommandSource::renderer));
                append_command_results(state.shell, {&result, 1});
            } else if (drag.kind == ProjectBlueprintDragKind::item) {
                auto* authoring = state.backend.server_authoring();
                const bool idle = authoring && !authoring->pending && authoring->outgoing.empty()
                    && !authoring->integer_edit && !authoring->string_edit && !authoring->variable_edit
                    && !authoring->spatial_edit && !authoring->member_edit && !authoring->tile_edit
                    && !authoring->placement_edit && !authoring->array_edit && !authoring->record_edit
                    && (authoring->phase == BrowserAuthoringPhase::ready || authoring->phase == BrowserAuthoringPhase::disabled);
                if (!idle) {
                    append_output(state, "warn", "Wait for the current edit before placing an item");
                } else if (drag.target.kind == ProjectBlueprintDropTargetKind::store_inventory
                    && drag.target.category >= 0 && drag.target.category < 5) {
                    const auto coll = static_cast<server::WorkspaceCollection>(
                        static_cast<size_t>(server::WorkspaceCollection::store_armor) + static_cast<size_t>(drag.target.category));
                    authoring->placement_edit = BrowserPlacementEdit{drag.resource_publication, 0, {}, {}, {},
                        {{drag.owner, coll, UINT16_MAX, UINT16_MAX, inventory_slot_grid, false, std::string{drag.resource.resref.view()}}}, true};
                } else if (drag.target.kind == ProjectBlueprintDropTargetKind::equipment
                    && static_cast<uint32_t>(drag.target.slot) < 18) {
                    authoring->placement_edit = BrowserPlacementEdit{drag.resource_publication, 0, {}, {}, {},
                        {{drag.owner, server::WorkspaceCollection::equipment, 0, 0,
                            static_cast<uint8_t>(drag.target.slot), false, std::string{drag.resource.resref.view()}}},
                        false};
                } else if (drag.target.kind == ProjectBlueprintDropTargetKind::inventory) {
                    const InventorySlot slot{drag.target.page, drag.target.row, drag.target.column};
                    std::array<std::pair<uint16_t, uint16_t>, 1> positions;
                    if (inventory_slots_to_xy(state.workbench.inventory_view.creature_inventory.row_count, {&slot, 1}, positions)) {
                        authoring->placement_edit = BrowserPlacementEdit{drag.resource_publication, 0, {}, {}, {},
                            {{drag.owner, server::WorkspaceCollection::inventory,
                                positions[0].first, positions[0].second, inventory_slot_grid, false, std::string{drag.resource.resref.view()}}},
                            false};
                    }
                }
            }
        }
        cancel_project_blueprint_drag(doc, state);
        return;
    }
    if (state.project_blueprint_drag.remote_records) {
        const auto& drag = state.project_blueprint_drag;
        std::string error;
        const bool target = drag.phase == ProjectBlueprintDragPhase::target_valid
            && drag.target.kind == ProjectBlueprintDropTargetKind::encounter_spawns
            && project_blueprint_drag_context_matches(state);
        if (target) {
            submit_browser_list_resources(std::move(*state.project_blueprint_drag.remote_records), state.browser_workbench.lists,
                state.browser_bindings.lists, ui_v1_host(), state.workbench, state.workspace, state.backend, error);
        }
        cancel_project_blueprint_drag(doc, state);
        if (!error.empty()) {
            append_output(state, "error", error);
        }
        return;
    }
    nw::toolset::commit_project_blueprint_drag(doc, state.project_blueprint_drag,
        state.backend, command_context(state, nw::toolset::CommandSource::renderer), state.shell);
}

} // namespace nw::toolset::client_application_detail
