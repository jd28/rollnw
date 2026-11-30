#include "browser_spells.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace nw::toolset {
namespace {
using Phase = BrowserSpellsPhase;
using namespace server;

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserSpells& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}

bool owns_widget(const CreatureWorkbenchViewState& widget, const BrowserSpells& demand)
{
    return demand.presentation_generation && widget.creature_spell_generation == demand.presentation_generation
        && widget.creature_spells.read_only && widget.creature_spells.object == demand.selection.object;
}

bool matches(const BrowserView& row, const BrowserSpells& demand, const BrowserSpellRequest& request)
{
    return row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.requested_scope == demand.area && row.manifest_request == demand.manifest_request
        && row.rules_request == demand.catalogues.manifest_request && row.record_selections == request.selections
        && row.accepted.propset_generation == demand.manifest_generation
        && row.accepted.catalogue_generation == demand.catalogues.rules_generation;
}

void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/spells] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Spells acquisition timed out");
}

bool waiting(const BrowserViews& views, uint64_t current)
{
    const bool pipelined = views.transfer_window > 0;
    size_t occupied = 0;
    size_t in_flight = 0;
    for (const auto& row : views.rows) {
        if (row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving) {
            if (!pipelined) { return true; }
            ++in_flight;
        }
        if (row.kind != ViewKind::information_records || row.phase == BrowserViewPhase::empty) { continue; }
        ++occupied;
        if (row.phase == BrowserViewPhase::ready || row.phase == BrowserViewPhase::applying
            || (row.request != current && row.phase != BrowserViewPhase::closing)) { return true; }
    }
    if (pipelined && in_flight >= view_transfer_concurrent_limit) { return true; }
    return !views.discovered
        || (pipelined ? views.outgoing.size() >= views.rows.size() : !views.outgoing.empty())
        || occupied == 2;
}

bool release(const BrowserSession& session, BrowserViews& views, CreatureWorkbenchViewState& widget,
    uint64_t now, BrowserSpells& demand, std::string& error)
{
    if (owns_widget(widget, demand)) { clear_active_creature_spells(widget); }
    demand.records = {};
    std::vector<uint64_t> requests;
    if (same_session(session, views, demand)) {
        for (const auto* request : {&demand.current, &demand.pending}) {
            if (!request->request) { continue; }
            const auto row = std::ranges::find(views.rows, request->request, &BrowserView::request);
            if (row == views.rows.end()) { continue; }
            require_with_context(matches(*row, demand, *request), "Spells cleanup request belongs to another consumer");
            requests.push_back(request->request);
        }
    }
    if (!requests.empty() && !close_browser_views(views, requests, now, error)) { return false; }
    demand.current = {};
    demand.pending = {};
    demand.closing = false;
    return cancel_browser_catalogues(session, views, now, demand.catalogues, error);
}

CreatureSpellSelection desired(const CreatureWorkbenchViewState& widget)
{
    return widget.creature_spell_selection.value_or(
        CreatureSpellSelection{widget.creature_spells.selected_class, widget.creature_spells.selected_metamagic});
}

std::vector<InformationRecordSelection> selections(const BrowserSpells& demand, CreatureSpellSelection choice)
{
    if (demand.records[0].results.empty()) {
        return {{demand.selection.object, demand.selected.classes, 2, {}},
            {demand.selection.object, demand.selected.modifiers, 2, {}}};
    }
    std::vector<int32_t> arguments(2);
    arguments[demand.selected.parameters[0]] = choice.class_id;
    arguments[demand.selected.parameters[1]] = choice.modifier;
    return {{demand.selection.object, demand.selected.state, 2, std::move(arguments)}};
}

