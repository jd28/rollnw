#pragma once

#include "../objects/AreaTileFields.hpp"
#include "view_subscriptions.hpp"

namespace nw::server {

constexpr size_t view_membership_retained_bytes_limit = 64 * 1024 * 1024;

// Trusted owner-thread preparation before durable acceptance: <=16 unique root
// slots and <=128 sorted unique (Area, object) targets, all one direction.
// Optional <=2048 prepared tile rows belong to these same roots; changed rows
// are retained and charged with the membership payload.
// Retained native objects and prepared displays remain pinned throughout.
// Output aligns with slots; sequence is assigned only during committed publication.
// Charges retained owned capacities globally, excluding the oldest cut evicted
// by each changed root. Reserves publication capacity, but changes no revisions.
// Invalid input, unavailable visuals or excess budget preserve output and return
// false. Caller may use full resync without rejecting an otherwise valid edit.
bool prepare_view_membership_updates(ViewAuthority& authority, std::span<const uint32_t> slots,
    std::span<const WorkspaceAreaMemberGrant> targets, bool restoring,
    std::vector<ViewAreaCut>& output, std::string& error,
    std::span<const AreaTileFieldRow> tiles = {});

} // namespace nw::server
