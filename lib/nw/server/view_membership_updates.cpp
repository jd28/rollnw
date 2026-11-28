#include "view_membership_updates.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"

#include <algorithm>

namespace nw::server {

bool prepare_view_membership_updates(ViewAuthority& authority, std::span<const uint32_t> slots,
    std::span<const WorkspaceAreaMemberGrant> targets, bool restoring,
    std::vector<ViewAreaCut>& output, std::string& error,
    std::span<const AreaTileFieldRow> tiles)
{
    ERRARE("[server/membership-views] prepare roots={} targets={} restoring={}", slots.size(), targets.size(), restoring);
    error.clear();
    try {
        require_with_context(authority.world && !slots.empty() && slots.size() <= view_batch_limit
                && !targets.empty() && targets.size() <= area_membership_delta_rows_limit
                && std::ranges::is_sorted(targets) && std::adjacent_find(targets.begin(), targets.end()) == targets.end(),
            "Invalid membership publication batch");
        require_with_context(tiles.size() <= area_tile_delta_rows_limit, "Membership tile publication exceeds cell limit");
        std::array<bool, view_root_limit> changed{};
        for (auto slot : slots) {
            require_with_context(slot < authority.roots.size() && !changed[slot]
                    && authority.roots[slot].source.document && authority.roots[slot].source.object.type == ObjectType::area,
                "Invalid or duplicate membership publication root");
            changed[slot] = true;
        }
        size_t retained = 0;
        const auto charge = [&](size_t bytes) {
            require_with_context(bytes <= view_membership_retained_bytes_limit - retained,
                "Retained membership display budget exceeded");
            retained += bytes;
        };
        for (size_t i = 0; i < authority.roots.size(); ++i) {
            const auto& cuts = authority.roots[i].area_changes;
            require_with_context(cuts.size() <= view_area_cuts_limit, "Invalid retained area cut count");
            const size_t first = changed[i] && cuts.size() == view_area_cuts_limit ? 1 : 0;
            for (size_t n = first; n < cuts.size(); ++n) {
                charge(cuts[n].membership_bytes);
            }
        }
        std::vector<ViewAreaCut> staged(slots.size());
        size_t selected_count = 0;
        size_t selected_tiles = 0;
        for (size_t i = 0; i < slots.size(); ++i) {
            auto& root = authority.roots[slots[i]];
            auto& cut = staged[i];
            std::vector<ObjectHandle> selected;
            for (const auto& target : targets) {
                if (target.area == root.source.object) { selected.push_back(target.object); }
            }
            require_with_context(!selected.empty(), "Membership publication root has no changed members");
            selected_count += selected.size();
            cut.baseline = root.changed_sequence;
            cut.membership_bytes = sizeof(ViewAreaCut);
            if (restoring) {
                size_t bytes = 0;
                require_with_context(capture_workspace_object_visuals(kernel::objects(), authority.world,
                                         selected, true, cut.inserted, error, &bytes),
                    error);
                cut.membership_bytes += bytes;
            } else {
                cut.removed = std::move(selected);
                std::ranges::sort(cut.removed, {}, &ObjectHandle::to_ull);
                cut.membership_bytes += cut.removed.capacity() * sizeof(ObjectHandle);
            }
            for (const auto& row : tiles) {
                if (row.owner != root.source.object) { continue; }
                ++selected_tiles;
                if (row.before == row.after) { continue; }
                require_with_context(cut.tiles.empty() || cut.tiles.back().index < row.tile,
                    "Membership tile publication rows are not ordered");
                cut.tiles.push_back({row.tile, row.after});
            }
            cut.membership_bytes += cut.tiles.capacity() * sizeof(AreaTileDeltaRow);
            charge(cut.membership_bytes);
            root.area_changes.reserve(view_area_cuts_limit);
        }
        require_with_context(selected_count == targets.size(), "Membership publication target has no selected root");
        require_with_context(selected_tiles == tiles.size(), "Membership tile publication has no selected root");
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
