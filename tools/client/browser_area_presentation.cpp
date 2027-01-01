#include "browser_area_presentation.hpp"
#include "browser_authoring.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/assets.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace nw::toolset {
namespace {
void require(bool condition, const std::string& error)
{
    require_with_context(condition, error);
}
std::vector<render::viewer::AreaTileRefreshRow> prepare_tile_refresh_rows(
    const server::ViewArea& installed, const server::ViewArea& retained,
    std::span<const server::AreaTileDeltaRow> changed_tiles,
    const NwnTileAssets& assets, const Tileset& tileset)
{
    require(assets.phase == NwnTileAssetPhase::ready && assets.areas.size() == 1
            && assets.tilesets.size() == 1 && assets.tilesets[0] == installed.tileset
            && assets.areas[0].models.size() == changed_tiles.size()
            && assets.areas[0].tile_height == tileset.tile_height,
        "Tile asset job does not match the update");
    std::vector<render::viewer::AreaTileRefreshRow> rows;
    rows.reserve(changed_tiles.size());
    for (size_t i = 0; i < changed_tiles.size(); ++i) {
        const auto& changed = changed_tiles[i];
        require(retained.tiles[changed.index] == installed.tiles[changed.index], "Retained tile differs from installed baseline");
        const auto model = assets.areas[0].models[i];
        if (area_tile_is_void(changed.tile)) {
            require(model == NwnTileAssets::absent, "Void tile has an acquired model");
        } else {
            require(changed.tile.id >= 0 && static_cast<size_t>(changed.tile.id) < tileset.tiles.size(), "Tile is outside the acquired SET");
            const auto& name = tileset.tiles[static_cast<size_t>(changed.tile.id)].model;
            require(name.empty() ? model == NwnTileAssets::absent
                                 : model < assets.model_names.size() && assets.model_names[model] == Resref{name}.view(),
                "Tile acquired model differs from the SET");
        }
        rows.push_back({changed.index, changed.tile});
    }
    return rows;
}
const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}
bool installed(const BrowserView* row)
{
    return row && (row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live);
}
void clear(render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output)
{
    if (output.area.type == ObjectType::area) { viewer.clear(); }
    output = {};
}
void clear_inspections(BrowserAreaPresentation& output)
{
    std::vector<ObjectDetailsSnapshot>{}.swap(output.details);
    std::vector<CreatureClassPresentationSnapshot>{}.swap(output.classes);
    output.inspection_request = 0;
}
bool current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& output)
{
    if (session.phase != BrowserPhase::ready || session.dependencies.world != output.context.world
        || views.world != output.context.world || session.generation != output.catalog_generation
        || views.generation != output.catalog_generation || session.directory != output.session_directory
        || kernel::services().generation() != output.service_generation) { return false; }
    if (output.area.type == ObjectType::area) {
        return viewer.scene() && viewer.scene()->external_object_identities
            && viewer.scene_generation() == output.scene_generation;
    }
    const auto* row = find(views, output.area_request);
    const auto* snapshot = browser_object(views, output.area_request);
    return installed(row) && snapshot && !output.scene_generation
        && snapshot->context == output.context && snapshot->object == output.area;
}
const BrowserView& ready(const BrowserSession& session, const BrowserViews& views,
    uint64_t request, server::ViewKind kind, uint64_t now)
{
    require(session.phase == BrowserPhase::ready && views.world == session.dependencies.world
            && views.generation == session.generation,
        "Presentation session is not current");
    const auto* row = find(views, request);
    require(row && row->kind == kind && row->phase == BrowserViewPhase::ready
            && now >= row->progress_ms && now - row->progress_ms < server::view_transfer_lease_ms,
        "Presentation view is not ready for installation");
    return *row;
}

const BrowserView* selection_area(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& output,
    std::string_view active_resource, ObjectHandle object)
{
    const auto* row = find(views, output.area_request);
    if (!current(session, views, viewer, output) || !row
        || row->phase != BrowserViewPhase::live || row->accepted.key.context != output.context
        || !row->resource || row->resource > session.catalog.size()) { return nullptr; }
    const auto& resource = session.catalog[row->resource - 1];
    if (resource.id != row->resource || resource.path != active_resource) { return nullptr; }
    if (row->kind == server::ViewKind::object) { return object == output.area ? row : nullptr; }
    if (row->kind != server::ViewKind::area || viewer.loaded_source() != active_resource) { return nullptr; }
    const auto* snapshot = std::get_if<server::AreaViewSnapshot>(&row->snapshot);
    if (!snapshot || snapshot->context != output.context || snapshot->view.area != output.area
        || (object != output.area
            && std::ranges::find(snapshot->view.objects, object, &server::ViewObject::object) == snapshot->view.objects.end())) { return nullptr; }
    return row;
}
} // namespace

