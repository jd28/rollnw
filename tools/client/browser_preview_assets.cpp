#include "browser_preview_assets.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace nw::toolset {
namespace {
void validate(const BrowserSession& session, const BrowserViews& views, const BrowserPreview& preview,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation, uint64_t now)
{
    const auto found = std::ranges::find(views.rows, presentation.area_request, &BrowserView::request);
    require_with_context(found != views.rows.end() && found->phase == BrowserViewPhase::live && !found->cancelled
            && found->accepted.key.context == presentation.context && found->accepted.area == presentation.area
            && preview.active && !preview.cancelled && preview.snapshot && preview.area == presentation.area
            && preview.receiver.phase == server::ViewTransferPhase::complete && preview.receiver.pending
            && preview.key.context == preview.snapshot->context && preview.snapshot->scope == presentation.area
            && preview.parent == presentation.context.subscription && preview.key.context.world == views.world
            && preview.objects && preview.objects <= 4 && preview.snapshot->view.objects.size() == preview.objects
            && now >= preview.started_ms && now - preview.started_ms < server::view_transfer_lease_ms,
        "Preview is incomplete, cancelled, expired or detached from its Area");
    require_with_context(session.phase == BrowserPhase::ready && session.dependencies.world == views.world
            && views.generation == session.generation && presentation.catalog_generation == session.generation
            && presentation.session_directory == session.directory && presentation.service_generation == kernel::services().generation()
            && viewer.scene() && viewer.scene_generation() == presentation.scene_generation,
        "Preview has a stale session or viewport");
}
void validate_staging(const BrowserPreview& preview, const render::viewer::ViewerSession& viewer,
    const BrowserPreviewAssets& state)
{
    require_with_context(state.key == preview.key && !state.installed
            && state.scene_generation == viewer.scene_generation() && state.publication == viewer.prepared_visual_publication()
            && state.resource_generation == kernel::resman().generation() && state.objects.size() == preview.objects,
        "Preview staging changed while assets were loading");
}
}

bool advance_browser_preview_assets(BrowserSession& session, const BrowserViews& views, const BrowserPreview& preview,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation, uint64_t now,
    BrowserPreviewAssets& output, std::string& error)
{
    ERRARE("[client/preview-assets] request {} area {}", preview.key.context.subscription, preview.area.to_ull());
    error.clear();
    try {
        validate(session, views, preview, viewer, presentation, now);
        if (!output.key.context.subscription) {
            BrowserPreviewAssets staged;
            staged.key = preview.key;
            staged.scene_generation = viewer.scene_generation();
            staged.publication = viewer.prepared_visual_publication();
            staged.resource_generation = kernel::resman().generation();
            for (const auto& row : preview.snapshot->view.objects) {
                staged.objects.push_back(row.object);
            }
            std::array<uint32_t, 4> indices;
            std::iota(indices.begin(), indices.end(), 0u);
            NwnAreaAssets assets;
            require_with_context(begin_nwn_visual_assets(session, kernel::resman(), *preview.snapshot,
                                     std::span{indices}.first(preview.objects), ObjectVisualRenderMode::toolset, assets, error),
                error);
            staged.assets = std::move(assets);
            staged.scenes.resize(preview.objects);
            output = std::move(staged);
            return false;
        }
        validate_staging(preview, viewer, output);
        if (output.ready) { return true; }
        require_with_context(output.assets.has_value(), "Preview acquisition is missing");
        if (output.assets->tiles.phase != NwnTileAssetPhase::ready) {
            require_with_context(advance_nwn_area_assets(session, kernel::resman(), *output.assets) != NwnTileAssetPhase::failed,
                output.assets->tiles.diagnostic);
            return false;
        }
        require_with_context(publish_nwn_area_assets(session, kernel::resman(), *output.assets, error), error);
        require_with_context(build_nwn_visual_scenes(session, *output.assets, *preview.snapshot, viewer.render_resources(), output.scenes, error), error);
        require_with_context(render::viewer::prepare_object_ghosts(output.scenes, 0.45f, error), error);
        output.resource_generation = kernel::resman().generation();
        output.assets.reset();
        output.ready = true;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_preview_ghost(const BrowserSession& session, const BrowserViews& views, const BrowserPreview& preview,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation, uint64_t now,
    BrowserPreviewAssets& state, std::string& error)
{
    ERRARE("[client/preview-assets] request {} area {}", preview.key.context.subscription, preview.area.to_ull());
    error.clear();
    try {
        validate(session, views, preview, viewer, presentation, now);
        validate_staging(preview, viewer, state);
        require_with_context(state.ready && state.scenes.size() == state.objects.size(), "Preview scenes are not ready");
        for (size_t i = 0; i < state.scenes.size(); ++i) {
            require_with_context(state.scenes[i] && state.scenes[i]->active_object == state.objects[i]
                    && state.objects[i] == preview.snapshot->view.objects[i].object,
                "Preview scene identity changed before installation");
        }
        const auto result = viewer.update_prepared_area_memberships(state.scene_generation, state.publication, {}, state.scenes);
        require_with_context(result.ok(), result.diagnostic);
        state.publication = viewer.prepared_visual_publication();
        state.installed = true;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool move_browser_preview_ghosts(const BrowserSession& session, const BrowserViews& views, const BrowserPreview& preview,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation, uint64_t now,
    const BrowserPreviewAssets& state, std::span<const ObjectSpatialState> input, std::string& error)
{
    ERRARE("[client/preview-assets] move request {} rows {}", preview.key.context.subscription, input.size());
    error.clear();
    try {
        validate(session, views, preview, viewer, presentation, now);
        require_with_context(state.installed && state.key == preview.key
                && state.scene_generation == viewer.scene_generation() && state.publication == viewer.prepared_visual_publication()
                && input.size() == preview.objects && state.objects.size() == input.size(),
            "Preview motion has a stale installation or mismatched rows");
        const auto finite = [](glm::vec3 value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        };
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[client/preview-assets] motion row {} owner {}", i, row.owner.to_ull());
            require_with_context(row.owner == state.objects[i] && row.owner == preview.snapshot->view.objects[i].object
                    && row.area == preview.area.id && finite(row.position) && finite(row.orientation) && finite(row.scale)
                    && row.scale.x > 0 && row.scale.y > 0 && row.scale.z > 0
                    && std::ranges::count(viewer.scene()->area_objects, row.owner) == 1,
                "Preview motion has an invalid owner or pose");
        }
        const auto result = viewer.update_area_object_spatial_states(input);
        require_with_context(result.input_count == input.size() && !result.rejected_input_count,
            "Preview motion was not applied");
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool remove_browser_preview_ghost(render::viewer::ViewerSession& viewer, BrowserPreviewAssets& state, std::string& error)
{
    error.clear();
    if (!state.installed || !viewer.scene() || viewer.scene_generation() != state.scene_generation) {
        state = {};
        return true;
    }
    const auto result = viewer.update_prepared_area_memberships(state.scene_generation, state.publication, state.objects, {});
    if (!result.ok()) {
        error = result.diagnostic;
        return false;
    }
    state = {};
    return true;
}
} // namespace nw::toolset
