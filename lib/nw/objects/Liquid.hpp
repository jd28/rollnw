#pragma once

#include <cstdint>
#include <optional>

namespace nw {

// Native CAF tile extension, independent of the NWN terrain catalog. Zero
// leaves imported materials untouched. Bits 0..2 select the surface, bit 3
// enables the optional sRGB RRGGBB tint in bits 4..27, including black.
enum class LiquidStyle : uint8_t { inherited,
    water,
    glacial,
    silt,
    blood,
    slime,
    lava,
    flowing_lava };
constexpr uint32_t liquid_word_limit = 0x0fffffff;

[[nodiscard]] constexpr uint32_t pack_liquid(
    LiquidStyle style, std::optional<uint32_t> rgb = {}) noexcept
{
    if (style == LiquidStyle::inherited) { return 0; }
    if (style > LiquidStyle::flowing_lava || (rgb && *rgb > 0xffffff)) { return UINT32_MAX; }
    return static_cast<uint32_t>(style) | (rgb ? (*rgb << 4) | 8u : 0u);
}

[[nodiscard]] constexpr bool valid_liquid(uint32_t word) noexcept
{
    if (word == 0) { return true; }
    return (word & 7u) != 0 && word <= liquid_word_limit && ((word & 8u) || word < 8u);
}

} // namespace nw
