#include "browser_workbench.hpp"
#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <tuple>
#include <utility>

namespace nw::toolset {
namespace {
bool cancel_sections(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, RmlSmallsBridge& bridge, VirtualListHost& lists,
    uint64_t now, BrowserWorkbench& output, std::string& error)
{
    error.clear();
    std::string detail;
    const auto check = [&](bool ok) {
        if (!ok && error.empty()) { error = detail; }
        return ok;
    };
    bool ok = check(cancel_browser_body_previews(session, views, viewer, now, output.bodies, detail));
    ok &= check(cancel_browser_appearances(session, views, widget, now, output.appearances, detail));
    ok &= check(cancel_browser_inventory(session, views, widget.inventory_view, now, output.inventory, detail));
    ok &= check(cancel_browser_lists(session, views, lists, now, output.lists, detail));
    widget.item_properties_editable = false;
    ok &= check(cancel_browser_spells(session, views, widget.creature_view, now, output.spells, detail));
    ok &= check(cancel_browser_feats(session, views, widget.creature_view, now, output.feats, detail));
    ok &= check(cancel_browser_variables(session, views, widget, now, output.variables, detail));
    ok &= check(cancel_browser_classes(session, views, widget, now, output.classes, detail));
    ok &= check(cancel_browser_sheet(session, views, presentation, bridge, now, output.sheet, detail));
    output.surface.reset();
    output.store_pending = false;
    if (!ok) { output.reset_required = true; }
    return ok;
}

template <typename Phase>
void report(Phase phase, const std::string& diagnostic, BrowserWorkbench& output)
{
    if (phase == Phase::failed || phase == Phase::reset_required) {
        if (output.diagnostic.empty()) { output.diagnostic = diagnostic; }
        output.reset_required |= phase == Phase::reset_required;
    }
}

auto state_key(const BrowserWorkbench& value, const ObjectWorkbenchViewState& widget)
{
    return std::tuple{value.details.phase, value.details.text.phase, value.sheet.phase, value.classes.phase,
        value.variables.phase, value.feats.phase, value.spells.phase, value.lists.phase,
        value.inventory.phase, value.appearances.phase, value.bodies.phase, value.items.phase,
        widget.object_details_publication, widget.inventory_view.presentation_generation,
        value.surface, value.parents.size(), value.store.has_value(), value.store_pending,
        value.lists.member.phase, value.store ? value.store->icons.phase : BrowserIconsPhase::idle,
        value.reset_required, widget.item_preview.revision,
        value.lists.item_properties.available_ready, value.lists.item_properties.options_open,
        value.lists.item_properties.options_ready, widget.item_properties_editable,
        active_appearance_catalog(widget.appearance_view).status};
}

bool cancel_items(const BrowserSession& session, BrowserViews& views, ObjectWorkbenchViewState& widget,
    render::viewer::ViewerSession* viewer, uint64_t now, BrowserWorkbench& output, std::string& error, bool retain_scene = false)
{
    if (output.items.phase == BrowserItemPreviewsPhase::idle) { return true; }
    const auto item = output.items.item;
    const bool ok = viewer && cancel_browser_item_previews(session, views, *viewer, now, output.items, error, retain_scene);
    if (widget.item_preview.external && widget.item_preview.item == item
        && output.items.phase != BrowserItemPreviewsPhase::suspended) {
        widget.item_preview.received_scene = 0;
        widget.item_preview.dragging = false;
    }
    if (!ok) {
        output.reset_required = true;
        output.diagnostic = error.empty() ? "The Item renderer was released before its preview" : error;
    }
    return ok;
}

void sync_items(BrowserSession& session, BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    const BrowserWorkbenchBindings& bindings, render::viewer::ViewerSession* item_viewer,
    uint64_t now, BrowserWorkbench& output)
{
    using Phase = BrowserItemPreviewsPhase;
    auto& preview = widget.item_preview;
    auto& demand = output.items;
    const auto& root = output.details;
    std::string error;
    if (!item_viewer || bindings.items.empty() || root.object.type != ObjectType::item
        || !browser_details_current(session, views, viewer, presentation, widget, workspace, root)) {
        (void)cancel_items(session, views, widget, item_viewer, now, output, error);
        return;
    }
    if (!preview.external || preview.item != root.object) {
        const auto revision = preview.revision + 1;
        preview = {};
        preview.item = root.object;
        preview.external = true;
        preview.revision = revision;
    }
    if (demand.phase != Phase::idle && demand.phase != Phase::suspended
        && (demand.item != root.object || demand.root_publication != root.publication)) {
        if (!cancel_items(session, views, widget, item_viewer, now, output, error)) { return; }
    }
    if (demand.phase == Phase::idle || demand.phase == Phase::suspended || demand.variant != preview.gender) {
        if (!begin_browser_item_previews(session, views, viewer, presentation, widget, workspace, root,
                bindings.items, preview.gender, *item_viewer, now, demand, error)) {
            const auto failure = error;
            if (!cancel_items(session, views, widget, item_viewer, now, output, error)) { return; }
            demand.phase = demand.phase == Phase::reset_required ? Phase::reset_required : Phase::failed;
            demand.item = root.object;
            demand.root_publication = root.publication;
            demand.variant = preview.gender;
            demand.diagnostic = failure;
        }
    }
    if (demand.phase != Phase::failed && demand.phase != Phase::reset_required) {
        (void)advance_browser_item_previews(session, views, viewer, presentation, widget, workspace, root,
            *item_viewer, now, demand);
    }
    const auto before = std::tuple{preview.received_scene, preview.armor, preview.displayed_gender, preview.diagnostic};
    preview.received_scene = demand.renderable ? demand.installed_scene : 0;
    if (demand.phase == Phase::installed) {
        preview.armor = demand.mannequin;
        preview.displayed_gender = demand.displayed_variant;
        preview.diagnostic = demand.renderable ? "" : "This Item has no 3D model.";
    } else {
        preview.diagnostic = demand.phase == Phase::loading ? "Loading preview..." : demand.diagnostic;
    }
    if (before != std::tuple{preview.received_scene, preview.armor, preview.displayed_gender, preview.diagnostic}) { ++preview.revision; }
    report(demand.phase, demand.diagnostic, output);
}

// Move only the one grid's owned rows and selection. Its registered texture
// collection must stay at the original widget address across navigation.
void move_inventory_rows(InventoryWorkbenchViewState& from, InventoryWorkbenchViewState& to)
{
    to.creature_inventory = std::move(from.creature_inventory);
    to.creature_inventory_page = from.creature_inventory_page;
    to.creature_inventory_selection = from.creature_inventory_selection;
    to.creature_inventory_rendered = false;
}

// Rebuild only when parent frames change, never during stable frame polling.
// Pixels stay in the single registered cache; parents retain only owned names.
void retain_inventory_icons(ObjectWorkbenchViewState& widget, const BrowserWorkbench& output, bool active = false)
{
    auto& sources = widget.inventory_view.item_icon_cache.retained_sources;
    sources.clear();
    const auto append = [&](const InventoryViewSnapshot& grid) {
        const auto rows = [&](const auto& values) {
            for (const auto& row : values) {
                const auto source = grid.text_view(row.icon_source);
                if (!source.empty()) { sources.emplace_back(source); }
            }
        };
        rows(grid.equipment);
        rows(grid.inventory);
    };
    if (output.store && output.store->icons.phase == BrowserIconsPhase::installed) {
        for (const auto& source : output.store->icons.images.sources) {
            if (!source.empty()) { sources.push_back(source); }
        }
    }
    for (const auto& parent : output.parents) {
        if (parent.inventory.phase != BrowserInventoryPhase::installed) { continue; }
        append(parent.widget.creature_inventory);
    }
    if (active) { append(widget.inventory_view.creature_inventory); }
}

bool restore_inventory(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now, BrowserWorkbench& output, std::string& error)
{
    ERRARE("[client/workbench] restore inventory depth {} publication {}",
        output.parents.size(), widget.inventory_view.presentation_generation);
    if (widget.inventory_view.presentation_generation == UINT64_MAX) {
        output.reset_required = true;
        output.diagnostic = error_with_context("Inventory presentation counter exhausted");
        return false;
    }
    auto& parent = output.parents.back();
    const auto page = parent.inventory.page;
    if (parent.inventory.phase == BrowserInventoryPhase::installed) {
        clear_active_creature_inventory(widget.inventory_view);
        move_inventory_rows(parent.widget, widget.inventory_view);
        output.inventory = std::move(parent.inventory);
        output.inventory.presentation_generation = widget.inventory_view.presentation_generation;
        output.surface = ObjectWorkbenchSurface::inventory;
    } else {
        if (!cancel_browser_inventory(session, views, parent.widget, now, parent.inventory, error)) {
            output.reset_required = true;
            output.diagnostic = error;
            return false;
        }
        output.surface.reset();
        widget.inventory_view.creature_inventory_page = page;
    }
    output.parents.pop_back();
    retain_inventory_icons(widget, output);
    widget.object_workbench_surface = ObjectWorkbenchSurface::inventory;
    return true;
}

void sync_parents(ObjectWorkbenchViewState& widget, const BrowserWorkbench& output)
{
    size_t count = output.parents.size();
    if (count && output.details.object == output.parents.back().inventory.object) { --count; }
    const bool store = output.store && output.details.object != output.store->lists.object;
    auto& parents = widget.inventory_item_parents;
    if (parents.size() == count + size_t(store)
        && (!store || parents.front().object == output.store->lists.object)
        && std::ranges::equal(std::span{parents}.subspan(size_t(store)), std::span{output.parents}.first(count),
            [](const auto& view, const auto& row) { return view.object == row.inventory.object; })) { return; }
    parents.clear();
    if (store) {
        parents.push_back({output.store->lists.object, ObjectWorkbenchSurface::store_inventory,
            0, ObjectHandle{}, output.store->title});
    }
    for (size_t i = 0; i < count; ++i) {
        const auto& parent = output.parents[i];
        parents.push_back({parent.inventory.object, ObjectWorkbenchSurface::inventory,
            parent.inventory.page, ObjectHandle{}, parent.title});
    }
    widget.inventory_item_area = output.details.area;
}

} // namespace

std::optional<BrowserWorkbenchRestore> capture_browser_workbench_restore(
    const BrowserWorkbench& current, const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    const BrowserWorkbenchRestore* pending)
{
    const auto* tab = workspace.active_tab();
    if (pending) {
        const auto& source = current.target.area_request ? current.target : current.details.selection;
        if (!workspace.read_only || !tab || current.reset_required || !current.diagnostic.empty()
            || pending->count + size_t(pending->store_item.type == ObjectType::item) > browser_workbench_parent_limit
            || pending->next > pending->count || widget.inventory_navigation
            || tab->id != pending->tab || tab->detail != pending->resource
            || widget.active_object_tab_id != tab->id || widget.object_resource != tab->detail
            || !widget.object_details.external || widget.object_details.status != ObjectDetailsStatus::ready
            || widget.object_details.object != pending->owner || current.details.object != pending->owner
            || widget.object_details_publication != current.details.publication
            || current.details.language != widget.toolset_language
            || (current.details.phase != BrowserDetailsPhase::suspended && current.details.phase != BrowserDetailsPhase::loading
                && current.details.phase != BrowserDetailsPhase::installed)
            || source.object != pending->source.object || source.context.world != pending->source.context.world
            || source.catalog_generation != pending->source.catalog_generation
            || source.service_generation != pending->source.service_generation
            || source.session_directory != pending->source.session_directory
            || (widget.object_workbench_surface != pending->surface
                && !(pending->surface == ObjectWorkbenchSurface::locstring && widget.object_workbench_surface == ObjectWorkbenchSurface::details))
            || (pending->configured && pending->surface == ObjectWorkbenchSurface::inventory
                && widget.inventory_view.creature_inventory_page != pending->expected_page)) { return std::nullopt; }
        auto result = *pending;
        result.next = 0;
        result.configured = result.reacquiring = false;
        return result;
    }
    if (!workspace.read_only || !tab || !current.target.area_request
        || current.parents.size() + size_t(current.store.has_value()) > browser_workbench_parent_limit
        || current.details.phase != BrowserDetailsPhase::installed || !widget.object_details.external
        || widget.active_object_tab_id != tab->id || widget.object_resource != tab->detail) { return std::nullopt; }
    BrowserWorkbenchRestore result;
    result.source = current.target;
    result.tab = tab->id;
    result.resource = tab->detail;
    result.owner = current.details.object;
    result.surface = widget.object_workbench_surface;
    result.page = widget.inventory_view.creature_inventory_page;
    if (result.surface == ObjectWorkbenchSurface::spells && current.spells.phase == BrowserSpellsPhase::installed
        && current.spells.presentation_generation == widget.creature_view.creature_spell_generation
        && widget.creature_view.creature_spells.object == result.owner) {
        const auto& spells = widget.creature_view;
        result.spells = spells.creature_spell_selection.value_or(CreatureSpellSelection{
            spells.creature_spells.selected_class, spells.creature_spells.selected_metamagic});
    }
    result.count = current.parents.size();
    if (current.store) {
        const auto& store = current.store->lists;
        if (store.phase != BrowserListsPhase::installed || store.member.phase != BrowserListsPhase::installed
            || store.object != current.target.object || store.member.item.type != ObjectType::item
            || store.member.item != (result.count ? current.parents.front().inventory.object : result.owner)) { return std::nullopt; }
        result.store_item = store.member.item;
        result.store_title = current.store->title;
    }
    for (size_t i = 0; i < result.count; ++i) {
        const auto& parent = current.parents[i].inventory;
        const auto child = i + 1 < result.count ? current.parents[i + 1].inventory.object : result.owner;
        if (parent.phase != BrowserInventoryPhase::installed || child.type != ObjectType::item
            || (i == 0 && parent.object != (current.store ? result.store_item : current.target.object))) { return std::nullopt; }
        result.edges[i] = {parent.object, child, parent.page, current.parents[i].title};
    }
    if (!result.count && !current.store && result.owner != current.target.object) { return std::nullopt; }
    const auto& inventory = widget.inventory_view;
    for (const auto& row : inventory.creature_inventory.inventory) {
        if (int32_t(row.source_index) == inventory.creature_inventory_selection) { result.selected = row.item; }
    }
    return result;
}

bool advance_browser_workbench_restore(std::optional<BrowserWorkbenchRestore>& pending,
    const BrowserWorkbench& current, ObjectWorkbenchViewState& widget, const WorkspaceState& workspace)
{
    if (!pending) { return false; }
    auto& restore = *pending;
    const auto cancel = [&] { pending.reset(); return false; };
    const auto* tab = workspace.active_tab();
    if (restore.count > restore.edges.size() || restore.next > restore.count
        || !workspace.read_only || !tab || tab->id != restore.tab || tab->detail != restore.resource
        || widget.inventory_navigation || current.reset_required || !current.diagnostic.empty()) { return cancel(); }
    if (!current.target.area_request) { return false; }
    if (current.target.object != restore.source.object || current.target.context.world != restore.source.context.world
        || current.target.catalog_generation != restore.source.catalog_generation
        || current.target.service_generation != restore.source.service_generation
        || current.target.session_directory != restore.source.session_directory) { return cancel(); }
    if (current.details.phase != BrowserDetailsPhase::installed) { return false; }
    const bool final = restore.next == restore.count;
    const auto owner = final ? restore.owner : restore.edges[restore.next].owner;
    if (current.details.object != owner || widget.object_details.object != owner) { return cancel(); }
    const auto surface = final ? restore.surface : ObjectWorkbenchSurface::inventory;
    auto& inventory = widget.inventory_view;
    if (!restore.configured) {
        // New owner publication starts on Details. A user-selected surface wins.
        if (widget.object_workbench_surface != ObjectWorkbenchSurface::details && widget.object_workbench_surface != surface) { return cancel(); }
        widget.object_workbench_surface = surface;
        inventory.creature_inventory_page = 0;
        restore.expected_page = 0;
        restore.configured = true;
        if (surface != ObjectWorkbenchSurface::inventory && !(surface == ObjectWorkbenchSurface::spells && restore.spells)) { pending.reset(); }
        return true;
    }
    if (widget.object_workbench_surface != surface || inventory.creature_inventory_page != restore.expected_page) { return cancel(); }
    if (surface == ObjectWorkbenchSurface::spells && restore.spells) {
        auto& spells = widget.creature_view;
        if (spells.creature_spell_selection && *spells.creature_spell_selection != *restore.spells) { return cancel(); }
        if (current.spells.phase != BrowserSpellsPhase::installed) { return false; }
        const auto& snapshot = spells.creature_spells;
        if (snapshot.object != owner || !snapshot.read_only
            || std::ranges::find(snapshot.classes, restore.spells->class_id, &CreatureSpellChoice::value) == snapshot.classes.end()
            || std::ranges::find(snapshot.metamagic, restore.spells->modifier, &CreatureSpellChoice::value) == snapshot.metamagic.end()) { return cancel(); }
        if (snapshot.selected_class == restore.spells->class_id && snapshot.selected_metamagic == restore.spells->modifier) {
            pending.reset();
        } else {
            spells.creature_spell_selection = *restore.spells;
        }
        return true;
    }
    if (current.inventory.phase != BrowserInventoryPhase::installed) { return false; }
    const auto& grid = inventory.creature_inventory;
    if (!grid.read_only || grid.status != InventoryViewStatus::ready || grid.object != owner
        || current.inventory.presentation_generation != inventory.presentation_generation) { return cancel(); }
    const int page = final ? restore.page : restore.edges[restore.next].page;
    if (page < 0 || page >= grid.page_count) { return cancel(); }
    if (grid.selected_page != page) {
        inventory.creature_inventory_page = restore.expected_page = page;
        return true;
    }
    const auto item = final ? restore.selected : restore.edges[restore.next].item;
    const auto row = std::ranges::find(grid.inventory, item, &InventoryRow::item);
    if (final) {
        if (row != grid.inventory.end()) { inventory.creature_inventory_selection = int32_t(row->source_index); }
        pending.reset();
        return true;
    }
    if (row == grid.inventory.end() || row->page != page) { return cancel(); }
    inventory.creature_inventory_selection = int32_t(row->source_index);
    InventoryItemNavigationClick click;
    click.kind = InventoryItemNavigationClick::Kind::edit;
    click.surface = ObjectWorkbenchSurface::inventory;
    click.owner = owner;
    click.item = item;
    click.tab_id = tab->id;
    click.selection = inventory.creature_inventory_selection;
    click.page = page;
    click.external = true;
    click.details_publication = widget.object_details_publication;
    click.inventory_publication = inventory.presentation_generation;
    widget.inventory_navigation = std::move(click);
    ++restore.next;
    restore.configured = false;
    return true;
}

bool load_browser_workbench_bindings(smalls::Runtime& runtime, std::string_view module,
    BrowserWorkbenchBindings& output, std::string& error)
{
    ERRARE("[client/workbench] load installed UI bindings '{}'", module);
    BrowserWorkbenchBindings next;
    if (!load_workbench_title_bindings(runtime, module, next.titles, error)
        || !load_workbench_text_bindings(runtime, module, next.text, error)
        || !load_workbench_information_bindings(runtime, module, next.information, error)
        || !load_workbench_catalogue_bindings(runtime, module, next.catalogues, error)
        || !load_workbench_spell_bindings(runtime, module, next.spells, error)
        || !load_workbench_list_bindings(runtime, module, next.lists, error)
        || !load_workbench_appearance_bindings(runtime, module, next.appearances, error)
        || !load_body_preview_bindings(runtime, module, next.bodies, error)
        || !load_item_preview_bindings(runtime, module, next.items, error)) { return false; }
    output = std::move(next);
    return true;
}

bool cancel_browser_workbench(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    RmlSmallsBridge& bridge, VirtualListHost& lists, uint64_t now,
    BrowserWorkbench& output, std::string& error, render::viewer::ViewerSession* item_viewer, bool retain_details)
{
    error.clear();
    // Release displayed consumers before any retained source page.
    bool ok = cancel_items(session, views, widget, item_viewer, now, output, error, retain_details);
    std::string detail;
    const bool details_ok = retain_details
        ? suspend_browser_details(session, views, widget, workspace, now, output.details, detail)
        : cancel_browser_details(session, views, widget, workspace, now, output.details, detail);
    if (!details_ok) {
        if (error.empty()) { error = detail; }
        ok = false;
    }
    if (!cancel_sections(session, views, viewer, presentation, widget, bridge, lists, now, output, detail)) {
        if (error.empty()) { error = detail; }
        ok = false;
    }
    for (size_t i = output.parents.size(); i > 0; --i) {
        auto& parent = output.parents[i - 1];
        if (!cancel_browser_inventory(session, views, parent.widget, now, parent.inventory, detail)) {
            if (error.empty()) { error = detail; }
            ok = false;
        }
    }
    if (output.store) {
        if (!cancel_browser_icons(session, views, now, output.store->icons, detail)) {
            if (error.empty()) { error = detail; }
            ok = false;
        }
        if (!cancel_browser_lists(session, views, lists, now, output.store->lists, detail)) {
            if (error.empty()) { error = detail; }
            ok = false;
        }
    }
    if (ok) {
        if (output.details.phase != BrowserDetailsPhase::suspended
            && !cancel_items(session, views, widget, item_viewer, now, output, error)) { return false; }
        auto retained_items = std::move(output.items);
        auto retained = std::move(output.details);
        output = {};
        if (retained.phase == BrowserDetailsPhase::suspended) {
            output.details = std::move(retained);
            output.items = std::move(retained_items);
        }
        widget.inventory_view.item_icon_cache.retained_sources.clear();
    } else {
        if (error.empty()) { error = output.diagnostic; }
        output.reset_required = true;
        output.diagnostic = error;
    }
    return ok;
}

bool advance_browser_workbench(BrowserSession& session, BrowserViews& views,
    const BrowserMetadata& metadata, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, RmlSmallsBridge& bridge, VirtualListHost& lists,
    const BrowserWorkbenchBindings& bindings, ObjectHandle selection,
    uint64_t now, BrowserWorkbench& output, render::viewer::ViewerSession* item_viewer, BrowserWorkbenchRestore* restore)
{
    const auto before = state_key(output, widget);
    if (output.reset_required) { return false; }
    const auto* tab = workspace.active_tab();
    if (!tab || tab->kind != (presentation.area.type == ObjectType::area ? WorkspaceTabKind::area : WorkspaceTabKind::preview) || !workspace.read_only
        || metadata.phase != BrowserMetadataPhase::ready || !presentation.area_request) {
        if (output.target.area_request) {
            std::string error;
            (void)cancel_browser_workbench(session, views, viewer, presentation, widget, workspace,
                bridge, lists, now, output, error, item_viewer);
        }
        return before != state_key(output, widget);
    }
    if (selection.type == ObjectType::invalid) { selection = presentation.area; }
    if (restore && (restore->count || restore->store_item.type == ObjectType::item)
        && (restore->reacquiring || (output.details.phase == BrowserDetailsPhase::suspended && output.details.object == restore->owner))) {
        std::string error;
        try {
            ERRARE("[client/workbench] reacquire parents {} of {} for Item {}", restore->next, restore->count, restore->owner.to_ull());
            const bool from_store = restore->store_item.type == ObjectType::item;
            require_with_context(restore->count + size_t(from_store) <= browser_workbench_parent_limit && restore->next <= restore->count
                    && restore->tab == tab->id && restore->resource == tab->detail
                    && restore->source.object == selection && restore->source.context.world == session.dependencies.world
                    && restore->source.catalog_generation == session.generation && restore->source.session_directory == session.directory
                    && restore->source.service_generation == presentation.service_generation
                    && output.details.phase == BrowserDetailsPhase::suspended && widget.object_details.external
                    && output.details.language == widget.toolset_language
                    && widget.object_details.object == restore->owner && widget.object_details_publication == output.details.publication
                    && !widget.inventory_navigation
                    && (widget.object_workbench_surface == restore->surface
                        || (restore->surface == ObjectWorkbenchSurface::locstring && widget.object_workbench_surface == ObjectWorkbenchSurface::details)),
                "Nested restoration selection, display or session changed");
            const auto information = std::ranges::find(bindings.information, ObjectWorkbenchSurface::inventory, &WorkbenchInformationBinding::surface);
            require_with_context(!restore->count || information != bindings.information.end(), "Nested restoration has no inventory binding");
            if (!restore->reacquiring) {
                const auto target = capture_browser_area_selection(session, views, viewer, presentation, tab->detail, selection);
                require_with_context(target.has_value() && output.parents.empty() && !output.store, "Nested restoration requires a current root and released parent pages");
                require_with_context(!from_store || (selection.type == ObjectType::store && (restore->count || restore->store_item == restore->owner)),
                    "Store restoration ancestry is inconsistent");
                for (size_t i = 0; i < restore->count; ++i) {
                    const auto& edge = restore->edges[i];
                    require_with_context(edge.owner == (i ? restore->edges[i - 1].item : (from_store ? restore->store_item : selection))
                            && edge.item.type == ObjectType::item
                            && (i + 1 != restore->count || edge.item == restore->owner),
                        "Nested restoration ancestry is inconsistent");
                }
                output.target = *target;
                restore->next = 0;
                restore->reacquiring = true;
            }
            require_with_context(browser_area_selection_current(session, views, viewer, presentation, tab->detail, output.target),
                "Nested restoration root changed during acquisition");
            if (from_store) {
                if (!output.store) {
                    const auto binding = std::ranges::find(bindings.lists, ObjectWorkbenchSurface::store_inventory, &WorkbenchListBinding::surface);
                    require_with_context(binding != bindings.lists.end(), "Store restoration has no list binding");
                    auto& store = output.store.emplace();
                    store.title = restore->store_title;
                    if (!begin_browser_lists(session, views, viewer, presentation, lists, BrowserObjectTarget{output.target},
                            binding->target, widget.toolset_language, tab->detail, now, store.lists, error)) {
                        throw std::runtime_error(error_with_context(error));
                    }
                }
                auto& store = *output.store;
                const auto phase = advance_browser_lists(session, views, viewer, presentation, lists, tab->detail, now, store.lists);
                require_with_context(phase != BrowserListsPhase::failed && phase != BrowserListsPhase::reset_required, store.lists.diagnostic);
                require_with_context(store.lists.member.phase != BrowserListsPhase::failed
                        && store.lists.member.phase != BrowserListsPhase::reset_required,
                    store.lists.member.diagnostic);
                if (phase != BrowserListsPhase::installed) { return before != state_key(output, widget); }
                if (store.lists.member.phase == BrowserListsPhase::idle) {
                    const UiListSelection intended_row{store.lists.target.list_id, std::to_string(restore->store_item.to_ull()), -1};
                    require_with_context(lists.set_selected(store.lists.target.list_id, intended_row, false), "Restored Store no longer contains the selected Item");
                    const auto selected = lists.get_selected(store.lists.target.list_id);
                    require_with_context(selected.has_value(), "Restored Store selection is unavailable");
                    if (!begin_browser_list_member(session, views, lists, *selected, now, store.lists, error)) {
                        throw std::runtime_error(error_with_context(error));
                    }
                }
                if (store.lists.member.phase != BrowserListsPhase::installed) { return before != state_key(output, widget); }
                if (store.icons.phase == BrowserIconsPhase::idle
                    && !begin_browser_icons(session, views, store.lists.member.request, 0, {&restore->store_item, 1}, now, store.icons, error)) {
                    throw std::runtime_error(error_with_context(error));
                }
            }
            if (restore->next < restore->count) {
                const auto index = restore->next;
                const auto& edge = restore->edges[index];
                require_with_context(output.parents.size() == index || output.parents.size() == index + 1,
                    "Nested restoration parent slots changed");
                if (output.parents.size() == index) {
                    auto& parent = output.parents.emplace_back();
                    parent.title = edge.title;
                    const BrowserObjectTarget target{output.target, index ? output.parents[index - 1].inventory.page_request : (from_store ? output.store->lists.member.request : 0),
                        (index || from_store) ? edge.owner : ObjectHandle{}};
                    if (!begin_browser_inventory(session, views, viewer, presentation, parent.widget, target,
                            metadata.requests[0], *information, widget.toolset_language, edge.page, 0,
                            tab->detail, now, parent.inventory, error)) { throw std::runtime_error(error_with_context(error)); }
                }
                auto& parent = output.parents[index];
                const auto phase = advance_browser_inventory(session, views, viewer, presentation, parent.widget,
                    tab->detail, now, parent.inventory, widget.inventory_view.item_icon_cache);
                require_with_context(phase != BrowserInventoryPhase::failed && phase != BrowserInventoryPhase::reset_required,
                    parent.inventory.diagnostic);
                if (phase != BrowserInventoryPhase::installed) { return before != state_key(output, widget); }
                const auto& rows = parent.widget.creature_inventory.inventory;
                const auto member = std::ranges::find(rows, edge.item, &InventoryRow::item);
                require_with_context(member != rows.end() && member->page == edge.page, "Restored parent no longer contains the selected Item");
                parent.widget.creature_inventory_selection = int32_t(member->source_index);
                ++restore->next;
                retain_inventory_icons(widget, output);
                if (restore->next < restore->count) { return true; }
            }
            const BrowserObjectTarget target{output.target, output.parents.empty() ? output.store->lists.member.request : output.parents.back().inventory.page_request, restore->owner};
            if (!begin_browser_details(session, views, viewer, presentation, widget, workspace, target,
                    metadata.requests[0], metadata.requests[1], bindings.titles, bindings.text,
                    now, output.details, error)) { throw std::runtime_error(error_with_context(error)); }
            output.surface.reset();
            restore->reacquiring = false;
            restore->configured = false;
        } catch (const std::exception& ex) {
            const auto diagnostic = error_with_context(ex.what());
            (void)cancel_browser_workbench(session, views, viewer, presentation, widget, workspace,
                bridge, lists, now, output, error, item_viewer);
            output.diagnostic = diagnostic;
            restore->reacquiring = false;
            restore->count = 0;
            return true;
        }
    }
    const bool changed = output.details.phase == BrowserDetailsPhase::suspended
        || output.target.object != selection || output.target.area_request != presentation.area_request
        || output.target.context != presentation.context || output.target.scene_generation != presentation.scene_generation
        || output.target.service_generation != presentation.service_generation
        || output.target.session_directory != session.directory || output.details.language != widget.toolset_language;
    std::string error;
    if (changed) {
        const bool retain = output.details.object == selection;
        if (!cancel_browser_workbench(session, views, viewer, presentation, widget, workspace,
                bridge, lists, now, output, error, item_viewer, retain)) { return true; }
        const auto target = capture_browser_area_selection(session, views, viewer, presentation, tab->detail, selection);
        if (!target) { return before != state_key(output, widget); }
        output.target = *target;
        if (!begin_browser_details(session, views, viewer, presentation, widget, workspace, {*target},
                metadata.requests[0], metadata.requests[1], bindings.titles, bindings.text,
                now, output.details, error)) {
            output.reset_required = output.details.phase == BrowserDetailsPhase::reset_required;
            if (!output.reset_required) { output.details.phase = BrowserDetailsPhase::failed; }
            output.details.language = widget.toolset_language;
            output.details.diagnostic = error;
            output.diagnostic = error;
            return true;
        }
    }
    bool parents_changed = false;
    if (auto click = std::exchange(widget.inventory_navigation, std::nullopt)) {
        const bool current = click->tab_id == tab->id && click->owner == output.details.object
            && inventory_item_navigation_current(*click, widget, lists);
        const auto parent_object = !output.parents.empty() ? output.parents.back().inventory.object
            : output.store                                 ? output.store->lists.object
                                                           : ObjectHandle{};
        const bool back = current && click->kind == InventoryItemNavigationClick::Kind::back
            && parent_object != ObjectHandle{} && click->item == parent_object;
        const bool open = current && click->kind == InventoryItemNavigationClick::Kind::edit
            && output.surface == ObjectWorkbenchSurface::inventory
            && output.details.phase == BrowserDetailsPhase::installed
            && output.inventory.phase == BrowserInventoryPhase::installed
            && output.inventory.object == output.details.object
            && output.inventory.presentation_generation == widget.inventory_view.presentation_generation;
        if (current && click->kind == InventoryItemNavigationClick::Kind::edit
            && click->surface == ObjectWorkbenchSurface::store_inventory && !output.store
            && output.details.phase == BrowserDetailsPhase::installed
            && output.lists.root_publication == widget.object_details_publication) {
            const UiListSelection selected{output.lists.target.list_id, click->store_key, click->selection};
            if (begin_browser_list_member(session, views, lists, selected, now, output.lists, error)) {
                output.store_pending = true;
                output.diagnostic.clear();
            } else {
                output.diagnostic = error;
                return true;
            }
        }
        if (open && output.parents.size() + size_t(output.store.has_value()) >= browser_workbench_parent_limit) {
            output.diagnostic = "The maximum retained inventory depth has been reached. Use Back before opening another container.";
            return true;
        }
        if (open || back) {
            parents_changed = true;
            if (!cancel_items(session, views, widget, item_viewer, now, output, error)) { return true; }
            if (back && !cancel_sections(session, views, viewer, presentation, widget, bridge, lists, now, output, error)) {
                output.diagnostic = error;
                return true;
            }
            BrowserObjectTarget target{output.target};
            if (open) {
                target.inventory_request = output.inventory.page_request;
                target.item = click->item;
                auto& parent = output.parents.emplace_back();
                parent.title = widget.object_title;
                parent.widget.presentation_generation = widget.inventory_view.presentation_generation;
                move_inventory_rows(widget.inventory_view, parent.widget);
                parent.inventory = std::exchange(output.inventory, {});
            } else {
                // Explicit Back can skip an invalidated nested source, retaining
                // the closest still-admissible parent or the placed root.
                while (output.parents.size() > 1 || (!output.parents.empty() && output.store)) {
                    auto& parent = output.parents.back();
                    ObjectHandle placed{};
                    if (build_browser_inventory_owners(views, parent.inventory.inventory_request,
                            {&parent.inventory.object, 1}, {&placed, 1}, error)
                        && placed == output.target.object) { break; }
                    if (!cancel_browser_inventory(session, views, parent.widget, now, parent.inventory, error)) {
                        output.reset_required = true;
                        output.diagnostic = error;
                        return true;
                    }
                    output.parents.pop_back();
                }
                if (!output.parents.empty()) {
                    const auto& parent = output.parents.back().inventory;
                    target.inventory_request = parent.inventory_request;
                    target.item = parent.inventory_request ? parent.object : ObjectHandle{};
                }
            }
            if (begin_browser_details(session, views, viewer, presentation, widget, workspace, target,
                    metadata.requests[0], metadata.requests[1], bindings.titles, bindings.text,
                    now, output.details, error)) {
                output.surface.reset();
                output.diagnostic.clear();
            } else {
                if (open) { (void)restore_inventory(session, views, widget, now, output, error); }
                output.diagnostic = error;
                output.reset_required |= output.details.phase == BrowserDetailsPhase::reset_required;
            }
        }
    }
    if (output.store_pending) {
        if (widget.object_workbench_surface != ObjectWorkbenchSurface::store_inventory
            || output.details.phase != BrowserDetailsPhase::installed) {
            output.store_pending = false;
        } else {
            const auto phase = advance_browser_lists(session, views, viewer, presentation, lists, tab->detail, now, output.lists);
            report(phase, output.lists.diagnostic, output);
            report(output.lists.member.phase, output.lists.member.diagnostic, output);
            if (phase != BrowserListsPhase::installed || output.lists.member.phase != BrowserListsPhase::loading) {
                output.store_pending = false;
                if (phase == BrowserListsPhase::installed && output.lists.member.phase == BrowserListsPhase::installed) {
                    // Selection may change after the install ack and before this
                    // frame consumes it. Revalidate the exact captured row.
                    if (!begin_browser_list_member(session, views, lists, output.lists.member.selection, now, output.lists, error)) {
                        output.diagnostic = error;
                        return true;
                    }
                    const BrowserObjectTarget target{output.target, output.lists.member.request, output.lists.member.item};
                    output.store.emplace(BrowserWorkbenchStore{std::exchange(output.lists, {}), widget.object_title});
                    if (begin_browser_details(session, views, viewer, presentation, widget, workspace, target,
                            metadata.requests[0], metadata.requests[1], bindings.titles, bindings.text,
                            now, output.details, error)) {
                        output.surface.reset();
                        output.diagnostic.clear();
                        if (!begin_browser_icons(session, views, target.inventory_request, 0, {&target.item, 1},
                                now, output.store->icons, error)) {
                            output.store->icons.phase = BrowserIconsPhase::failed;
                            output.store->icons.diagnostic = error;
                        }
                    } else {
                        output.lists = std::move(output.store->lists);
                        output.store.reset();
                        output.diagnostic = error;
                        output.reset_required |= output.details.phase == BrowserDetailsPhase::reset_required;
                    }
                }
            }
        }
    }
    if (output.store) {
        report(advance_browser_lists(session, views, viewer, presentation, lists, tab->detail, now, output.store->lists),
            output.store->lists.diagnostic, output);
        auto& icons = output.store->icons;
        // A late icon may finish while this Item's own grid is visible. Protect
        // that grid during composition as well as the retained ancestor rows.
        const bool composing = icons.phase == BrowserIconsPhase::loading;
        if (composing) { retain_inventory_icons(widget, output, true); }
        const auto before_icons = icons.phase;
        report(advance_browser_icons(session, views, widget.inventory_view.item_icon_cache, now, icons),
            icons.diagnostic, output);
        if (composing || before_icons != icons.phase) { retain_inventory_icons(widget, output); }
    }
    for (auto& parent : output.parents) {
        const auto phase = parent.inventory.phase;
        report(advance_browser_inventory(session, views, viewer, presentation, parent.widget,
                   tab->detail, now, parent.inventory, widget.inventory_view.item_icon_cache),
            parent.inventory.diagnostic, output);
        parents_changed |= phase != parent.inventory.phase;
    }
    if (parents_changed) { retain_inventory_icons(widget, output); }
    const auto live_record = [&](uint64_t request) {
        const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
        return request && row != views.rows.end()
            && row->kind == server::ViewKind::information_records
            && row->phase == BrowserViewPhase::live && !row->cancelled;
    };
    const uint64_t retained_record = output.classes.phase == BrowserClassesPhase::installed && live_record(output.classes.request)
        ? output.classes.request
        : output.items.phase == BrowserItemPreviewsPhase::installed && live_record(output.items.request)
        ? output.items.request
        : 0;
    const auto retained_records = retained_record
        ? std::span<const uint64_t>{&retained_record, 1}
        : std::span<const uint64_t>{};
    const auto details = advance_browser_details(session, views, viewer, presentation, widget, workspace, now, output.details, retained_records);
    report(details, output.details.diagnostic, output);
    if (!output.parents.empty() && details == BrowserDetailsPhase::installed
        && output.details.object == output.parents.back().inventory.object) {
        if (!restore_inventory(session, views, widget, now, output, error)) { return true; }
    }
    if (output.store && output.parents.empty() && details == BrowserDetailsPhase::installed
        && output.details.object == output.store->lists.object) {
        if (!cancel_browser_icons(session, views, now, output.store->icons, error)) {
            output.reset_required = true;
            output.diagnostic = error;
            return true;
        }
        if (output.store->lists.phase == BrowserListsPhase::installed) {
            output.lists = std::move(output.store->lists);
            output.lists.root_publication = widget.object_details_publication;
            output.surface = ObjectWorkbenchSurface::store_inventory;
        } else if (!cancel_browser_lists(session, views, lists, now, output.store->lists, error)) {
            output.reset_required = true;
            output.diagnostic = error;
            return true;
        }
        output.store.reset();
        retain_inventory_icons(widget, output);
        widget.object_workbench_surface = ObjectWorkbenchSurface::store_inventory;
    }
    sync_parents(widget, output);
    if (!output.parents.empty() && details == BrowserDetailsPhase::installed) {
        const auto& parent = output.parents.back();
        if (parent.inventory.phase == BrowserInventoryPhase::installed) {
            (void)refresh_inventory_item_preview(widget.item_preview, output.details.object,
                parent.widget.creature_inventory, widget.inventory_view.item_icon_cache,
                parent.widget.presentation_generation);
        }
    } else if (output.store && details == BrowserDetailsPhase::installed
        && output.details.object == output.store->lists.member.item) {
        const auto& icons = output.store->icons;
        const bool installed = icons.phase == BrowserIconsPhase::installed && icons.images.sources.size() == 1;
        (void)refresh_received_item_preview(widget.item_preview, output.details.object, output.store->lists.object,
            installed ? std::string_view{icons.images.sources[0]} : std::string_view{},
            widget.inventory_view.item_icon_cache, installed ? icons.source : 0);
    }
    if (details != BrowserDetailsPhase::installed) {
        const bool retain_item = details == BrowserDetailsPhase::loading
            && output.items.phase == BrowserItemPreviewsPhase::suspended
            && output.items.item == output.details.object
            && widget.object_details.status == ObjectDetailsStatus::ready;
        (void)cancel_items(session, views, widget, item_viewer, now, output, error, retain_item);
        if (output.surface && !cancel_sections(session, views, viewer, presentation, widget, bridge, lists, now, output, error)) {
            output.diagnostic = error;
        }
        return before != state_key(output, widget);
    }
    const auto surface = widget.object_workbench_surface;
    const int32_t page = widget.inventory_view.creature_inventory_page;
    const bool entering = output.surface != surface;
    if (entering) {
        if (!cancel_sections(session, views, viewer, presentation, widget, bridge, lists, now, output, error)) {
            output.diagnostic = error;
            return true;
        }
        output.surface = surface;
        output.diagnostic.clear();
        const auto information = std::ranges::find(bindings.information, surface, &WorkbenchInformationBinding::surface);
        const auto inventory_request = output.details.inventory_request;
        const bool supported = !inventory_request || surface == ObjectWorkbenchSurface::details
            || surface == ObjectWorkbenchSurface::locstring || surface == ObjectWorkbenchSurface::inventory || surface == ObjectWorkbenchSurface::variables
            || surface == ObjectWorkbenchSurface::appearance || surface == ObjectWorkbenchSurface::item_properties;
        if (!supported) {
            error = "This section is not available for an inventory Item";
        } else
            switch (surface) {
            case ObjectWorkbenchSurface::sheet:
                (void)begin_browser_sheet(session, views, viewer, presentation, bridge, output.target,
                    metadata.requests[0], bindings.information, widget.toolset_language, tab->detail, now, output.sheet, error);
                break;
            case ObjectWorkbenchSurface::classes:
                (void)begin_browser_classes(session, views, viewer, presentation, widget, workspace,
                    metadata.requests[0], metadata.requests[1], bindings.information, now, output.classes, error);
                break;
            case ObjectWorkbenchSurface::variables:
                (void)begin_browser_variables(session, views, widget, workspace, inventory_request ? inventory_request : presentation.area_request, now, output.variables, error);
                break;
            case ObjectWorkbenchSurface::feats: {
                const auto binding = std::ranges::find(bindings.catalogues, surface, &WorkbenchCatalogueBinding::surface);
                if (binding == bindings.catalogues.end()) {
                    error = "The installed UI has no information binding for this section";
                    break;
                }
                (void)begin_browser_feats(session, views, viewer, presentation, widget.creature_view, output.target,
                    metadata.requests[0], metadata.requests[1], *binding, tab->detail, now, output.feats, error);
                break;
            }
            case ObjectWorkbenchSurface::spells:
                (void)begin_browser_spells(session, views, viewer, presentation, widget.creature_view, output.target,
                    metadata.requests[0], metadata.requests[1], bindings.spells, tab->detail, now, output.spells, error);
                break;
            case ObjectWorkbenchSurface::inventory:
                if (information == bindings.information.end()) {
                    error = "The installed UI has no information binding for this section";
                    break;
                }
                if (page < 0 || page > UINT8_MAX) {
                    error = "Inventory page is outside the supported range";
                    break;
                }
                (void)begin_browser_inventory(session, views, viewer, presentation, widget.inventory_view, BrowserObjectTarget{output.target, inventory_request, inventory_request ? output.details.object : ObjectHandle{}},
                    metadata.requests[0], *information, widget.toolset_language, static_cast<uint8_t>(page), 0,
                    tab->detail, now, output.inventory, error);
                break;
            case ObjectWorkbenchSurface::appearance:
                if (begin_browser_appearances(session, views, viewer, presentation, widget, workspace,
                        metadata.requests[0], metadata.requests[1], bindings.appearances, now, output.appearances, error, inventory_request)
                    && !inventory_request && presentation.area.type == ObjectType::area && selection.type == ObjectType::creature) {
                    (void)begin_browser_body_previews(session, views, viewer, presentation, tab->detail,
                        metadata.requests[0], metadata.requests[1], bindings.bodies, now, output.bodies, error);
                }
                break;
            case ObjectWorkbenchSurface::store_inventory:
            case ObjectWorkbenchSurface::spawns:
            case ObjectWorkbenchSurface::sounds:
            case ObjectWorkbenchSurface::item_properties:
                (void)begin_browser_workbench_lists(session, views, viewer, presentation, lists, widget, workspace,
                    bindings.lists, now, output.lists, error, inventory_request,
                    metadata.requests[0], metadata.requests[1]);
                break;
            default:
                break;
            }
        if (!error.empty()) { output.diagnostic = error; }
    }
    // Each controller is an idle no-op outside its selected section. This fixed
    // batch also drains failure state without introducing a second request queue.
    report(advance_browser_sheet(session, views, viewer, presentation, bridge, tab->detail, now, output.sheet), output.sheet.diagnostic, output);
    report(advance_browser_classes(session, views, viewer, presentation, widget, workspace, now, output.classes), output.classes.diagnostic, output);
    report(advance_browser_variables(session, views, widget, workspace, now, output.variables), output.variables.diagnostic, output);
    report(advance_browser_feats(session, views, viewer, presentation, widget.creature_view, tab->detail, now, output.feats), output.feats.diagnostic, output);
    report(advance_browser_spells(session, views, viewer, presentation, widget.creature_view, tab->detail, now, output.spells), output.spells.diagnostic, output);
    report(advance_browser_workbench_lists(session, views, viewer, presentation, lists, widget, workspace, bindings.lists, now, output.lists), output.lists.diagnostic, output);
    widget.item_properties_editable = output.lists.phase == BrowserListsPhase::installed
        && output.lists.target.surface == ObjectListSurface::item_properties
        && output.lists.item_properties.available_ready;
    report(advance_browser_inventory(session, views, viewer, presentation, widget.inventory_view, tab->detail, now, output.inventory), output.inventory.diagnostic, output);
    report(advance_browser_appearances(session, views, viewer, presentation, widget, workspace, now, output.appearances), output.appearances.diagnostic, output);
    report(advance_browser_body_previews(session, views, viewer, presentation, tab->detail, now, output.bodies), output.bodies.diagnostic, output);
    sync_items(session, views, viewer, presentation, widget, workspace, bindings, item_viewer, now, output);
    return entering || before != state_key(output, widget);
}
} // namespace nw::toolset
