#include "browser_membership_assets.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <numeric>

namespace nw::toolset {

bool advance_browser_membership_assets(BrowserSession& session, const BrowserViews& views,
    render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    uint64_t now, BrowserMembershipAssets& output, std::string& error)
{
    ERRARE("[client/membership-assets] request {} completed {}", presentation.area_request, output.completed);
    error.clear();
    try {
        const auto found = std::ranges::find(views.rows, presentation.area_request, &BrowserView::request);
        require_with_context(found != views.rows.end(), "Membership preparation has no Area view");
        const auto index = static_cast<size_t>(found - views.rows.begin());
        require_with_context(index < views.area_updates.size() && found->phase == BrowserViewPhase::live
                && !found->cancelled && found->accepted.membership_updates && found->accepted.key.context == presentation.context
                && session.phase == BrowserPhase::ready && views.world == session.dependencies.world
                && views.generation == session.generation && presentation.catalog_generation == session.generation
                && presentation.session_directory == session.directory && presentation.service_generation == kernel::services().generation()
                && viewer.scene() && viewer.scene_generation() == presentation.scene_generation,
            "Membership preparation has a stale Area/session");
        const auto& update = views.area_updates[index];
        const auto* delta = std::get_if<server::AreaMembershipDelta>(&update.snapshot);
        require_with_context(delta && update.phase == BrowserViewPhase::ready && now >= update.progress_ms
                && now - update.progress_ms < server::view_transfer_lease_ms && delta->context == update.key.context
                && delta->baseline == presentation.context.sequence && delta->area == presentation.area,
            "Membership preparation has a stale or expired update");
        auto& resources = kernel::resman();
        if (!output.request) {
            require_with_context(server::validate_area_membership_deltas({delta, 1}, error), error);
            BrowserMembershipAssets next;
            next.request = presentation.area_request;
            next.key = update.key;
            next.scene_generation = viewer.scene_generation();
            next.publication = viewer.prepared_visual_publication();
            next.resource_generation = resources.generation();
            next.scenes.resize(delta->inserted.objects.size());
            output = std::move(next);
        }
        require_with_context(output.request == presentation.area_request && output.key == update.key
                && output.scene_generation == viewer.scene_generation() && output.publication == viewer.prepared_visual_publication()
                && output.resource_generation == resources.generation() && output.scenes.size() == delta->inserted.objects.size()
                && output.completed <= output.scenes.size(),
            "Membership preparation changed while assets were loading");
        if (output.completed == output.scenes.size()) {
            if (!delta->tiles.empty()) {
                require_with_context(found->accepted.membership_updates,
                    "Combined membership preparation requires membership updates");
                if (!output.tiles) {
                    const auto* installed = std::get_if<server::AreaViewSnapshot>(&found->snapshot);
                    require_with_context(installed, "Combined membership has no installed Area");
                    NwnTileAssets tiles;
                    const server::AreaTileDelta changed{delta->context, delta->baseline, delta->area, delta->tiles};
                    require_with_context(begin_nwn_area_tile_assets(session, resources, *installed, changed, tiles, error), error);
                    output.tiles = std::move(tiles);
                    return false;
                }
                if (output.tiles->phase != NwnTileAssetPhase::ready) {
                    const auto phase = advance_nwn_tile_assets(session, resources, *output.tiles);
                    require_with_context(phase != NwnTileAssetPhase::failed, output.tiles->diagnostic);
                    return false;
                }
            }
            return true;
        }
        const auto count = std::min(size_t{16}, output.scenes.size() - output.completed);
        if (!output.assets) {
            std::array<uint32_t, 16> indices;
            std::iota(indices.begin(), indices.end(), static_cast<uint32_t>(output.completed));
            NwnAreaAssets assets;
            require_with_context(begin_nwn_area_member_assets(session, resources, *delta,
                                     std::span{indices}.first(count), found->toolset ? ObjectVisualRenderMode::toolset : ObjectVisualRenderMode::game,
                                     assets, error),
                error);
            output.assets = std::move(assets);
            return false;
        }
        if (output.assets->tiles.phase != NwnTileAssetPhase::ready) {
            const auto phase = advance_nwn_area_assets(session, resources, *output.assets);
            require_with_context(phase != NwnTileAssetPhase::failed, output.assets->tiles.diagnostic);
            return false;
        }
        require_with_context(publish_nwn_area_assets(session, resources, *output.assets, error), error);
        require_with_context(build_nwn_area_member_scenes(session, *output.assets, *delta, viewer.render_resources(),
                                 std::span{output.scenes}.subspan(output.completed, count), error),
            error);
        output.resource_generation = resources.generation();
        output.completed += count;
        output.assets.reset();
        return output.completed == output.scenes.size() && delta->tiles.empty();
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
