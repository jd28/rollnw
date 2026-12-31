#pragma once

#include "NavGeometry.hpp"

#include "../objects/AreaTransforms.hpp"
#include "../resources/assets.hpp"

namespace nw::nav {

// The simulation supplies instantiated objects, the client supplies replicated
// game visuals. Both use the same PWK/DWK selection and world transforms.
struct NavObstacleInput {
    ObjectHandle object{};
    Resource resource;
    AreaObjectTransformInput transform;
    NavGeometryKind kind = NavGeometryKind::placeable_pwk;
    int32_t door_state = 0;
};

NavObjectGeometryStats build_object_nav_obstacles(std::span<const NavObstacleInput> rows,
    const ResourceManager& resources, NavObjectObstacleSnapshot& output);

} // namespace nw::nav
