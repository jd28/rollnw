#pragma once

#include <nw/objects/AreaDoorHooks.hpp>

// Existing client call sites share the core tiled-area door-hook helpers.
namespace nw::toolset {
using nw::area_door_hook_tile;
using nw::area_door_hook_type;
using nw::AreaDoorHook;
using nw::AreaDoorHookSnapshot;
using nw::build_area_door_hooks;
using nw::k_area_door_any_hook_type;
using nw::nearest_area_door_hook;
using nw::validate_area_door_hook_transforms;
} // namespace nw::toolset
