#pragma once

#include "../objects/ObjectHandle.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <vector>

namespace nw {

// A one-shot presentation event. Zero flight ticks plays at the target.
// Positions are copied at application so the caster can leave after release.
struct VisualCue {
    ObjectHandle source{};
    ObjectHandle target{};
    glm::vec3 origin{0};
    glm::vec3 destination{0};
    int32_t visual = -1;
    uint16_t flight_ticks = 0;
};

// Borrow the world's output buffer on the simulation thread. Nested calls
// restore the enclosing world. Outside a simulation play_visual returns false.
std::vector<VisualCue>* bind_visual_cues(std::vector<VisualCue>* outputs) noexcept;

} // namespace nw
