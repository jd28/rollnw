#include "browser_classes.hpp"

#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using Phase = BrowserClassesPhase;
using namespace server;

const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}
bool owns(const ObjectWorkbenchViewState& widget, const BrowserClasses& demand)
{
    const auto& classes = widget.creature_view.creature_class_presentation;
    return demand.publication && widget.creature_view.creature_class_publication == demand.publication
        && classes.read_only && classes.object == demand.selection.object
        && widget.object_details.external && widget.object_details.object == demand.selection.object
        && widget.object_details_publication == demand.root_publication && widget.active_object_tab_id == demand.tab_id;
}
bool selected(const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserClasses& demand)
{
    const auto target = object_workbench_target(widget, workspace);
    const auto* tab = workspace.active_tab();
    return workspace.read_only && target.external && target.details_ready && target.matches_active_tab
        && tab && tab->kind == (demand.area.type == ObjectType::area ? WorkspaceTabKind::area : WorkspaceTabKind::preview)
        && target.surface == ObjectWorkbenchSurface::classes && target.object == demand.selection.object
        && workspace.active_tab_id() == demand.tab_id && widget.toolset_language == demand.language;
}
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserClasses& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}
bool current(const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, const WorkspaceState& workspace, const BrowserClasses& demand)
{
    const auto* tab = workspace.active_tab();
    const auto* manifest = browser_information(views, demand.manifest_request);
    const auto* metadata = find(views, demand.manifest_request);
    const auto* rules = browser_rule_catalogues(views, demand.rules_request);
    return tab && views.discovered && (views.capabilities & read_information_views)
        && browser_area_selection_current(session, views, viewer, presentation, tab->detail, demand.selection)
        && browser_selected_object(viewer, presentation) == demand.selection.object
        && manifest && manifest->generation == demand.manifest_generation
        && metadata && metadata->accepted.key.context == demand.manifest_context
        && rules && rules->manifest().generation == demand.rules_generation && rules->manifest().context == demand.rules_context;
}
bool matches(const BrowserView& row, const BrowserClasses& demand)
{
    return row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.requested_scope == demand.area && !row.inventory_request && row.manifest_request == demand.manifest_request
        && row.rules_request == demand.rules_request && row.record_selections.size() == 1 && row.record_selections[0] == demand.record
        && row.accepted.catalogue_generation == demand.rules_generation
        && row.accepted.propset_generation == demand.manifest_generation
        && row.accepted.manifest_subscription == demand.manifest_context.subscription;
}
void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/classes-demand] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Classes acquisition or acknowledgement timed out");
}
bool release(const BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    uint64_t now, BrowserClasses& demand, std::string& error)
{
    if (owns(widget, demand)) {
        widget.creature_view.creature_class_presentation = {.object = demand.selection.object, .read_only = true};
    }
    if (same_session(session, views, demand)) {
        if (const auto* row = find(views, demand.request)) {
            require_with_context(matches(*row, demand), "Classes cleanup request belongs to another consumer");
            if (!close_browser_views(views, {&demand.request, 1}, now, error)) { return false; }
        }
    }
    demand.request = 0;
    return true;
}
} // namespace

