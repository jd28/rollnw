#include "browser_feats.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
using Phase = BrowserFeatsPhase;
using namespace server;
constexpr size_t assignment_batches_limit = 1 + (smalls::propset_snapshot_array_limit / smalls::propset_snapshot_page_limit + smalls::propset_snapshot_objects_limit - 1) / smalls::propset_snapshot_objects_limit;

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserFeats& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}

bool owns_widget(const CreatureWorkbenchViewState& widget, const BrowserFeats& demand)
{
    return demand.presentation_generation && widget.creature_feat_generation == demand.presentation_generation
        && widget.creature_feats.read_only && widget.creature_feats.object == demand.selection.object;
}

bool matches(const BrowserView& row, const BrowserFeats& demand)
{
    return row.kind == ViewKind::propset_baseline && row.parent == demand.selection.area_request
        && row.requested_scope == demand.area && row.manifest_request == demand.manifest_request
        && row.propset_selection == demand.pending && row.accepted.catalogue_generation == demand.catalogues.rules_generation;
}

void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/feats] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Feats acquisition timed out");
}

bool waiting(const BrowserViews& views)
{
    return !views.discovered || !views.outgoing.empty() || std::ranges::any_of(views.rows, [](const auto& row) {
        return row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving
            || (row.kind == ViewKind::propset_baseline && row.phase != BrowserViewPhase::empty);
    });
}

bool release(const BrowserSession& session, BrowserViews& views, CreatureWorkbenchViewState& widget,
    uint64_t now, BrowserFeats& demand, std::string& error)
{
    if (owns_widget(widget, demand)) { clear_active_creature_feats(widget); }
    demand.assignments.clear();
    if (demand.request && same_session(session, views, demand)) {
        const auto row = std::ranges::find(views.rows, demand.request, &BrowserView::request);
        if (row != views.rows.end()) {
            require_with_context(matches(*row, demand), "Feats cleanup request belongs to another consumer");
            if (!close_browser_views(views, {&demand.request, 1}, now, error)) { return false; }
        }
    }
    demand.request = 0; // BrowserViews owns any queued close through its acknowledgement.
    demand.pending = {};
    demand.closing = false;
    return cancel_browser_catalogues(session, views, now, demand.catalogues, error);
}

bool publish(const PropsetManifest& manifest, const RuleCatalogueCache& cache,
    CreatureWorkbenchViewState& widget, BrowserFeats& demand, std::string& error)
{
    CreatureFeatViewSnapshot rows;
    auto query = widget.creature_feat_query;
    if (!build_workbench_catalogue_feats(demand.binding, manifest, cache, demand.selection.object,
            demand.assignments, query, rows, error)) { return false; }
    publish_creature_feats(widget, std::move(rows));
    // Keep complete received values, not the filtered catalogue rows, for CAS.
    // Two copies plus framing must fit the bounded 64 KiB intent.
    constexpr uint32_t editable_entries_limit = 8000;
    if (demand.total <= editable_entries_limit) {
        PropsetArrayAssignmentBatch baseline;
        baseline.world = manifest.world;
        baseline.generation = manifest.generation;
        for (const auto& batch : demand.assignments) {
            for (const auto& field : batch.fields) {
                const auto values = std::span{batch.integers}.subspan(field.offset, field.count);
                baseline.expected.integers.insert(baseline.expected.integers.end(), values.begin(), values.end());
            }
        }
        if (std::ranges::is_sorted(baseline.expected.integers)) {
            baseline.fields = {{{demand.selection.object, demand.selected.schema, demand.selected.field},
                smalls::PropsetPrimitive::integer, 0, demand.total, 0, demand.total, 0}};
            baseline.desired = baseline.expected;
            widget.creature_feat_baseline = std::move(baseline);
        } else {
            widget.creature_feats.diagnostic = "Read-only: received feat assignments are not ordered.";
        }
    } else {
        widget.creature_feats.diagnostic = "Read-only: " + std::to_string(demand.total)
            + " assigned feats exceed the edit limit of " + std::to_string(editable_entries_limit) + ". The full list remains available for browsing.";
    }
    demand.presentation_generation = widget.creature_feat_generation;
    demand.query = std::move(query);
    return true;
}