bool publish(const BrowserViews& views, const PropsetManifest& manifest, const RuleCatalogueCache& rules,
    CreatureWorkbenchViewState& widget, BrowserSpells& demand, std::string& error)
{
    const bool choices = demand.records[0].results.empty();
    auto& receipt = demand.records[choices ? 0 : 1];
    if (!build_browser_record_values(views, demand.pending.request, receipt, error)) { return false; }
    require_with_context(receipt.context.sequence == demand.selection.context.sequence, "Spells source sequence changed");
    CreatureSpellViewSnapshot snapshot;
    if (choices) {
        if (!build_workbench_spell_choices(demand.bindings, manifest, rules.manifest(), demand.selection.object,
                {&receipt, 1}, -1, -1, snapshot, error)) { return false; }
    } else {
        if (!build_workbench_spells(demand.bindings, manifest, rules, demand.selection.object,
                demand.records, snapshot, error)) { return false; }
        receipt = {};
    }
    snapshot.known_editable = demand.selected.edits[0].source && demand.selected.edits[1].source;
    snapshot.prepared_editable = views.interest_revision >= view_interest_version
        && demand.selected.edits[2].source && demand.selected.edits[3].source;
    publish_creature_spells(widget, std::move(snapshot));
    demand.presentation_generation = widget.creature_spell_generation;
    demand.phase = widget.creature_spells.status == CreatureSpellViewStatus::ready ? Phase::installed : Phase::loading;
    return true;
}
} // namespace

CommandResult submit_browser_spell_commands(const BrowserSpells& demand,
    const CreatureWorkbenchViewState& widget, ObjectWorkbenchTarget target,
    WorkspaceState& workspace, ToolsetBackend& backend,
    const CommandInvocation& invocation, CommandContext& context)
{
    const auto reject = [] { return CommandResult{CommandStatus::rejected,
                                 "Load the selected creature's Spells and use valid class/spell/modifier arguments; another edit may be pending", CommandOutputChannel::warn}; };
    const bool prepared = invocation.command_id == "object.creature.adjust_memorized_spell";
    auto* authoring = backend.server_authoring();
    const auto* views = backend.server_views();
    if ((!prepared && invocation.command_id != "object.creature.set_known_spell") || invocation.args.size() != (prepared ? 4u : 3u)
        || !target.external || !workspace.read_only || context.workspace != &workspace
        || context.active_tab_id != workspace.active_tab_id() || demand.phase != Phase::installed
        || !owns_widget(widget, demand) || !active_creature_spells_match_tab(widget, target)
        || !(prepared ? widget.creature_spells.prepared_editable : widget.creature_spells.known_editable) || widget.creature_spell_selection
        || !views || !same_session(backend.server_session(), *views, demand)
        || !authoring || authoring->phase != BrowserAuthoringPhase::ready || authoring->pending
        || authoring->record_edit || authoring->array_edit || authoring->integer_edit || authoring->string_edit
        || authoring->spatial_edit || authoring->variable_edit || authoring->placement_edit
        || authoring->tile_edit || authoring->member_edit || !authoring->outgoing.empty()) { return reject(); }
    std::array<int32_t, 4> args{};
    for (size_t i = 0; i < invocation.args.size(); ++i) {
        const auto text = command_arg_string(invocation.args, i);
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), args[i]);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || (i < 2 && args[i] < 0)) { return reject(); }
    }
    if (args[0] != widget.creature_spells.selected_class
        || (prepared ? args[2] != widget.creature_spells.selected_metamagic || (args[3] != -1 && args[3] != 1)
                     : args[2] < 0 || args[2] > 1)) { return reject(); }
    const auto row = std::ranges::find(widget.creature_spells.rows, args[1], &CreatureSpellRow::spell_id);
    if (row == widget.creature_spells.rows.end()) { return reject(); }
    if (!prepared && int(row->known) == args[2]) { return {CommandStatus::noop, "Known spell is already set", CommandOutputChannel::none}; }
    if (prepared && (!widget.creature_spells.memorizes || (args[3] < 0 && row->uses <= 0))) { return reject(); }
    const auto& action = demand.selected.edits[prepared ? (args[3] > 0 ? 2 : 3) : (args[2] ? 0 : 1)];
    const size_t count = prepared ? 3 : 2;
    if (!action.source || !action.schema || !action.field) { return reject(); }
    for (size_t i = 0; i < count; ++i) {
        if (action.parameters[i] >= count) { return reject(); }
        for (size_t j = 0; j < i; ++j) {
            if (action.parameters[i] == action.parameters[j]) { return reject(); }
        }
    }
    BrowserRecordEdit edit;
    edit.origin = BrowserRecordOrigin::spells;
    edit.publication = demand.presentation_generation;
    edit.values.world = demand.selection.context.world;
    edit.values.generation = demand.manifest_generation;
    edit.values.fields.emplace_back().target = {target.object, action.schema, action.field};
    auto& candidate = edit.candidate.emplace();
    candidate.directory = demand.selection.session_directory;
    candidate.catalog_generation = demand.selection.catalog_generation;
    candidate.parent = demand.selection.area_request;
    candidate.manifest = demand.manifest_request;
    candidate.rules = demand.catalogues.manifest_request;
    std::vector<int32_t> parameters(count);
    for (size_t i = 0; i < count; ++i) {
        parameters[action.parameters[i]] = args[i];
    }
    candidate.selections.push_back({target.object, action.source, 2, std::move(parameters)});
    authoring->record_edit = std::move(edit);
    return {CommandStatus::pending, "", CommandOutputChannel::none};
}

