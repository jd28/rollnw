#pragma once

#include "../objects/ObjectHandle.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <vector>

namespace nw {

// Complete visible attachment set. Equal rows share a single particle system.
struct EffectVisual {
    ObjectHandle target{};
    int32_t visual = -1;

    bool operator==(const EffectVisual&) const = default;
};

inline constexpr size_t effect_visual_limit = 256;

// Project one actor's applied effects. Detached previews can display the
// result on a different model from the object holding the effects.
void append_effect_visuals(std::vector<EffectVisual>& output, ObjectHandle actor, ObjectHandle model);

// Private to the controlled actor. One countdown per spell, including linked groups.
struct ActiveSpell {
    int32_t spell = -1;
    uint8_t percent = 0;

    bool operator==(const ActiveSpell&) const = default;
};

inline constexpr size_t active_spell_limit = 32;
std::vector<ActiveSpell> project_active_spells(ObjectHandle actor);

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
