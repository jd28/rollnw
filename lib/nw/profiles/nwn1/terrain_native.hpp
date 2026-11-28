#pragma once

namespace nw::smalls {
struct Runtime;
}

namespace nwn1 {
// Exposes the explicitly imported core.terrain_native module; registration does
// not select it as the active profile policy.
void register_terrain_native(nw::smalls::Runtime& runtime);
}
