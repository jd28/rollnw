#include "browser_lists.hpp"
#include "browser_authoring.hpp"
#include "object_workbench_view.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include <nw/util/utf8.hpp>

namespace nw::toolset {
namespace {
using Phase = BrowserListsPhase;

const BrowserView* inventory(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}

bool current_inventory(const BrowserViews& views, const BrowserLists& demand)
{
    if (!demand.inventory_request) { return true; }
    const auto* row = inventory(views, demand.inventory_request);
    return row && row->phase == BrowserViewPhase::live && !row->cancelled
        && (row->kind == server::ViewKind::inventory_pages || row->kind == server::ViewKind::lists)
        && row->parent == demand.selection.area_request && row->requested_scope == demand.area
        && row->accepted.key.context == demand.inventory_context;
}

void bind_inventory(const BrowserViews& views, BrowserLists& demand)
{
    ERRARE("[client/lists] page {} placed owner {} Item {}", demand.inventory_request,
        demand.selection.object.to_ull(), demand.object.to_ull());
    const auto* row = inventory(views, demand.inventory_request);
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

bool external_workbench(const ObjectWorkbenchTarget& target, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace)
{
    return workspace.read_only && workbench.object_details.external && target.matches_active_tab
        && target.details_ready && (target.area_tab || target.preview_tab);
}

bool owns_widget(const VirtualListHost& host, const BrowserLists& demand)
{
    return demand.publication && host.generation() == demand.host_generation
        && host.publication(demand.target.list_id) == demand.publication;
}

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserLists& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}

bool matches(const BrowserView& row, const BrowserLists& demand)
{
    return row.kind == server::ViewKind::lists && row.parent == demand.selection.area_request
        && row.inventory_request == demand.inventory_request
        && row.requested_scope == demand.area && row.list_selections == demand.pending;
}

ObjectListSelection member_selection(const BrowserLists& demand)
{
    return {demand.object, demand.target.surface, demand.language,
        static_cast<uint32_t>(demand.member.selection.index), 1};
}

bool matches_member(const BrowserView& row, const BrowserLists& demand)
{
    return row.kind == server::ViewKind::lists && row.parent == demand.selection.area_request
        && row.inventory_request == demand.inventory_request && row.requested_scope == demand.area
        && row.list_selections.size() == 1 && row.list_selections[0] == member_selection(demand);
}

bool selected_member(const VirtualListHost& host, const BrowserLists& demand)
{
    const auto selected = host.get_selected(demand.target.list_id);
    return selected && selected->index == demand.member.selection.index && selected->key == demand.member.selection.key;
}

void lease(uint64_t progress, uint64_t now)
{
    require_with_context(now >= progress && now - progress < server::view_transfer_lease_ms,
        "Collection receipt, installation or capacity wait timed out");
}

bool waiting(const BrowserViews& views)
{
    return browser_views_waiting(views, server::ViewKind::lists);
}

bool publish(VirtualListHost& host, BrowserLists& demand, std::string_view title,
    std::span<const UiListItem> rows, std::string& error)
{
    const UiListPublication input{demand.target.list_id, title, rows, {},
        demand.target.surface == ObjectListSurface::sound_resources};
    if (!host.publish_lists({&input, 1}, error)) { return false; }
    demand.host_generation = host.generation();
    demand.publication = host.publication(demand.target.list_id);
    return true;
}

void clear_staging(BrowserLists& demand)
{
    std::vector<UiListItem>{}.swap(demand.rows);
    demand.bytes = 0;
}

constexpr std::string_view item_available_list = "item.properties.available";
constexpr std::string_view item_options_list = "item.properties.options";

bool owns_item_list(const VirtualListHost& host, const BrowserLists& demand, std::string_view id, uint64_t publication)
{
    return publication && host.generation() == demand.host_generation && host.publication(id) == publication;
}

bool matches_item_records(const BrowserView& row, const BrowserLists& demand)
{
    return row.kind == server::ViewKind::information_records && row.parent == demand.selection.area_request
        && row.inventory_request == demand.inventory_request && row.requested_scope == demand.area
        && row.manifest_request == demand.item_properties.manifest_request
        && row.rules_request == demand.item_properties.rules_request
        && row.record_selections.size() == 1 && row.record_selections[0].owner == demand.object;
}

void release_item_property_lists(VirtualListHost& host, BrowserLists& demand)
{
    auto& ip = demand.item_properties;
    std::array<std::string_view, 2> ids{};
    size_t count = 0;
    if (owns_item_list(host, demand, item_available_list, ip.available_publication)) { ids[count++] = item_available_list; }
    if (owns_item_list(host, demand, item_options_list, ip.options_publication)) { ids[count++] = item_options_list; }
    if (count) { host.release_lists(std::span{ids}.first(count)); }
    ip.available_publication = 0;
    ip.options_publication = 0;
}

bool close_item_property_options_popup(VirtualListHost& host, BrowserLists& demand, std::string& error)
{
    auto& ip = demand.item_properties;
    ip.options_open = false;
    ip.options_ready = false;
    ip.options_index = -1;
    ip.options_field = -1;
    ip.options.clear();
    if (!host.contains(item_options_list)) { return true; }
    if (host.externally_owned(item_options_list) && !owns_item_list(host, demand, item_options_list, ip.options_publication)) {
        return true;
    }
    const UiListPublication input{item_options_list, {}, {}, false};
    if (!host.publish_lists({&input, 1}, error)) { return false; }
    ip.options_publication = host.publication(item_options_list);
    return true;
}

bool close_request(const BrowserSession& session, BrowserViews& views, uint64_t now,
    BrowserLists& demand, std::string& error)
{
    clear_staging(demand);
    if (!same_session(session, views, demand)) { return true; }
    std::array<uint64_t, 4> requests{};
    size_t count = 0;
    const auto add = [&](uint64_t req, bool item_rec) {
        const auto active = std::span{requests}.first(count);
        if (!req || std::ranges::find(active, req) != active.end()) { return; }
        const auto row = std::ranges::find(views.rows, req, &BrowserView::request);
        if (row == views.rows.end()) { return; }
        if (item_rec) {
            require_with_context(matches_item_records(*row, demand), "Item property cleanup request belongs to another consumer");
        } else {
            require_with_context(req == demand.request ? matches(*row, demand) : matches_member(*row, demand),
                "Collection cleanup request belongs to another consumer");
        }
        requests[count++] = req;
    };
    add(demand.request, false);
    add(demand.member.request, false);
    add(demand.item_properties.available_request, true);
    add(demand.item_properties.options_request, true);
    return !count || close_browser_views(views, std::span{requests}.first(count), now, error);
}

bool close_member(const BrowserSession& session, BrowserViews& views, uint64_t now,
    const BrowserLists& demand, std::string& error)
{
    if (!demand.member.request || demand.member.request == demand.request || !same_session(session, views, demand)) { return true; }
    const auto row = std::ranges::find(views.rows, demand.member.request, &BrowserView::request);
    if (row == views.rows.end()) { return true; }
    require_with_context(matches_member(*row, demand), "Selected collection cleanup belongs to another consumer");
    return close_browser_views(views, {&demand.member.request, 1}, now, error);
}

void advance_member(BrowserSession& session, BrowserViews& views, const VirtualListHost& host,
    uint64_t now, BrowserLists& demand)
{
    auto& member = demand.member;
    if (member.phase != Phase::loading) { return; }
    ERRARE("[client/lists] selected Item {} row {} request {}", member.item.to_ull(), member.selection.index, member.request);
    std::string error;
    try {
        require_with_context(selected_member(host, demand), "Selected collection row changed before inspection");
        lease(member.started_ms, now);
        if (!member.request) {
            if (waiting(views)) { return; }
            const auto selection = member_selection(demand);
            if (!open_browser_lists(session, views, demand.selection.area_request,
                    {&selection, 1}, now, member.request, error)) { throw std::runtime_error(error_with_context(error)); }
            return;
        }
        const auto row = std::ranges::find(views.rows, member.request, &BrowserView::request);
        require_with_context(row != views.rows.end() && matches_member(*row, demand) && !row->cancelled,
            "Selected collection request disappeared or was replaced");
        require_with_context(row->phase != BrowserViewPhase::invalid && row->phase != BrowserViewPhase::closing,
            "Selected collection request was rejected or invalidated");
        if (row->phase != BrowserViewPhase::opening) {
            require_with_context(row->accepted.key.context.world == demand.selection.context.world
                    && row->accepted.key.context.sequence == demand.selection.context.sequence,
                "Selected collection source sequence changed");
        }
        if (row->phase == BrowserViewPhase::ready) {
            if (!views.outgoing.empty()) { return; }
            ObjectListPresentation page;
            if (!build_browser_list_presentations(views, member.request, {&page, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
            ERRARE("[client/lists] selected page expected total {} received {} rows {} Item {}",
                demand.total, page.total, page.items.size(), member.item.to_ull());
            require_with_context(page.total == demand.total && page.items.size() == 1
                    && page.items[0].key == member.selection.key,
                "Selected collection row no longer matches its displayed Item or total");
            std::vector<ObjectListSelection> pending{member_selection(demand)};
            if (!install_browser_views(views, {&member.request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
            // Installation retires the old final page. Keep its owned display;
            // only the single-row admission source changes, without republication.
            demand.request = member.request;
            demand.pending = std::move(pending);
        } else if (row->phase == BrowserViewPhase::live) {
            require_with_context(demand.request == member.request, "Selected collection was not installed by this consumer");
            member.phase = Phase::installed;
        }
    } catch (const std::exception& ex) {
        member.phase = Phase::failed;
        member.diagnostic = error_with_context(ex.what());
        if (!close_member(session, views, now, demand, error)) { throw std::runtime_error(error_with_context(error)); }
    }
}

void collect(const BrowserView& row, const BrowserViews& views, BrowserLists& demand)
{
    std::vector<ObjectListPresentation> pages(row.list_selections.size());
    std::string error;
    if (!build_browser_list_presentations(views, demand.request, pages, error)) { throw std::runtime_error(error); }
    require_with_context(!pages.empty(), "Collection response contains no selected pages");
    if (demand.rows.empty()) {
        demand.total = pages.front().total;
        demand.required = std::min(demand.total, demand.target.row_limit);
        require_with_context(demand.required <= browser_list_bytes_limit / sizeof(UiListItem), "Collection row storage exceeds budget");
        demand.rows.reserve(demand.required);
        demand.bytes = demand.rows.capacity() * sizeof(UiListItem);
        require_with_context(demand.bytes <= browser_list_bytes_limit, "Collection allocated row storage exceeds budget");
    }
    for (auto& page : pages) {
        ERRARE("[client/lists] page first {} count {} total {} acquired {} required {}",
            page.selection.first, page.items.size(), page.total, demand.rows.size(), demand.required);
        require_with_context(page.selection.owner == demand.object && page.selection.surface == demand.target.surface
                && page.selection.language == demand.language && page.selection.first == demand.rows.size()
                && page.total == demand.total && page.items.size() <= demand.required - demand.rows.size(),
            "Collection pages changed owner, range, total or source policy");
        for (auto& item : page.items) {
            const auto account = [&](const std::string& text) {
                require_with_context(text.capacity() < browser_list_bytes_limit - demand.bytes, "Collection text storage exceeds 16 MiB");
                demand.bytes += text.capacity() + 1;
            };
            account(item.key);
            account(item.icon_source);
            for (const auto& cell : item.cells) {
                account(cell);
            }
            demand.rows.push_back(std::move(item));
        }
    }
}
} // namespace

namespace {
bool record_authoring_available(const BrowserAuthoring* authoring)
{
    return authoring && (authoring->phase == BrowserAuthoringPhase::ready || authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)
        && !authoring->pending && !authoring->record_edit && !authoring->array_edit && !authoring->integer_edit
        && !authoring->string_edit && !authoring->spatial_edit && !authoring->variable_edit && !authoring->placement_edit
        && !authoring->tile_edit && !authoring->member_edit && authoring->outgoing.empty();
}
} // namespace

bool current_browser_list_edits(const BrowserSession& session, const BrowserViews& views,
    const VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    const BrowserLists& demand, uint64_t publication)
{
    const auto target = object_workbench_target(workbench, workspace);
    const auto* request = inventory(views, demand.request);
    return demand.phase == Phase::installed && publication == demand.publication && owns_widget(host, demand)
        && external_workbench(target, workbench, workspace) && target.object == demand.object
        && ((target.surface == ObjectWorkbenchSurface::spawns && demand.target.surface == ObjectListSurface::encounter_spawns)
            || (target.surface == ObjectWorkbenchSurface::sounds && demand.target.surface == ObjectListSurface::sound_resources)
            || (target.surface == ObjectWorkbenchSurface::item_properties && demand.target.surface == ObjectListSurface::item_properties))
        && same_session(session, views, demand) && current_inventory(views, demand)
        && request && request->phase == BrowserViewPhase::live && !request->cancelled && matches(*request, demand)
        && request->accepted.key.context.world == demand.selection.context.world
        && request->accepted.key.context.sequence == demand.selection.context.sequence;
}

bool prepare_browser_list_resources(const BrowserLists& demand, std::span<const WorkbenchListBinding> bindings,
    const VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    ToolsetBackend& backend, std::span<const Resource> sources, BrowserRecordEdit& output, std::string& error)
{
    ERRARE("[client/list-resource] owner {} publication {} generation {} sources {}", demand.object.to_ull(),
        demand.publication, demand.host_generation, sources.size());
    error.clear();
    try {
        const auto* views = backend.server_views();
        const auto& metadata = backend.server_metadata();
        require_with_context(views && metadata.phase == BrowserMetadataPhase::ready
                && record_authoring_available(backend.server_authoring())
                && current_browser_list_edits(backend.server_session(), *views, host, workbench, workspace, demand, demand.publication),
            "Load the current collection before dropping resources; another edit may be pending");
        require_with_context(!sources.empty() && sources.size() <= 4
                && std::ranges::all_of(sources, [](const auto& resource) { return resource.valid(); }),
            "Resource drop requires 1..4 valid resource keys");
        const auto binding = std::ranges::find(bindings, workbench.object_workbench_surface, &WorkbenchListBinding::surface);
        const auto* manifest = browser_information(*views, metadata.requests[0]);
        require_with_context(binding != bindings.end() && binding->target == demand.target && manifest,
            "Resource drop binding is unavailable");
        require_with_context(demand.total <= binding->target.row_limit && sources.size() <= binding->target.row_limit - demand.total,
            "Resource drop exceeds the collection row limit");
        WorkbenchListEdits selected;
        if (!select_workbench_list_edits({&*binding, 1}, *manifest, {&selected, 1}, error)) { return false; }
        require_with_context(selected.resource_action && selected.resource_action <= manifest->resource_preparations.size(),
            "This server does not advertise resource insertion for this collection");
        const auto& action = manifest->resource_preparations[selected.resource_action - 1];
        BrowserRecordEdit staged;
        staged.origin = BrowserRecordOrigin::lists;
        staged.publication = demand.publication;
        staged.publication_generation = demand.host_generation;
        staged.values.world = manifest->world;
        staged.values.generation = manifest->generation;
        auto& resources = staged.resources.emplace();
        resources.fields.push_back({{demand.object, selected.schema, selected.field}, 0, action.name, 0, uint32_t(sources.size())});
        resources.sources.reserve(sources.size());
        for (const auto& resource : sources) {
            resources.sources.push_back({std::string{resource.resref.view()}, uint32_t(resource.type)});
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool submit_browser_list_resources(BrowserRecordEdit draft, const BrowserLists& demand, std::span<const WorkbenchListBinding> bindings,
    const VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    ToolsetBackend& backend, std::string& error)
{
    ERRARE("[client/list-resource] submit owner {} publication {} generation {}", demand.object.to_ull(),
        draft.publication, draft.publication_generation);
    error.clear();
    try {
        require_with_context(draft.resources && !draft.resources->sources.empty() && draft.resources->sources.size() <= 4
                && draft.publication_generation == demand.host_generation
                && current_browser_record_edits(draft, demand.object, demand.publication),
            "Resource drop no longer belongs to this list publication");
        std::array<Resource, 4> sources;
        for (size_t i = 0; i < draft.resources->sources.size(); ++i) {
            const auto& source = draft.resources->sources[i];
            sources[i] = Resource{std::string_view{source.name}, static_cast<ResourceType::type>(source.type)};
        }
        BrowserRecordEdit current;
        if (!prepare_browser_list_resources(demand, bindings, host, workbench, workspace, backend,
                std::span{sources}.first(draft.resources->sources.size()), current, error)) { return false; }
        require_with_context(current.values.world == draft.values.world && current.values.generation == draft.values.generation
                && current.resources->fields == draft.resources->fields && current.resources->sources == draft.resources->sources,
            "Resource drop action or source keys changed");
        backend.server_authoring()->record_edit = std::move(current);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

CommandResult submit_browser_list_commands(BrowserLists& demand, std::span<const WorkbenchListBinding> bindings,
    VirtualListHost& host, const ObjectWorkbenchViewState& workbench, WorkspaceState& workspace,
    ToolsetBackend& backend, const CommandInvocation& invocation, CommandContext& context)
{
    const auto reject = [](std::string message = "Load the current editable collection and select a valid row; another edit may be pending") {
        return CommandResult{CommandStatus::rejected, std::move(message), CommandOutputChannel::warn};
    };
    if (invocation.command_id == "toolset.store.inventory.remove") {
        auto* authoring = backend.server_authoring();
        const auto* views = backend.server_views();
        if (context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
            || !views || !authoring
            || !current_browser_list_edits(backend.server_session(), *views, host, workbench, workspace, demand, demand.publication)
            || demand.target.surface != ObjectListSurface::store_inventory
            || demand.object.type != ObjectType::store) {
            return reject("Select a current Store inventory entry before removing it");
        }
        if (authoring->pending || !authoring->outgoing.empty()
            || authoring->integer_edit || authoring->string_edit || authoring->variable_edit
            || authoring->spatial_edit || authoring->member_edit || authoring->tile_edit
            || authoring->placement_edit || authoring->array_edit || authoring->record_edit
            || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled)) {
            return reject("Wait for the current edit before modifying Store inventory");
        }
        const auto selected = host.get_selected(demand.target.list_id);
        if (!selected || selected->index < 0 || static_cast<uint32_t>(selected->index) >= demand.required) {
            return reject("Select a current Store inventory entry before removing it");
        }
        uint64_t packed = 0;
        const auto parsed = std::from_chars(selected->key.data(), selected->key.data() + selected->key.size(), packed);
        if (selected->key.empty() || parsed.ec != std::errc{} || parsed.ptr != selected->key.data() + selected->key.size()) {
            return reject("The Store inventory selection is unavailable");
        }
        const auto item = ObjectHandle::from_ull(packed);
        if (item.type != ObjectType::item || item.id == object_invalid) {
            return reject("The Store inventory selection is unavailable");
        }
        authoring->placement_edit = BrowserPlacementEdit{demand.publication, 0, {}, {},
            {{demand.object, item, server::WorkspaceCollection::root, 0, 0, inventory_slot_grid}}, {}, true};
        (void)host.set_selected(demand.target.list_id, UiListSelection{.list_id = demand.target.list_id}, false);
        return CommandResult{CommandStatus::pending, "Submitting Store inventory removal...", CommandOutputChannel::none};
    }
    const bool ip_close = invocation.command_id == "toolset.item.properties.close";
    const bool ip_applied_activate = invocation.command_id == "toolset.item.properties.applied.activate";
    const bool ip_add = invocation.command_id == "toolset.item.properties.add";
    const bool ip_remove = invocation.command_id == "toolset.item.properties.remove";
    const bool ip_option_activate = invocation.command_id == "toolset.item.properties.option.activate";
    const bool ip_obj_add = invocation.command_id == "object.item.add_property";
    const bool ip_obj_remove = invocation.command_id == "object.item.remove_property";
    const bool ip_obj_set = invocation.command_id == "object.item.set_property_value";
    const bool ip_cmd = ip_close || ip_applied_activate || ip_add || ip_remove || ip_option_activate
        || ip_obj_add || ip_obj_remove || ip_obj_set;
    if (ip_cmd) {
        auto* authoring = backend.server_authoring();
        const auto* views = backend.server_views();
        const auto& metadata = backend.server_metadata();
        if (context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
            || !views || views->interest_revision < server::view_interest_version
            || !current_browser_list_edits(backend.server_session(), *views, host, workbench, workspace, demand, demand.publication)
            || demand.target.surface != ObjectListSurface::item_properties
            || metadata.phase != BrowserMetadataPhase::ready) {
            return reject();
        }
        const auto binding = std::ranges::find(bindings, ObjectWorkbenchSurface::item_properties, &WorkbenchListBinding::surface);
        const auto* manifest = browser_information(*views, metadata.requests[0]);
        if (binding == bindings.end() || binding->target != demand.target || !manifest
            || !browser_rule_catalogues(*views, metadata.requests[1])) {
            return reject();
        }
        WorkbenchListEdits action;
        std::string error;
        if (!select_workbench_list_edits({&*binding, 1}, *manifest, {&action, 1}, error)
            || !action.schema || !action.field || !action.available_source || !action.options_source
            || !action.add_source || !action.sources[0] || !action.sources[1]) {
            return reject("This server does not advertise Item property authoring");
        }
        auto& ip = demand.item_properties;
        const auto parse_i32 = [](std::string_view text, int32_t& out) {
            if (text.empty()) { return false; }
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), out);
            return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
        };
        if (ip_close) {
            if (!close_item_property_options_popup(host, demand, error)) {
                return {CommandStatus::failed, std::move(error), CommandOutputChannel::error};
            }
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        if (ip_applied_activate) {
            if (invocation.args.size() != 4 || !ip.available_ready) { return reject(); }
            const auto list_id = command_arg_string(invocation.args, 0);
            const auto key = command_arg_string(invocation.args, 1);
            int32_t index = -1, cell = -1;
            if (list_id != demand.target.list_id || !parse_i32(command_arg_string(invocation.args, 2), index)
                || !parse_i32(command_arg_string(invocation.args, 3), cell)) {
                return reject("Invalid Item property selection");
            }
            const auto rows = host.rows(demand.target.list_id);
            if (index < 0 || size_t(index) >= rows.size() || rows[size_t(index)].key != key) {
                return reject("Stale Item property selection");
            }
            if (cell == -1 || cell == 0) {
                return {CommandStatus::success, {}, CommandOutputChannel::none};
            }
            if (cell < 1 || cell > 3 || !(rows[size_t(index)].enabled_mask & uint8_t(1u << cell))) {
                return reject("Selected Item property cell is not editable");
            }
            if (!host.contains(item_options_list)
                || (host.externally_owned(item_options_list) && !owns_item_list(host, demand, item_options_list, ip.options_publication))) {
                return reject("Item property options list belongs to another publisher");
            }
            const UiListPublication loading{item_options_list, "Loading options...", {}, true};
            if (!host.publish_lists({&loading, 1}, error)) {
                return {CommandStatus::failed, std::move(error), CommandOutputChannel::error};
            }
            ip.options_publication = host.publication(item_options_list);
            ip.options_open = true;
            ip.options_ready = false;
            ip.options_index = index;
            ip.options_field = cell - 1;
            ip.options.clear();
            return {CommandStatus::success, {}, CommandOutputChannel::none};
        }
        if (!record_authoring_available(authoring)) { return reject(); }
        uint32_t view_id = 0;
        std::vector<int32_t> parameters;
        const auto rows = host.rows(demand.target.list_id);
        if (ip_add) {
            if (!invocation.args.empty() || !ip.available_ready
                || !owns_item_list(host, demand, item_available_list, ip.available_publication)) {
                return reject("Available Item properties are not loaded");
            }
            const auto selected = host.get_selected(item_available_list);
            if (!selected || selected->index < 0 || size_t(selected->index) >= ip.available.size()) {
                return reject("No available Item property is selected");
            }
            const auto& row = ip.available[size_t(selected->index)];
            if (selected->key != std::to_string(row.prop_type)) {
                return reject("Selected available Item property is stale");
            }
            view_id = action.add_source;
            parameters = {row.prop_type};
            (void)close_item_property_options_popup(host, demand, error);
        } else if (ip_obj_add) {
            std::array<int32_t, 6> parsed{};
            if (invocation.args.size() != 6 || !ip.available_ready) {
                return reject("Usage: object.item.add_property <type> <subtype> <cost-table> <cost-value> <param-table> <param-value>");
            }
            for (size_t i = 0; i < 6; ++i) {
                if (!parse_i32(command_arg_string(invocation.args, i), parsed[i])) {
                    return reject("Usage: object.item.add_property <type> <subtype> <cost-table> <cost-value> <param-table> <param-value>");
                }
            }
            const auto found = std::ranges::find(ip.available, parsed[0], &ItemEditorAvailableProperty::prop_type);
            if (found == ip.available.end() || found->subtype != parsed[1] || found->cost_table != parsed[2]
                || found->cost_value != parsed[3] || found->param_table != parsed[4] || found->param_value != parsed[5]) {
                return reject("Requested Item property is not available for this Item");
            }
            view_id = action.add_source;
            parameters = {found->prop_type};
            (void)close_item_property_options_popup(host, demand, error);
        } else if (ip_remove) {
            if (!invocation.args.empty()) { return reject(); }
            const auto selected = host.get_selected(demand.target.list_id);
            if (!selected || selected->index < 0 || size_t(selected->index) >= rows.size()
                || rows[size_t(selected->index)].key != selected->key) {
                return reject("No applied Item property is selected");
            }
            view_id = action.sources[0];
            parameters = {selected->index};
            (void)close_item_property_options_popup(host, demand, error);
        } else if (ip_obj_remove) {
            int32_t index = -1;
            if (invocation.args.size() != 1 || !parse_i32(command_arg_string(invocation.args, 0), index)
                || index < 0 || size_t(index) >= rows.size()) {
                return reject("Item property index is unavailable");
            }
            view_id = action.sources[0];
            parameters = {index};
            (void)close_item_property_options_popup(host, demand, error);
        } else if (ip_option_activate) {
            if (invocation.args.size() < 3 || !ip.options_open || !ip.options_ready
                || ip.options_index < 0 || ip.options_field < 0 || ip.options_field > 2
                || !owns_item_list(host, demand, item_options_list, ip.options_publication)) {
                return reject("Stale Item property option selection");
            }
            const auto list_id = command_arg_string(invocation.args, 0);
            const auto key = command_arg_string(invocation.args, 1);
            int32_t opt_index = -1;
            if (list_id != item_options_list || !parse_i32(command_arg_string(invocation.args, 2), opt_index)
                || opt_index < 0 || size_t(opt_index) >= ip.options.size()
                || std::to_string(ip.options[size_t(opt_index)].value) != key) {
                return reject("Stale Item property option selection");
            }
            const std::array<int32_t, 3> values{ip.options_index, ip.options_field, ip.options[size_t(opt_index)].value};
            view_id = action.sources[1];
            parameters.resize(3);
            for (size_t p = 0; p < 3; ++p) {
                parameters[action.parameters[p]] = values[p];
            }
            (void)close_item_property_options_popup(host, demand, error);
        } else if (ip_obj_set) {
            int32_t index = -1, value = -1;
            const auto field_name = command_arg_string(invocation.args, 1);
            int32_t field = field_name == "subtype" ? 0 : field_name == "param" ? 1
                : field_name == "cost"                                          ? 2
                                                                                : -1;
            if (invocation.args.size() != 3 || !parse_i32(command_arg_string(invocation.args, 0), index)
                || field < 0 || !parse_i32(command_arg_string(invocation.args, 2), value)
                || index < 0 || size_t(index) >= rows.size()
                || !(rows[size_t(index)].enabled_mask & uint8_t(1u << (field + 1)))) {
                return reject("Usage: object.item.set_property_value <property-index> <subtype|param|cost> <value>");
            }
            const std::array<int32_t, 3> values{index, field, value};
            view_id = action.sources[1];
            parameters.resize(3);
            for (size_t p = 0; p < 3; ++p) {
                parameters[action.parameters[p]] = values[p];
            }
            (void)close_item_property_options_popup(host, demand, error);
        }
        BrowserRecordEdit edit;
        edit.origin = BrowserRecordOrigin::lists;
        edit.publication_generation = demand.host_generation;
        edit.publication = demand.publication;
        edit.values.world = manifest->world;
        edit.values.generation = manifest->generation;
        edit.values.fields.emplace_back().target = {demand.object, action.schema, action.field};
        auto& candidate = edit.candidate.emplace();
        candidate.directory = demand.selection.session_directory;
        candidate.catalog_generation = demand.selection.catalog_generation;
        candidate.parent = demand.inventory_request ? demand.inventory_request : demand.selection.area_request;
        candidate.manifest = metadata.requests[0];
        candidate.rules = metadata.requests[1];
        candidate.selections.push_back({demand.object, view_id, 2, std::move(parameters)});
        authoring->record_edit = std::move(edit);
        return {CommandStatus::pending, {}, CommandOutputChannel::none};
    }
    const bool remove = invocation.command_id == "toolset.encounter.spawns.remove";
    const bool remove_resource = invocation.command_id == "toolset.sound.resources.remove";
    const bool reorder_resource = invocation.command_id == "toolset.sound.resources.reorder";
    const bool add_resource = invocation.command_id == "toolset.sound.resources.add";
    const bool resource_edit = remove_resource || reorder_resource || add_resource;
    auto* authoring = backend.server_authoring();
    const auto* views = backend.server_views();
    const auto& metadata = backend.server_metadata();
    if ((!remove && !resource_edit && invocation.command_id != "toolset.encounter.spawns.set_single")
        || (add_resource ? invocation.args.empty() || invocation.args.size() > demand.target.row_limit
                         : invocation.args.size() != (remove || remove_resource ? 0u : 4u))
        || context.workspace != &workspace
        || context.active_tab_id != workspace.active_tab_id() || !views || views->interest_revision < server::view_interest_version
        || !current_browser_list_edits(backend.server_session(), *views, host, workbench, workspace, demand, demand.publication)
        || metadata.phase != BrowserMetadataPhase::ready || !record_authoring_available(authoring)) { return reject(); }
    const auto binding = std::ranges::find(bindings, resource_edit ? ObjectWorkbenchSurface::sounds : ObjectWorkbenchSurface::spawns, &WorkbenchListBinding::surface);
    const auto* manifest = browser_information(*views, metadata.requests[0]);
    if (binding == bindings.end() || binding->target != demand.target || !manifest
        || !browser_rule_catalogues(*views, metadata.requests[1])) { return reject(); }
    WorkbenchListEdits action;
    std::string error;
    if (!select_workbench_list_edits({&*binding, 1}, *manifest, {&action, 1}, error)) { return reject(std::move(error)); }
    if (resource_edit) {
        const auto selected = host.get_selected(demand.target.list_id);
        const auto rows = host.rows(demand.target.list_id);
        if (!action.schema || !action.field || rows.size() != demand.total || rows.size() > demand.target.row_limit) { return reject(); }
        uint64_t source = 0, destination = 0;
        if (remove_resource) {
            if (!selected || selected->index < 0 || size_t(selected->index) >= rows.size()
                || rows[size_t(selected->index)].key != selected->key) { return reject("Select a current Sound resource before removing it"); }
            source = uint64_t(selected->index);
        } else if (reorder_resource) {
            std::array<uint64_t, 4> args{};
            for (size_t i = 0; i < args.size(); ++i) {
                const auto text = command_arg_string(invocation.args, i);
                const auto parsed = std::from_chars(text.data(), text.data() + text.size(), args[i]);
                if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) { return reject(); }
            }
            source = args[0];
            destination = args[1];
            if (source >= rows.size() || destination >= rows.size() || args[2] != demand.host_generation
                || args[3] != demand.publication) { return reject("Sound resource drag belongs to an invalid or replaced list"); }
            if (source == destination) { return {CommandStatus::noop, {}, CommandOutputChannel::none}; }
        }
        if (add_resource) {
            if (invocation.args.size() > demand.target.row_limit - rows.size()) { return reject("The Sound resource list is full"); }
            for (size_t i = 0; i < invocation.args.size(); ++i) {
                const auto text = command_arg_string(invocation.args, i);
                if (text.empty() || text.size() > Resref::maximum_size || text.find('\0') != text.npos || !nw::string::valid_utf8(text)) {
                    return reject("Invalid Sound resource reference");
                }
            }
        }
        BrowserArrayEdit edit;
        edit.publication = demand.publication;
        edit.list_generation = demand.host_generation;
        edit.values.world = manifest->world;
        edit.values.generation = manifest->generation;
        edit.values.fields = {{{demand.object, action.schema, action.field}, smalls::PropsetPrimitive::resref,
            0, uint32_t(rows.size()), 0, uint32_t(rows.size() + (add_resource ? invocation.args.size() : 0) - (remove_resource ? 1 : 0)), 0}};
        for (const auto& row : rows) {
            edit.values.expected.resources.push_back(row.cells[0]);
        }
        edit.values.desired.resources = edit.values.expected.resources;
        auto& desired = edit.values.desired.resources;
        if (add_resource) {
            for (size_t i = 0; i < invocation.args.size(); ++i) {
                desired.emplace_back(command_arg_string(invocation.args, i));
            }
        } else if (remove_resource) {
            desired.erase(desired.begin() + source);
        } else if (source < destination) {
            std::rotate(desired.begin() + source, desired.begin() + source + 1, desired.begin() + destination + 1);
        } else {
            std::rotate(desired.begin() + destination, desired.begin() + source, desired.begin() + source + 1);
        }
        authoring->array_edit = std::move(edit);
        return {CommandStatus::pending, {}, CommandOutputChannel::none};
    }
    if (!action.schema || !action.field || !action.sources[remove ? 0 : 1]) { return reject("This profile does not declare spawn-list authoring"); }
    std::array<int32_t, 3> args{};
    std::string key;
    if (remove) {
        const auto selected = host.get_selected(demand.target.list_id);
        if (!selected) { return reject(); }
        args[0] = selected->index;
        key = selected->key;
    } else {
        key = command_arg_string(invocation.args, 0);
        for (size_t i = 0; i < args.size(); ++i) {
            const auto text = command_arg_string(invocation.args, i + 1);
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), args[i]);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) { return reject(); }
        }
    }
    const auto rows = host.rows(demand.target.list_id);
    if (args[0] < 0 || size_t(args[0]) >= rows.size() || rows[size_t(args[0])].key != key) { return reject(); }
    if (!remove) {
        if ((args[1] != 0 && args[1] != 1) || (args[2] != 0 && args[2] != 1)
            || rows[size_t(args[0])].cells[2] != std::to_string(args[1])) { return reject(); }
        if (args[1] == args[2]) { return {CommandStatus::noop, "Single Spawn is already set", CommandOutputChannel::none}; }
    }
    BrowserRecordEdit edit;
    edit.origin = BrowserRecordOrigin::lists;
    edit.publication_generation = demand.host_generation;
    edit.publication = demand.publication;
    edit.values.world = manifest->world;
    edit.values.generation = manifest->generation;
    edit.values.fields.emplace_back().target = {demand.object, action.schema, action.field};
    auto& candidate = edit.candidate.emplace();
    candidate.directory = demand.selection.session_directory;
    candidate.catalog_generation = demand.selection.catalog_generation;
    candidate.parent = demand.selection.area_request;
    candidate.manifest = metadata.requests[0];
    candidate.rules = metadata.requests[1];
    std::vector<int32_t> parameters(remove ? 1 : 3);
    if (remove) {
        parameters[0] = args[0];
    } else {
        for (size_t i = 0; i < args.size(); ++i) {
            parameters[action.parameters[i]] = args[i];
        }
    }
    candidate.selections.push_back({demand.object, action.sources[remove ? 0 : 1], 2, std::move(parameters)});
    authoring->record_edit = std::move(edit);
    return {CommandStatus::pending, {}, CommandOutputChannel::none};
}

bool begin_browser_lists(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    VirtualListHost& host, const BrowserObjectTarget& input, const BrowserListTarget& target,
    LanguageID language, std::string_view active_resource, uint64_t now,
    BrowserLists& output, std::string& error)
{
    const auto& selection = input.selection;
    ERRARE("[client/lists] begin object {} list '{}' limit {}", selection.object.to_ull(), std::string_view{target.list_id}, target.row_limit);
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Collection requires a connection reset");
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, selection),
            "Collection selection no longer belongs to the active server area");
        require_with_context(views.discovered && (views.capabilities & server::read_list_views), "Server collection capability is unavailable");
        require_with_context(target.row_limit && target.row_limit <= 65535 && host.contains(target.list_id), "Invalid collection widget or row limit");
        require_with_context(!host.externally_owned(target.list_id)
                || (target.list_id == output.target.list_id && owns_widget(host, output)),
            "Collection widget belongs to another publisher");
        BrowserLists next{.phase = Phase::loading, .selection = selection, .area = presentation.area, .object = input.inventory_request ? input.item : selection.object, .inventory_request = input.inventory_request, .target = target, .language = language, .progress_ms = now};
        if (next.inventory_request) { bind_inventory(views, next); }
        require_with_context(valid_object_list_selection({next.object, target.surface, language}), "Invalid collection owner, surface or language");
        require_with_context(!target.empty_text.empty() && target.empty_text.size() <= object_list_text_limit
                && target.empty_text.find('\0') == target.empty_text.npos,
            "Invalid collection empty-state text");
        (void)nlohmann::json(target.empty_text).dump();
        if (!cancel_browser_lists(session, views, host, now, output, error)) { return false; }
        changed = true;
        output = std::move(next);
        auto intent = output.selection;
        if (input.inventory_request) {
            require_with_context(viewer.set_area_object_selection(selection.object), "Contained collection placed owner is no longer selectable");
        } else if (!apply_browser_area_selection(intent, session, views, viewer, presentation, active_resource, now, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        if (!publish(host, output, "Loading entries...", {}, error)) { throw std::runtime_error(error_with_context(error)); }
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

bool begin_browser_list_member(const BrowserSession& session, BrowserViews& views,
    const VirtualListHost& host, const UiListSelection& selection, uint64_t now,
    BrowserLists& output, std::string& error)
{
    ERRARE("[client/lists] inspect selected row {} key '{}' list '{}' owner {}",
        selection.index, std::string_view{selection.key}, std::string_view{selection.list_id}, output.object.to_ull());
    error.clear();
    try {
        require_with_context(session.phase == BrowserPhase::ready && output.phase == Phase::installed && owns_widget(host, output)
                && same_session(session, views, output) && views.discovered && (views.capabilities & server::read_list_views),
            "Selected collection requires its installed publication and session");
        require_with_context(output.target.surface == ObjectListSurface::store_inventory && output.object.type == ObjectType::store
                && !output.inventory_request && selection.list_id == output.target.list_id
                && selection.index >= 0 && uint32_t(selection.index) < output.required,
            "Selected collection requires a displayed Store row");
        const auto selected = host.get_selected(output.target.list_id);
        require_with_context(selected && selected->index == selection.index && selected->key == selection.key,
            "Selected collection row differs from the displayed selection");
        uint64_t packed = 0;
        const auto parsed = std::from_chars(selection.key.data(), selection.key.data() + selection.key.size(), packed);
        require_with_context(!selection.key.empty() && parsed.ec == std::errc{} && parsed.ptr == selection.key.data() + selection.key.size(),
            "Selected collection key is not a full object handle");
        const auto item = ObjectHandle::from_ull(packed);
        require_with_context(item.type == ObjectType::item && item.id != object_invalid,
            "Selected collection member is not an Item");
        if ((output.member.phase == Phase::loading || output.member.phase == Phase::installed)
            && output.member.selection.index == selection.index && output.member.item == item) { return true; }
        BrowserListMember next{.phase = Phase::loading, .selection = selection, .item = item, .started_ms = now};
        if (!close_member(session, views, now, output, error)) { return false; }
        output.member = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserListsPhase advance_browser_lists(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    VirtualListHost& host, std::string_view active_resource, uint64_t now, BrowserLists& output)
{
    if (output.phase != Phase::loading && output.phase != Phase::installed) { return output.phase; }
    ERRARE("[client/lists] advance object {} request {} phase {} acquired {} total {}",
        output.selection.object.to_ull(), output.request, int(output.phase), output.rows.size(), output.total);
    std::string error;
    try {
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, output.selection)
                && browser_selected_object(viewer, presentation) == output.selection.object && owns_widget(host, output) && current_inventory(views, output),
            "Collection selection, session or widget was replaced");
        if (!output.request) {
            lease(output.progress_ms, now);
            if (waiting(views)) { return output.phase; }
            std::vector<ObjectListSelection> pending;
            auto first = static_cast<uint32_t>(output.rows.size());
            do {
                const auto count = output.rows.empty() ? std::min(output.target.row_limit, object_list_page_limit)
                                                       : std::min(output.required - first, object_list_page_limit);
                pending.push_back({output.object, output.target.surface, output.language, first, count});
                first += count;
            } while (!output.rows.empty() && first < output.required && pending.size() < object_list_batch_limit);
            if (!open_browser_lists(session, views, output.inventory_request ? output.inventory_request : output.selection.area_request,
                    pending, now, output.request, error)) { throw std::runtime_error(error); }
            output.pending = std::move(pending);
            return output.phase;
        }
        const auto row = std::ranges::find(views.rows, output.request, &BrowserView::request);
        if (row == views.rows.end()) {
            require_with_context(output.phase == Phase::loading && output.closing && !output.rows.empty() && output.rows.size() < output.required,
                "Collection interest disappeared before completion or while installed");
            output.request = 0;
            output.closing = false;
            output.progress_ms = now;
            return output.phase;
        }
        require_with_context(matches(*row, output) && !row->cancelled, "Collection request was replaced or cancelled");
        if (row->phase == BrowserViewPhase::invalid) {
            throw std::runtime_error(error_with_context(fmt::format("Collection request invalidated; last connection diagnostic: {}", views.diagnostic)));
        }
        if (row->phase != BrowserViewPhase::live || output.phase == Phase::loading) { lease(row->progress_ms, now); }
        if (row->phase != BrowserViewPhase::opening) {
            require_with_context(row->accepted.key.context.world == output.selection.context.world
                    && row->accepted.key.context.sequence == output.selection.context.sequence,
                "Collection source sequence changed");
        }
        if (output.phase == Phase::installed) {
            require_with_context(row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live,
                "Installed collection was closed or invalidated");
            if (row->phase == BrowserViewPhase::live) { advance_member(session, views, host, now, output); }
            return output.phase;
        }
        if (row->phase == BrowserViewPhase::ready) {
            if (!views.outgoing.empty()) { return output.phase; }
            collect(*row, views, output);
            if (output.rows.size() == output.required) {
                const auto title = !output.total     ? output.target.empty_text
                    : output.total > output.required ? fmt::format("Showing first {} of {} entries", output.required, output.total)
                                                     : fmt::format("{} entries", output.total);
                if (!publish(host, output, title, output.rows, error)) { throw std::runtime_error(error); }
                output.phase = Phase::installed;
                clear_staging(output);
            }
            if (!install_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error); }
        } else if (row->phase == BrowserViewPhase::live) {
            if (!views.outgoing.empty()) { return output.phase; }
            if (!close_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error); }
            output.closing = true;
        } else {
            require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving
                    || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::closing,
                "Collection request was rejected or invalidated");
        }
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        if (output.member.phase != Phase::idle) {
            output.member.phase = Phase::failed;
            output.member.diagnostic = output.diagnostic;
        }
        bool reset = false;
        try {
            clear_staging(output);
            release_item_property_lists(host, output);
            if (owns_widget(host, output) && !publish(host, output, output.diagnostic, {}, error)) { reset = true; }
            if (!close_request(session, views, now, output, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_lists(const BrowserSession& session, BrowserViews& views,
    VirtualListHost& host, uint64_t now, BrowserLists& output, std::string& error)
{
    ERRARE("[client/lists] cancel object {} request {}", output.selection.object.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Collection requires a connection reset");
        if (owns_widget(host, output)) {
            const std::string_view id = output.target.list_id;
            host.release_lists({&id, 1});
        }
        release_item_property_lists(host, output);
        if (!close_request(session, views, now, output, error)) { throw std::runtime_error(error); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

namespace {
void advance_item_properties(BrowserSession& session, BrowserViews& views, VirtualListHost& host,
    std::span<const WorkbenchListBinding> bindings, uint64_t now, BrowserLists& output)
{
    auto& ip = output.item_properties;
    if (output.phase != Phase::installed || output.target.surface != ObjectListSurface::item_properties
        || !ip.manifest_request || !ip.rules_request) { return; }
    const auto binding = std::ranges::find(bindings, ObjectWorkbenchSurface::item_properties, &WorkbenchListBinding::surface);
    const auto* manifest = browser_information(views, ip.manifest_request);
    if (binding == bindings.end() || !manifest || binding->available_source.empty()) { return; }
    WorkbenchListEdits action;
    std::string error;
    if (!select_workbench_list_edits({&*binding, 1}, *manifest, {&action, 1}, error) || !action.available_source) { return; }
    try {
        const uint64_t parent = output.inventory_request ? output.inventory_request : output.selection.area_request;
        // 1. Load available Item properties once per installed list publication.
        if (!ip.available_ready) {
            if (!ip.available_started_ms) { ip.available_started_ms = now; }
            lease(ip.available_started_ms, now);
            if (!ip.available_request) {
                if (browser_records_waiting(views)) { return; }
                const server::InformationRecordSelection sel{output.object, action.available_source, 2, {}};
                if (!open_browser_records(session, views, parent, ip.manifest_request, ip.rules_request,
                        {&sel, 1}, now, ip.available_request, error)) { throw std::runtime_error(error_with_context(error)); }
                return;
            }
            const auto row = std::ranges::find(views.rows, ip.available_request, &BrowserView::request);
            require_with_context(row != views.rows.end() && matches_item_records(*row, output) && !row->cancelled,
                "Available Item properties request disappeared or changed");
            if (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving) { return; }
            require_with_context(row->phase == BrowserViewPhase::ready, "Available Item properties request was rejected or invalidated");
            if (!views.outgoing.empty()) { return; }
            server::InformationRecordsView received;
            std::vector<ItemEditorAvailableProperty> decoded;
            if (!build_browser_record_values(views, ip.available_request, received, error)
                || !build_workbench_item_available_properties(*manifest, received, decoded, error)
                || !close_browser_views(views, {&ip.available_request, 1}, now, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            ip.available_request = 0;
            ip.available_started_ms = 0;
            require_with_context(host.contains(item_available_list)
                    && (!host.externally_owned(item_available_list) || owns_item_list(host, output, item_available_list, ip.available_publication)),
                "Available Item properties widget is owned by another publisher");
            std::vector<UiListItem> items;
            items.reserve(decoded.size());
            for (const auto& entry : decoded) {
                items.push_back(UiListItem{
                    .key = std::to_string(entry.prop_type),
                    .cells = {entry.label, {}, {}, {}},
                    .cell_count = 1,
                    .enabled_mask = 1,
                });
            }
            const UiListPublication pub{item_available_list, {}, items, true};
            if (!host.publish_lists({&pub, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
            ip.available_publication = host.publication(item_available_list);
            ip.available = std::move(decoded);
            ip.available_ready = true;
        }
        // 2. Manage on-demand Item property option popup.
        if (ip.options_request
            && (!ip.options_open || ip.requested_options_index != ip.options_index || ip.requested_options_field != ip.options_field)) {
            const auto row = std::ranges::find(views.rows, ip.options_request, &BrowserView::request);
            require_with_context(row != views.rows.end() && matches_item_records(*row, output),
                "Item property options cleanup changed");
            if (!close_browser_views(views, {&ip.options_request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
            ip.options_request = 0;
            ip.options_started_ms = 0;
        }
        if (!ip.options_open || ip.options_ready || ip.options_index < 0 || ip.options_field < 0 || ip.options_field > 2) { return; }
        if (!ip.options_started_ms) { ip.options_started_ms = now; }
        lease(ip.options_started_ms, now);
        if (!ip.options_request) {
            if (browser_records_waiting(views)) { return; }
            std::vector<int32_t> args(2);
            args[action.option_parameters[0]] = ip.options_index;
            args[action.option_parameters[1]] = ip.options_field;
            const server::InformationRecordSelection sel{output.object, action.options_source, 2, std::move(args)};
            ip.requested_options_index = ip.options_index;
            ip.requested_options_field = ip.options_field;
            if (!open_browser_records(session, views, parent, ip.manifest_request, ip.rules_request,
                    {&sel, 1}, now, ip.options_request, error)) { throw std::runtime_error(error_with_context(error)); }
            return;
        }
        const auto row = std::ranges::find(views.rows, ip.options_request, &BrowserView::request);
        require_with_context(row != views.rows.end() && matches_item_records(*row, output) && !row->cancelled,
            "Item property options request disappeared or changed");
        if (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving) { return; }
        require_with_context(row->phase == BrowserViewPhase::ready, "Item property options request was rejected or invalidated");
        if (!views.outgoing.empty()) { return; }
        server::InformationRecordsView received;
        std::vector<ItemEditorPropertyOption> decoded;
        if (!build_browser_record_values(views, ip.options_request, received, error)
            || !build_workbench_item_property_options(*manifest, received, decoded, error)
            || !close_browser_views(views, {&ip.options_request, 1}, now, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        ip.options_request = 0;
        ip.options_started_ms = 0;
        require_with_context(owns_item_list(host, output, item_options_list, ip.options_publication),
            "Item property options list ownership changed before publication");
        static constexpr std::array<std::string_view, 3> titles{"Subtype", "Parameter", "Cost"};
        std::vector<UiListItem> items;
        items.reserve(decoded.size());
        for (const auto& opt : decoded) {
            items.push_back(UiListItem{
                .key = std::to_string(opt.value),
                .cells = {opt.label, {}, {}, {}},
                .cell_count = 1,
                .enabled_mask = 1,
            });
        }
        const UiListPublication pub{item_options_list, titles[size_t(ip.options_field)], items, true};
        if (!host.publish_lists({&pub, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
        ip.options_publication = host.publication(item_options_list);
        ip.options = std::move(decoded);
        ip.options_ready = true;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        bool reset = false;
        try {
            release_item_property_lists(host, output);
            if (!close_request(session, views, now, output, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
}
} // namespace

bool begin_browser_workbench_lists(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    std::span<const WorkbenchListBinding> bindings, uint64_t now,
    BrowserLists& output, std::string& error, uint64_t inventory_request,
    uint64_t manifest_request, uint64_t rules_request)
{
    const auto target = object_workbench_target(workbench, workspace);
    ERRARE("[client/workbench-lists] enter object {} section {}", target.object.to_ull(), int(target.surface));
    error.clear();
    try {
        require_with_context(external_workbench(target, workbench, workspace), "Collection requires matching external object workbench Details");
        if (!validate_workbench_list_bindings(bindings, error)) { return false; }
        const auto binding = std::ranges::find(bindings, target.surface, &WorkbenchListBinding::surface);
        require_with_context(binding != bindings.end(), "Workbench section has no installed collection binding");
        const auto& resource = workspace.active_tab()->detail;
        const auto owner = inventory_request ? browser_selected_object(viewer, presentation) : target.object;
        const auto selected = capture_browser_area_selection(session, views, viewer, presentation, resource, owner);
        require_with_context(selected.has_value(), "Workbench owner is not a current server root or Area member");
        if (!begin_browser_lists(session, views, viewer, presentation, host,
                {*selected, inventory_request, inventory_request ? target.object : ObjectHandle{}}, binding->target,
                workbench.toolset_language, resource, now, output, error)) { return false; }
        output.root_publication = workbench.object_details_publication;
        output.item_properties.manifest_request = manifest_request;
        output.item_properties.rules_request = rules_request;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserListsPhase advance_browser_workbench_lists(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    VirtualListHost& host, const ObjectWorkbenchViewState& workbench, const WorkspaceState& workspace,
    std::span<const WorkbenchListBinding> bindings, uint64_t now, BrowserLists& output)
{
    if (output.phase == Phase::idle || output.phase == Phase::reset_required) { return output.phase; }
    const auto target = object_workbench_target(workbench, workspace);
    const auto binding = std::ranges::find(bindings, target.surface, &WorkbenchListBinding::surface);
    const auto resource = output.selection.resource;
    if (!external_workbench(target, workbench, workspace) || target.object != output.object
        || workbench.object_details_publication != output.root_publication
        || workbench.toolset_language != output.language
        || binding == bindings.end() || binding->target != output.target
        || !resource || resource > session.catalog.size()
        || workspace.active_tab()->detail != session.catalog[resource - 1].path) {
        std::string error;
        (void)cancel_browser_lists(session, views, host, now, output, error);
        return output.phase;
    }
    const auto phase = advance_browser_lists(session, views, viewer, presentation, host, workspace.active_tab()->detail, now, output);
    if (phase == Phase::installed && output.target.surface == ObjectListSurface::item_properties) {
        advance_item_properties(session, views, host, bindings, now, output);
    }
    return output.phase;
}
} // namespace nw::toolset
