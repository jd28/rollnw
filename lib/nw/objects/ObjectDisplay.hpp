#pragma once

#include "ObjectHandle.hpp"

#include <string>
#include <vector>

namespace nw {

// Consumer projection layouts, not profile storage. Marker diagnostics own their
// text and model names. Sound fields describe the existing radius/elevation
// display. Profiles resolve their own schemas/rules into these rows.
struct ObjectMarkerDisplay {
    std::string model;
    int32_t appearance = -1;
    std::string error;
    bool valid() const noexcept { return appearance >= 0 && !model.empty() && error.empty(); }
};
struct ObjectSoundDisplay {
    bool operator==(const ObjectSoundDisplay&) const = default;
    float distance_min = 0.0f, distance_max = 0.0f, elevation = 0.0f;
    bool positional = false, random_position = false;
};
struct ObjectNameSelection {
    ObjectHandle object{};
    bool last = false;
};

// Profile inputs are opaque integers; no native creature or propset is required.
struct CreatureModelSelection {
    int32_t appearance = -1, body_variant = 0;
};

// Ordered root candidates and already-resolved assembly policy. Owned for use
// across asynchronous acquisition; no resource or VM references escape.
struct CreatureModelDisplay {
    std::vector<std::string> models;
    std::string error;
    float wing_tail_scale = 1.0f, helmet_scale = 1.0f, hand_item_scale = 1.0f;
    bool humanoid = false, hand_item_visible = true;
    bool valid() const noexcept { return error.empty() && !models.empty(); }
};

struct CreatureModelBinding {
    CreatureModelSelection selection;
    CreatureModelDisplay display;
    std::string model; // First available candidate, fixed before acquisition.
};

// Metadata only; the profile interprets its model-kind/slot vocabulary.
struct SceneModelSelection {
    int32_t type = 0, kind = 0, slot = -1, part = 0;
    bool humanoid = false, hand_item_visible = true;
};
struct ToolsetModelSelection {
    int32_t type = 0;
    bool positional = false, random_position = false;
};
struct ToolsetModelDisplay {
    std::string model; // Empty means procedural fallback, with no resource request.
    float scale = 1.0f;
    bool render = true; // False means CPU geometry, not textured rendering.
};

} // namespace nw
