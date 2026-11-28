#pragma once

#include <nw/profiles/nwn1/area_door_hooks.hpp>

// Existing client call sites share the profile-owned implementation. No policy
// or native lifetime is owned by this compatibility header.
namespace nw::toolset {
using nwn1::area_door_hook_tile;
using nwn1::area_door_hook_type;
using nwn1::AreaDoorHook;
using nwn1::AreaDoorHookSnapshot;
using nwn1::build_area_door_hooks;
using nwn1::k_area_door_any_hook_type;
using nwn1::nearest_area_door_hook;
using nwn1::validate_area_door_hook_transforms;
} // namespace nw::toolset