bool begin_browser_spells(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, const BrowserAreaSelection& selection,
    uint64_t manifest_request, uint64_t rules_request, std::span<const WorkbenchSpellBinding> bindings,
    std::string_view active_resource, uint64_t now, BrowserSpells& output, std::string& error)
{
    ERRARE("[client/spells] begin world {} object {} schema request {} rules request {}",
        selection.context.world, selection.object.to_ull(), manifest_request, rules_request);
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Spells requires a connection reset");
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, selection)
                && selection.object.type == ObjectType::creature,
            "Spells selection is not a current server Creature");
        constexpr auto capabilities = read_information_views | read_rule_catalogues;
        require_with_context(views.discovered && (views.capabilities & capabilities) == capabilities,
            "Server records/catalogue capabilities are unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require_with_context(manifest && rules, "Spells requires live information and rules manifests");
        BrowserSpells next{.phase = Phase::loading, .selection = selection, .area = presentation.area, .manifest_request = manifest_request, .manifest_generation = manifest->generation, .progress_ms = now};
        if (!select_workbench_spells(bindings, *manifest, rules->manifest(), next.selected, error)) { return false; }
        require_with_context(next.selected.classes, "Installed UI does not declare Spells");
        next.bindings.assign(bindings.begin(), bindings.end());
        if (!begin_browser_catalogues(session, views, rules_request, {&next.selected.catalogue, 1}, now, next.catalogues, error)) { return false; }
        CreatureSpellViewSnapshot loading;
        loading.object = selection.object;
        loading.read_only = true;
        loading.diagnostic = "Loading spells...";
        if (!cancel_browser_spells(session, views, widget, now, output, error)) { return false; }
        changed = true;
        auto intent = selection;
        if (!apply_browser_area_selection(intent, session, views, viewer, presentation, active_resource, now, error)) {
            throw std::runtime_error(error);
        }
        publish_creature_spells(widget, std::move(loading));
        next.presentation_generation = widget.creature_spell_generation;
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

BrowserSpellsPhase advance_browser_spells(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, std::string_view active_resource, uint64_t now, BrowserSpells& output)
{
    if (output.phase != Phase::loading && output.phase != Phase::installed) { return output.phase; }
    ERRARE("[client/spells] advance world {} owner {} current {} pending {} phase {}",
        output.selection.context.world, output.selection.object.to_ull(), output.current.request, output.pending.request, int(output.phase));
    std::string error;
    try {
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, output.selection)
                && browser_selected_object(viewer, presentation) == output.selection.object && owns_widget(widget, output),
            "Spells selection, session or widget was replaced");
        const auto* manifest = browser_information(views, output.manifest_request);
        const auto* rules = browser_rule_catalogues(views, output.catalogues.manifest_request);
        require_with_context(manifest && manifest->generation == output.manifest_generation
                && rules && rules->manifest().context == output.catalogues.context
                && rules->manifest().generation == output.catalogues.rules_generation,
            "Spells information or rules manifest was closed or replaced");
        if (output.current.request) {
            const auto row = std::ranges::find(views.rows, output.current.request, &BrowserView::request);
            require_with_context(row != views.rows.end() && matches(*row, output, output.current) && !row->cancelled
                    && (row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                    && row->accepted.key.context.sequence == output.selection.context.sequence,
                "Installed Spells interest was closed or invalidated");
            if (row->phase == BrowserViewPhase::applying) { lease(row->progress_ms, now); }
        }
        const auto choice = desired(widget);
        ERRARE("[client/spells] class {} modifier {} schema generation {} rules generation {}",
            choice.class_id, choice.modifier, output.manifest_generation, output.catalogues.rules_generation);
        if (widget.creature_spell_selection) {
            require_with_context(std::ranges::find(widget.creature_spells.classes, choice.class_id, &CreatureSpellChoice::value) != widget.creature_spells.classes.end()
                    && std::ranges::find(widget.creature_spells.metamagic, choice.modifier, &CreatureSpellChoice::value) != widget.creature_spells.metamagic.end(),
                "Spells selection is not offered by the current choices");
        }
        if (output.phase == Phase::installed && widget.creature_spell_selection) {
            output.phase = Phase::loading;
            output.progress_ms = now;
        }
        if (output.pending.request) {
            const auto row = std::ranges::find(views.rows, output.pending.request, &BrowserView::request);
            if (row == views.rows.end()) {
                require_with_context(output.closing, "Pending Spells interest disappeared");
                output.pending = {};
                output.closing = false;
                output.progress_ms = now;
            } else {
                require_with_context(matches(*row, output, output.pending), "Spells request belongs to another consumer");
                lease(row->progress_ms, now);
                if (output.closing) { return output.phase; }
                require_with_context(!row->cancelled, "Spells request was cancelled");
                if (!output.records[0].results.empty() && output.pending.selections != selections(output, choice)) {
                    if (views.outgoing.size() >= views.rows.size()) { return output.phase; }
                    if (!close_browser_views(views, {&output.pending.request, 1}, now, error)) { throw std::runtime_error(error); }
                    output.closing = true;
                    return output.phase;
                }
                if (row->phase == BrowserViewPhase::ready) {
                    if (!views.outgoing.empty()) { return output.phase; }
                    if (!publish(views, *manifest, *rules, widget, output, error)) { throw std::runtime_error(error); }
                    if (!install_browser_views(views, {&output.pending.request, 1}, now, error)) { throw std::runtime_error(error); }
                    output.current = std::move(output.pending);
                    output.pending = {};
                    output.progress_ms = output.catalogues.progress_ms = now;
                } else {
                    require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving,
                        "Spells interest was rejected or invalidated");
                }
                return output.phase;
            }
        }
        if (!output.records[0].results.empty()) {
            if (widget.creature_spells.status == CreatureSpellViewStatus::ready
                && choice == CreatureSpellSelection{widget.creature_spells.selected_class, widget.creature_spells.selected_metamagic}) {
                require_with_context(widget.creature_spells.classes.empty() || browser_catalogues(session, views, output.catalogues),
                    "Installed Spells definitions are no longer complete");
                widget.creature_spell_selection.reset();
                output.phase = Phase::installed;
                return output.phase;
            }
            const bool acquiring = output.catalogues.phase == BrowserCataloguesPhase::loading;
            const auto phase = advance_browser_catalogues(session, views, now, output.catalogues);
            require_with_context(phase == BrowserCataloguesPhase::loading || phase == BrowserCataloguesPhase::ready, output.catalogues.diagnostic);
            if (phase != BrowserCataloguesPhase::ready) { return output.phase; }
            if (acquiring) { output.progress_ms = now; }
        }
        lease(output.progress_ms, now);
        if (waiting(views, output.current.request)) { return output.phase; }
        auto selected = selections(output, choice);
        if (!open_browser_records(session, views, output.selection.area_request, output.manifest_request,
                output.catalogues.manifest_request, selected, now, output.pending.request, error)) { throw std::runtime_error(error); }
        output.pending.selections = std::move(selected);
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        bool reset = false;
        try {
            reset = !release(session, views, widget, now, output, error);
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_spells(const BrowserSession& session, BrowserViews& views,
    CreatureWorkbenchViewState& widget, uint64_t now, BrowserSpells& output, std::string& error)
{
    ERRARE("[client/spells] cancel world {} owner {} current {} pending {}",
        output.selection.context.world, output.selection.object.to_ull(), output.current.request, output.pending.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Spells requires a connection reset");
        if (!release(session, views, widget, now, output, error)) { throw std::runtime_error(error); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::toolset
