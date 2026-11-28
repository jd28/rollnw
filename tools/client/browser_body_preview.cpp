#include "browser_body_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using Phase = BrowserBodyPreviewsPhase;
using namespace server;
constexpr uint32_t capabilities = read_information_views | read_rule_catalogues;

const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserBodyPreviews& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}
bool owns(const render::viewer::ViewerSession& viewer, const BrowserBodyPreviews& demand)
{
    return viewer.scene() && viewer.scene()->external_object_identities
        && viewer.scene_generation() == demand.selection.scene_generation
        && viewer.prepared_visual_publication() == demand.publication;
}
bool matches(const BrowserView& row, const BrowserBodyPreviews& demand)
{
    return row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.requested_scope == demand.area && !row.inventory_request && row.manifest_request == demand.manifest_request
        && row.rules_request == demand.rules_request && row.record_selections == demand.selections
        && row.accepted.propset_generation == demand.manifest_generation
        && row.accepted.manifest_subscription == demand.information_context.subscription
        && row.accepted.catalogue_generation == demand.rules_generation;
}
void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/body-preview] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Body preview acquisition or acknowledgement timed out");
}
bool release(const BrowserSession& session, BrowserViews& views, render::viewer::ViewerSession& viewer,
    uint64_t now, BrowserBodyPreviews& demand, std::string& error)
{
    bool restored = true;
    if (demand.displaced[0] && owns(viewer, demand)) {
        if (!same_session(session, views, demand) || session.phase != BrowserPhase::ready
            || kernel::services().generation() != demand.selection.service_generation) {
            viewer.clear();
        } else {
            const auto result = viewer.exchange_prepared_area_visuals(demand.selection.scene_generation, demand.publication, demand.displaced);
            restored = result.ok();
            if (!restored) {
                error = result.diagnostic;
                // Invalid input also leaves our body installed; it must not
                // survive releasing its restoration/source lifetime.
                if (owns(viewer, demand)) { viewer.clear(); }
            }
        }
    }
    demand.displaced[0].reset();
    demand.assets = {};
    const auto restoration_error = error;
    if (same_session(session, views, demand)) {
        if (const auto* row = find(views, demand.request)) {
            require_with_context(matches(*row, demand), "Body preview cleanup request belongs to another consumer");
            if (!close_browser_views(views, {&demand.request, 1}, now, error)) { return false; }
        }
    }
    demand.request = 0;
    if (!restored) { error = restoration_error; }
    return restored;
}
} // namespace

