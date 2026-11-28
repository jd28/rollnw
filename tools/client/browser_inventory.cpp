#include "browser_inventory.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
using Phase = BrowserInventoryPhase;
using Kind = server::ViewKind;

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserInventory& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}

bool current_inventory(const BrowserViews& views, const BrowserInventory& demand)
{
    if (!demand.inventory_request) { return true; }
    const auto row = std::ranges::find(views.rows, demand.inventory_request, &BrowserView::request);
    return row != views.rows.end() && row->phase == BrowserViewPhase::live && !row->cancelled
        && (row->kind == Kind::inventory_pages || row->kind == Kind::lists)
        && row->parent == demand.selection.area_request && row->requested_scope == demand.area
        && row->accepted.key.context == demand.inventory_context;
}

bool owns_widget(const InventoryWorkbenchViewState& widget, const BrowserInventory& demand)
{
    return widget.presentation_generation == demand.presentation_generation && widget.creature_inventory.read_only
        && widget.creature_inventory.object == demand.object;
}

bool matches(const BrowserView& row, Kind kind, const BrowserInventory& demand)
{
    if (row.kind != kind || row.parent != demand.selection.area_request || row.requested_scope != demand.area) { return false; }
    if (kind == Kind::inventory_pages) {
        return row.inventory_selections.size() == 1
            && row.inventory_selections[0] == server::WorkspaceInventorySelection{demand.object, demand.page}
        && row.inventory_request == demand.inventory_request;
    }
    if (row.inventory_request != demand.page_request) { return false; }
    if (kind == Kind::item_icons) { return row.icon_variant == demand.variant && row.icon_items == demand.items; }
    return row.manifest_request == demand.manifest_request;
}

const BrowserView& checked_row(const BrowserViews& views, uint64_t request, Kind kind, const BrowserInventory& demand, uint64_t now)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    ERRARE("[client/inventory] check request {} kind {} phase {}", request, int(kind),
        row == views.rows.end() ? -1 : int(row->phase));
    require_with_context(request && row != views.rows.end() && matches(*row, kind, demand) && !row->cancelled,
        "Inventory request was replaced or cancelled");
    require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving
            || row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live,
        "Inventory request was rejected, closed or invalidated");
    require_with_context(row->phase == BrowserViewPhase::live
            || (now >= row->progress_ms && now - row->progress_ms < server::view_transfer_lease_ms),
        "Inventory receipt or installation timed out");
    if (row->phase != BrowserViewPhase::opening) {
        require_with_context(row->accepted.key.context.world == demand.selection.context.world
                && row->accepted.key.context.sequence == demand.selection.context.sequence,
            "Inventory request source sequence changed");
    }
    return *row;
}

bool waiting(const BrowserViews& views, Kind kind, uint64_t since, uint64_t now)
{
    require_with_context(now >= since && now - since < server::view_transfer_lease_ms, "Inventory timed out waiting for request capacity");
    return browser_views_waiting(views, kind);
}

void release_staging(BrowserInventory& demand)
{
    demand.pages = {};
    demand.summaries.clear();
    demand.icons = {};
    demand.assets = {};
}

bool release(const BrowserSession& session, BrowserViews& views, InventoryWorkbenchViewState& widget,
    uint64_t now, BrowserInventory& demand, std::string& error)
{
    if (owns_widget(widget, demand)) { clear_active_creature_inventory(widget); }
    release_staging(demand);
    if (!same_session(session, views, demand)) { return true; }
    std::vector<uint64_t> requests;
    for (const auto [id, kind] : {std::pair{demand.page_request, Kind::inventory_pages},
             {demand.summary_request, Kind::inspections}, {demand.icon_request, Kind::item_icons}}) {
        if (!id) { continue; }
        const auto row = std::ranges::find(views.rows, id, &BrowserView::request);
        if (row == views.rows.end()) { continue; }
        require_with_context(matches(*row, kind, demand), "Inventory cleanup request belongs to another consumer");
        requests.push_back(id);
    }
    return requests.empty() || close_browser_views(views, requests, now, error);
}

} // namespace