bool collect(const BrowserSession& session, const BrowserViews& views, BrowserFeats& demand, std::string& error)
{
    PropsetBaseline batch;
    if (!build_browser_catalogue_propsets(session, views, demand.catalogues, demand.request, batch, error)) { return false; }
    require_with_context(batch.source_sequence == demand.selection.context.sequence, "Feats assignment source sequence changed");
    auto acquired = demand.acquired;
    auto total = demand.total;
    require_with_context(!batch.fields.empty(), "Feats assignment receipt has no field pages");
    if (demand.assignments.empty()) { total = batch.fields.front().total; }
    for (const auto& field : batch.fields) {
        ERRARE("[client/feats] owner {} schema {} field {} first {} count {} total {} expected first {} total {}",
            field.target.owner.to_ull(), field.target.schema, field.target.field, field.first, field.count, field.total, acquired, total);
        require_with_context(field.target == PropsetGrantedField{demand.selection.object, demand.selected.schema, demand.selected.field}
                && field.present && field.first == acquired && field.total == total
                && (field.count || (demand.assignments.empty() && batch.fields.size() == 1 && !total)),
            "Feats assignment pages are absent, incomplete or inconsistent");
        acquired += field.count;
    }
    require_with_context(acquired <= total && total <= smalls::propset_snapshot_array_limit
            && demand.assignments.size() < assignment_batches_limit,
        "Feats assignments exceed their bounded complete list");
    demand.assignments.push_back(std::move(batch));
    demand.total = total;
    demand.acquired = acquired;
    return true;
}
} // namespace

