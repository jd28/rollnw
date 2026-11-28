#include "browser_appearance.hpp"

#include "object_workbench_view.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <charconv>

namespace nw::toolset {
namespace {
using Phase = BrowserAppearancesPhase;
using namespace server;
constexpr uint32_t capabilities = read_information_views | read_rule_catalogues;

const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}
bool current_inventory(const BrowserViews& views, const BrowserAppearances& demand)
{
    if (!demand.inventory_request) { return true; }
    const auto* row = find(views, demand.inventory_request);
    return row && row->phase == BrowserViewPhase::live && !row->cancelled
        && (row->kind == ViewKind::inventory_pages || row->kind == ViewKind::lists)
        && row->parent == demand.selection.area_request && row->requested_scope == demand.area
        && row->accepted.key.context == demand.inventory_context;
}
void bind_inventory(const BrowserViews& views, BrowserAppearances& demand)
{
    ERRARE("[client/appearance] page {} placed owner {} Item {}", demand.inventory_request,
        demand.selection.object.to_ull(), demand.object.to_ull());
    const auto* row = find(views, demand.inventory_request);
    require_with_context(row, "Selected Item source page is absent");
    demand.inventory_context = row->accepted.key.context;
    ObjectHandle owner{};
    std::string error;
    if (!build_browser_inventory_owners(views, demand.inventory_request, {&demand.object, 1}, {&owner, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
    require_with_context(owner == demand.selection.object && current_inventory(views, demand)
            && demand.inventory_context.world == demand.selection.context.world
            && demand.inventory_context.sequence == demand.selection.context.sequence,
        "Selected Item source does not lead to the current placed owner");
}

bool owns(const ObjectWorkbenchViewState& widget, const BrowserAppearances& demand)
{
    return demand.publication && widget.appearance_view.appearance_publication == demand.publication
        && widget.appearance_view.external && widget.appearance_view.appearance_object == demand.object
        && widget.object_details.external && widget.object_details.object == demand.object
        && widget.object_details_publication == demand.root_publication && widget.active_object_tab_id == demand.tab_id;
}
bool selected(const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserAppearances& demand)
{
    const auto target = object_workbench_target(widget, workspace);
    return workspace.read_only && target.external && target.details_ready && target.matches_active_tab && (target.area_tab || target.preview_tab)
        && target.surface == ObjectWorkbenchSurface::appearance && target.object == demand.object
        && workspace.active_tab_id() == demand.tab_id && widget.toolset_language == demand.language;
}
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserAppearances& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}
bool current(const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, const WorkspaceState& workspace, const BrowserAppearances& demand)
{
    const auto* tab = workspace.active_tab();
    const auto* manifest = browser_information(views, demand.manifest_request);
    const auto* metadata = find(views, demand.manifest_request);
    const auto* rules = browser_rule_catalogues(views, demand.rules_request);
    return tab && views.discovered && (views.capabilities & capabilities) == capabilities
        && browser_area_selection_current(session, views, viewer, presentation, tab->detail, demand.selection)
        && browser_selected_object(viewer, presentation) == demand.selection.object && current_inventory(views, demand)
        && manifest && manifest->generation == demand.manifest_generation
        && metadata && metadata->accepted.key.context == demand.information_context
        && rules && rules->manifest().generation == demand.rules_generation && rules->manifest().context == demand.rules_context;
}
bool matches(const BrowserView& row, const BrowserAppearances& demand)
{
    return row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.requested_scope == demand.area && row.inventory_request == demand.inventory_request && row.manifest_request == demand.manifest_request
        && row.rules_request == demand.rules_request && row.record_selections == demand.selections
        && row.accepted.propset_generation == demand.manifest_generation
        && row.accepted.manifest_subscription == demand.information_context.subscription
        && row.accepted.catalogue_generation == demand.rules_generation;
}
void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/appearance-demand] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Appearance acquisition or acknowledgement timed out");
}
bool matches_options(const BrowserViews& views, const BrowserView& row, const BrowserAppearances& demand)
{
    const auto* manifest = browser_information(views, demand.manifest_request);
    const auto role = demand.options_field == AppearanceEditorField::appearance ? WorkbenchAppearanceRole::options
        : demand.options_field == AppearanceEditorField::wings                  ? WorkbenchAppearanceRole::wing_options
                                                                                : WorkbenchAppearanceRole::tail_options;
    const auto binding = std::ranges::find(demand.bindings, role, &WorkbenchAppearanceBinding::role);
    if (!manifest || binding == demand.bindings.end() || row.record_selections.size() != 1) { return false; }
    const auto& selection = row.record_selections[0];
    return row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.inventory_request == demand.inventory_request && row.requested_scope == demand.area
        && row.manifest_request == demand.manifest_request && row.rules_request == demand.rules_request
        && selection.owner == demand.object && selection.view && selection.view <= manifest->views.size()
        && manifest->views[selection.view - 1].name == binding->source
        && selection.arguments.size() == 3 && selection.arguments[0] == int32_t(demand.language)
        && selection.arguments[1] == demand.options_after && selection.arguments[2] == appearance_options_page_limit;
}
bool options_needed(const AppearanceViewState& state)
{
    return state.received && state.received->options_sources[size_t(state.appearance_editor_field)]
        && (state.appearance_selector_open || state.appearance_object.type == ObjectType::door
            || state.appearance_object.type == ObjectType::placeable);
}
bool matches_body(const BrowserViews& views, const BrowserView& row, const BrowserAppearances& demand)
{
    const auto* manifest = browser_information(views, demand.manifest_request);
    std::vector<InformationRecordSelection> expected;
    std::string error;
    return manifest && select_workbench_body_options(demand.bindings, *manifest, {&demand.object, 1}, demand.requested_body_part, expected, error)
        && row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.inventory_request == demand.inventory_request && row.requested_scope == demand.area
        && row.manifest_request == demand.manifest_request && row.rules_request == demand.rules_request
        && row.record_selections == expected;
}
bool matches_item_model(const BrowserViews& views, const BrowserView& row, const BrowserAppearances& demand)
{
    const auto* manifest = browser_information(views, demand.manifest_request);
    std::vector<InformationRecordSelection> expected;
    std::string error;
    return manifest && select_workbench_item_model_options(demand.bindings, *manifest, {&demand.object, 1}, demand.requested_item_part, demand.requested_item_axis, expected, error)
        && row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.inventory_request == demand.inventory_request && row.requested_scope == demand.area
        && row.manifest_request == demand.manifest_request && row.rules_request == demand.rules_request
        && row.record_selections == expected;
}

void advance_item_model_options(BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    BrowserAppearances& demand, uint64_t now)
{
    auto& state = widget.appearance_view;
    std::string error;
    if (demand.item_model_request
        && (!state.item_model_popup_open || demand.requested_item_part != state.item_model_part
            || demand.requested_item_axis != state.item_model_axis)) {
        const auto* row = find(views, demand.item_model_request);
        require_with_context(row && matches_item_model(views, *row, demand), "Item model option cleanup changed");
        if (!close_browser_views(views, {&demand.item_model_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
        demand.item_model_request = 0;
        demand.item_model_started_ms = 0;
    }
    if (!state.item_model_popup_open || state.item_model_part < 0 || state.item_model_options_ready) { return; }
    const auto* manifest = browser_information(views, demand.manifest_request);
    require_with_context(manifest && state.received && state.received->item_model_options_source,
        "Item model option source is unavailable");
    if (!demand.item_model_started_ms) { demand.item_model_started_ms = now; }
    lease(demand.item_model_started_ms, now);
    if (!demand.item_model_request) {
        if (browser_records_waiting(views)) { return; }
        std::vector<InformationRecordSelection> selections;
        if (!select_workbench_item_model_options(demand.bindings, *manifest, {&demand.object, 1},
                state.item_model_part, state.item_model_axis, selections, error)) { throw std::runtime_error(error_with_context(error)); }
        demand.requested_item_part = state.item_model_part;
        demand.requested_item_axis = state.item_model_axis;
        if (!open_browser_records(session, views, demand.inventory_request ? demand.inventory_request : demand.selection.area_request,
                demand.manifest_request, demand.rules_request, selections, now, demand.item_model_request, error)) { throw std::runtime_error(error_with_context(error)); }
        return;
    }
    const auto* row = find(views, demand.item_model_request);
    require_with_context(row && matches_item_model(views, *row, demand) && !row->cancelled, "Item model option subscription changed");
    if (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving) { return; }
    require_with_context(row->phase == BrowserViewPhase::ready, "Item model options were rejected or invalidated");
    if (!views.outgoing.empty()) { return; }
    InformationRecordsView received;
    if (!build_browser_record_values(views, demand.item_model_request, received, error)) { throw std::runtime_error(error_with_context(error)); }
    auto request = row->accepted;
    request.op = ViewInterestOp::open;
    request.key.context = {demand.selection.context.world, 0, 0};
    request.source_sequence = demand.selection.context.sequence;
    request.records = row->record_selections;
    std::vector<ItemEditorModelOption> options;
    if (!build_workbench_item_model_options(demand.bindings, *manifest, request, received, {&options, 1}, error)
        || !close_browser_views(views, {&demand.item_model_request, 1}, now, error)
        || !publish_appearance_item_model_options(state, demand.requested_item_part, demand.requested_item_axis, options, true, true, error)) {
        throw std::runtime_error(error_with_context(error));
    }
    demand.item_model_request = 0;
    demand.item_model_started_ms = 0;
}

void advance_body_options(BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    BrowserAppearances& demand, uint64_t now)
{
    auto& state = widget.appearance_view;
    std::string error;
    if (demand.body_request && demand.requested_body_part != state.body_part) {
        const auto* row = find(views, demand.body_request);
        require_with_context(row && matches_body(views, *row, demand), "Body option cleanup changed");
        if (!close_browser_views(views, {&demand.body_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
        demand.body_request = 0;
        demand.body_started_ms = 0;
    }
    if (state.body_part < 0 || state.body_options_ready) { return; }
    const auto* manifest = browser_information(views, demand.manifest_request);
    require_with_context(manifest && state.received && state.received->body_options_source, "Body option source is unavailable");
    if (!demand.body_started_ms) { demand.body_started_ms = now; }
    lease(demand.body_started_ms, now);
    if (!demand.body_request) {
        if (browser_records_waiting(views)) { return; }
        std::vector<InformationRecordSelection> selections;
        if (!select_workbench_body_options(demand.bindings, *manifest, {&demand.object, 1}, state.body_part, selections, error)) { throw std::runtime_error(error_with_context(error)); }
        demand.requested_body_part = state.body_part;
        if (!open_browser_records(session, views, demand.inventory_request ? demand.inventory_request : demand.selection.area_request,
                demand.manifest_request, demand.rules_request, selections, now, demand.body_request, error)) { throw std::runtime_error(error_with_context(error)); }
        return;
    }
    const auto* row = find(views, demand.body_request);
    require_with_context(row && matches_body(views, *row, demand) && !row->cancelled, "Body option subscription changed");
    if (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving) { return; }
    require_with_context(row->phase == BrowserViewPhase::ready, "Body options were rejected or invalidated");
    if (!views.outgoing.empty()) { return; }
    InformationRecordsView received;
    if (!build_browser_record_values(views, demand.body_request, received, error)) { throw std::runtime_error(error_with_context(error)); }
    auto request = row->accepted;
    request.op = ViewInterestOp::open;
    request.key.context = {demand.selection.context.world, 0, 0};
    request.source_sequence = demand.selection.context.sequence;
    request.records = row->record_selections;
    std::vector<AppearanceBodyOption> options;
    if (!build_workbench_body_options(demand.bindings, *manifest, request, received, {&options, 1}, error)
        || !close_browser_views(views, {&demand.body_request, 1}, now, error)
        || !publish_appearance_body_options(state, demand.requested_body_part, options, true, error)) { throw std::runtime_error(error_with_context(error)); }
    demand.body_request = 0;
    demand.body_started_ms = 0;
}

bool release(const BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    uint64_t now, BrowserAppearances& demand, std::string& error)
{
    if (owns(widget, demand)) { release_appearance_presentations(widget.appearance_view); }
    if (same_session(session, views, demand)) {
        if (const auto* row = find(views, demand.item_model_request)) {
            require_with_context(matches_item_model(views, *row, demand), "Item model option cleanup belongs to another consumer");
            if (!close_browser_views(views, {&demand.item_model_request, 1}, now, error)) { return false; }
        }
        if (const auto* row = find(views, demand.body_request)) {
            require_with_context(matches_body(views, *row, demand), "Body option cleanup belongs to another consumer");
            if (!close_browser_views(views, {&demand.body_request, 1}, now, error)) { return false; }
        }
        if (const auto* row = find(views, demand.options_request)) {
            require_with_context(matches_options(views, *row, demand), "Appearance options cleanup belongs to another consumer");
            if (!close_browser_views(views, {&demand.options_request, 1}, now, error)) { return false; }
        }
        if (const auto* row = find(views, demand.request)) {
            require_with_context(matches(*row, demand), "Appearance cleanup request belongs to another consumer");
            if (!close_browser_views(views, {&demand.request, 1}, now, error)) { return false; }
        }
    }
    demand.item_model_request = 0;
    demand.item_model_started_ms = 0;
    demand.requested_item_part = -1;
    demand.requested_item_axis = 0;
    demand.body_request = 0;
    demand.request = 0;
    demand.options_request = 0;
    demand.options = {};
    demand.options_after = -1;
    demand.options_bytes = 0;
    return true;
}

void advance_options(BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    BrowserAppearances& demand, uint64_t now)
{
    auto& state = widget.appearance_view;
    if (!state.received || !state.received->options_sources[size_t(state.appearance_editor_field)]) { return; }
    std::string error;
    if (!options_needed(state) || demand.options_field != state.appearance_editor_field) {
        if (demand.options_request) {
            const auto* row = find(views, demand.options_request);
            require_with_context(row && matches_options(views, *row, demand), "Appearance options cleanup changed");
            if (!close_browser_views(views, {&demand.options_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
            demand.options_request = 0;
        }
        demand.options_started_ms = 0;
        demand.options = {};
        demand.options_after = -1;
        demand.options_bytes = 0;
        demand.options_field = state.appearance_editor_field;
        if (!options_needed(state)) { return; }
    }
    if (active_appearance_catalog(state).status != AppearanceCatalogStatus::empty) { return; }
    if (!demand.options_started_ms) { demand.options_started_ms = now; }
    lease(demand.options_started_ms, now);
    const auto* manifest = browser_information(views, demand.manifest_request);
    require_with_context(manifest, "Appearance options manifest is unavailable");
    std::vector<InformationRecordSelection> selections;
    if (!select_workbench_appearance_options(demand.bindings, *manifest, {&demand.object, 1}, demand.language, demand.options_field, demand.options_after, selections, error)) { throw std::runtime_error(error_with_context(error)); }
    if (!demand.options_request) {
        if (browser_records_waiting(views)) { return; }
        if (!open_browser_records(session, views, demand.inventory_request ? demand.inventory_request : demand.selection.area_request,
                demand.manifest_request, demand.rules_request, selections, now, demand.options_request, error)) { throw std::runtime_error(error_with_context(error)); }
        return;
    }
    const auto* row = find(views, demand.options_request);
    require_with_context(row && matches_options(views, *row, demand) && row->record_selections == selections && !row->cancelled,
        "Appearance options subscription changed");
    if (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving) { return; }
    require_with_context(row->phase == BrowserViewPhase::ready, "Appearance options were rejected or invalidated");
    if (!views.outgoing.empty()) { return; }
    InformationRecordsView received;
    if (!build_browser_record_values(views, demand.options_request, received, error)) { throw std::runtime_error(error_with_context(error)); }
    auto request = row->accepted;
    request.op = ViewInterestOp::open;
    request.key.context = {demand.selection.context.world, 0, 0};
    request.source_sequence = demand.selection.context.sequence;
    request.records = selections;
    AppearanceCatalog catalog;
    if (!build_workbench_appearance_options(demand.bindings, *manifest, request, received, {&catalog, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
    if (!close_browser_views(views, {&demand.options_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
    demand.options_request = 0;
    constexpr size_t bytes_limit = 16 * 1024 * 1024;
    constexpr size_t rows_limit = smalls::record_snapshot_rows_limit;
    const auto count = catalog.rows.size();
    require_with_context(count <= rows_limit - demand.options.rows.size(), "Appearance catalog exceeds row limit");
    size_t added = count * sizeof(AppearanceCatalogRow);
    for (const auto& value : catalog.rows) {
        added += value.name.capacity() + value.label.capacity() + value.model.capacity()
            + value.sort_key.capacity() + value.search_text.capacity();
    }
    const auto size = demand.options.rows.size() + count;
    const auto capacity = size > demand.options.rows.capacity()
        ? std::min(rows_limit, std::max(size, demand.options.rows.capacity() * 2))
        : demand.options.rows.capacity();
    const auto unused = (capacity - size) * sizeof(AppearanceCatalogRow);
    require_with_context(added <= bytes_limit - demand.options_bytes && unused <= bytes_limit - demand.options_bytes - added,
        "Appearance catalog exceeds 16 MiB storage limit");
    demand.options.rows.reserve(capacity);
    demand.options_bytes += added;
    demand.options.kind = catalog.kind;
    for (auto& value : catalog.rows) {
        demand.options_after = std::max(demand.options_after, value.id);
        demand.options.rows.push_back(std::move(value));
    }
    demand.options_started_ms = now;
    if (count == appearance_options_page_limit) { return; }
    demand.options.source_row_count = demand.options.rows.size();
    sort_appearance_catalogs({&demand.options, 1});
    publish_appearance_options(state, std::move(demand.options));
}
} // namespace

bool current_browser_appearance_edits(const BrowserIntegerEdit& edit,
    const BrowserAppearances& demand, const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace)
{
    const auto& received = widget.appearance_view.received;
    if (!received || !edit.choice) { return false; }
    bool same_value = false;
    if (edit.choice->source && edit.choice->source == received->candidate_source) {
        same_value = received->fields[0] && (edit.candidate || edit.choice->property > 0)
            && edit.choice->current == received->fields[0]->value;
    } else if (edit.choice->source && edit.choice->source == received->accessory_candidate_source && edit.choice->property > 0 && edit.choice->property <= 2) {
        const auto& value = received->fields[size_t(edit.choice->property)];
        same_value = value && value->value == edit.choice->current;
    } else if (edit.choice->source && edit.choice->source == received->body_candidate_source && edit.choice->property > 0) {
        const auto row = std::ranges::find(received->parts, edit.choice->property - 1, &AppearancePartValue::part);
        same_value = row != received->parts.end() && row->value == edit.choice->current;
    } else if (edit.choice->source && edit.choice->source == received->color_candidate_source && edit.choice->property > 0) {
        const auto row = std::ranges::find(received->colors, edit.choice->property - 1, &AppearanceColorValue::color);
        same_value = row != received->colors.end() && row->value == edit.choice->current;
    } else if (edit.choice->source && edit.choice->source == received->item_model_candidate_source && edit.choice->property > 0) {
        const auto row = std::ranges::find(received->item_parts, edit.choice->property - 1, &ItemEditorPart::part);
        same_value = row != received->item_parts.end() && row->value == edit.choice->current;
    } else if (edit.choice->source && edit.choice->source == received->item_reset_candidate_source && edit.choice->property > 0 && edit.choice->current == 0) {
        if (edit.choice->property == 1) {
            same_value = !received->item_parts.empty() && std::ranges::none_of(received->item_parts, &ItemEditorPart::split_model_variation);
        } else {
            const auto row = std::ranges::find(received->item_parts, edit.choice->property - 2, &ItemEditorPart::part);
            same_value = row != received->item_parts.end() && !row->split_model_variation;
        }
    } else if (edit.choice->source && edit.choice->source == received->item_color_candidate_source && edit.choice->property > 0) {
        const int32_t encoded = edit.choice->property - 1;
        const int32_t part = encoded / 6 - 1;
        const int32_t color = encoded % 6;
        const auto row = std::ranges::find_if(received->item_colors, [&](const auto& entry) {
            return entry.part == part && entry.color == color;
        });
        same_value = row != received->item_colors.end() && row->stored_value == edit.choice->current;
    }
    return demand.phase == Phase::installed && owns(widget, demand) && selected(widget, workspace, demand)
        && same_value && edit.publication == demand.publication && edit.dependencies.empty()
        && (edit.candidate ? edit.candidate->selections.size() == 1 && edit.candidate->selections[0].owner == demand.object
                           : !edit.rows.empty() && std::ranges::all_of(edit.rows, [&](const auto& row) { return row.target.owner == demand.object; }));
}

CommandResult submit_browser_appearance_commands(BrowserAppearances& demand,
    ObjectWorkbenchViewState& widget, WorkspaceState& workspace, ToolsetBackend& backend,
    const CommandInvocation& invocation, CommandContext& context, uint64_t now)
{
    const auto reject = [](std::string message = "Load the current Appearance before editing; another edit may be pending") {
        return CommandResult{CommandStatus::rejected, std::move(message), CommandOutputChannel::warn};
    };
    const auto parse_int = [](std::string_view text, int32_t& out) {
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
        return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
    };
    const bool item_open_model = invocation.command_id == "toolset.item.appearance.open_model";
    const bool item_close = invocation.command_id == "toolset.item.appearance.close";
    const bool item_open_color = invocation.command_id == "toolset.item.appearance.open_color";
    const bool item_select_color = invocation.command_id == "toolset.item.appearance.select_color";
    const bool item_apply_color = invocation.command_id == "toolset.item.appearance.apply_color";
    const bool item_inherit_color = invocation.command_id == "toolset.item.appearance.inherit_color";
    const bool item_model_activate = invocation.command_id == "toolset.item.appearance.model.activate";
    if (item_open_model || item_close || item_open_color || item_select_color
        || item_apply_color || item_inherit_color || item_model_activate) {
        auto& state = widget.appearance_view;
        if (context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
            || demand.phase != Phase::installed || !owns(widget, demand) || !selected(widget, workspace, demand)
            || !appearance_presentations_current(state) || !state.received || demand.object.type != ObjectType::item
            || !state.received->item_model_options_source || !state.received->item_model_candidate_source
            || !state.received->item_reset_candidate_source || !state.received->item_color_candidate_source) { return reject(); }
        std::string error;
        if (item_close) {
            if (!invocation.args.empty()) { return reject("Invalid Item appearance close"); }
            state.item_color_part = -2;
            state.item_color_channel = 0;
            if (!publish_appearance_item_model_options(state, -1, 0, {}, false, false, error)) { return reject(error); }
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        if (item_open_model) {
            int32_t part = -1, axis = -1;
            if (invocation.args.size() != 2 || !parse_int(command_arg_string(invocation.args, 0), part)
                || !parse_int(command_arg_string(invocation.args, 1), axis) || (axis != 0 && axis != 1)) {
                return reject("Invalid Item model selection");
            }
            const auto row = std::ranges::find(state.received->item_parts, part, &ItemEditorPart::part);
            if (row == state.received->item_parts.end() || (axis == 1 && !row->split_model_variation)) {
                return reject("Item model part is unavailable");
            }
            state.item_color_part = -2;
            state.item_color_channel = 0;
            if (state.item_model_popup_open && state.item_model_part == part && state.item_model_axis == axis) {
                if (state.item_model_options_ready) {
                    const auto kept = state.item_model_options;
                    if (!publish_appearance_item_model_options(state, part, axis, kept, true, false, error)) { return reject(error); }
                } else {
                    if (!publish_appearance_item_model_options(state, -1, 0, {}, false, false, error)) { return reject(error); }
                }
                return {CommandStatus::success, {}, CommandOutputChannel::none};
            }
            if (!publish_appearance_item_model_options(state, part, axis, {}, false, true, error)) { return reject(error); }
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        if (item_open_color) {
            int32_t part = -2, color = -1;
            if (invocation.args.size() != 2 || !parse_int(command_arg_string(invocation.args, 0), part)
                || !parse_int(command_arg_string(invocation.args, 1), color)) {
                return reject("Invalid Item color selection");
            }
            const auto found = std::ranges::find_if(state.received->item_colors, [&](const auto& entry) {
                return entry.part == part && entry.color == color && !item_editor_palette_asset(entry.palette).empty();
            });
            if (found == state.received->item_colors.end()) { return reject("Item color is unavailable"); }
            if (state.item_model_part >= 0 || state.item_model_popup_open) {
                if (!publish_appearance_item_model_options(state, -1, 0, {}, false, false, error)) { return reject(error); }
            }
            state.item_color_part = part;
            state.item_color_channel = color;
            ++state.item_ui_revision;
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        if (item_select_color) {
            int32_t color = -1;
            if (invocation.args.size() != 1 || state.item_color_part < -1
                || !parse_int(command_arg_string(invocation.args, 0), color)) {
                return reject("Invalid Item color channel");
            }
            const auto found = std::ranges::find_if(state.received->item_colors, [&](const auto& entry) {
                return entry.part == state.item_color_part && entry.color == color;
            });
            if (found == state.received->item_colors.end()) { return reject("Item color channel is unavailable"); }
            state.item_color_channel = color;
            ++state.item_ui_revision;
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        if (item_apply_color || item_inherit_color) {
            if (state.item_color_part < -1) { return reject("Open an Item color channel before editing"); }
            int32_t value = 255;
            if (item_apply_color) {
                if (invocation.args.size() != 1 || !parse_int(command_arg_string(invocation.args, 0), value)
                    || value < 0 || value >= item_editor_palette_cell_count) {
                    return reject("Invalid Item color value");
                }
            } else if (!invocation.args.empty() || state.item_color_part < 0) {
                return reject("Global Item colors cannot inherit");
            }
            const std::array<std::string, 3> storage{
                std::to_string(state.item_color_part), std::to_string(state.item_color_channel), std::to_string(value)};
            return backend.execute_command("object.item.set_color", {storage[0], storage[1], storage[2]}, context);
        }
        constexpr std::string_view list = "item.appearance.models";
        if (invocation.args.size() != 3 || command_arg_string(invocation.args, 0) != list) { return reject("Invalid Item model activation"); }
        const auto key = command_arg_string(invocation.args, 1);
        int32_t index = -1;
        const auto rows = ui_v1_host().rows(list);
        if (!parse_int(command_arg_string(invocation.args, 2), index) || index < 0 || size_t(index) >= rows.size()
            || rows[size_t(index)].key != key || !state.item_model_options_ready || state.item_model_part < 0
            || size_t(index) >= state.item_model_options.size()
            || std::to_string(state.item_model_options[size_t(index)].value) != key) {
            return reject("Stale Item model selection");
        }
        const auto part = std::to_string(state.item_model_part);
        const auto packed = std::to_string(state.item_model_options[size_t(index)].packed_value);
        auto result = backend.execute_command("object.item.set_model_part", {part, packed}, context);
        if (result.ok() || result.status == CommandStatus::pending) {
            const auto kept = state.item_model_options;
            if (!publish_appearance_item_model_options(state, state.item_model_part, state.item_model_axis, kept, true, false, error)) {
                return reject(error);
            }
        }
        return result;
    }
    const bool part_open = invocation.command_id == "toolset.creature.body_parts.activate";
    const bool part_select = invocation.command_id == "toolset.creature.body_parts.option.activate";
    const bool part_close = invocation.command_id == "toolset.creature.body_parts.close";
    if (part_open || part_select || part_close) {
        auto& state = widget.appearance_view;
        if (context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
            || demand.phase != Phase::installed || !owns(widget, demand) || !selected(widget, workspace, demand)
            || !appearance_presentations_current(state) || !state.received || !state.received->body_candidate_source || !state.received->body_options_source) { return reject(); }
        std::string error;
        if (part_close) {
            if (!invocation.args.empty() || !publish_appearance_body_options(state, -1, {}, false, error)) { return reject(error); }
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        const std::string_view list = part_open ? "creature.appearance.body_parts" : "creature.appearance.body_part_options";
        if (invocation.args.size() != 3 || command_arg_string(invocation.args, 0) != list) { return reject("Invalid body list activation"); }
        const auto key = command_arg_string(invocation.args, 1);
        const auto text = command_arg_string(invocation.args, 2);
        int32_t index = -1;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), index);
        const auto rows = ui_v1_host().rows(list);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || index < 0 || size_t(index) >= rows.size() || rows[size_t(index)].key != key) { return reject("Stale body list selection"); }
        if (part_open) {
            if (size_t(index) >= state.received->parts.size()) { return reject(); }
            const auto part = state.received->parts[size_t(index)].part;
            close_appearance_selector(state);
            clear_color_editor(state);
            if (!publish_appearance_body_options(state, state.body_part == part ? -1 : part, {}, false, error)) { return reject(error); }
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        if (!state.body_options_ready || state.body_part < 0 || size_t(index) >= state.body_options.size()) { return reject("Body options are unavailable"); }
        const auto part = std::to_string(state.body_part);
        const auto value = std::to_string(state.body_options[size_t(index)].id);
        auto result = backend.execute_command("object.creature.set_body_part", {part, value}, context);
        if (result.ok() || result.status == CommandStatus::pending) {
            if (!publish_appearance_body_options(state, -1, {}, false, error)) { return reject(error); }
        }
        return result;
    }
    const bool item_model = invocation.command_id == "object.item.set_model_part";
    const bool item_reset = invocation.command_id == "toolset.item.appearance.reset_model";
    const bool item_reset_all = invocation.command_id == "toolset.item.appearance.reset_models";
    const bool item_color = invocation.command_id == "object.item.set_color";
    const bool item_edit = item_model || item_reset || item_reset_all || item_color;
    const bool body = invocation.command_id == "object.creature.set_body_part";
    const bool accessory = invocation.command_id == "object.creature.set_accessory";
    const bool color = invocation.command_id == "object.creature.set_color";
    const bool door = invocation.command_id == "object.door.set_appearance";
    const size_t expected_args = item_color                                      ? 3u
        : item_reset_all                                                         ? 0u
        : (item_reset || (!item_edit && !door && !color && !accessory && !body)) ? 1u
                                                                                 : 2u;
    if ((!item_edit && !door && !color && !accessory && !body && invocation.command_id != "object.set_appearance")
        || invocation.args.size() != expected_args
        || (item_edit && demand.object.type != ObjectType::item)
        || ((color || accessory || body) && demand.object.type != ObjectType::creature)
        || (!item_edit && (door ? demand.object.type != ObjectType::door : demand.object.type != ObjectType::creature && demand.object.type != ObjectType::placeable))
        || context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()) { return reject(); }
    std::array<int32_t, 3> values{};
    for (size_t i = 0; i < invocation.args.size(); ++i) {
        const auto text = command_arg_string(invocation.args, i);
        if (accessory && i == 0) {
            if (text != "wings" && text != "tail") { return reject("Unknown Creature accessory"); }
            values[0] = text == "wings" ? 0 : 1;
            continue;
        }
        const int32_t minimum = item_color && i == 0 ? -1 : 0;
        if (!parse_int(text, values[i]) || values[i] < minimum) {
            return reject("Appearance selectors require valid integers");
        }
    }
    auto* authoring = backend.server_authoring();
    auto* views = backend.server_views();
    const auto& received = widget.appearance_view.received;
    if (!authoring || !views || !received
        || (!item_edit && (!received->fields[0] || !received->candidate_source))
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled && authoring->phase != BrowserAuthoringPhase::disconnected)
        || authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit || authoring->record_edit
        || authoring->array_edit || authoring->string_edit || authoring->spatial_edit || authoring->variable_edit
        || authoring->placement_edit || authoring->tile_edit || authoring->member_edit
        || !same_session(backend.server_session(), *views, demand)) { return reject(); }
    const auto* manifest = browser_information(*views, demand.manifest_request);
    const auto* metadata = find(*views, demand.manifest_request);
    const auto* rules = browser_rule_catalogues(*views, demand.rules_request);
    if (!manifest || manifest->generation != demand.manifest_generation
        || !metadata || metadata->accepted.key.context != demand.information_context
        || !rules || rules->manifest().generation != demand.rules_generation
        || rules->manifest().context != demand.rules_context) { return reject("Appearance metadata changed; reload the current view"); }
    BrowserIntegerEdit edit;
    edit.publication = demand.publication;
    uint32_t source = received->candidate_source;
    int32_t property = 0;
    int32_t current_value = received->fields[0] ? received->fields[0]->value : 0;
    std::vector<int32_t> candidate_args{values[0], values[1]};
    if (item_model) {
        const auto row = std::ranges::find(received->item_parts, values[0], &ItemEditorPart::part);
        if (!received->item_model_candidate_source || row == received->item_parts.end() || values[1] > 255) {
            return reject("Item model part is unavailable");
        }
        if (row->value == values[1]) {
            return {CommandStatus::noop, "Item model part is already set", CommandOutputChannel::none};
        }
        source = received->item_model_candidate_source;
        property = values[0] + 1;
        current_value = row->value;
    } else if (item_reset || item_reset_all) {
        if (!received->item_reset_candidate_source || received->item_parts.empty()) {
            return reject("Item model reset is unavailable");
        }
        if (item_reset) {
            const auto row = std::ranges::find(received->item_parts, values[0], &ItemEditorPart::part);
            if (row == received->item_parts.end() || row->split_model_variation) {
                return reject("Invalid Item variation reset");
            }
            if (row->value == row->reset_value) {
                return {CommandStatus::noop, "Item variation is already reset", CommandOutputChannel::none};
            }
            property = values[0] + 2;
            candidate_args = {values[0]};
        } else {
            if (std::ranges::any_of(received->item_parts, &ItemEditorPart::split_model_variation)) {
                return reject("Invalid Item variation reset");
            }
            if (std::ranges::all_of(received->item_parts, [](const auto& row) { return row.value == row.reset_value; })) {
                return {CommandStatus::noop, "Item variations are already reset", CommandOutputChannel::none};
            }
            property = 1;
            candidate_args = {-1};
        }
        if (widget.appearance_view.item_model_part >= 0 || widget.appearance_view.item_model_popup_open) {
            std::string close_error;
            if (!publish_appearance_item_model_options(widget.appearance_view, -1, 0, {}, false, false, close_error)) {
                return reject(close_error);
            }
        }
        source = received->item_reset_candidate_source;
        current_value = 0;
    } else if (item_color) {
        const auto row = std::ranges::find_if(received->item_colors, [&](const auto& entry) {
            return entry.part == values[0] && entry.color == values[1];
        });
        if (!received->item_color_candidate_source || row == received->item_colors.end()
            || (values[2] != 255 && values[2] >= item_editor_palette_cell_count)
            || (values[2] == 255 && values[0] < 0)) {
            return reject("Item color is unavailable");
        }
        if (row->stored_value == values[2]) {
            return {CommandStatus::noop, "Item color is already set", CommandOutputChannel::none};
        }
        source = received->item_color_candidate_source;
        property = (values[0] + 1) * 6 + values[1] + 1;
        current_value = row->stored_value;
        candidate_args = {values[0], values[1], values[2]};
    } else if (color) {
        const auto row = std::ranges::find(received->colors, values[0], &AppearanceColorValue::color);
        if (!received->color_candidate_source || row == received->colors.end()) { return reject("Creature color is unavailable"); }
        source = received->color_candidate_source;
        property = values[0] + 1;
        current_value = row->value;
    } else if (accessory) {
        const auto& field = received->fields[size_t(values[0] + 1)];
        if (!received->accessory_candidate_source || !field) { return reject("Creature accessory is unavailable"); }
        source = received->accessory_candidate_source;
        property = values[0] + 1;
        current_value = field->value;
    } else if (body) {
        const auto row = std::ranges::find(received->parts, values[0], &AppearancePartValue::part);
        if (!received->body_candidate_source || row == received->parts.end()) { return reject("Body part is unavailable"); }
        source = received->body_candidate_source;
        property = values[0] + 1;
        current_value = row->value;
    }
    edit.choice = BrowserIntegerChoiceLease{source, property, current_value};
    edit.candidate = BrowserRecordCandidate{demand.selection.session_directory, demand.selection.catalog_generation,
        demand.inventory_request ? demand.inventory_request : demand.selection.area_request,
        demand.manifest_request, demand.rules_request, 0, 0,
        {{demand.object, source, uint8_t(smalls::PropsetClient::toolset), std::move(candidate_args)}}};
    if (!current_browser_appearance_edits(edit, demand, widget, workspace)) { return reject(); }
    // Release only this presentation's subscription; copied displayed values
    // remain fenced by the publication and root sequence until reconciliation.
    if (demand.request) {
        const auto* row = find(*views, demand.request);
        if (!row || !matches(*row, demand)) { return reject("Appearance subscription changed"); }
        std::string error;
        if (!close_browser_views(*views, {&demand.request, 1}, now, error)) { return reject(error); }
        demand.request = 0;
    }
    demand.subscription_released = true;
    authoring->integer_edit = std::move(edit);
    return {CommandStatus::pending, "Preparing appearance on server", CommandOutputChannel::none};
}

bool begin_browser_appearances(const BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchAppearanceBinding> bindings,
    uint64_t now, BrowserAppearances& output, std::string& error, uint64_t inventory_request)
{
    const auto target = object_workbench_target(widget, workspace);
    ERRARE("[client/appearance-demand] begin owner {} schema request {} rules request {}", target.object.to_ull(), manifest_request, rules_request);
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Appearance requires a connection reset");
        require_with_context(workspace.read_only && target.external && target.details_ready && target.matches_active_tab && (target.area_tab || target.preview_tab)
                && target.surface == ObjectWorkbenchSurface::appearance && (inventory_request || browser_selected_object(viewer, presentation) == target.object),
            "Appearance requires the selected external object workbench");
        const auto selection = capture_browser_area_selection(session, views, viewer, presentation, workspace.active_tab()->detail, inventory_request ? browser_selected_object(viewer, presentation) : target.object);
        require_with_context(selection.has_value(), "Appearance owner is not a current server root or Area member");
        require_with_context(views.discovered && (views.capabilities & capabilities) == capabilities, "Server Appearance capabilities are unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        const auto* metadata = find(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require_with_context(manifest && metadata && rules, "Appearance requires live information and rules manifests");
        require_with_context(widget.appearance_view.external && widget.appearance_view.appearance_object == target.object
                && widget.appearance_view.appearance_publication != UINT64_MAX,
            "Appearance publication is unavailable or exhausted");
        BrowserAppearances next{.phase = Phase::loading, .selection = *selection, .area = presentation.area, .object = target.object, .inventory_request = inventory_request, .language = widget.toolset_language, .tab_id = workspace.active_tab_id(), .information_context = metadata->accepted.key.context, .rules_context = rules->manifest().context, .manifest_request = manifest_request, .manifest_generation = manifest->generation, .rules_request = rules_request, .rules_generation = rules->manifest().generation, .started_ms = now, .root_publication = widget.object_details_publication};
        if (!select_workbench_appearances(bindings, *manifest, {&target.object, 1}, next.language, next.selections, error)) { return false; }
        if (inventory_request) { bind_inventory(views, next); }
        next.bindings.assign(bindings.begin(), bindings.end());
        if (!cancel_browser_appearances(session, views, widget, now, output, error)) { return false; }
        changed = true;
        if (!publish_appearance_presentations({}, widget.appearance_view, target, error)) { throw std::runtime_error(error_with_context(error)); }
        next.publication = widget.appearance_view.appearance_publication;
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (changed) {
            output.phase = Phase::reset_required;
            output.diagnostic = error;
        }
        return false;
    }
}

BrowserAppearancesPhase advance_browser_appearances(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, uint64_t now, BrowserAppearances& output)
{
    if (output.phase == Phase::idle || output.phase == Phase::reset_required) { return output.phase; }
    ERRARE("[client/appearance-demand] advance world {} owner {} request {} phase {}",
        output.selection.context.world, output.selection.object.to_ull(), output.request, int(output.phase));
    std::string error;
    if (!owns(widget, output) || !selected(widget, workspace, output)) {
        (void)cancel_browser_appearances(session, views, widget, now, output, error);
        return output.phase;
    }
    if (output.phase == Phase::failed) { return output.phase; }
    try {
        require_with_context(current(session, views, viewer, presentation, workspace, output), "Appearance session, source, scene or metadata was replaced");
        if (output.subscription_released) {
            advance_item_model_options(session, views, widget, output, now);
            advance_body_options(session, views, widget, output, now);
            advance_options(session, views, widget, output, now);
            return output.phase;
        }
        if (!output.request) {
            lease(output.started_ms, now);
            if (browser_records_waiting(views)) { return output.phase; }
            if (!open_browser_records(session, views, output.inventory_request ? output.inventory_request : output.selection.area_request, output.manifest_request, output.rules_request,
                    output.selections, now, output.request, error)) { throw std::runtime_error(error_with_context(error)); }
            return output.phase;
        }
        const auto* row = find(views, output.request);
        require_with_context(row && matches(*row, output) && !row->cancelled, "Appearance request was replaced or cancelled");
        if (output.phase == Phase::installed) {
            require_with_context((row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                    && row->accepted.key.context.sequence == output.selection.context.sequence
                    && appearance_presentations_current(widget.appearance_view),
                "Installed Appearance interest or list publication was invalidated");
            if (row->phase == BrowserViewPhase::applying) { lease(row->progress_ms, now); }
            const bool need_item_models = widget.appearance_view.item_model_popup_open
                && widget.appearance_view.item_model_part >= 0 && !widget.appearance_view.item_model_options_ready;
            if (row->phase == BrowserViewPhase::live && (options_needed(widget.appearance_view) || widget.appearance_view.body_part >= 0 || need_item_models)) {
                if (!close_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
                output.request = 0;
                output.subscription_released = true;
                advance_item_model_options(session, views, widget, output, now);
                advance_body_options(session, views, widget, output, now);
                advance_options(session, views, widget, output, now);
            }
            return output.phase;
        }
        lease(row->progress_ms, now);
        require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready,
            "Appearance interest was rejected or invalidated");
        if (row->phase != BrowserViewPhase::ready || !views.outgoing.empty()) { return output.phase; }
        InformationRecordsView received;
        if (!build_browser_record_values(views, output.request, received, error)) { throw std::runtime_error(error_with_context(error)); }
        auto request = row->accepted;
        request.op = ViewInterestOp::open;
        request.key.context = {output.selection.context.world, 0, 0};
        request.source_sequence = output.selection.context.sequence;
        request.records = output.selections;
        std::vector<WorkbenchAppearance> values;
        if (!build_workbench_appearances(output.bindings, *browser_information(views, output.manifest_request), request, received, values, error)
            || !publish_appearance_presentations(values, widget.appearance_view, object_workbench_target(widget, workspace), error)) {
            throw std::runtime_error(error_with_context(error));
        }
        output.publication = widget.appearance_view.appearance_publication;
        std::vector<uint64_t> retained;
        for (const auto& other : views.rows) {
            if (other.kind == ViewKind::information_records && other.phase == BrowserViewPhase::live) { retained.push_back(other.request); }
        }
        if (!install_browser_views(views, {&output.request, 1}, now, error, retained)) { throw std::runtime_error(error_with_context(error)); }
        output.phase = Phase::installed;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        const bool show = owns(widget, output) && selected(widget, workspace, output);
        bool reset = false;
        try {
            reset = !release(session, views, widget, now, output, error);
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        if (show) { widget.appearance_view.appearance_diagnostic = output.diagnostic; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_appearances(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now, BrowserAppearances& output, std::string& error)
{
    ERRARE("[client/appearance-demand] cancel owner {} request {}", output.selection.object.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Appearance requires a connection reset");
        if (!release(session, views, widget, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        if (owns(widget, output)) { widget.appearance_view.appearance_diagnostic = error; }
        return false;
    }
}
} // namespace nw::toolset
