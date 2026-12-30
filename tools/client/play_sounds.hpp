#pragma once

#include <nw/objects/ObjectHandle.hpp>
#include <nw/resources/assets.hpp>

#include <vector>

namespace nw::toolset {

// Per-frame presentation requests, consumed in order by the SDL client.
// An empty resource stops only that caster's hand and voice sounds.
// Unowned sounds (flights and hits) outlive the cast that produced them.
struct PlaySound {
    Resref resource;
    ObjectHandle caster{};
    float offset_seconds = 0.0f;
    float duration_seconds = 0.0f; // Zero plays the remainder of the clip.
};

using PlaySounds = std::vector<PlaySound>;

} // namespace nw::toolset