bool begin_browser_inventory(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, const BrowserObjectTarget& target,
    uint64_t manifest_request, const WorkbenchInformationBinding& binding,
    LanguageID language, uint8_t page, uint8_t variant, std::string_view active_resource,
    uint64_t now, BrowserInventory& output, std::string& error)
{
    const auto& selection = target.selection;
    const auto object = target.inventory_request ? target.item : selection.object;
    ERRARE("[client/inventory] begin world={} area={} owner={} page={} manifest={}",
        selection.context.world, presentation.area.to_ull(), object.to_ull(), uint32_t(page), manifest_request);
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Inventory requires a connection reset");
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, selection),
            "Inventory selection no longer belongs to the active server area");
        require_with_context(object_has_grid_inventory(object.type)
                && valid_object_inspection_selection({object, ObjectInspectionSurface::details, language})
                && variant < ObjectItemIconState::variant_count,
            "Invalid inventory owner, language or icon variant");
        constexpr auto required = server::read_inventory_views | server::read_information_views | server::read_item_icons;
        require_with_context(views.discovered && (views.capabilities & required) == required, "Server inventory display capabilities are unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        require_with_context(manifest && binding.surface == ObjectWorkbenchSurface::inventory
                && std::ranges::any_of(manifest->views, [&](const auto& row) { return row.name == binding.view && (row.presentation_clients & 2); }),
            "Installed manifest has no declared toolset inventory presentation");
        BrowserInventory next{.phase = Phase::loading, .selection = selection, .area = presentation.area, .object = object, .inventory_request = target.inventory_request, .binding = binding, .language = language, .page = page, .variant = variant, .manifest_request = manifest_request, .manifest_generation = manifest->generation, .started_ms = now};
        require_with_context(target.inventory_request || target.item == ObjectHandle{}, "Direct inventory cannot override its placed owner");
        if (target.inventory_request) {
            const auto row = std::ranges::find(views.rows, target.inventory_request, &BrowserView::request);
            require_with_context(row != views.rows.end(), "Contained inventory source page is absent");
            next.inventory_context = row->accepted.key.context;
            ObjectHandle placed{};
            if (!build_browser_inventory_owners(views, target.inventory_request, {&object, 1}, {&placed, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
            require_with_context(placed == selection.object && current_inventory(views, next) && browser_selected_object(viewer, presentation) == selection.object,
                "Contained inventory source is no longer owned by the selected Area member");
        }
        InventoryViewSnapshot loading;
        if (owns_widget(widget, output) && output.selection.context == selection.context
            && output.object == object && same_session(session, views, output)) {
            loading.page_count = widget.creature_inventory.page_count;
            loading.row_count = widget.creature_inventory.row_count;
            loading.column_count = widget.creature_inventory.column_count;
        }
        if (!cancel_browser_inventory(session, views, widget, now, output, error)) { return false; }
        changed = true;
        auto intent = next.selection;
        if (!target.inventory_request && !apply_browser_area_selection(intent, session, views, viewer, presentation, active_resource, now, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        clear_active_creature_inventory(widget);
        loading.object = next.object;
        loading.read_only = true;
        loading.selected_page = page;
        loading.status = InventoryViewStatus::loading;
        widget.creature_inventory = std::move(loading);
        widget.creature_inventory_page = page;
        next.presentation_generation = widget.presentation_generation;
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

bool begin_browser_inventory(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, const BrowserAreaSelection& selection,
    uint64_t manifest_request, const WorkbenchInformationBinding& binding,
    LanguageID language, uint8_t page, uint8_t variant, std::string_view active_resource,
    uint64_t now, BrowserInventory& output, std::string& error)
{
    return begin_browser_inventory(session, views, viewer, presentation, widget, BrowserObjectTarget{selection},
        manifest_request, binding, language, page, variant, active_resource, now, output, error);
}

BrowserInventoryPhase advance_browser_inventory(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, std::string_view active_resource, uint64_t now, BrowserInventory& output)
{
    return advance_browser_inventory(session, views, viewer, presentation, widget, active_resource, now, output, widget.item_icon_cache);
}

BrowserInventoryPhase advance_browser_inventory(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    InventoryWorkbenchViewState& widget, std::string_view active_resource, uint64_t now, BrowserInventory& output, ItemIconTextureCache& cache)
{
    if (output.phase != Phase::loading && output.phase != Phase::installed) { return output.phase; }
    ERRARE("[client/inventory] advance world={} owner={} page={} request={} summaries={} phase={}",
        output.selection.context.world, output.object.to_ull(), uint32_t(output.page),
        output.page_request, output.summaries.size(), int(output.phase));
    std::string error;
    try {
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, output.selection)
                && browser_selected_object(viewer, presentation) == output.selection.object && current_inventory(views, output) && owns_widget(widget, output),
            "Inventory selection, widget or server area is no longer current");
        const auto* manifest = browser_information(views, output.manifest_request);
        require_with_context(manifest && manifest->generation == output.manifest_generation, "Inventory information manifest was invalidated");
        if (widget.creature_inventory_page != output.page) {
            require_with_context(widget.creature_inventory_page >= 0 && widget.creature_inventory_page < widget.creature_inventory.page_count,
                "Requested inventory page is out of range");
            if (!begin_browser_inventory(session, views, viewer, presentation, widget, BrowserObjectTarget{output.selection, output.inventory_request, output.inventory_request ? output.object : ObjectHandle{}},
                    output.manifest_request, output.binding, output.language, static_cast<uint8_t>(widget.creature_inventory_page),
                    output.variant, active_resource, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
            return output.phase;
        }
        if (!output.page_request) {
            if (waiting(views, Kind::inventory_pages, output.started_ms, now)) { return output.phase; }
            const server::WorkspaceInventorySelection selected{output.object, output.page};
            if (!open_browser_inventory_pages(session, views, output.inventory_request ? output.inventory_request : output.selection.area_request, {&selected, 1}, now, output.page_request, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return output.phase;
        }
        const auto& page = checked_row(views, output.page_request, Kind::inventory_pages, output, now);
        if (output.phase == Phase::installed) {
            // Pixels and rows are owned copies, fenced by the retained page.
            // Retire their temporary icon interest after its installation ack.
            if (output.icon_request) {
                const auto icon = std::ranges::find(views.rows, output.icon_request, &BrowserView::request);
                if (icon == views.rows.end()) {
                    output.icon_request = 0;
                } else {
                    require_with_context(matches(*icon, Kind::item_icons, output), "Installed inventory icons belong to another consumer");
                    if (icon->cancelled || icon->phase == BrowserViewPhase::closing) {
                        output.icon_request = 0;
                    } else {
                        (void)checked_row(views, output.icon_request, Kind::item_icons, output, now);
                        if (icon->phase == BrowserViewPhase::live && views.outgoing.size() < views.rows.size()) {
                            if (!close_browser_views(views, {&output.icon_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
                            output.icon_request = 0;
                        }
                    }
                }
            }
            return output.phase;
        }
        if (output.summary_request) { (void)checked_row(views, output.summary_request, Kind::inspections, output, now); }
        if (output.icon_request) { (void)checked_row(views, output.icon_request, Kind::item_icons, output, now); }
        if (output.pages.pages.empty()) {
            if (page.phase != BrowserViewPhase::ready || !views.outgoing.empty()) { return output.phase; }
            if (!build_browser_inventory_pages(views, output.page_request, output.pages.pages, error)) { throw std::runtime_error(error_with_context(error)); }
            output.pages.context = page.accepted.key.context;
            output.pages.scope = output.area;
            const auto& dimensions = output.pages.pages.front();
            widget.creature_inventory.page_count = dimensions.page_count;
            widget.creature_inventory.row_count = dimensions.row_count;
            widget.creature_inventory.column_count = dimensions.column_count;
            widget.creature_inventory_rendered = false;
            for (const auto& row : output.pages.pages) {
                for (auto item : row.equipment) {
                    if (item != ObjectHandle{}) { output.items.push_back(item); }
                }
                for (const auto& cell : row.items) {
                    output.items.push_back(cell.item);
                }
            }
            std::ranges::sort(output.items, {}, &ObjectHandle::to_ull);
            output.items.erase(std::unique(output.items.begin(), output.items.end()), output.items.end());
            require_with_context(output.items.size() <= object_list_page_limit, "Selected inventory exceeds Item display capacity");
            if (!install_browser_views(views, {&output.page_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
            output.started_ms = now;
            return output.phase;
        }
        if (page.phase != BrowserViewPhase::live) { return output.phase; }
        if (output.summary_request) {
            const auto& row = checked_row(views, output.summary_request, Kind::inspections, output, now);
            if (row.phase == BrowserViewPhase::ready && views.outgoing.empty()) {
                std::vector<NamedInspection> batch;
                if (!build_browser_presentations(views, output.summary_request, batch, error)) { throw std::runtime_error(error_with_context(error)); }
                require_with_context(output.summaries.size() == output.summary_first
                        && batch.size() == std::min(object_inspection_batch_limit, output.items.size() - output.summary_first),
                    "Inventory summary batch count changed");
                for (size_t i = 0; i < batch.size(); ++i) {
                    require_with_context(batch[i].selection == NamedInspectionSelection{output.items[output.summary_first + i], output.binding.view, 2, output.language},
                        "Inventory summary selection changed");
                }
                output.summaries.insert(output.summaries.end(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
                if (!install_browser_views(views, {&output.summary_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
                output.started_ms = now;
                return output.phase;
            }
            if (row.phase != BrowserViewPhase::live) { return output.phase; }
        }
        if (output.summaries.size() < output.items.size()) {
            if (waiting(views, Kind::inspections, output.started_ms, now)) { return output.phase; }
            output.summary_first = output.summaries.size();
            const auto items = std::span{output.items}.subspan(output.summary_first, std::min(object_inspection_batch_limit, output.items.size() - output.summary_first));
            std::vector<NamedInspectionSelection> selections(items.size());
            if (!select_workbench_information({&output.binding, 1}, ObjectWorkbenchSurface::inventory, items, output.language, selections, error)
                || !open_browser_inventory_presentations(session, views, output.page_request, output.manifest_request, selections, now, output.summary_request, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return output.phase;
        }
        if (!output.items.empty()) {
            if (!output.icon_request) {
                if (waiting(views, Kind::item_icons, output.started_ms, now)) { return output.phase; }
                if (!open_browser_item_icons(session, views, output.page_request, output.variant, output.items, now, output.icon_request, error)) {
                    throw std::runtime_error(error_with_context(error));
                }
                return output.phase;
            }
            const auto& row = checked_row(views, output.icon_request, Kind::item_icons, output, now);
            if (row.phase != BrowserViewPhase::ready) { return output.phase; }
            if (!output.assets.index.scope.world) {
                if (!build_browser_item_icons(views, output.icon_request, output.icons.icons, error)) { throw std::runtime_error(error_with_context(error)); }
                output.icons.context = row.accepted.key.context;
                output.icons.scope = output.area;
                if (!prepare_browser_icon_assets(session, kernel::resman(), output.icons, output.assets, error)) { throw std::runtime_error(error_with_context(error)); }
                return output.phase;
            }
            if (!acquire_browser_icon_assets(session, kernel::resman(), output.assets, error)) {
                require_with_context(error.empty(), error);
                return output.phase;
            }
        }
        if (!views.outgoing.empty()) { return output.phase; }
        if (!output.items.empty() && !publish_browser_resources(session, kernel::resman(), error)) { throw std::runtime_error(error_with_context(error)); }
        if (!publish_selected_inventory_page(output.pages, output.summaries, output.icons, cache, widget, error)) { throw std::runtime_error(error_with_context(error)); }
        output.presentation_generation = widget.presentation_generation;
        if (output.icon_request && !install_browser_views(views, {&output.icon_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
        // All summary batches are owned by the grid at this point. The live
        // page/Area sequence and manifest protect them; free the final temporary
        // inspection before nested Item Details needs that same bounded pool.
        if (output.summary_request) {
            if (!close_browser_views(views, {&output.summary_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
            output.summary_request = 0;
        }
        output.phase = Phase::installed;
        release_staging(output);
        return output.phase;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        const bool owned = owns_widget(widget, output);
        bool reset = output.phase == Phase::reset_required;
        try {
            if (!release(session, views, widget, now, output, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (owned) {
            widget.creature_inventory.object = output.object;
            widget.creature_inventory.read_only = true;
            widget.creature_inventory.status = InventoryViewStatus::invalid_data;
            widget.creature_inventory.diagnostic = output.diagnostic;
            output.presentation_generation = widget.presentation_generation;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
        return output.phase;
    }
}

bool cancel_browser_inventory(const BrowserSession& session, BrowserViews& views,
    InventoryWorkbenchViewState& widget, uint64_t now, BrowserInventory& output, std::string& error)
{
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    ERRARE("[client/inventory] cancel world={} owner={} page request={}",
        output.selection.context.world, output.object.to_ull(), output.page_request);
    try {
        require_with_context(output.phase != Phase::reset_required, "Inventory requires a connection reset");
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
