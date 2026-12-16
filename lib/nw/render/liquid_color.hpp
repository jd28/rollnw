#pragma once

#include <glm/vec3.hpp>

#include <cmath>
#include <cstdint>

namespace nw::render {

// The surface and its spill light share the same packed sRGB tint.
inline glm::vec3 linear_liquid_tint(uint32_t word)
{
    const auto channel = [word](unsigned shift) {
        const float c = static_cast<float>((word >> shift) & 255u) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return {channel(20), channel(12), channel(4)};
}

} // namespace nw::render