bool build_received_class_presentations(const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, std::span<CreatureClassPresentationSnapshot> output, std::string& error)
{
    using smalls::DataValueType;
    ERRARE("[client/classes-records] build selections={}", input.results.size());
    error.clear();
    try {
        require_with_context(output.size() == input.results.size(), "Classes output count differs from selected records");
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<CreatureClassPresentationSnapshot> staged;
        staged.reserve(input.results.size());
        for (const auto& result : input.results) {
            require_with_context(result.selection.owner.type == ObjectType::creature && result.selection.client == 2
                    && result.selection.arguments.empty() && result.total <= smalls::propset_snapshot_page_limit,
                "Classes requires bounded toolset Creature records without arguments");
            const auto& columns = manifest.views[result.selection.view - 1].records.columns;
            const auto column = [&](std::string_view name, DataValueType type) {
                uint32_t offset = 0;
                for (const auto& value : columns) {
                    if (value.name == name) {
                        require_with_context(value.type == type && !value.fixed_array, "Classes column has incompatible type: " + std::string{name});
                        return offset;
                    }
                    if (value.type == type) { offset += value.extent; }
                }
                throw std::runtime_error(error_with_context("Classes column is missing: " + std::string{name}));
            };
            const auto slot = column("slot", DataValueType::integer), id = column("class_id", DataValueType::integer),
                       level = column("level", DataValueType::integer), minimum = column("minimum", DataValueType::integer),
                       maximum = column("maximum", DataValueType::integer), removable = column("removable", DataValueType::boolean), editable = column("editable", DataValueType::boolean),
                       label = column("label", DataValueType::string), schema = column("schema", DataValueType::string),
                       level_field = column("level_field", DataValueType::string), identity_field = column("identity_field", DataValueType::string),
                       choice_source = column("choice_source", DataValueType::string), choice_property = column("choice_property", DataValueType::integer),
                       choice_current = column("choice_current", DataValueType::integer);
            CreatureClassPresentationSnapshot snapshot{.object = result.selection.owner, .status = ObjectDetailsStatus::ready, .read_only = true};
            snapshot.rows.reserve(result.total);
            for (const auto& page : result.pages) {
                const auto count = result.total; // This adapter accepts at most one bounded page.
                for (uint32_t i = 0; i < count; ++i) {
                    const auto integer = [&](uint32_t field) { return page.integers[field * count + i]; };
                    const auto string = [&](uint32_t field) -> const std::string& { return page.strings[field * count + i]; };
                    CreatureClassPresentationRow row;
                    row.slot = integer(slot);
                    row.class_id = integer(id);
                    row.level = integer(level);
                    row.minimum_level = integer(minimum);
                    row.maximum_level = integer(maximum);
                    row.level_editable = page.booleans[editable * count + i] != 0;
                    row.removable = page.booleans[removable * count + i] != 0;
                    require_with_context(row.slot >= 0 && ((row.class_id == -1 && row.level == 0) || (row.class_id >= 0 && row.level > 0))
                            && row.minimum_level <= row.maximum_level
                            && std::ranges::none_of(snapshot.rows, [&](const auto& prior) { return prior.slot == row.slot; })
                            && std::ranges::none_of(snapshot.available_slots, [&](const auto& prior) { return prior.slot == row.slot; }),
                        "Invalid or repeated Classes slot or bounds");
                    const auto type = std::ranges::find(manifest.schemas, string(schema), &PropsetSchema::name);
                    require_with_context(type != manifest.schemas.end() && type->object_type == ObjectType::creature, "Classes schema is unavailable or incompatible");
                    const auto resolve = [&](const std::string& name) {
                        const auto field = std::ranges::find(type->fields, name, &PropsetSchemaField::name);
                        require_with_context(field != type->fields.end() && field->primitive == smalls::PropsetPrimitive::integer
                                && field->shape == smalls::PropsetFieldShape::fixed_array && uint32_t(row.slot) < field->extent,
                            "Classes field is unavailable or incompatible");
                        return uint32_t(field - type->fields.begin() + 1);
                    };
                    row.authored_schema = uint32_t(type - manifest.schemas.begin() + 1);
                    row.authored_level_field = resolve(string(level_field));
                    row.authored_identity_field = resolve(string(identity_field));
                    require_with_context(row.authored_level_field != row.authored_identity_field, "Classes level and identity fields must differ");
                    const auto provider = std::ranges::find(manifest.views, string(choice_source), &PropsetInformationView::name);
                    require_with_context(provider != manifest.views.end(), "Classes choice provider is unavailable");
                    row.choice_source = uint32_t(provider - manifest.views.begin() + 1);
                    row.choice_property = integer(choice_property);
                    row.choice_current = integer(choice_current);
                    require_with_context(row.choice_current >= 0 && (row.class_id >= 0 || (!row.level_editable && !row.removable)), "Invalid Classes empty-slot policy or current choice");
                    const WorkbenchChoiceSelection choice{result.selection.owner, row.choice_source, row.choice_property};
                    InformationRecordSelection selected;
                    if (!select_workbench_choices(manifest, {&choice, 1}, {&selected, 1}, error)) { return false; }
                    const auto append = [&](std::string_view text) {
                        PropertyTextSlice slice{uint32_t(snapshot.text.size()), uint32_t(text.size())};
                        snapshot.text.append(text);
                        return slice;
                    };
                    row.label = append(string(label));
                    row.value = append(std::to_string(row.level));
                    (row.class_id < 0 ? snapshot.available_slots : snapshot.rows).push_back(row);
                }
            }
            staged.push_back(std::move(snapshot));
        }
        for (size_t i = 0; i < staged.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool begin_browser_classes(const BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchInformationBinding> bindings,
    uint64_t now, BrowserClasses& output, std::string& error)
{
    const auto target = object_workbench_target(widget, workspace);
    ERRARE("[client/classes-demand] begin owner {} manifest request {}", target.object.to_ull(), manifest_request);
    error.clear();
    try {
        require_with_context(output.phase != Phase::reset_required, "Classes requires a connection reset");
        const auto* tab = workspace.active_tab();
        require_with_context(workspace.read_only && target.external && target.details_ready && target.matches_active_tab
                && tab && tab->kind == (presentation.area.type == ObjectType::area ? WorkspaceTabKind::area : WorkspaceTabKind::preview)
                && target.surface == ObjectWorkbenchSurface::classes && target.object.type == ObjectType::creature
                && browser_selected_object(viewer, presentation) == target.object,
            "Classes requires the selected external Creature workbench");
        const auto selection = capture_browser_area_selection(session, views, viewer, presentation, workspace.active_tab()->detail, target.object);
        require_with_context(selection.has_value(), "Classes owner is not a current server root or Area member");
        require_with_context(views.discovered && (views.capabilities & read_information_views), "Server named information capability is unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        const auto* metadata = find(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require_with_context(manifest && metadata && rules, "Classes requires live information and rules manifests");
        require_with_context(widget.creature_view.creature_class_publication != UINT64_MAX, "Classes publication is exhausted");
        BrowserClasses next{.phase = Phase::loading, .selection = *selection, .area = presentation.area, .language = widget.toolset_language, .manifest_context = metadata->accepted.key.context, .rules_context = rules->manifest().context, .tab_id = workspace.active_tab_id(), .manifest_request = manifest_request, .manifest_generation = manifest->generation, .rules_request = rules_request, .rules_generation = rules->manifest().generation, .started_ms = now, .root_publication = widget.object_details_publication};
        const auto binding = std::ranges::find(bindings, ObjectWorkbenchSurface::classes, &WorkbenchInformationBinding::surface);
        require_with_context(binding != bindings.end(), "Classes has no installed UI binding");
        const auto view = std::ranges::find(manifest->views, binding->view, &PropsetInformationView::name);
        require_with_context(view != manifest->views.end(), "Classes record view is unavailable");
        next.record = {target.object, uint32_t(view - manifest->views.begin() + 1), 2, {}};
        if (!validate_record_selections(*manifest, {&next.record, 1}, error)) { return false; }
        CreatureClassPresentationSnapshot placeholder{.object = target.object, .diagnostic = "Loading Classes...", .read_only = true};
        if (!cancel_browser_classes(session, views, widget, now, output, error)) { return false; }
        widget.creature_view.creature_class_presentation = std::move(placeholder);
        next.publication = ++widget.creature_view.creature_class_publication;
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserClassesPhase advance_browser_classes(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, uint64_t now, BrowserClasses& output)
{
    if (output.phase == Phase::idle || output.phase == Phase::reset_required) { return output.phase; }
    ERRARE("[client/classes-demand] advance world {} owner {} request {} phase {}",
        output.selection.context.world, output.selection.object.to_ull(), output.request, int(output.phase));
    std::string error;
    if (!owns(widget, output) || !selected(widget, workspace, output)) {
        (void)cancel_browser_classes(session, views, widget, now, output, error);
        return output.phase;
    }
    if (output.phase == Phase::failed) { return output.phase; }
    try {
        require_with_context(current(session, views, viewer, presentation, workspace, output), "Classes session, source, scene or manifest was replaced");
        if (!output.request) {
            lease(output.started_ms, now);
            if (browser_records_waiting(views)) { return output.phase; }
            if (!open_browser_records(session, views, output.selection.area_request, output.manifest_request, output.rules_request,
                    {&output.record, 1}, now, output.request, error)) { throw std::runtime_error(error_with_context(error)); }
            return output.phase;
        }
        const auto* row = find(views, output.request);
        require_with_context(row && matches(*row, output) && !row->cancelled, "Classes request was replaced or cancelled");
        if (output.phase == Phase::installed) {
            require_with_context((row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                    && row->accepted.key.context.sequence == output.selection.context.sequence,
                "Installed Classes interest was invalidated");
            if (row->phase == BrowserViewPhase::applying) { lease(row->progress_ms, now); }
            return output.phase;
        }
        lease(row->progress_ms, now);
        require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready,
            "Classes interest was rejected or invalidated");
        if (row->phase != BrowserViewPhase::ready || !views.outgoing.empty()) { return output.phase; }
        InformationRecordsView received;
        if (!build_browser_record_values(views, output.request, received, error)) { throw std::runtime_error(error_with_context(error)); }
        require_with_context(received.results.size() == 1 && received.results[0].selection == output.record, "Classes receipt does not match the selected record view");
        ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {received.context.world, 0, 0}}, output.request};
        if (output.area.type == ObjectType::area) {
            request.area = output.area;
        } else {
            request.object = output.area;
        }
        request.source_sequence = output.selection.context.sequence;
        request.propset_generation = output.manifest_generation;
        request.manifest_subscription = output.manifest_context.subscription;
        request.catalogue_generation = output.rules_generation;
        request.records = {output.record};
        std::array<CreatureClassPresentationSnapshot, 1> next;
        if (!build_received_class_presentations(*browser_information(views, output.manifest_request), request, received, next, error)) { throw std::runtime_error(error_with_context(error)); }
        widget.creature_view.creature_class_presentation = std::move(next[0]);
        if (!install_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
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
        if (show) {
            auto& classes = widget.creature_view.creature_class_presentation;
            classes.status = ObjectDetailsStatus::invalid_data;
            classes.diagnostic = output.diagnostic;
        }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_classes(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now, BrowserClasses& output, std::string& error)
{
    ERRARE("[client/classes-demand] cancel owner {} request {}", output.selection.object.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Classes requires a connection reset");
        if (!release(session, views, widget, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::toolset
