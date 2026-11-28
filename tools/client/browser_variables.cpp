#include "browser_variables.hpp"

#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using Phase = BrowserVariablesPhase;
using namespace server;

const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}
ObjectHandle scope(const BrowserView& row)
{
    return view_scope(row.accepted);
}
bool owns(const ObjectWorkbenchViewState& widget, const BrowserVariables& demand)
{
    return demand.publication && widget.object_variables_publication == demand.publication
        && widget.object_variables.read_only && widget.object_variables.object == demand.owner
        && widget.object_details.external && widget.object_details.object == demand.owner
        && widget.object_details_publication == demand.root_publication && widget.active_object_tab_id == demand.tab_id;
}
bool selected(const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserVariables& demand)
{
    const auto target = object_workbench_target(widget, workspace);
    const auto* tab = workspace.active_tab();
    return workspace.read_only && target.external && target.details_ready && target.matches_active_tab
        && target.surface == ObjectWorkbenchSurface::variables && target.object == demand.owner
        && tab && tab->id == demand.tab_id && tab->detail == demand.resource_path;
}
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserVariables& demand)
{
    return session.dependencies.world == demand.parent.context.world && views.world == demand.parent.context.world
        && session.generation == demand.catalog_generation && views.generation == demand.catalog_generation
        && session.directory == demand.session_directory;
}
bool current(const BrowserSession& session, const BrowserViews& views, const BrowserVariables& demand)
{
    const auto* parent = find(views, demand.parent_request);
    const auto* page = find(views, demand.inventory_request);
    return session.phase == BrowserPhase::ready && same_session(session, views, demand)
        && kernel::services().generation() == demand.service_generation
        && views.discovered && (views.capabilities & read_variable_views)
        && parent && parent->phase == BrowserViewPhase::live && !parent->cancelled
        && parent->kind == demand.parent.kind && parent->accepted.key == demand.parent
        && parent->resource == demand.resource && scope(*parent) == demand.scope
        && (parent->kind != ViewKind::object || browser_object(views, parent->request))
        && (!demand.inventory_request || (page && (page->kind == ViewKind::inventory_pages || page->kind == ViewKind::lists) && page->phase == BrowserViewPhase::live && !page->cancelled && page->parent == demand.parent_request && scope(*page) == demand.scope && page->accepted.key.context == demand.inventory_context));
}
bool matches(const BrowserView& row, const BrowserVariables& demand)
{
    return row.kind == ViewKind::variables && row.parent == demand.parent_request
        && row.inventory_request == demand.inventory_request
        && row.requested_scope == demand.scope && row.variable_selections.size() == 1
        && row.variable_selections[0] == demand.pending;
}
bool waiting(const BrowserViews& views)
{
    if (!views.outgoing.empty() || std::ranges::any_of(views.rows, [](const auto& row) {
            return row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving;
        })) { return true; }
    const auto slots = std::span{views.rows}.subspan(8, 2);
    return std::ranges::any_of(slots, [](const auto& row) {
        return row.phase == BrowserViewPhase::ready || row.phase == BrowserViewPhase::applying;
    }) || std::ranges::none_of(slots, [](const auto& row) { return row.phase == BrowserViewPhase::empty; });
}
void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/variables-demand] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Variables acquisition, acknowledgement or close timed out");
}
bool release(const BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    uint64_t now, BrowserVariables& demand, std::string& error)
{
    std::vector<ObjectVariableSnapshotRow>{}.swap(demand.rows);
    demand.bytes = 0;
    if (owns(widget, demand)) {
        widget.object_variables = {.object = demand.owner, .read_only = true};
        invalidate_object_variable_render(widget);
    }
    if (same_session(session, views, demand)) {
        if (const auto* row = find(views, demand.request)) {
            require_with_context(matches(*row, demand), "Variables cleanup request belongs to another consumer");
            if (!close_browser_views(views, {&demand.request, 1}, now, error)) { return false; }
        }
    }
    demand.request = 0;
    return true;
}
void collect(const BrowserViews& views, BrowserVariables& demand)
{
    ObjectVariablePagePresentation page;
    std::string error;
    if (!build_browser_variable_presentations(views, demand.request, {&page, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
    ERRARE("[client/variables-demand] first {} rows {} total {} staged {} bytes {} limit {}",
        page.selection.first, page.snapshot.rows.size(), page.total, demand.rows.size(), demand.bytes, browser_variable_bytes_limit);
    require_with_context(page.selection == demand.pending && page.selection.first == demand.rows.size()
            && page.snapshot.object == demand.owner && page.snapshot.read_only && page.snapshot.status == ObjectVariableSnapshotStatus::ready,
        "Variables page does not match the selected owner and contiguous range");
    if (!page.selection.first) {
        require_with_context(page.total <= browser_variable_bytes_limit / sizeof(ObjectVariableSnapshotRow), "Variables row storage exceeds the client table budget");
        demand.total = page.total;
        demand.rows.reserve(demand.total);
        demand.bytes = demand.rows.capacity() * sizeof(ObjectVariableSnapshotRow);
        require_with_context(demand.bytes <= browser_variable_bytes_limit, "Variables allocated row storage exceeds the client table budget");
    }
    require_with_context(page.total == demand.total && demand.rows.size() <= demand.total
            && page.snapshot.rows.size() <= demand.total - demand.rows.size(),
        "Variables total changed during table acquisition");
    for (auto& row : page.snapshot.rows) {
        if (!demand.rows.empty()) {
            const auto& last = demand.rows.back().variable;
            require_with_context(std::pair{std::string_view{last.name}, last.type}
                    < std::pair{std::string_view{row.variable.name}, row.variable.type},
                "Variables pages are not strictly ordered by name and type");
        }
        const auto bytes = row.variable.name.capacity() + row.variable.string.capacity() + 2;
        require_with_context(bytes <= browser_variable_bytes_limit - demand.bytes, "Variables text exceeds the client table budget");
        demand.bytes += bytes;
        demand.rows.push_back(std::move(row));
    }
}
} // namespace

bool begin_browser_variables(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    uint64_t parent_request, uint64_t now, BrowserVariables& output, std::string& error)
{
    const auto target = object_workbench_target(widget, workspace);
    ERRARE("[client/variables-demand] begin owner {} parent {}", target.object.to_ull(), parent_request);
    error.clear();
    try {
        require_with_context(output.phase != Phase::reset_required, "Variables requires a connection reset");
        const auto* tab = workspace.active_tab();
        require_with_context(workspace.read_only && target.external && target.details_ready && target.matches_active_tab && tab
                && target.surface == ObjectWorkbenchSurface::variables,
            "Variables requires the selected external workbench");
        const auto* parent = find(views, parent_request);
        const auto* inventory = parent && (parent->kind == ViewKind::inventory_pages || parent->kind == ViewKind::lists) ? parent : nullptr;
        if (inventory) {
            parent_request = inventory->parent;
            parent = find(views, parent_request);
        }
        require_with_context(parent && (parent->kind == ViewKind::area || parent->kind == ViewKind::module || parent->kind == ViewKind::object),
            "Variables requires a live Module, Area or standalone parent");
        BrowserVariables next{.phase = Phase::loading, .parent = parent->accepted.key, .scope = scope(*parent), .owner = target.object, .resource = parent->resource, .parent_request = parent_request, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .progress_ms = now, .root_publication = widget.object_details_publication, .session_directory = session.directory, .tab_id = tab->id, .resource_path = tab->detail};
        ObjectHandle placed_owner = target.object;
        if (inventory) {
            next.inventory_request = inventory->request;
            next.inventory_context = inventory->accepted.key.context;
            require_with_context((parent->kind == ViewKind::area || parent->kind == ViewKind::object)
                    && next.inventory_context.world == next.parent.context.world
                    && next.inventory_context.sequence == next.parent.context.sequence,
                "Variables source page does not match the root context");
            if (!build_browser_inventory_owners(views, inventory->request,
                    {&target.object, 1}, {&placed_owner, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
        }
        require_with_context(current(session, views, next), "Variables parent, session or capability is unavailable");
        require_with_context(valid_scalar_variable_selection({target.object, 0, browser_variable_page_rows}), "Invalid scalar Variables owner");
        if (parent->kind == ViewKind::module) {
            const auto* snapshot = std::get_if<ModuleViewSnapshot>(&parent->snapshot);
            require_with_context(tab->kind == WorkspaceTabKind::home && target.object == next.scope && snapshot
                    && snapshot->context == next.parent.context && snapshot->view.selection.object == next.scope,
                "Variables owner does not match the active Home Module");
        } else if (parent->kind == ViewKind::object) {
            const auto* snapshot = browser_object(views, parent_request);
            require_with_context(tab->kind == WorkspaceTabKind::preview && snapshot
                    && next.resource && next.resource <= session.catalog.size()
                    && session.catalog[next.resource - 1].id == next.resource && session.catalog[next.resource - 1].path == tab->detail
                    && snapshot->context == next.parent.context && placed_owner == snapshot->object,
                "Variables owner does not match the active standalone catalog root");
        } else {
            const auto* snapshot = std::get_if<AreaViewSnapshot>(&parent->snapshot);
            require_with_context(tab->kind == WorkspaceTabKind::area && next.resource && next.resource <= session.catalog.size()
                    && session.catalog[next.resource - 1].id == next.resource && session.catalog[next.resource - 1].path == tab->detail
                    && snapshot && snapshot->context == next.parent.context && snapshot->view.area == next.scope
                    && (placed_owner == next.scope || std::ranges::find(snapshot->view.objects, placed_owner, &ViewObject::object) != snapshot->view.objects.end()),
                "Variables owner does not belong to the active catalog Area");
        }
        require_with_context(widget.object_variables_publication != UINT64_MAX, "Variables publication is exhausted");
        ObjectVariableSnapshot placeholder{.object = target.object, .diagnostic = "Loading Variables...", .read_only = true};
        if (!cancel_browser_variables(session, views, widget, now, output, error)) { return false; }
        widget.object_variables = std::move(placeholder);
        next.publication = ++widget.object_variables_publication;
        invalidate_object_variable_render(widget);
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserVariablesPhase advance_browser_variables(BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, uint64_t now, BrowserVariables& output)
{
    if (output.phase == Phase::idle || output.phase == Phase::reset_required) { return output.phase; }
    ERRARE("[client/variables-demand] advance owner {} parent {} request {} staged {} total {} phase {}",
        output.owner.to_ull(), output.parent_request, output.request, output.rows.size(), output.total, int(output.phase));
    std::string error;
    if (!owns(widget, output) || !selected(widget, workspace, output)) {
        (void)cancel_browser_variables(session, views, widget, now, output, error);
        return output.phase;
    }
    if (output.phase == Phase::failed) { return output.phase; }
    try {
        require_with_context(current(session, views, output), "Variables parent, source or session was replaced");
        if (!output.request) {
            lease(output.progress_ms, now);
            if (waiting(views)) { return output.phase; }
            const auto first = static_cast<uint32_t>(output.rows.size());
            const auto count = first ? std::min(browser_variable_page_rows, output.total - first) : browser_variable_page_rows;
            const ScalarVariableSelection pending{output.owner, first, count};
            if (!open_browser_variables(session, views, output.inventory_request ? output.inventory_request : output.parent_request,
                    {&pending, 1}, now, output.request, error)) { throw std::runtime_error(error_with_context(error)); }
            output.pending = pending;
            return output.phase;
        }
        const auto* row = find(views, output.request);
        if (!row) {
            require_with_context(output.phase == Phase::loading && output.closing && !output.rows.empty() && output.rows.size() < output.total,
                "Variables interest disappeared before completion or while installed");
            output.request = 0;
            output.closing = false;
            output.progress_ms = now;
            return output.phase;
        }
        require_with_context(matches(*row, output) && !row->cancelled, "Variables request was replaced or cancelled");
        if (row->phase == BrowserViewPhase::invalid) {
            throw std::runtime_error(error_with_context(fmt::format("Variables interest invalidated: {}", views.diagnostic)));
        }
        if (row->phase != BrowserViewPhase::live || output.phase == Phase::loading) { lease(row->progress_ms, now); }
        if (row->phase != BrowserViewPhase::opening) {
            require_with_context(row->accepted.key.context.world == output.parent.context.world
                    && row->accepted.key.context.sequence == output.parent.context.sequence,
                "Variables source sequence changed");
        }
        if (output.phase == Phase::installed) {
            require_with_context(row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live,
                "Installed Variables interest was closed or invalidated");
            return output.phase;
        }
        if (row->phase == BrowserViewPhase::ready) {
            if (!views.outgoing.empty()) { return output.phase; }
            collect(views, output);
            if (output.rows.size() == output.total) {
                widget.object_variables = {.object = output.owner, .status = ObjectVariableSnapshotStatus::ready, .rows = std::move(output.rows), .read_only = true};
                output.bytes = 0;
                invalidate_object_variable_render(widget);
                output.phase = Phase::installed;
            }
            if (!install_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
        } else if (row->phase == BrowserViewPhase::live) {
            if (!views.outgoing.empty()) { return output.phase; }
            if (!close_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
            output.closing = true;
        } else {
            require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving
                    || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::closing,
                "Variables interest was rejected or invalidated");
        }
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
            widget.object_variables.status = ObjectVariableSnapshotStatus::invalid_data;
            widget.object_variables.diagnostic = output.diagnostic;
            invalidate_object_variable_render(widget);
        }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_variables(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now, BrowserVariables& output, std::string& error)
{
    ERRARE("[client/variables-demand] cancel owner {} parent {} request {}", output.owner.to_ull(), output.parent_request, output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Variables requires a connection reset");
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
