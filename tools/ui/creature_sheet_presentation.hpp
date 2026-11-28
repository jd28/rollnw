#pragma once

#include <nw/objects/ObjectInspection.hpp>

namespace nw::smalls {
struct Runtime;
}

namespace nw::toolset {

// The displayed sheet is a singleton: zero inspections releases it, one complete
// creature_sheet replaces it. Existing row/text/batch limits apply. Failure
// preserves the model. Only row text crosses into the installed UI script; no
// native object or server handle is published. No network/rule/object lookups.
// Call on publication/invalidation, then dirty the existing RmlSmallsDataModel.
// Clear before returning to native presentation or releasing the owning view.
bool publish_creature_sheet_inspections(smalls::Runtime& runtime,
    std::span<const ObjectInspection> input, std::string& error);

} // namespace nw::toolset
