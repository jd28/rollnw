#pragma once

#include "../../objects/ObjectHandle.hpp"

#include <glm/vec3.hpp>

#include <span>
#include <string>
#include <vector>

namespace nw {
struct Area;
}

namespace nwn1 {
struct AreaDuplicatePose {
    glm::vec3 position{0.0f}, orientation{0.0f};
    bool operator==(const AreaDuplicatePose&) const = default;
};
struct AreaDuplicatePlan {
    glm::vec3 offset{0.0f};
    std::vector<AreaDuplicatePose> poses;
    bool operator==(const AreaDuplicatePlan&) const = default;
};
// Ordered selection -> common NWN offset and aligned final duplicate poses.
// Caller validates direct membership and bounds the batch. Borrows native state
// for this synchronous owner-thread call only; no object allocation/publication.
// Door-only batches use zero offset before snapping to distinct free hooks.
// Empty/stale input or unavailable placements reject; failure preserves output.
bool plan_area_duplicate_placements(const nw::Area& area,
    std::span<const nw::ObjectHandle> objects, AreaDuplicatePlan& output, std::string& diagnostic);
} // namespace nwn1