bool compare_browser_area_views(std::span<const server::AreaViewSnapshot> previous,
    std::span<const server::AreaViewSnapshot> replacement,
    std::span<BrowserAreaChanges> output, std::string& error)
{
    error.clear();
    try {
        require(previous.size() == replacement.size() && previous.size() == output.size()
                && previous.size() <= server::view_batch_limit,
            "Area comparison batch capacity is invalid");
        require(server::validate_area_views(previous, error), error);
        require(server::validate_area_views(replacement, error), error);
        std::array<BrowserAreaChanges, server::view_batch_limit> staged;
        const auto equal_range = [](const auto& a, server::ViewRange ar, const auto& b, server::ViewRange br) {
            return ar.count == br.count && std::ranges::equal(std::span{a}.subspan(ar.first, ar.count), std::span{b}.subspan(br.first, br.count));
        };
        const auto visual_fields = [](const server::ViewObject& row) {
            return std::tie(row.appearance, row.body_variant, row.ground_rotation,
                row.base_plt_color_mask, row.base_plt_colors, row.hold_animation);
        };
        for (size_t batch = 0; batch < previous.size(); ++batch) {
            const auto& before = previous[batch];
            const auto& after = replacement[batch];
            ERRARE("[client/area-comparison] batch={} area={} sequence={}->{}", batch,
                before.view.area.to_ull(), before.context.sequence, after.context.sequence);
            require(before.context.world == after.context.world && before.view.area == after.view.area
                    && before.context.sequence <= after.context.sequence,
                "Area comparison belongs to a different world/area or older sequence");
            const auto& a = before.view;
            const auto& b = after.view;
            auto& changes = staged[batch];
            changes.structural = a.width != b.width || a.height != b.height || a.flags != b.flags
                || render::viewer::with_area_frame_inputs(a.weather, b.weather) != b.weather
                || a.weather_track != b.weather_track
                || a.tileset != b.tileset || a.tiles != b.tiles
                || a.objects.size() != b.objects.size();
            if (!changes.structural) {
                for (size_t i = 0; i < a.objects.size(); ++i) {
                    if (a.objects[i].object != b.objects[i].object) {
                        changes.structural = true;
                        break;
                    }
                }
            }
            if (changes.structural) { continue; }
            size_t ai = 0, bi = 0;
            for (uint32_t i = 0; i < a.objects.size(); ++i) {
                const auto& old = a.objects[i];
                const auto& next = b.objects[i];
                BrowserAreaObjectChange change{i,
                    old.position != next.position || old.orientation != next.orientation || old.scale != next.scale,
                    visual_fields(old) != visual_fields(next)
                        || !equal_range(a.models, old.models, b.models, next.models)
                        || !equal_range(a.lights, old.lights, b.lights, next.lights)};
                // Toolset rows are validated in increasing object-index order.
                const bool has_a = ai < a.toolset.objects.size() && a.toolset.objects[ai].object == i;
                const bool has_b = bi < b.toolset.objects.size() && b.toolset.objects[bi].object == i;
                if (has_a != has_b) { change.visual = true; }
                if (has_a && has_b) {
                    const auto& x = a.toolset.objects[ai];
                    const auto& y = b.toolset.objects[bi];
                    const bool sound_a = x.sound != UINT32_MAX, sound_b = y.sound != UINT32_MAX;
                    change.visual |= x.highlight_height != y.highlight_height || x.visual_error != y.visual_error
                        || !equal_range(a.toolset.points, x.points, b.toolset.points, y.points)
                        || !equal_range(a.toolset.spawns, x.spawns, b.toolset.spawns, y.spawns)
                        || sound_a != sound_b
                        || (sound_a && sound_b && a.toolset.sounds[x.sound] != b.toolset.sounds[y.sound]);
                }
                ai += has_a;
                bi += has_b;
                if (change.spatial || change.visual) { changes.objects.push_back(change); }
            }
        }
        std::move(staged.begin(), staged.begin() + output.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

ObjectHandle browser_selected_object(const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation)
{
    const auto selected = presentation.area.type == ObjectType::area ? viewer.active_object() : ObjectHandle{};
    return selected == ObjectHandle{} ? presentation.area : selected;
}

std::optional<BrowserAreaSelection> capture_browser_area_selection(
    const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, std::string_view active_resource, ObjectHandle object)
{
    const auto* row = selection_area(session, views, viewer, presentation, active_resource, object);
    if (!row) { return std::nullopt; }
    return BrowserAreaSelection{presentation.context, presentation.area_request, presentation.catalog_generation,
        presentation.service_generation, presentation.scene_generation, row->resource, object, presentation.session_directory};
}

bool browser_area_selection_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, const BrowserAreaSelection& selection)
{
    const auto* row = selection_area(session, views, viewer, presentation, active_resource, selection.object);
    return row && selection.area_request == presentation.area_request && selection.context == presentation.context
        && selection.catalog_generation == presentation.catalog_generation && selection.service_generation == presentation.service_generation
        && selection.scene_generation == presentation.scene_generation && selection.session_directory == presentation.session_directory
        && selection.resource == row->resource;
}

bool advance_browser_area_tile_edits(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, std::optional<BrowserAreaSelection>& selection,
    BrowserAuthoring& authoring, uint64_t now, std::string& error)
{
    error.clear();
    if (!authoring.tile_edit) {
        selection.reset();
        return true;
    }
    const auto* row = find(views, presentation.area_request);
    const auto* snapshot = row ? std::get_if<server::AreaViewSnapshot>(&row->snapshot) : nullptr;
    const auto& edit = *authoring.tile_edit;
    bool valid = authoring.phase != BrowserAuthoringPhase::failed
        && !edit.rows.empty() && edit.rows.size() <= server::tile_assignment_fields_limit
        && selection && selection->object == presentation.area
        && browser_area_selection_current(session, views, viewer, presentation, active_resource, *selection)
        && edit.publication == presentation.scene_generation && snapshot && snapshot->tile_generation
        && !snapshot->tile_fields.empty() && edit.grids.size() == 1;
    if (valid) {
        const auto& grid = edit.grids[0];
        valid = edit.removals.size() <= server::area_membership_delta_rows_limit
            && (edit.removals.empty() || row->accepted.membership_updates)
            && std::ranges::all_of(edit.removals, [&](const auto& target) {
                   return target.area == snapshot->view.area
                       && std::ranges::find(snapshot->view.objects, target.object, &server::ViewObject::object) != snapshot->view.objects.end();
               })
            && grid.owner == snapshot->view.area && grid.width == snapshot->view.width && grid.height == snapshot->view.height && grid.tileset.view() == snapshot->view.tileset && std::ranges::all_of(edit.rows, [&](const auto& field) {
                   if (field.target.owner != grid.owner || field.target.tile >= snapshot->view.tiles.size()
                       || !field.target.field || field.target.field > snapshot->tile_fields.size()) { return false; }
                   const auto domain = snapshot->tile_fields[field.target.field - 1].domain;
                   return field.expected >= domain.minimum && field.expected <= domain.maximum
                       && field.desired >= domain.minimum && field.desired <= domain.maximum;
               });
    }
    if (valid && (authoring.phase == BrowserAuthoringPhase::disabled || authoring.phase == BrowserAuthoringPhase::disconnected)) {
        if (!begin_browser_authoring(authoring, snapshot->context.world, snapshot->tile_generation, now, error)) {
            authoring.tile_edit.reset();
            selection.reset();
            return false;
        }
    }
    valid = valid && authoring.world == snapshot->context.world && authoring.generation == snapshot->tile_generation;
    const bool result = advance_browser_tile_edits(authoring, valid, now, error);
    if (!authoring.tile_edit) { selection.reset(); }
    return result;
}

std::optional<BrowserAreaSelection> rebind_browser_area_selection(
    const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, std::string_view active_resource,
    const BrowserAreaSelection& selection)
{
    if (selection.context.world != presentation.context.world
        || selection.catalog_generation != presentation.catalog_generation
        || selection.service_generation != presentation.service_generation
        || selection.session_directory != presentation.session_directory) { return std::nullopt; }
    auto current = capture_browser_area_selection(session, views, viewer, presentation, active_resource, selection.object);
    return current && current->resource == selection.resource ? current : std::nullopt;
}

std::optional<BrowserAreaSelection> take_browser_creation_selection(
    const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, std::string_view active_resource,
    const BrowserAuthoring& authoring, std::optional<BrowserCreationSelection>& pending)
{
    if (!pending) { return std::nullopt; }
    const auto matches_request = [&](const server::WorkspaceRequest& request) {
        const auto& expected = pending->request;
        return std::tie(request.store_token, request.stream, request.sequence, request.digest)
            == std::tie(expected.store_token, expected.stream, expected.sequence, expected.digest);
    };
    const auto& source = pending->source;
    if (!current(session, views, viewer, presentation) || viewer.active_object() != source.object
        || source.area_request != presentation.area_request || source.context.world != presentation.context.world
        || source.context.subscription != presentation.context.subscription
        || source.scene_generation != presentation.scene_generation || source.catalog_generation != presentation.catalog_generation
        || source.service_generation != presentation.service_generation || source.session_directory != presentation.session_directory
        || authoring.phase == BrowserAuthoringPhase::failed || authoring.phase == BrowserAuthoringPhase::disconnected
        || (authoring.pending ? !matches_request(authoring.pending_key)
                              : !authoring.outcome || !matches_request(authoring.outcome->request))) {
        pending.reset();
        return std::nullopt;
    }
    const auto* row = find(views, presentation.area_request);
    if (!row || row->resource != source.resource || source.resource > session.catalog.size()
        || !source.resource || session.catalog[source.resource - 1].path != active_resource) {
        pending.reset();
        return std::nullopt;
    }
    if (!authoring.outcome || !matches_request(authoring.outcome->request)) { return std::nullopt; }
    const auto& result = *authoring.outcome;
    if (result.outcome.status != server::WorkspaceOutcomeStatus::committed || !result.created
        || result.created->world != presentation.context.world || result.created->generation != presentation.catalog_generation
        || result.created->area != presentation.area || result.created->objects.empty()) {
        pending.reset();
        return std::nullopt;
    }
    // A complete update can arrive before its outcome, or vice versa. Selection
    // is allowed only after the ordinary view installation/acknowledgment path.
    std::optional<BrowserAreaSelection> primary;
    for (const auto object : result.created->objects) {
        auto installed = capture_browser_area_selection(session, views, viewer, presentation, active_resource, object);
        if (!installed) { return std::nullopt; }
        if (!primary) { primary = std::move(installed); }
    }
    pending.reset();
    return primary;
}

bool apply_browser_area_selection(BrowserAreaSelection& selection,
    const BrowserSession& session, BrowserViews& views, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, std::string_view active_resource, uint64_t now, std::string& error)
{
    const auto input = std::exchange(selection, {});
    ERRARE("[client/selection] world {} request {} subscription {} sequence {} resource {} object {} scene {}",
        input.context.world, input.area_request, input.context.subscription, input.context.sequence,
        input.resource, input.object.to_ull(), input.scene_generation);
    error.clear();
    bool handoff = false;
    try {
        require(browser_area_selection_current(session, views, viewer, presentation, active_resource, input),
            "Selection is stale or does not belong to the active server root");
        if (presentation.area.type == ObjectType::area) {
            if (input.object == presentation.area) {
                (void)viewer.clear_area_object_selection();
            } else {
                require(viewer.set_area_object_selection(input.object), "Area selection is unavailable in the installed scene");
            }
        }
        handoff = true;
        // The pointer picker may already have moved the highlight. Accepted
        // intents still invalidate the previous inspector's dependent batches.
        require(close_browser_inspection_presentation(views, presentation, now, error), error);
        require(close_browser_list_presentation(views, presentation, now, error), error);
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { clear(viewer, presentation); }
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_workbench_presentations(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, uint64_t manifest_request,
    std::span<const WorkbenchInformationBinding> bindings, ObjectWorkbenchSurface surface,
    std::span<const ObjectHandle> objects, LanguageID language,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/workbench] open world {} area request {} manifest {} resource '{}' owners {}",
        views.world, presentation.area_request, manifest_request, active_resource, objects.size());
    error.clear();
    try {
        require_with_context(objects.size() <= object_inspection_batch_limit, "Workbench information owner batch exceeds limit");
        std::vector<NamedInspectionSelection> selections(objects.size());
        if (!select_workbench_information(bindings, surface, objects, language, selections, error)) { return false; }
        for (const auto object : objects) {
            ERRARE("[client/workbench] area {} member {}", presentation.area.to_ull(), object.to_ull());
            require_with_context(selection_area(session, views, viewer, presentation, active_resource, object),
                "Workbench owner does not belong to the active server root");
        }
        return open_browser_presentations(session, views, presentation.area_request,
            manifest_request, selections, now, request, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

const ObjectInspection* browser_area_inspection(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, const ObjectInspectionSelection& selection)
{
    if (presentation.area.type != ObjectType::area || !valid_object_inspection_selection(selection)
        || !selection_area(session, views, viewer, presentation, active_resource, selection.object)) { return nullptr; }
    const auto* row = find(views, presentation.inspection_request);
    if (!installed(row) || row->kind != server::ViewKind::inspections || row->manifest_request
        || row->parent != presentation.area_request || row->requested_scope != presentation.area
        || row->accepted.key.context.sequence != presentation.context.sequence
        || row->accepted.key.context.world != presentation.context.world) { return nullptr; }
    const auto* snapshot = std::get_if<server::InspectionViewSnapshot>(&row->snapshot);
    if (!snapshot || snapshot->context != row->accepted.key.context || snapshot->scope != presentation.area
        || snapshot->generation || snapshot->views.size() != row->selections.size()
        || presentation.details.size() != row->selections.size()) { return nullptr; }
    const auto selected = std::ranges::find(row->selections, selection);
    if (selected == row->selections.end()) { return nullptr; }
    const auto index = static_cast<size_t>(selected - row->selections.begin());
    const auto& details = presentation.details[index];
    return snapshot->views[index].selection == selection && details.object == selection.object
            && details.status == ObjectDetailsStatus::ready
        ? &snapshot->views[index]
        : nullptr;
}

bool install_browser_area_spatial_presentation(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output, uint64_t now, std::string& error)
{
    ERRARE("[client/area] install spatial update request={} sequence={}", output.area_request, output.context.sequence);
    bool handoff = false;
    try {
        require(current(session, views, viewer, output) && output.scene_source, "Area update presentation is not current");
        const auto* row = find(views, output.area_request);
        require(row && row->kind == server::ViewKind::area && row->phase == BrowserViewPhase::live
                && row->accepted.spatial_updates && !row->cancelled
                && row->accepted.key.context == output.context,
            "Area update presentation differs from installed view");
        const auto index = static_cast<size_t>(row - views.rows.data());
        require(index < views.area_updates.size(), "Area update slot is invalid");
        const auto& update = views.area_updates[index];
        require(update.phase == BrowserViewPhase::ready && now >= update.progress_ms
                && now - update.progress_ms < server::view_transfer_lease_ms,
            "Area update is not ready");
        const auto* delta = std::get_if<server::AreaSpatialDelta>(&update.snapshot);
        const auto* installed = std::get_if<server::AreaViewSnapshot>(&row->snapshot);
        require(delta && installed && delta->context == update.key.context && installed->context == output.context,
            "Area update snapshot identity mismatch");
        require(server::validate_area_spatial_deltas({delta, 1}, {installed, 1}, error), error);
        auto& retained = *output.scene_source;
        require(retained.scene_generation == output.scene_generation
                && retained.resource_generation == kernel::resman().generation()
                && retained.world == views.world && retained.catalog_generation == views.generation
                && retained.service_generation == output.service_generation && retained.session_directory == session.directory
                && retained.resource == row->resource && retained.source.area == delta->area,
            "Area update retained scene source is stale");
        // Let the control pump make space before starting an irreversible scene
        // handoff. Receipt readiness remains leased while waiting.
        if (!views.outgoing.empty()) {
            error.clear();
            return false;
        }
        auto* scene = viewer.scene();
        if (scene->runtime_update_indices_dirty) { scene->rebuild_runtime_update_indices(); }
        std::array<ObjectSpatialState, server::area_spatial_delta_rows_limit> spatial{};
        std::array<size_t, server::area_spatial_delta_rows_limit> source_indices{};
        for (size_t i = 0; i < delta->objects.size(); ++i) {
            const auto& changed = delta->objects[i];
            const auto found = std::ranges::find(retained.source.objects, changed.object, &server::ViewObject::object);
            require(found != retained.source.objects.end()
                    && std::ranges::find(scene->area_objects, changed.object) != scene->area_objects.end(),
                "Area update owner is absent from retained scene");
            source_indices[i] = static_cast<size_t>(found - retained.source.objects.begin());
            spatial[i] = {.owner = changed.object, .area = delta->area.id, .position = changed.position, .orientation = changed.orientation, .scale = changed.scale};
            auto model = std::lower_bound(scene->area_object_model_indices.begin(), scene->area_object_model_indices.end(), changed.object,
                [](const auto& entry, ObjectHandle owner) { return entry.object < owner; });
            for (; model != scene->area_object_model_indices.end() && model->object == changed.object; ++model) {
                require(scene->static_model_instance(model->model_index), "Area update render instance is stale");
            }
            for (const auto& range : scene->debug_shape_object_ranges) {
                if (range.object != changed.object) { continue; }
                require(static_cast<size_t>(range.first_vertex) + range.vertex_count <= scene->debug_shape_vertices.size()
                        && static_cast<size_t>(range.first_sound_dot) + range.sound_dot_count <= scene->sound_debug_dot_instances.size(),
                    "Area update debug range is invalid");
            }
            for (const auto& range : scene->debug_shape_selection_ranges) {
                if (range.object == changed.object) {
                    require(static_cast<size_t>(range.first_point) + range.point_count <= scene->debug_shape_selection_points.size(),
                        "Area update selection range is invalid");
                }
            }
        }
        handoff = true;
        const auto stats = render::viewer::update_area_object_spatial_states(*scene, std::span{spatial}.first(delta->objects.size()));
        require(!stats.rejected_input_count, "Area update scene transform rejected input");
        require(install_browser_area_updates(views, {&output.area_request, 1}, now, error), error);
        for (size_t i = 0; i < delta->objects.size(); ++i) {
            const auto& changed = delta->objects[i];
            auto& destination = retained.source.objects[source_indices[i]];
            destination.position = changed.position;
            destination.orientation = changed.orientation;
            destination.scale = changed.scale;
        }
        output.context = delta->context;
        retained.context = delta->context;
        clear_inspections(output);
        output.lists.clear();
        output.list_request = 0;
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { clear(viewer, output); }
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_area_tile_presentation(BrowserSession& session, BrowserViews& views,
    NwnTileAssets& assets, const Tileset& tileset, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now, std::string& error)
{
    ERRARE("[client/area] install tile update request={} sequence={}", output.area_request, output.context.sequence);
    bool handoff = false;
    try {
        require(current(session, views, viewer, output) && output.scene_source, "Tile presentation is not current");
        const auto* row = find(views, output.area_request);
        require(row && row->kind == server::ViewKind::area && row->phase == BrowserViewPhase::live
                && row->accepted.tile_updates && !row->cancelled && row->accepted.key.context == output.context,
            "Tile presentation differs from installed view");
        const auto index = static_cast<size_t>(row - views.rows.data());
        require(index < views.area_updates.size(), "Tile update slot is invalid");
        const auto& update = views.area_updates[index];
        require(update.phase == BrowserViewPhase::ready && now >= update.progress_ms
                && now - update.progress_ms < server::view_transfer_lease_ms,
            "Tile update is not ready");
        const auto* delta = std::get_if<server::AreaTileDelta>(&update.snapshot);
        const auto* installed = std::get_if<server::AreaViewSnapshot>(&row->snapshot);
        require(delta && installed && delta->context == update.key.context && installed->context == output.context,
            "Tile update identity mismatch");
        require(server::validate_area_tile_deltas({delta, 1}, {installed, 1}, error), error);
        auto& retained = *output.scene_source;
        require(retained.scene_generation == output.scene_generation && retained.context == output.context
                && retained.resource_generation == kernel::resman().generation()
                && retained.world == views.world && retained.catalog_generation == views.generation
                && retained.service_generation == output.service_generation && retained.session_directory == session.directory
                && retained.resource == row->resource && retained.source.area == delta->area
                && retained.source.tiles.size() == installed->view.tiles.size(),
            "Tile scene source is stale");
        const auto rows = prepare_tile_refresh_rows(installed->view, retained.source, delta->tiles, assets, tileset);
        if (!views.outgoing.empty()) {
            error.clear();
            return false;
        }
        require(publish_nwn_tile_assets(session, kernel::resman(), assets, error), error);
        const render::viewer::AreaTilePreviewSource source{delta->area, installed->view.width, installed->view.height, &tileset};
        handoff = true;
        const auto refreshed = viewer.refresh_area_tiles(source, rows);
        require(refreshed.ok(), refreshed.diagnostic);
        require(install_browser_area_updates(views, {&output.area_request, 1}, now, error), error);
        for (const auto& changed : delta->tiles) {
            retained.source.tiles[changed.index] = changed.tile;
        }
        output.context = retained.context = delta->context;
        retained.resource_generation = kernel::resman().generation();
        clear_inspections(output);
        output.lists.clear();
        output.list_request = 0;
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { clear(viewer, output); }
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_area_membership_presentation(BrowserSession& session, BrowserViews& views,
    const server::ViewTransferKey& prepared_key, uint64_t resource_generation, uint64_t publication,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> inserted,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output, uint64_t now, std::string& error,
    std::optional<BrowserMembershipTilePreparation> tiles)
{
    ERRARE("[client/area] install membership request={} sequence={}", output.area_request, output.context.sequence);
    bool handoff = false;
    try {
        require(current(session, views, viewer, output) && output.scene_source, "Membership presentation is not current");
        const auto* row = find(views, output.area_request);
        require(row && row->kind == server::ViewKind::area && row->phase == BrowserViewPhase::live
                && row->accepted.membership_updates && !row->cancelled && row->accepted.key.context == output.context,
            "Membership presentation differs from installed view");
        const auto index = static_cast<size_t>(row - views.rows.data());
        require(index < views.area_updates.size(), "Membership update slot is invalid");
        const auto& update = views.area_updates[index];
        require(update.phase == BrowserViewPhase::ready && update.key == prepared_key
                && now >= update.progress_ms && now - update.progress_ms < server::view_transfer_lease_ms,
            "Prepared membership update is stale or not ready");
        const auto* delta = std::get_if<server::AreaMembershipDelta>(&update.snapshot);
        const auto* installed = std::get_if<server::AreaViewSnapshot>(&row->snapshot);
        require(delta && installed && delta->context == update.key.context && installed->context == output.context,
            "Membership update identity mismatch");
        auto& retained = *output.scene_source;
        require(retained.scene_generation == output.scene_generation && retained.context == output.context
                && resource_generation == kernel::resman().generation()
                && publication == viewer.prepared_visual_publication()
                && retained.world == views.world && retained.catalog_generation == views.generation
                && retained.service_generation == output.service_generation && retained.session_directory == session.directory
                && retained.resource == row->resource && retained.source.area == delta->area,
            "Membership scene source or preparation is stale");
        require(inserted.size() == delta->inserted.objects.size(), "Prepared membership insertion count differs");
        for (size_t i = 0; i < inserted.size(); ++i) {
            require(inserted[i] && inserted[i]->active_object == delta->inserted.objects[i].object,
                "Prepared membership owner differs from received row");
        }
        if (!views.outgoing.empty()) {
            error.clear();
            return false;
        }
        server::ViewObjectRows next;
        require(server::prepare_area_membership_deltas({delta, 1}, {installed, 1}, {&next, 1}, error), error);
        require(delta->tiles.empty() == !tiles.has_value(), "Combined membership tile preparation differs");
        std::vector<render::viewer::AreaTileRefreshRow> tile_rows;
        if (tiles) {
            require(row->accepted.membership_updates && retained.source.tiles.size() == installed->view.tiles.size(),
                "Combined membership tile baseline differs");
            tile_rows = prepare_tile_refresh_rows(installed->view, retained.source, delta->tiles, tiles->assets, tiles->tileset);
            require(publish_nwn_tile_assets(session, kernel::resman(), tiles->assets, error), error);
        }
        const auto refreshed = viewer.update_prepared_area_memberships(output.scene_generation, publication, delta->removed, inserted);
        handoff = refreshed.status != render::viewer::ObjectVisualRefreshStatus::invalid_input;
        require(refreshed.ok(), refreshed.diagnostic);
        if (tiles) {
            const render::viewer::AreaTilePreviewSource source{delta->area, installed->view.width, installed->view.height, &tiles->tileset};
            const auto refreshed_tiles = viewer.refresh_area_tiles(source, tile_rows);
            require(refreshed_tiles.ok(), refreshed_tiles.diagnostic);
        }
        require(install_browser_area_updates(views, {&output.area_request, 1}, now, error), error);
        for (const auto& changed : delta->tiles) {
            retained.source.tiles[changed.index] = changed.tile;
        }
        retained.source.objects.swap(next.objects);
        retained.source.models.swap(next.models);
        retained.source.lights.swap(next.lights);
        std::swap(retained.source.toolset, next.toolset);
        output.context = retained.context = delta->context;
        retained.resource_generation = kernel::resman().generation();
        clear_inspections(output);
        output.lists.clear();
        output.list_request = 0;
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { clear(viewer, output); }
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_area_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, const NwnAreaAssets& assets, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now, std::string& error)
{
    error.clear();
    bool handoff = false;
    try {
        const auto& row = ready(session, views, request, server::ViewKind::area, now);
        if (!views.outgoing.empty()) { return false; }
        const auto* snapshot = std::get_if<server::AreaViewSnapshot>(&row.snapshot);
        require(snapshot && snapshot->context == row.accepted.key.context && snapshot->view.area == row.accepted.area,
            "Presentation snapshot does not match its interest");
        require(row.resource && row.resource <= session.catalog.size(), "Presentation catalog resource is unavailable");
        const auto& resource = session.catalog[row.resource - 1];
        require(resource.id == row.resource && (resource.type == ResourceType::caf && resource.format == "json"),
            "Presentation requires a supported catalog Area");
        BrowserAreaPresentation next{.area_request = request, .context = snapshot->context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .session_directory = session.directory, .area = snapshot->view.area};
        std::array<std::unique_ptr<render::viewer::PreviewScene>, 1> scenes;
        require(build_nwn_area_scenes(session, assets, std::span{snapshot, 1}, viewer.render_resources(), scenes, error), error);
        handoff = true;
        require(viewer.install_prepared_area(scenes[0], resource.path), "Cannot install prepared area scene");
        next.scene_generation = viewer.scene_generation();
        next.scene_source = BrowserAreaSceneReuse{snapshot->view, next.scene_generation, kernel::resman().generation(), session.dependencies.world, session.generation, kernel::services().generation(), row.resource, session.directory, snapshot->context};
        output = std::move(next); // Release previous Details/lists before old interests close.
        require(install_browser_views(views, std::span{&request, 1}, now, error), error);
        return true;
    } catch (const std::exception& ex) {
        if (handoff) {
            viewer.clear();
            output = {};
        }
        error = ex.what();
        return false;
    }
}

bool sync_browser_preview_documents(BrowserSession& session, BrowserAreaPresentation& presentation, std::string& error)
{
    auto& resources = kernel::resman();
    const auto before = resources.generation();
    if (session.revision_update) {
        // The startup module owns its decoded metadata. Area membership
        // changes can release the cached IFO with the other native documents.
        // Other consumers must release their own render assets.
        for (const auto id : session.invalidation_resources) {
            const auto type = session.catalog[id - 1].type;
            if (type != ResourceType::ifo && type != ResourceType::caf && type != ResourceType::utc && type != ResourceType::uti) { return true; }
        }
        if (!complete_browser_invalidations(session, session.invalidation_resources, error)
            || !resources.refresh_module_resources(error)) { return false; }
    } else if (!publish_browser_resources(session, resources, error)) {
        return false;
    }
    // The editor renders a server snapshot. Registering native documents
    // leaves its assets unchanged. Never revive an already stale scene.
    auto& source = presentation.scene_source;
    if (source && source->resource_generation == before && source->session_directory == session.directory) {
        source->resource_generation = resources.generation();
    }
    return true;
}

bool browser_area_scene_current(const BrowserSession& session, uint32_t resource,
    const BrowserAreaSceneReuse& retained, const render::viewer::ViewerSession& viewer)
{
    return retained.world == session.dependencies.world && retained.catalog_generation == session.generation
        && retained.service_generation == kernel::services().generation() && retained.resource == resource
        && retained.session_directory == session.directory && viewer.scene() && viewer.scene()->external_object_identities
        && viewer.scene_generation() == retained.scene_generation && kernel::resman().generation() == retained.resource_generation
        && !session.revision_update && resource && resource <= session.catalog.size()
        && viewer.loaded_source() == session.catalog[resource - 1].path;
}

bool reuse_browser_area_scene(const BrowserSession& session, BrowserViews& views,
    uint64_t request, BrowserAreaSceneReuse& retained, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now, std::string& error)
{
    error.clear();
    try {
        const auto& row = ready(session, views, request, server::ViewKind::area, now);
        if (!views.outgoing.empty()) { return false; }
        const auto* snapshot = std::get_if<server::AreaViewSnapshot>(&row.snapshot);
        if (!snapshot || snapshot->context != row.accepted.key.context || snapshot->view.area != row.accepted.area
            || snapshot->context.sequence < retained.context.sequence
            || !browser_area_scene_current(session, row.resource, retained, viewer)) { return false; }

        // Compare against the new frame inputs without copying tile, object or model arrays.
        // Keep the retained baseline intact until the replacement is accepted.
        const auto weather = retained.source.weather;
        retained.source.weather = render::viewer::with_area_frame_inputs(weather, snapshot->view.weather);
        const bool matches = snapshot->view == retained.source;
        retained.source.weather = weather;
        if (!matches) { return false; }
        BrowserAreaPresentation next{.area_request = request, .context = snapshot->context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewer.scene_generation(), .session_directory = session.directory, .area = snapshot->view.area};
        require(install_browser_views(views, {&request, 1}, now, error), error);
        auto& displayed = viewer.scene()->area_weather;
        displayed = render::viewer::with_area_frame_inputs(displayed, snapshot->view.weather);
        retained.source.weather = snapshot->view.weather;
        retained.context = snapshot->context;
        next.scene_source = std::move(retained);
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_object_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, BrowserAreaPresentation& output, uint64_t now, std::string& error)
{
    ERRARE("[client/presentation] bind standalone world {} generation {} request {}", views.world, views.generation, request);
    error.clear();
    bool handoff = false;
    try {
        require(!output.area_request, "Release the previous presentation before binding another root");
        require(session.phase == BrowserPhase::ready && views.world == session.dependencies.world
                && views.generation == session.generation,
            "Presentation session is not current");
        const auto* row = find(views, request);
        const auto* snapshot = browser_object(views, request);
        require(row && snapshot && (row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::live)
                && row->resource && row->resource <= session.catalog.size()
                && session.catalog[row->resource - 1].id == row->resource,
            "Standalone identity is not ready or retained in the current catalog");
        const bool installing = row->phase == BrowserViewPhase::ready;
        if (installing) {
            (void)ready(session, views, request, server::ViewKind::object, now);
            if (!views.outgoing.empty()) { return false; }
        }
        BrowserAreaPresentation next{.area_request = request, .context = snapshot->context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .session_directory = session.directory, .area = snapshot->object};
        output = std::move(next);
        handoff = true;
        if (installing) { require(install_browser_views(views, {&request, 1}, now, error), error); }
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { output = {}; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_inspection_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now, std::string& error)
{
    error.clear();
    bool handoff = false;
    try {
        const auto& row = ready(session, views, request, server::ViewKind::inspections, now);
        require(current(session, views, viewer, output) && row.parent == output.area_request
                && row.requested_scope == output.area && installed(find(views, output.area_request)),
            "Inspection does not belong to the installed area");
        if (!views.outgoing.empty()) { return false; }
        std::vector<ObjectDetailsSnapshot> next(row.selections.size());
        require(build_browser_inspection_details(views, request, next, error), error);
        handoff = true;
        clear_inspections(output);
        output.details = std::move(next);
        output.inspection_request = request;
        require(install_browser_views(views, std::span{&request, 1}, now, error), error);
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { clear(viewer, output); }
        error = ex.what();
        return false;
    }
}

bool install_browser_class_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now, std::string& error)
{
    ERRARE("[client/classes] install world {} request {} area request {} area {} sequence {}",
        views.world, request, output.area_request, output.area.to_ull(), output.context.sequence);
    error.clear();
    bool handoff = false;
    try {
        const auto& row = ready(session, views, request, server::ViewKind::inspections, now);
        ERRARE("[client/classes] requested parent {} scope {} sequence {} generation {} manifest {}",
            row.parent, row.requested_scope.to_ull(), row.accepted.key.context.sequence,
            row.accepted.propset_generation, row.accepted.manifest_subscription);
        require(current(session, views, viewer, output) && row.parent == output.area_request
                && row.requested_scope == output.area && row.accepted.key.context.sequence == output.context.sequence
                && installed(find(views, output.area_request)),
            "Classes do not belong to the installed server area sequence");
        if (!views.outgoing.empty()) { return false; }
        std::vector<NamedInspection> information;
        require(build_browser_presentations(views, request, information, error), error);
        std::vector<CreatureClassPresentationSnapshot> next(information.size());
        require(build_readonly_class_presentations(information, next, error), error);
        handoff = true;
        clear_inspections(output);
        output.classes = std::move(next);
        output.inspection_request = request;
        require(install_browser_views(views, std::span{&request, 1}, now, error), error);
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { clear(viewer, output); }
        error = error_with_context(ex.what());
        return false;
    }
}

bool close_browser_inspection_presentation(BrowserViews& views, BrowserAreaPresentation& output,
    uint64_t now, std::string& error)
{
    ERRARE("[client/inspections] close world {} area request {}", views.world, output.area_request);
    std::array<uint64_t, 2> requests{};
    size_t count = 0;
    // One installed batch and one replacement in the inspection partition.
    for (size_t i = 2; i < 4; ++i) {
        const auto& row = views.rows[i];
        if (row.kind == server::ViewKind::inspections && row.phase != BrowserViewPhase::empty
            && row.parent == output.area_request) {
            requests[count++] = row.request;
        }
    }
    clear_inspections(output);
    return close_browser_views(views, std::span{requests}.first(count), now, error);
}

bool install_browser_list_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now, std::string& error)
{
    error.clear();
    bool handoff = false;
    try {
        const auto& row = ready(session, views, request, server::ViewKind::lists, now);
        require(current(session, views, viewer, output) && row.parent == output.area_request
                && row.requested_scope == output.area && row.accepted.key.context.sequence == output.context.sequence
                && installed(find(views, output.area_request)),
            "List does not belong to the installed area sequence");
        if (!views.outgoing.empty()) { return false; }
        std::vector<ObjectListPresentation> next(row.list_selections.size());
        require(build_browser_list_presentations(views, request, next, error), error);
        handoff = true;
        output.lists = std::move(next);
        output.list_request = request;
        require(install_browser_views(views, std::span{&request, 1}, now, error), error);
        return true;
    } catch (const std::exception& ex) {
        if (handoff) { clear(viewer, output); }
        error = ex.what();
        return false;
    }
}

bool close_browser_list_presentation(BrowserViews& views, BrowserAreaPresentation& output,
    uint64_t now, std::string& error)
{
    std::array<uint64_t, server::view_batch_limit> requests{};
    size_t count = 0;
    // Two dedicated slots and at most twelve overflow list slots.
    for (size_t i = 4; i < views.rows.size(); ++i) {
        const auto& row = views.rows[i];
        if (row.kind == server::ViewKind::lists && row.phase != BrowserViewPhase::empty && row.parent == output.area_request) {
            requests[count++] = row.request;
        }
    }
    std::vector<ObjectListPresentation>{}.swap(output.lists);
    output.list_request = 0;
    return close_browser_views(views, std::span{requests}.first(count), now, error);
}

bool reconcile_browser_area_presentation(const BrowserSession& session, const BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output)
{
    if (!output.area_request) { return false; }
    const auto* area = find(views, output.area_request);
    if (!current(session, views, viewer, output) || !installed(area) || area->accepted.key.context != output.context) {
        clear(viewer, output);
        return true;
    }
    bool changed = false;
    if (output.inspection_request && !installed(find(views, output.inspection_request))) {
        clear_inspections(output);
        changed = true;
    }
    if (output.list_request && !installed(find(views, output.list_request))) {
        std::vector<ObjectListPresentation>{}.swap(output.lists);
        output.list_request = 0;
        changed = true;
    }
    return changed;
}

bool close_browser_area_presentation(BrowserViews& views, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now, std::string& error)
{
    const auto request = output.area_request;
    clear(viewer, output);
    error.clear();
    return !find(views, request) || close_browser_views(views, std::span{&request, 1}, now, error);
}

} // namespace nw::toolset