bool begin_browser_body_previews(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, uint64_t manifest_request, uint64_t rules_request,
    std::span<const BodyPreviewBinding> bindings, uint64_t now, BrowserBodyPreviews& output, std::string& error)
{
    const auto owner = viewer.active_object();
    ERRARE("[client/body-preview] begin owner {} schema request {} rules request {}", owner.to_ull(), manifest_request, rules_request);
    error.clear();
    try {
        require_with_context(output.phase != Phase::reset_required && owner.type == ObjectType::creature,
            "Body preview requires a selected Creature and no pending connection reset");
        const auto selection = capture_browser_area_selection(session, views, viewer, presentation, active_resource, owner);
        require_with_context(selection.has_value(), "Body preview owner is not a current server Area member");
        require_with_context(views.discovered && (views.capabilities & capabilities) == capabilities,
            "Server body preview capabilities are unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        const auto* metadata = find(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require_with_context(manifest && metadata && rules, "Body preview requires live information and rules manifests");
        BrowserBodyPreviews next{.phase = Phase::loading, .selection = *selection, .area = presentation.area, .information_context = metadata->accepted.key.context, .rules_context = rules->manifest().context, .manifest_request = manifest_request, .manifest_generation = manifest->generation, .rules_request = rules_request, .rules_generation = rules->manifest().generation, .started_ms = now};
        if (!select_workbench_body_previews(bindings, *manifest, {&owner, 1}, next.selections, error)) { return false; }
        next.bindings.assign(bindings.begin(), bindings.end());
        const auto* parent = find(views, selection->area_request);
        const auto* snapshot = parent ? std::get_if<AreaViewSnapshot>(&parent->snapshot) : nullptr;
        require_with_context(snapshot != nullptr, "Body preview Area snapshot is unavailable");
        const auto object = std::ranges::find(snapshot->view.objects, owner, &ViewObject::object);
        require_with_context(object != snapshot->view.objects.end(), "Body preview spatial row is unavailable");
        next.placement = {object->position, object->orientation, object->scale};
        glm::mat4 transform;
        require_with_context(!build_area_object_world_transforms({&next.placement, 1}, {&transform, 1}).rejected_count
                && glm::all(glm::greaterThan(next.placement.scale, glm::vec3{0.0f})),
            "Body preview spatial row is invalid");
        require_with_context(viewer.prepared_visual_publication() != UINT64_MAX, "Body preview publication is exhausted");
        if (!cancel_browser_body_previews(session, views, viewer, now, output, error)) { return false; }
        next.publication = viewer.prepared_visual_publication();
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserBodyPreviewsPhase advance_browser_body_previews(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, uint64_t now, BrowserBodyPreviews& output)
{
    if (output.phase == Phase::idle || output.phase == Phase::failed || output.phase == Phase::reset_required) { return output.phase; }
    ERRARE("[client/body-preview] advance owner {} request {} phase {}", output.selection.object.to_ull(), output.request, int(output.phase));
    std::string error;
    if (viewer.active_object() != output.selection.object
        || output.selection.resource > session.catalog.size()
        || !output.selection.resource || session.catalog[output.selection.resource - 1].path != active_resource) {
        (void)cancel_browser_body_previews(session, views, viewer, now, output, error);
        return output.phase;
    }
    bool reset = false;
    try {
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, output.selection)
                && owns(viewer, output) && views.discovered && (views.capabilities & capabilities) == capabilities,
            "Body preview session, source, scene or publication was replaced");
        const auto* manifest = browser_information(views, output.manifest_request);
        const auto* metadata = find(views, output.manifest_request);
        const auto* rules = browser_rule_catalogues(views, output.rules_request);
        require_with_context(manifest && metadata && manifest->generation == output.manifest_generation
                && metadata->accepted.key.context == output.information_context && rules
                && rules->manifest().context == output.rules_context && rules->manifest().generation == output.rules_generation,
            "Body preview information or rules metadata was replaced");
        if (!output.request) {
            lease(output.started_ms, now);
            if (browser_records_waiting(views)) { return output.phase; }
            if (!open_browser_records(session, views, output.selection.area_request, output.manifest_request, output.rules_request,
                    output.selections, now, output.request, error)) { throw std::runtime_error(error_with_context(error)); }
            return output.phase;
        }
        const auto* row = find(views, output.request);
        require_with_context(row && matches(*row, output) && !row->cancelled, "Body preview request was replaced or cancelled");
        if (output.phase == Phase::installed) {
            require_with_context((row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                    && row->accepted.key.context.sequence == output.selection.context.sequence,
                "Installed body preview interest was invalidated");
            if (row->phase == BrowserViewPhase::applying) { lease(row->progress_ms, now); }
            return output.phase;
        }
        lease(row->progress_ms, now);
        require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready,
            "Body preview interest was rejected or invalidated");
        if (row->phase != BrowserViewPhase::ready) { return output.phase; }
        if (output.assets.model_assets.phase == NwnModelAssetPhase::idle) {
            InformationRecordsView received;
            if (!build_browser_record_values(views, output.request, received, error)) { throw std::runtime_error(error_with_context(error)); }
            auto request = row->accepted;
            request.op = ViewInterestOp::open;
            request.key.context = {output.selection.context.world, 0, 0};
            request.source_sequence = output.selection.context.sequence;
            request.records = output.selections;
            WorkbenchBodyPreviews values;
            if (!build_workbench_body_previews(output.bindings, *manifest, request, received, values, error)
                || !begin_nwn_body_assets(session, kernel::resman(), values, output.assets, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return output.phase;
        }
        if (output.assets.model_assets.phase != NwnModelAssetPhase::ready) {
            const auto phase = advance_nwn_model_assets(session, kernel::resman(), output.assets.model_assets);
            require_with_context(phase != NwnModelAssetPhase::failed, output.assets.model_assets.diagnostic);
            return output.phase;
        }
        if (!views.outgoing.empty()) { return output.phase; }
        std::vector<uint64_t> retained;
        for (const auto& other : views.rows) {
            if (other.kind == ViewKind::information_records && other.phase == BrowserViewPhase::live) { retained.push_back(other.request); }
        }
        if (!publish_nwn_model_assets(session, kernel::resman(), output.assets.model_assets, error)) { throw std::runtime_error(error_with_context(error)); }
        std::array<std::unique_ptr<render::viewer::PreviewScene>, 1> scenes;
        if (!build_nwn_body_scenes(session, output.assets, viewer.render_resources(), scenes, error)) { throw std::runtime_error(error_with_context(error)); }
        auto result = render::viewer::place_prepared_creature_scenes({&output.placement, 1}, scenes);
        require_with_context(result.ok(), result.diagnostic);
        result = viewer.exchange_prepared_area_visuals(output.selection.scene_generation, output.publication, scenes);
        reset = result.status == render::viewer::ObjectVisualRefreshStatus::failed;
        require_with_context(result.ok(), result.diagnostic);
        output.displaced = std::move(scenes);
        output.publication = viewer.prepared_visual_publication();
        reset = true; // A failed applied transition after handoff requires reset.
        if (!install_browser_views(views, {&output.request, 1}, now, error, retained)) { throw std::runtime_error(error_with_context(error)); }
        output.assets = {};
        output.phase = Phase::installed;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        // Clear only the scene we just mutated, never a successor publication.
        if (reset && owns(viewer, output)) { viewer.clear(); }
        try {
            if (!release(session, views, viewer, now, output, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_body_previews(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, uint64_t now, BrowserBodyPreviews& output, std::string& error)
{
    ERRARE("[client/body-preview] cancel owner {} request {}", output.selection.object.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Body preview requires a connection reset");
        if (!release(session, views, viewer, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