bool begin_browser_feats(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, const BrowserAreaSelection& selection,
    uint64_t manifest_request, uint64_t rules_request, const WorkbenchCatalogueBinding& binding,
    std::string_view active_resource, uint64_t now, BrowserFeats& output, std::string& error)
{
    ERRARE("[client/feats] begin world {} object {} schema request {} rules request {}",
        selection.context.world, selection.object.to_ull(), manifest_request, rules_request);
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Feats requires a connection reset");
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, selection)
                && selection.object.type == ObjectType::creature,
            "Feats selection is not a current server Creature");
        constexpr auto capabilities = read_information_views | read_rule_catalogues;
        require_with_context(views.discovered && (views.capabilities & capabilities) == capabilities,
            "Server catalogue/assignment capabilities are unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require_with_context(manifest && rules, "Feats requires live field and rule manifests");
        BrowserFeats next{.phase = Phase::loading, .selection = selection, .area = presentation.area, .binding = binding, .manifest_request = manifest_request, .manifest_generation = manifest->generation, .progress_ms = now};
        if (!select_workbench_catalogues({&binding, 1}, *manifest, rules->manifest(), {&next.selected, 1}, error)) { return false; }
        if (!begin_browser_catalogues(session, views, rules_request, {&next.selected.catalogue, 1}, now, next.catalogues, error)) { return false; }
        CreatureFeatViewSnapshot loading;
        loading.object = selection.object;
        loading.read_only = true;
        loading.diagnostic = "Loading feats...";
        if (!cancel_browser_feats(session, views, widget, now, output, error)) { return false; }
        changed = true;
        auto intent = selection;
        if (!apply_browser_area_selection(intent, session, views, viewer, presentation, active_resource, now, error)) {
            throw std::runtime_error(error);
        }
        publish_creature_feats(widget, std::move(loading));
        next.presentation_generation = widget.creature_feat_generation;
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

BrowserFeatsPhase advance_browser_feats(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    CreatureWorkbenchViewState& widget, std::string_view active_resource, uint64_t now, BrowserFeats& output)
{
    if (output.phase != Phase::loading && output.phase != Phase::installed) { return output.phase; }
    ERRARE("[client/feats] advance world {} owner {} request {} acquired {} total {} phase {}",
        output.selection.context.world, output.selection.object.to_ull(), output.request, output.acquired, output.total, int(output.phase));
    std::string error;
    try {
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, output.selection)
                && browser_selected_object(viewer, presentation) == output.selection.object && owns_widget(widget, output),
            "Feats selection, session or widget was replaced");
        const auto* manifest = browser_information(views, output.manifest_request);
        require_with_context(manifest && manifest->generation == output.manifest_generation, "Feats field manifest was closed or replaced");
        const bool acquiring = output.catalogues.phase == BrowserCataloguesPhase::loading;
        const auto phase = advance_browser_catalogues(session, views, now, output.catalogues);
        require_with_context(phase == BrowserCataloguesPhase::loading || phase == BrowserCataloguesPhase::ready, output.catalogues.diagnostic);
        if (phase != BrowserCataloguesPhase::ready) { return output.phase; }
        if (acquiring) { output.progress_ms = now; }
        const auto* cache = browser_catalogues(session, views, output.catalogues);
        require_with_context(cache, "Feats catalogue is no longer current");
        if (!output.request) {
            lease(output.progress_ms, now);
            if (waiting(views)) { return output.phase; }
            std::vector<PropsetViewSelection> selected;
            auto first = output.acquired;
            do {
                selected.push_back({output.selection.object, output.selected.view, smalls::PropsetClient::toolset, first});
                first += smalls::propset_snapshot_page_limit;
            } while (!output.assignments.empty() && first < output.total && selected.size() < smalls::propset_snapshot_objects_limit);
            if (!open_browser_propsets(session, views, output.selection.area_request, output.manifest_request,
                    selected, now, output.request, error, output.catalogues.rules_generation)) { throw std::runtime_error(error); }
            output.pending = std::ranges::find(views.rows, output.request, &BrowserView::request)->propset_selection;
            return output.phase;
        }
        const auto row = std::ranges::find(views.rows, output.request, &BrowserView::request);
        if (row == views.rows.end()) {
            require_with_context(output.phase == Phase::loading && output.closing && !output.assignments.empty() && output.acquired < output.total,
                "Feats interest disappeared before completion or while installed");
            output.request = 0;
            output.closing = false;
            output.progress_ms = now;
            return output.phase;
        }
        require_with_context(matches(*row, output) && !row->cancelled, "Feats request was replaced or cancelled");
        if (row->phase != BrowserViewPhase::live || output.phase == Phase::loading) { lease(row->progress_ms, now); }
        if (output.phase == Phase::installed) {
            require_with_context(row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live,
                "Installed Feats interest was closed or invalidated");
            if (output.query != widget.creature_feat_query && !publish(*manifest, *cache, widget, output, error)) { throw std::runtime_error(error); }
            return output.phase;
        }
        if (row->phase == BrowserViewPhase::ready) {
            if (!views.outgoing.empty()) { return output.phase; }
            if (!collect(session, views, output, error)) { throw std::runtime_error(error); }
            if (output.acquired == output.total) {
                if (!publish(*manifest, *cache, widget, output, error)) { throw std::runtime_error(error); }
                output.phase = Phase::installed;
            }
            if (!install_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error); }
        } else if (row->phase == BrowserViewPhase::live) {
            if (!views.outgoing.empty()) { return output.phase; }
            if (!close_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error); }
            output.closing = true;
        } else {
            require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving
                    || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::closing,
                "Feats interest was rejected or invalidated");
        }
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

bool cancel_browser_feats(const BrowserSession& session, BrowserViews& views,
    CreatureWorkbenchViewState& widget, uint64_t now, BrowserFeats& output, std::string& error)
{
    ERRARE("[client/feats] cancel world {} owner {} request {}", output.selection.context.world, output.selection.object.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Feats requires a connection reset");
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
