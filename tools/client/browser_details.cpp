#include "browser_details.hpp"

#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <utility>

namespace nw::toolset {
namespace {
using Phase = BrowserDetailsPhase;
using namespace server;

const BrowserView* inventory(const BrowserViews& views, const BrowserDetails& demand)
{
    const auto row = std::ranges::find(views.rows, demand.inventory_request, &BrowserView::request);
    return demand.inventory_request && row != views.rows.end() ? &*row : nullptr;
}
bool current_inventory(const BrowserViews& views, const BrowserDetails& demand)
{
    if (!demand.inventory_request) { return true; }
    const auto* row = inventory(views, demand);
    return row && row->phase == BrowserViewPhase::live && !row->cancelled
        && (row->kind == server::ViewKind::inventory_pages || row->kind == server::ViewKind::lists)
        && row->parent == demand.selection.area_request && row->requested_scope == demand.area
        && row->accepted.key.context == demand.inventory_context;
}

void bind_inventory(const BrowserViews& views, BrowserDetails& demand)
{
    ERRARE("[client/details] page {} placed owner {} Item {}", demand.inventory_request,
        demand.selection.object.to_ull(), demand.object.to_ull());
    const auto* row = inventory(views, demand);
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

ObjectInspectionSelection inspection(const BrowserDetails& demand)
{
    return {demand.object, ObjectInspectionSurface::details, demand.language};
}
bool owns(const ObjectWorkbenchViewState& widget, const BrowserDetails& demand)
{
    return demand.publication && widget.object_details_publication == demand.publication
        && widget.object_details.external && widget.object_details.object == demand.object
        && widget.active_object_tab_id == demand.tab_id;
}
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserDetails& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}
// A retained display changes hands without republishing the old rows. Only
// the newly received records will restore edit authority.
bool transfer_suspended_details(const BrowserSession& session, const BrowserViews& views,
    const ObjectWorkbenchViewState& widget, std::string_view resource, BrowserDetails& previous, BrowserDetails& next)
{
    if (previous.phase != Phase::suspended || !owns(widget, previous)
        || !same_session(session, views, previous) || previous.object != next.object
        || previous.tab_id != next.tab_id || previous.language != next.language
        || previous.selection.service_generation != next.selection.service_generation
        || widget.object_resource != resource) { return false; }
    next.publication = std::exchange(previous.publication, 0);
    return true;
}

bool current_root(const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, const ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, const BrowserDetails& demand)
{
    const auto* tab = workspace.active_tab();
    const auto* manifest = browser_information(views, demand.manifest_request);
    const auto* rules = browser_rule_catalogues(views, demand.rules_request);
    constexpr auto capabilities = read_information_views | read_rule_catalogues;
    return tab && tab->kind == (presentation.area.type == ObjectType::area ? WorkspaceTabKind::area : WorkspaceTabKind::preview)
        && tab->id == demand.tab_id && workspace.read_only
        && widget.toolset_language == demand.language && tab->detail == widget.object_resource
        && (views.capabilities & capabilities) == capabilities
        && browser_area_selection_current(session, views, viewer, presentation, tab->detail, demand.selection)
        && browser_selected_object(viewer, presentation) == demand.selection.object
        && manifest && manifest->generation == demand.manifest_generation
        && rules && rules->manifest().generation == demand.rules_generation;
}
bool current_root(const BrowserSession& session, const BrowserViews& views,
    const BrowserModulePresentation& presentation, const ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, const BrowserDetails& demand)
{
    const auto* tab = workspace.active_tab();
    const auto* manifest = browser_information(views, demand.manifest_request);
    const auto* rules = browser_rule_catalogues(views, demand.rules_request);
    const auto row = std::ranges::find(views.rows, presentation.request, &BrowserView::request);
    constexpr auto capabilities = read_information_views | read_rule_catalogues;
    return workspace.read_only && tab && tab->kind == WorkspaceTabKind::home && tab->id == demand.tab_id
        && tab->detail == widget.object_resource && widget.toolset_language == demand.language
        && browser_module_presentation_current(session, views, presentation)
        && row != views.rows.end() && row->phase == BrowserViewPhase::live
        && row->language == demand.language && presentation.details.object.type == ObjectType::module
        && demand.area == presentation.details.object && demand.object == demand.area
        && demand.selection.object == demand.object && !demand.inventory_request
        && demand.selection.area_request == presentation.request && demand.selection.context == presentation.context
        && same_session(session, views, demand) && kernel::services().generation() == demand.selection.service_generation
        && (views.capabilities & capabilities) == capabilities
        && manifest && manifest->generation == demand.manifest_generation
        && rules && rules->manifest().generation == demand.rules_generation;
}

bool current(const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, const ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, const BrowserDetails& demand)
{
    return current_root(session, views, viewer, presentation, widget, workspace, demand) && current_inventory(views, demand);
}

bool matches(const BrowserView& row, const BrowserDetails& demand, std::span<const InformationRecordSelection> selections)
{
    return row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.requested_scope == demand.area && row.inventory_request == demand.inventory_request
        && row.manifest_request == demand.manifest_request && row.rules_request == demand.rules_request
        && row.accepted.propset_generation == demand.manifest_generation
        && row.accepted.catalogue_generation == demand.rules_generation
        && std::ranges::equal(row.record_selections, selections);
}
void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/details] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Details acquisition or acknowledgement timed out");
}
bool waiting(const BrowserViews& views, ViewKind kind)
{
    return browser_views_waiting(views, kind);
}
bool placeholder(ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, BrowserDetails& demand,
    std::string diagnostic, bool failed, std::string& error)
{
    const ObjectInspection empty{inspection(demand), {}};
    if (!publish_object_workbench_inspections({&empty, 1}, {}, widget, workspace, error)) { return false; }
    demand.publication = widget.object_details_publication;
    widget.object_details.status = failed ? ObjectDetailsStatus::invalid_data : ObjectDetailsStatus::empty;
    widget.object_details.diagnostic = std::move(diagnostic);
    return true;
}
bool release(const BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, uint64_t now, BrowserDetails& demand, std::string& error)
{
    if (owns(widget, demand) && !publish_object_workbench_inspections({}, {}, widget, workspace, error)) { return false; }
    std::array<uint64_t, 3> requests{};
    size_t count = 0;
    if (same_session(session, views, demand)) {
        const std::array ids{demand.request, demand.text.request, demand.choice.request};
        const std::array selections{std::span<const InformationRecordSelection>{demand.selections},
            std::span<const InformationRecordSelection>{&demand.text.selection, 1},
            std::span<const InformationRecordSelection>{&demand.choice.selection, 1}};
        for (size_t i = 0; i < ids.size(); ++i) {
            const auto id = ids[i];
            if (!id) { continue; }
            ERRARE("[client/details] release request {} child index {}", id, i);
            const auto row = std::ranges::find(views.rows, id, &BrowserView::request);
            if (row == views.rows.end()) { continue; }
            const auto selected = selections[i];
            require_with_context(matches(*row, demand, selected), "Details cleanup request belongs to another consumer");
            requests[count++] = id;
        }
    }
    if (count && !close_browser_views(views, std::span{requests}.first(count), now, error)) { return false; }
    demand.request = 0;
    demand.text = {};
    demand.choice = {};
    return true;
}
const BrowserView& receipt(const BrowserViews& views, const BrowserDetails& demand, uint64_t id, std::span<const InformationRecordSelection> selections, uint64_t now)
{
    const auto row = std::ranges::find(views.rows, id, &BrowserView::request);
    require_with_context(row != views.rows.end() && matches(*row, demand, selections) && !row->cancelled,
        "Details request was replaced or cancelled");
    require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready,
        "Details request was rejected or invalidated");
    lease(row->progress_ms, now);
    return *row;
}
// Published copies have Area lifetime. Close acknowledged temporary interests;
// a child may already have replaced/closed one. Neither case discards the copy.
void retire(BrowserViews& views, const BrowserDetails& demand, uint64_t& id, std::span<const InformationRecordSelection> selections, uint64_t now, std::string& error)
{
    if (!id) { return; }
    const auto row = std::ranges::find(views.rows, id, &BrowserView::request);
    if (row == views.rows.end()) {
        id = 0;
        return;
    }
    require_with_context(matches(*row, demand, selections), "Installed Details request belongs to another consumer");
    if (row->phase == BrowserViewPhase::closing || row->cancelled) {
        id = 0;
        return;
    }
    if (row->phase == BrowserViewPhase::applying) {
        lease(row->progress_ms, now);
        return;
    }
    require_with_context(row->phase == BrowserViewPhase::live, "Installed Details request was invalidated");
    if (views.outgoing.size() >= views.rows.size()) {
        lease(row->progress_ms, now);
        return;
    }
    if (!close_browser_views(views, {&id, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
    id = 0;
}

void close_text(BrowserViews& views, BrowserDetails& demand, uint64_t now)
{
    const auto id = demand.text.request;
    ERRARE("[client/selected-text] close request {} owner {}", id, demand.object.to_ull());
    if (!id) { return; }
    const auto row = std::ranges::find(views.rows, id, &BrowserView::request);
    if (row != views.rows.end()) {
        require_with_context(matches(*row, demand, {&demand.text.selection, 1}), "Text request belongs to another consumer");
        std::string error;
        if (!close_browser_views(views, {&id, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
    }
    demand.text.request = 0;
}
// Called only after the displayed root and retained source page pass their fences.
void advance_text(BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    uint64_t now, BrowserDetails& demand, std::span<const uint64_t> retained_records)
{
    auto& text = demand.text;
    const auto selected = selected_object_workbench_text(widget);
    if (selected != text.selected) {
        close_text(views, demand, now);
        text = {.phase = selected ? Phase::loading : Phase::idle, .selected = selected, .started_ms = now};
        widget.locstring_received.reset();
        widget.locstring_publication = demand.publication;
        widget.locstring_diagnostic = selected ? "Loading text..." : "";
        widget.locstring_panel_rendered = false;
    }
    if (text.phase == Phase::idle || text.phase == Phase::failed) { return; }
    ERRARE("[client/selected-text] owner {} field {} language {} feminine {} request {}", demand.object.to_ull(),
        text.selected->field, uint32_t(text.selected->language), text.selected->feminine, text.request);
    std::string error;
    try {
        if (text.phase == Phase::installed) {
            retire(views, demand, text.request, {&text.selection, 1}, now, error);
            return;
        }
        const auto& manifest = *browser_information(views, demand.manifest_request);
        if (!text.request) {
            lease(text.started_ms, now);
            if (waiting(views, ViewKind::information_records)) { return; }
            if (!select_workbench_text_values(demand.text_bindings, manifest, {&*text.selected, 1}, {&text.selection, 1}, error)
                || !open_browser_records(session, views, demand.inventory_request ? demand.inventory_request : demand.selection.area_request,
                    demand.manifest_request, demand.rules_request, {&text.selection, 1}, now, text.request, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return;
        }
        const auto& row = receipt(views, demand, text.request, {&text.selection, 1}, now);
        if (row.phase != BrowserViewPhase::ready || !views.outgoing.empty()) { return; }
        InformationRecordsView records;
        if (!build_browser_record_values(views, text.request, records, error)) { throw std::runtime_error(error_with_context(error)); }
        auto request = row.accepted;
        request.op = ViewInterestOp::open;
        request.key.context = {demand.selection.context.world, 0, 0};
        request.source_sequence = demand.selection.context.sequence;
        request.records = {text.selection};
        WorkbenchTextValue value;
        if (!build_workbench_text_values(demand.text_bindings, manifest, request, records, {&value, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
        require_with_context(value.selection == text.selected, "Received text differs from the displayed selection");
        widget.locstring_received = std::move(value);
        widget.locstring_publication = demand.publication;
        widget.locstring_diagnostic.clear();
        if (widget.locstring_choose_source) {
            widget.locstring_language = widget.locstring_received->reference ? std::nullopt : std::optional{demand.language};
            widget.locstring_choose_source = false;
        }
        widget.locstring_panel_rendered = false;
        if (!install_browser_views(views, {&text.request, 1}, now, error, retained_records)) { throw std::runtime_error(error_with_context(error)); }
        text.phase = Phase::installed;
    } catch (const std::exception& ex) {
        widget.locstring_received.reset();
        widget.locstring_diagnostic = error_with_context(ex.what());
        widget.locstring_choose_source = false;
        widget.locstring_panel_rendered = false;
        close_text(views, demand, now); // Cleanup failure propagates to root/reset handling.
        text.phase = Phase::failed;
    }
}

void close_choice(BrowserViews& views, BrowserDetails& demand, uint64_t now)
{
    const auto id = demand.choice.request;
    if (!id) { return; }
    const auto row = std::ranges::find(views.rows, id, &BrowserView::request);
    if (row != views.rows.end()) {
        require_with_context(matches(*row, demand, {&demand.choice.selection, 1}), "Choice request belongs to another consumer");
        std::string error;
        if (!close_browser_views(views, {&id, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
    }
    demand.choice.request = 0;
}

// Shares all installed Details/root/page fences; only an explicitly selected
// choice control starts a child request. No transient interest owns native data.
void advance_choices(BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    uint64_t now, BrowserDetails& demand, std::span<const uint64_t> retained_records)
{
    auto& choice = demand.choice;
    std::optional<WorkbenchChoiceSelection> selected;
    int32_t current_option = 0;
    uint64_t publication = demand.publication;
    if (widget.object_workbench_surface == ObjectWorkbenchSurface::details
        && widget.object_details_combobox_row && *widget.object_details_combobox_row < widget.object_details.rows.size()) {
        const auto& row = widget.object_details.rows[*widget.object_details_combobox_row];
        if (row.editor == ObjectDetailsEditorKind::integer_choice && row.authored_choice_source && row.authored_choice_property > 0) {
            selected = {demand.object, row.authored_choice_source, row.authored_choice_property};
            current_option = row.edit_value;
        }
    }
    if (widget.object_workbench_surface == ObjectWorkbenchSurface::classes && widget.creature_class_choice
        && widget.creature_view.creature_class_presentation.read_only) {
        const auto& requested = *widget.creature_class_choice;
        publication = widget.creature_view.creature_class_publication;
        const auto* row = find_creature_class_row(widget.creature_view.creature_class_presentation, requested.slot);
        if (row && requested.object == demand.object && requested.publication == publication
            && requested.class_id == row->class_id && requested.level == row->level
            && row->choice_source && row->choice_property > 0) {
            selected = {demand.object, row->choice_source, row->choice_property};
            current_option = row->choice_current;
        }
    }
    if (selected != choice.selected || (selected && widget.object_details_choices_publication != publication)) {
        close_choice(views, demand, now);
        choice = {.phase = selected ? Phase::loading : Phase::idle, .selected = selected, .started_ms = now};
        widget.object_details_choices.reset();
        widget.object_details_choices_publication = publication;
        widget.object_details_choices_diagnostic = selected ? "Loading choices..." : "";
    }
    if (choice.phase == Phase::idle || choice.phase == Phase::failed) { return; }
    ERRARE("[client/choices] owner={} provider={} property={} request={}", demand.object.to_ull(),
        choice.selected->source, choice.selected->property, choice.request);
    std::string error;
    try {
        if (choice.phase == Phase::installed) {
            require_with_context(widget.object_details_choices && widget.object_details_choices_publication == publication
                    && widget.object_details_choices->selection == choice.selected && widget.object_details_choices->current == current_option,
                "Installed choices differ from the current Details row");
            retire(views, demand, choice.request, {&choice.selection, 1}, now, error);
            return;
        }
        const auto& manifest = *browser_information(views, demand.manifest_request);
        if (!choice.request) {
            lease(choice.started_ms, now);
            if (waiting(views, ViewKind::information_records)) { return; }
            if (!select_workbench_choices(manifest, {&*choice.selected, 1}, {&choice.selection, 1}, error)
                || !open_browser_records(session, views, demand.inventory_request ? demand.inventory_request : demand.selection.area_request,
                    demand.manifest_request, demand.rules_request, {&choice.selection, 1}, now, choice.request, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return;
        }
        const auto& row = receipt(views, demand, choice.request, {&choice.selection, 1}, now);
        if (row.phase != BrowserViewPhase::ready || !views.outgoing.empty()) { return; }
        InformationRecordsView records;
        if (!build_browser_record_values(views, choice.request, records, error)) { throw std::runtime_error(error_with_context(error)); }
        auto request = row.accepted;
        request.op = ViewInterestOp::open;
        request.key.context = {demand.selection.context.world, 0, 0};
        request.source_sequence = demand.selection.context.sequence;
        request.records = {choice.selection};
        WorkbenchIntegerChoices value;
        if (!build_workbench_choices(manifest, request, records, {&value, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
        require_with_context(value.selection == choice.selected && value.current == current_option,
            "Choices changed on the server; refresh the selected Details row");
        widget.object_details_choices = std::move(value);
        widget.object_details_choices_publication = publication;
        widget.object_details_choices_diagnostic.clear();
        if (!install_browser_views(views, {&choice.request, 1}, now, error, retained_records)) { throw std::runtime_error(error_with_context(error)); }
        choice.phase = Phase::installed;
    } catch (const std::exception& ex) {
        widget.object_details_choices.reset();
        widget.object_details_choices_diagnostic = error_with_context(ex.what());
        close_choice(views, demand, now);
        choice.phase = Phase::failed;
    }
}

} // namespace

bool browser_details_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    const BrowserDetails& details)
{
    return details.phase == BrowserDetailsPhase::installed && owns(widget, details)
        && current(session, views, viewer, presentation, widget, workspace, details);
}

bool begin_browser_details(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserObjectTarget& target,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchTitleBinding> bindings,
    std::span<const WorkbenchTextBinding> text_bindings,
    uint64_t now, BrowserDetails& output, std::string& error)
{
    const auto& selection = target.selection;
    ERRARE("[client/details] begin world {} placed owner {} Item {} schema {} rules {}", selection.context.world,
        selection.object.to_ull(), target.item.to_ull(), manifest_request, rules_request);
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Details requires a connection reset");
        const auto* tab = workspace.active_tab();
        require_with_context(tab && tab->kind == (presentation.area.type == ObjectType::area ? WorkspaceTabKind::area : WorkspaceTabKind::preview)
                && !tab->id.empty() && workspace.read_only
                && browser_area_selection_current(session, views, viewer, presentation, tab->detail, selection),
            "Details selection requires the active read-only server root");
        constexpr auto capabilities = read_information_views | read_rule_catalogues;
        require_with_context(views.discovered && (views.capabilities & capabilities) == capabilities, "Server Details capabilities are unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require_with_context(manifest && rules, "Details requires live information and rules manifests");
        require_with_context(widget.object_details_publication != UINT64_MAX, "External workbench publication counter exhausted");
        BrowserDetails next{.phase = Phase::loading, .selection = selection, .area = presentation.area, .object = target.inventory_request ? target.item : selection.object, .inventory_request = target.inventory_request, .language = widget.toolset_language, .tab_id = tab->id, .manifest_request = manifest_request, .manifest_generation = manifest->generation, .rules_request = rules_request, .rules_generation = rules->manifest().generation, .started_ms = now};
        require_with_context(target.inventory_request || target.item == ObjectHandle{}, "Direct Details cannot override its selected owner");
        if (target.inventory_request) { bind_inventory(views, next); }
        if (!select_workbench_titles(bindings, *manifest, {&next.object, 1}, next.language, {next.selections.data(), 1}, error)
            || !select_workbench_text_details(text_bindings, *manifest, {&next.object, 1}, next.language, {next.selections.data() + 1, 1}, error)
            || !validate_record_selections(*manifest, next.selections, error)) { return false; }
        next.bindings.assign(bindings.begin(), bindings.end());
        next.text_bindings.assign(text_bindings.begin(), text_bindings.end());
        // Returning from an Item to its same placed owner must keep the source
        // collection retained by the workbench. A different Area selection still
        // goes through the ordinary dependent-interest invalidation path.
        const bool returning = !target.inventory_request && output.inventory_request
            && selection.object == output.selection.object
            && current_root(session, views, viewer, presentation, widget, workspace, output);
        const bool retained = transfer_suspended_details(session, views, widget, tab->detail, output, next);
        if (!cancel_browser_details(session, views, widget, workspace, now, output, error)) { return false; }
        changed = true;
        auto intent = selection;
        if (target.inventory_request || returning) {
            if (presentation.area.type == ObjectType::area) {
                require_with_context(viewer.set_area_object_selection(selection.object), "Contained Details placed owner is no longer selectable");
            }
        } else if (!apply_browser_area_selection(intent, session, views, viewer, presentation, tab->detail, now, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        if (!retained && !placeholder(widget, workspace, next, "Loading Details...", false, error)) {
            throw std::runtime_error(error_with_context(error));
        }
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

namespace {
BrowserDetailsPhase advance_details(BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    bool selected_root, uint64_t now, BrowserDetails& output, std::span<const uint64_t> retained_records = {})
{
    if (output.phase == Phase::idle || output.phase == Phase::reset_required || output.phase == Phase::suspended) { return output.phase; }
    ERRARE("[client/details] advance world {} owner {} request {} phase {}", output.selection.context.world,
        output.object.to_ull(), output.request, int(output.phase));
    std::string error;
    try {
        const bool active = selected_root && current_inventory(views, output);
        if (output.phase == Phase::failed) {
            // A lost source page clears values, but preserves an empty read-only
            // header so explicit Back can still return through retained parents.
            if (!selected_root && !release(session, views, widget, workspace, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
            return output.phase;
        }
        require_with_context(active, "Details selection, Area, metadata, language or workbench was replaced");
        if (output.phase == Phase::installed) {
            retire(views, output, output.request, output.selections, now, error);
            advance_text(session, views, widget, now, output, retained_records);
            advance_choices(session, views, widget, now, output, retained_records);
            return output.phase;
        }
        if (!output.request) {
            lease(output.started_ms, now);
            if (waiting(views, ViewKind::information_records)) { return output.phase; }
            if (!open_browser_records(session, views, output.inventory_request ? output.inventory_request : output.selection.area_request, output.manifest_request, output.rules_request,
                    output.selections, now, output.request, error)) { throw std::runtime_error(error_with_context(error)); }
            return output.phase;
        }
        const auto& row = receipt(views, output, output.request, output.selections, now);
        if (row.phase != BrowserViewPhase::ready || !views.outgoing.empty()) { return output.phase; }
        InformationRecordsView records;
        if (!build_browser_record_values(views, output.request, records, error)) { throw std::runtime_error(error_with_context(error)); }
        auto request = row.accepted;
        request.op = ViewInterestOp::open;
        request.key.context = {output.selection.context.world, 0, 0};
        request.source_sequence = output.selection.context.sequence;
        request.records.assign(output.selections.begin(), output.selections.end());
        const auto& manifest = *browser_information(views, output.manifest_request);
        if (!validate_information_records(manifest, request, records, error)) { throw std::runtime_error(error_with_context(error)); }
        // Decode the validated pair with existing role-specific batch consumers.
        // Moving results avoids duplicating their owned column buffers.
        InformationRecordsView single{records.context, records.scope, records.generation, records.manifest_subscription, records.catalogue_generation};
        single.results.push_back(std::move(records.results[0]));
        request.records = {output.selections[0]};
        std::string title;
        if (!build_workbench_titles(output.bindings, manifest, request, single, {&title, 1}, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        single.results[0] = std::move(records.results[1]);
        request.records = {output.selections[1]};
        ObjectDetailsSnapshot details;
        if (!build_workbench_text_details(output.text_bindings, manifest, request, single, {&details, 1}, error)
            || !publish_object_workbench_details(std::move(details), title, widget, workspace, error)) { throw std::runtime_error(error_with_context(error)); }
        output.publication = widget.object_details_publication;
        if (!install_browser_views(views, {&output.request, 1}, now, error, retained_records)) { throw std::runtime_error(error_with_context(error)); }
        output.phase = Phase::installed;
    } catch (const std::exception& ex) {
        const bool show = owns(widget, output) && selected_root;
        output.diagnostic = error_with_context(ex.what());
        bool reset = false;
        try {
            reset = !release(session, views, widget, workspace, now, output, error);
            if (!reset && show) { reset = !placeholder(widget, workspace, output, output.diagnostic, true, error); }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

} // namespace

BrowserDetailsPhase advance_browser_details(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, uint64_t now, BrowserDetails& output, std::span<const uint64_t> retained_records)
{
    const bool selected = owns(widget, output) && current_root(session, views, viewer, presentation, widget, workspace, output);
    return advance_details(session, views, widget, workspace, selected, now, output, retained_records);
}

bool begin_browser_module_details(const BrowserSession& session, BrowserViews& views,
    const BrowserModulePresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, uint64_t manifest_request, uint64_t rules_request,
    std::span<const WorkbenchTitleBinding> bindings, std::span<const WorkbenchTextBinding> text_bindings,
    uint64_t now, BrowserDetails& output, std::string& error)
{
    ERRARE("[client/details] begin Module {} parent {}", presentation.details.object.to_ull(), presentation.request);
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Module Details requires a connection reset");
        const auto* tab = workspace.active_tab();
        const auto* manifest = browser_information(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require_with_context(tab && !tab->id.empty() && manifest && rules, "Module Details requires Home and live metadata");
        BrowserDetails next{.phase = Phase::loading,
            .selection = {.context = presentation.context, .area_request = presentation.request, .catalog_generation = presentation.catalog_generation, .service_generation = kernel::services().generation(), .object = presentation.details.object, .session_directory = presentation.session_directory},
            .area = presentation.details.object,
            .object = presentation.details.object,
            .language = widget.toolset_language,
            .tab_id = tab->id,
            .manifest_request = manifest_request,
            .manifest_generation = manifest->generation,
            .rules_request = rules_request,
            .rules_generation = rules->manifest().generation,
            .started_ms = now};
        constexpr auto capabilities = read_information_views | read_rule_catalogues;
        require_with_context(views.discovered && (views.capabilities & capabilities) == capabilities,
            "Server Details capabilities are unavailable");
        // The placeholder will bind object_resource to this Home tab after preflight.
        require_with_context(workspace.read_only && tab->kind == WorkspaceTabKind::home
                && browser_module_presentation_current(session, views, presentation)
                && presentation.language == next.language,
            "Module Details requires the current read-only Home parent and language");
        const auto row = std::ranges::find(views.rows, presentation.request, &BrowserView::request);
        require_with_context(row != views.rows.end() && row->phase == BrowserViewPhase::live
                && next.object.type == ObjectType::module,
            "Module Details parent is not live");
        require_with_context(widget.object_details_publication != UINT64_MAX, "External workbench publication counter exhausted");
        if (!select_workbench_titles(bindings, *manifest, {&next.object, 1}, next.language, {next.selections.data(), 1}, error)
            || !select_workbench_text_details(text_bindings, *manifest, {&next.object, 1}, next.language, {next.selections.data() + 1, 1}, error)
            || !validate_record_selections(*manifest, next.selections, error)) { return false; }
        next.bindings.assign(bindings.begin(), bindings.end());
        next.text_bindings.assign(text_bindings.begin(), text_bindings.end());
        const bool retained = transfer_suspended_details(session, views, widget, tab->detail, output, next);
        if (!cancel_browser_details(session, views, widget, workspace, now, output, error)) { return false; }
        changed = true;
        if (!retained && !placeholder(widget, workspace, next, "Loading Details...", false, error)) { throw std::runtime_error(error_with_context(error)); }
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

BrowserDetailsPhase advance_browser_module_details(BrowserSession& session, BrowserViews& views,
    const BrowserModulePresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, uint64_t now, BrowserDetails& output)
{
    const bool selected = owns(widget, output) && current_root(session, views, presentation, widget, workspace, output);
    return advance_details(session, views, widget, workspace, selected, now, output);
}

bool suspend_browser_details(const BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, uint64_t now, BrowserDetails& output, std::string& error)
{
    const auto* tab = workspace.active_tab();
    const bool retain = session.phase == BrowserPhase::ready && owns(widget, output) && same_session(session, views, output)
        && output.selection.service_generation == kernel::services().generation()
        && tab && output.tab_id == tab->id && widget.object_resource == tab->detail
        && output.language == widget.toolset_language && workspace.read_only
        && widget.object_details.status == ObjectDetailsStatus::ready
        && (output.phase == Phase::installed || output.phase == Phase::suspended || output.phase == Phase::loading);
    if (!retain) { return cancel_browser_details(session, views, widget, workspace, now, output, error); }
    error.clear();
    if (output.phase == Phase::suspended) { return true; }
    try {
        if (!retire_object_workbench_details(widget, error)) { throw std::runtime_error(error_with_context(error)); }
        // Retirement changed the publication, so release closes requests without
        // erasing the independently owned display. Restore its cleanup ownership.
        const bool released = release(session, views, widget, workspace, now, output, error);
        output.publication = widget.object_details_publication;
        if (!released) { throw std::runtime_error(error_with_context(error)); }
        output.phase = Phase::suspended;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        output.phase = Phase::reset_required;
        output.diagnostic = error;
        return false;
    }
}

bool cancel_browser_details(const BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, uint64_t now, BrowserDetails& output, std::string& error)
{
    ERRARE("[client/details] cancel world {} owner {} request {}", output.selection.context.world,
        output.object.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Details requires a connection reset");
        if (!release(session, views, widget, workspace, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        output.phase = Phase::reset_required;
        output.diagnostic = error;
        return false;
    }
}
} // namespace nw::toolset
